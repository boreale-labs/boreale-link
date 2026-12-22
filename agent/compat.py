#!/usr/bin/env python3
"""Which releases of the agent, the apps and the integration work together.

Nothing here is decided by hand: the numbers are the ones the code compares when
two programs meet (PROTOCOLS below), read in the source each release was built
from. They are kept in agent/compat.json, which a console can read (docs/
compatibility.md says how), and shown as tables in docs/compatibility.md. Only
"tried" in compat.json is written by hand: what was run on a real console.

  agent/compat.py             the two files agree with each other and with this
                              source (no network: every pull request)
  agent/compat.py --released  and with the releases' tags on GitHub (nightly)
  agent/compat.py --update    writes both files from the tags

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import argparse
import json
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DATA = ROOT / "agent/compat.json"
PAGE = ROOT / "docs/compatibility.md"
SCHEMA = 1
GITHUB = "https://github.com/boreale-labs/"
LIBRARY = "library/boreale-link"   # the submodule, in the apps

# The number of each contract: its file in this library, and its line. "relay" and
# "ipc" are the words of the agent's system document (`agent.protocols`).
PROTOCOLS = {
    "relay": ("source/bl_relay.h", r"^#define BL_RELAY_PROTOCOL\s+(\d+)"),
    "ipc": ("modules/playguard/sync/agent_ipc.h", r"^#define AGENT_PROTOCOL\s+(\d+)"),
    "documents": ("modules/playguard/sync/sync_state.h", r"^#define SYNC_SCHEMA\s+(\d+)"),
}
# The apps, and the protocols each one speaks to the agent.
APPS = {
    "playguard": ("PlayGuard", ("relay", "ipc")),
    "pulka": ("PlayShelf", ("relay",)),   # the repository's name until it is renamed; GitHub redirects it after
}
# The id an app had before its rename: compat.json repeats the app's entries under it,
# for the builds that still look themselves up there. "playshelf" goes once PlayShelf
# is released, or installed everywhere, as Pulka; the label above changes with it.
FORMER_IDS = {"pulka": "playshelf"}
INTEGRATION = ("boreale-ha", "custom_components/boreale/const.py", r"^SCHEMA: Final = (\d+)")
RESULTS = ("works", "fails")


def number(text, pattern, where):
    found = re.search(pattern, text, re.M)
    if not found:
        raise SystemExit(f"compat.py: no number in {where} ({pattern})")
    return int(found.group(1))


def order(version):
    return tuple(int(part) for part in version.split("."))


def speaks(app, app_release, agent_protocols):
    """Whether a release of `app` and an agent accept each other's Hello."""
    mine = app_release["protocols"]
    return bool(mine) and all(mine[name] == agent_protocols[name] for name in APPS[app][1])


def oldest(app, releases, agent_protocols):
    """The oldest release of `app` that speaks an agent's protocols, None without one."""
    fit = [r["version"] for r in releases if speaks(app, r, agent_protocols)]
    return min(fit, key=order) if fit else None


def with_former_ids(by_app):
    """`by_app`, and the same entries under the ids the renamed apps had before."""
    return {**by_app, **{old: by_app[app] for app, old in FORMER_IDS.items()}}


def complete(data):
    """`data` with what follows from the rest of it: newest first, "apps" of each agent."""
    apps = {app: sorted(data["apps"][app], key=lambda r: order(r["version"]), reverse=True) for app in APPS}
    agents = [{"version": a["version"], "protocols": a["protocols"],
               "apps": with_former_ids({app: oldest(app, apps[app], a["protocols"]) for app in APPS})}
              for a in sorted(data["agents"], key=lambda a: order(a["version"]), reverse=True)]
    return {"schema": SCHEMA, "agents": agents, "apps": with_former_ids(apps),
            "integration": sorted(data["integration"], key=lambda r: order(r["version"]), reverse=True),
            "tried": data["tried"]}


def check_tried(data):
    agents = {a["version"] for a in data["agents"]}
    for t in data["tried"]:
        if set(t) != {"app", "version", "agent", "result", "date", "source"}:
            raise SystemExit(f"compat.py: tried: app, version, agent, result, date and source, all of them: {t}")
        if t["app"] not in APPS or t["version"] not in {r["version"] for r in data["apps"][t["app"]]} or t["agent"] not in agents:
            raise SystemExit(f"compat.py: tried: not a release: {t}")
        if t["result"] not in RESULTS:
            raise SystemExit(f"compat.py: tried: result is one of {', '.join(RESULTS)}: {t}")


def this_source():
    return {name: number((ROOT / path).read_text(encoding="utf-8"), pattern, path) for name, (path, pattern) in PROTOCOLS.items()}


# ---- the tags on GitHub ----

class Repo:
    """The releases of a repository, fetched one commit at a time in a folder of their own."""

    def __init__(self, folder, name):
        self.folder = str(Path(folder, name))
        subprocess.run(["git", "init", "-q", "--bare", self.folder], check=True)
        self.git("remote", "add", "origin", GITHUB + name + ".git")
        self.releases = re.findall(r"refs/tags/v(\d+\.\d+\.\d+)$", self.git("ls-remote", "--tags", "origin"), re.M)
        if self.releases:
            self.fetch(*(f"refs/tags/v{v}:refs/tags/v{v}" for v in self.releases))

    def git(self, *args):
        return subprocess.run(["git", "-C", self.folder, *args], check=True, stdout=subprocess.PIPE, text=True).stdout

    def fetch(self, *what):
        self.git("fetch", "-q", "--no-tags", "--depth", "1", "--filter=blob:none", "origin", *what)

    def has(self, commit, path):
        return bool(self.git("ls-tree", commit, path))

    def number(self, commit, path, pattern):
        return number(self.git("show", f"{commit}:{path}"), pattern, f"{Path(self.folder).name} {commit}:{path}")

    def library(self, commit):
        """The commit of this library an app's release carries, None when it has none."""
        found = re.match(r"160000 commit ([0-9a-f]{40})\t", self.git("ls-tree", commit, LIBRARY))
        return found.group(1) if found else None


def released(tried):
    with tempfile.TemporaryDirectory() as folder:
        link = Repo(folder, "boreale-link")

        def protocols(commit, names):
            return {name: link.number(commit, *PROTOCOLS[name]) for name in names}

        agents = [{"version": v, "protocols": protocols(f"v{v}", PROTOCOLS)} for v in link.releases]
        at = {link.git("rev-parse", f"v{v}^{{commit}}").strip(): v for v in link.releases}
        apps = {}
        for app, (name, names) in APPS.items():
            repo, apps[app] = Repo(folder, name), []
            for version in repo.releases:
                commit = repo.library(f"v{version}")
                entry = {"version": version, "library": None, "protocols": {}}   # from before the shared agent
                if commit:
                    if commit not in at:
                        link.fetch(commit)
                    entry["library"] = at.get(commit, commit)
                    entry["protocols"] = protocols(commit, names)
                apps[app].append(entry)
        name, path, pattern = INTEGRATION
        repo = Repo(folder, name)
        # None for the integration from before the agent (custom_components/playguard):
        # it listens to `playguard/…`, where the agent publishes nothing.
        integration = [{"version": v, "documents": repo.number(f"v{v}", path, pattern) if repo.has(f"v{v}", path) else None}
                       for v in repo.releases]
    return complete({"agents": agents, "apps": apps, "integration": integration, "tried": tried})


# ---- the page ----

def table(head, rows):
    return "\n".join("| " + " | ".join(row) + " |" for row in [head, ["---"] * len(head), *rows])


def cell(data, app, release, agent):
    if not release["protocols"]:
        return "no agent"
    for t in data["tried"]:
        if (t["app"], t["version"], t["agent"]) == (app, release["version"], agent["version"]):
            return f"[{'✅ works' if t['result'] == 'works' else '❌ fails'}, tried]({t['source']})"
    if speaks(app, release, agent["protocols"]):
        return "☑️ same protocols, not tried"
    ahead = any(agent["protocols"][n] > release["protocols"][n] for n in APPS[app][1])
    return f"❌ update {APPS[app][0]} first" if ahead else "❌ agent too old"


def tables(data, source):
    numbers = lambda p: [str(p[n]) for n in PROTOCOLS]
    needs = lambda apps: [apps[app] or "none released yet" for app in APPS]
    names = [APPS[app][0] for app in APPS]
    agents = [["the next one (this source)", *numbers(source),
               *needs({app: oldest(app, data["apps"][app], source) for app in APPS})]]
    agents += [[a["version"], *numbers(a["protocols"]), *needs(a["apps"])] for a in data["agents"]]
    out = {"agents": table(["Agent", "`relay`", "`ipc`", "`documents`", *(f"{n}, from" for n in names)], agents)}
    rows = []

    def add(name, version, cells):
        """One row, or one for all the releases in a row (newest first) that say the same."""
        if rows and rows[-1][0].startswith(name + " ") and rows[-1][1:] == cells:
            rows[-1][0] = f"{name} {version} to {rows[-1][0].split()[-1]}"
        else:
            rows.append([f"{name} {version}", *cells])

    for app in APPS:
        for r in data["apps"][app]:
            add(APPS[app][0], r["version"], [cell(data, app, r, a) for a in data["agents"]])
        if not data["apps"][app]:
            rows.append([f"{APPS[app][0]}, no release yet", *("not tried" for _ in data["agents"])])
    for r in data["integration"]:
        # The integration reads documents up to its own schema.
        reads = [r["documents"] is not None and a["protocols"]["documents"] <= r["documents"] for a in data["agents"]]
        add("boreale-ha", r["version"], ["☑️ reads its documents, not tried" if ok else "❌ update boreale-ha first" for ok in reads])
    out["matrix"] = table(["", *(f"Agent {a['version']}" for a in data["agents"])], rows)
    return out


def fill(page, made):
    for name, text in made.items():
        page, n = re.subn(rf"(<!-- {name}: [^\n]*-->\n).*?(\n<!-- /{name} -->)", lambda m: m.group(1) + text + m.group(2), page, flags=re.S)
        if n != 1:
            raise SystemExit(f"compat.py: {PAGE.name} has no place for the table {name}")
    return page


def main():
    ask = argparse.ArgumentParser(description="Which releases work together (docs/compatibility.md).")
    mode = ask.add_mutually_exclusive_group()
    mode.add_argument("--released", action="store_true", help="also check the releases' tags on GitHub")
    mode.add_argument("--update", action="store_true", help="write both files from the tags")
    args = ask.parse_args()

    text = DATA.read_text(encoding="utf-8")
    data = json.loads(text)
    want = released(data["tried"]) if args.update or args.released else complete(data)
    check_tried(want)
    new = {DATA: json.dumps(want, indent=2) + "\n",
           PAGE: fill(PAGE.read_text(encoding="utf-8"), tables(want, this_source()))}
    stale = [path for path, content in new.items() if path.read_text(encoding="utf-8") != content]
    if args.update:
        for path in stale:
            path.write_text(new[path], encoding="utf-8")
            print(f"{path.relative_to(ROOT)}: written")
        return 0
    for path in stale:
        print(f"{path.relative_to(ROOT)} is out of date: run agent/compat.py --update", file=sys.stderr)
    return 1 if stale else 0


if __name__ == "__main__":
    sys.exit(main())

#!/usr/bin/env python3
"""The job summaries of ci.yml, as Markdown on stdout.

  tools/ci_summary.py host-tests make.log --compiler gcc --outcome success
  tools/ci_summary.py host-agent agent/host/out/smoke
  tools/ci_summary.py run            (reads NEEDS, the jobs' results as JSON)

Read on a phone first, as PlayGuard's tools/ci_summary.py: the verdict in the
title, then what failed as short lists, no table wider than three columns, the
run's figures last.

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import argparse
import json
import os
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OK, FAIL, SKIP = "✅", "❌", "⏭️"
SHOWN = 20   # failures listed before "and N more"


def code(s):
    return "`" + s.replace("`", "'")[:240] + "`"


def bullets(items):
    lines = [f"- {i}" for i in items[:SHOWN]]
    if len(items) > SHOWN:
        lines.append(f"- and {len(items) - SHOWN} more, in the job's log")
    return "\n".join(lines)


def count(n, word):
    return f"{n} {word}{'' if n == 1 else 's'}"


def figures(*facts):
    return "<sub>" + " · ".join(f for f in facts if f) + "</sub>"


def suite_count(makefile):
    m = re.search(r"^TESTS\s*:=\s*(.+)$", makefile, re.M)
    return len(m.group(1).split()) if m else 0


def host_tests(log, compiler, passed, suites):
    title = f"Host tests, {compiler}"
    if passed:
        return f"## {OK} {title}: all passed\n\n{figures(count(suites, 'suite'), 'ASan + UBSan')}\n"
    wrong = [line for line in log.splitlines()
             if re.search(r"check failed|: error:|runtime error:|ERROR: \w+Sanitizer|^make.*\*\*\*", line)]
    # Nothing recognised (a crash, a timeout): the end of the log says more than nothing.
    wrong = wrong or [line for line in log.splitlines() if line.strip()][-5:]
    return f"## {FAIL} {title}: failed\n\n{bullets([code(w) for w in wrong]) or '- the tests did not run'}\n"


def smoke_suites(folder):
    """(name, passed checks, failed check lines, exit code, seconds) per suite of smoke-all.sh."""
    suites = []
    for log in sorted(pathlib.Path(folder).glob("*.log")):
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
        try:
            code_, seconds = (int(v) for v in log.with_suffix(".status").read_text().split())
        except (OSError, ValueError):
            code_, seconds = None, 0   # still running when the job stopped
        suites.append((log.stem, sum(l.startswith("ok ") for l in lines),
                       [l[5:] for l in lines if l.startswith("FAIL ")], code_, seconds))
    return suites


def host_agent(suites):
    if not suites:
        return f"## {FAIL} Host agent: no test ran\n"
    bad = [s for s in suites if s[3] != 0 or s[2]]
    out = [f"## {FAIL} Host agent: {count(len(bad), 'suite')} failed" if bad else f"## {OK} Host agent: all passed", ""]
    for name, _, failed, code_, _ in bad:
        why = "did not finish" if code_ is None else f"exit {code_}"
        out += [f"**{name}**", "", bullets([code(f) for f in failed] or [why]), ""]
    out += ["| Suite | Checks | Time |", "|---|---:|---:|"]
    for name, ok, failed, code_, seconds in suites:
        mark = FAIL if code_ != 0 or failed else OK
        out.append(f"| {mark} {name} | {ok} | {'—' if code_ is None else f'{seconds} s'} |")
    checks = sum(s[1] + len(s[2]) for s in suites)
    out += ["", figures(count(checks, "check"), f"run at once, longest {max(s[4] for s in suites)} s")]
    return "\n".join(out) + "\n"


def run(needs):
    by = {}
    for name, job in needs.items():
        by.setdefault(job.get("result"), []).append(name)
    bad = sorted(by.get("failure", []) + by.get("cancelled", []))
    out = [f"## {FAIL} CI failed" if bad else f"## {OK} CI passed", ""]
    if bad:
        out += [bullets([f"**{n}**: {needs[n]['result']}" for n in bad]), ""]
    ran = sorted(by.get("success", []))
    if ran:
        out.append(f"{OK} {', '.join(ran)}")
    if by.get("skipped"):
        out += ["", f"{SKIP} Not needed by this change: {', '.join(sorted(by['skipped']))}"]
    return "\n".join(out) + "\n"


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="command", required=True)
    h = sub.add_parser("host-tests")
    h.add_argument("log")
    h.add_argument("--compiler", required=True)
    h.add_argument("--outcome", required=True)
    sub.add_parser("host-agent").add_argument("logs")
    sub.add_parser("run")
    a = p.parse_args(argv)
    if a.command == "host-tests":
        try:
            log = pathlib.Path(a.log).read_text(encoding="utf-8", errors="replace")
        except OSError:
            log = ""
        text = host_tests(log, a.compiler, a.outcome == "success",
                          suite_count((ROOT / "Makefile").read_text(encoding="utf-8")))
    elif a.command == "host-agent":
        text = host_agent(smoke_suites(a.logs))
    else:
        text = run(json.loads(os.environ["NEEDS"]))
    sys.stdout.write(text)


if __name__ == "__main__":
    main()

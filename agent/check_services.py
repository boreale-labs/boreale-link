#!/usr/bin/env python3
"""The services the agent opens or offers, against boreale-link.json.

sm refuses a service the manifest does not list (0x1015), and the agent only
says so on a console: this reads the sources agent/Makefile compiles and fails
when one of them opens (or registers) a service that is missing, or when the
manifest lists one nothing uses. Needs boreale-kit beside this repository.

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import json
import re
import sys
from pathlib import Path

AGENT = Path(__file__).resolve().parent
ROOT = AGENT.parent
SOURCES = [AGENT / "source", ROOT / "modules/playguard/core", ROOT / "modules/playguard/sync",
           ROOT / "modules/playguard/util", ROOT.parent / "boreale-kit/source/core", ROOT / "source",
           ROOT / "modules/lantern", ROOT / "third_party/monocypher"]

# What each libnx initializer asks sm for (libnx, nx/source/services). All of
# them must be listed, but for pctl's last resort, which only applications have.
LIBNX = {
    "set": ["set"], "setsys": ["set:sys"], "psm": ["psm"], "ts": ["ts"], "apm": ["apm"], "nifm": ["nifm:u"], "pminfo": ["pm:info"],
    "spl": ["spl:"], "splCrypto": ["spl:mig"], "fs": ["fsp-srv"], "time": ["time:u"], "pdmqry": ["pdm:qry"], "ssl": ["ssl"],
    "socket": ["bsd:u", "bsd:s", "sfdnsres"], "pctl": ["pctl:a", "pctl:s", "pctl:r"],
}
NO_SERVICE = {"sm"}   # sm itself is a named port
# Compiled with the shared module, but only the apps call it.
APPS_ONLY = {"ns": "playstats.c", "account": "playstats.c"}
# Asked first, with a listed service as the fallback (time_ops.c).
# Opened on a Switch 2 only, where the agent is a kaiHEN plugin and there is no
# list: an Atmosphère must not grant it.
KAIHEN_ONLY = {"ldr:ro": "console_info.c"}
WITH_FALLBACK = {"time:s": "time:u"}


def main():
    manifest = json.loads((AGENT / "boreale-link.json").read_text())
    access, host = set(manifest["service_access"]), set(manifest["service_host"])
    text = (AGENT / "files.mk").read_text().replace("\\\n", " ")
    names = re.search(r"^CFILES\s*:=(.*)$", text, re.M).group(1).split()

    code, errors = {}, []
    for name in names:
        path = next((d / name for d in SOURCES if (d / name).is_file()), None)
        if path is None:
            errors.append(f"{name}: not found (is boreale-kit beside this repository?)")
            continue
        code[name] = re.sub(r"/\*.*?\*/|//[^\n]*", "", path.read_text(), flags=re.S)
    defines = {}
    for header in (p for d in SOURCES for p in d.glob("*.h")):
        defines.update(re.findall(r'^#define\s+(\w+)\s+"([^"]+)"', header.read_text(), re.M))

    opened, offered = {}, {}
    for name, src in code.items():
        for arg in re.findall(r'\bsmGetService\([^,]+,\s*("[^"]+"|\w+)\)', src):
            opened.setdefault(arg.strip('"') if arg[0] == '"' else defines.get(arg, arg), name)
        for arg in re.findall(r'\bsmRegisterService\([^,]+,\s*smEncodeName\(("[^"]+"|\w+)\)', src):
            offered.setdefault(arg.strip('"') if arg[0] == '"' else defines.get(arg, arg), name)
        for lib in re.findall(r"\b([a-z]+(?:Crypto)?)Initialize\(", src):
            if lib in NO_SERVICE or APPS_ONLY.get(lib) == name:
                continue
            if lib not in LIBNX:
                errors.append(f"{name}: {lib}Initialize is not known here: add its services to LIBNX")
            for service in LIBNX.get(lib, []):
                opened.setdefault(service, name)

    for service, name in sorted(opened.items()):
        if KAIHEN_ONLY.get(service) == name:
            continue
        if service not in access and WITH_FALLBACK.get(service) not in access:
            errors.append(f"{name} opens {service}: not in service_access")
    for service, name in sorted(offered.items()):
        if service not in host:
            errors.append(f"{name} registers {service}: not in service_host")
    errors += [f"service_access lists {s}: nothing opens it" for s in sorted(access - opened.keys())]
    errors += [f"service_host lists {s}: nothing registers it" for s in sorted(host - offered.keys())]

    for e in errors:
        print(f"check_services: {e}", file=sys.stderr)
    if not errors:
        print(f"check_services: ok ({len(access)} services opened, {len(host)} offered)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())

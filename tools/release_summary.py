#!/usr/bin/env python3
"""Put a release's hand-written summary in its notes, above release-please's lists.

  tools/release_summary.py 0.4.0 < notes.md > new-notes.md

The summary is .github/release-notes/<version>.md. It goes right under the
"## [0.4.0](...) (date)" heading: the homebrews' components screen reads what is
under that heading (boreale-kit, util/changelog.cpp). A summary already there is
replaced, so running it again changes nothing. Without a file for the version, the
notes come out as they are; notes without that heading or without a list are an error.

Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
"""
import json
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
BREAKING = "⚠ BREAKING CHANGES"   # release-please's own, listed before the sections


def sections(root=ROOT):
    """The headings release-please writes, as its configuration names them."""
    config = json.loads((root / "release-please-config.json").read_text(encoding="utf-8"))
    return {BREAKING} | {s["section"] for s in config["changelog-sections"]}


def with_summary(notes, version, summary, names):
    """`notes` with `summary` between the version's heading and its first list."""
    lines = notes.replace("\r\n", "\n").split("\n")
    heading = re.compile(r"## \[?v?" + re.escape(version) + r"(?![\w.-])")
    start = next((i for i, line in enumerate(lines) if heading.match(line)), None)
    if start is None:
        raise ValueError(f"no heading for {version} in the notes")
    for i in range(start + 1, len(lines)):
        if lines[i].startswith("## "):
            break
        if lines[i].startswith("### ") and lines[i][4:].strip() in names:
            return "\n".join(lines[:start + 1] + ["", summary.strip(), ""] + lines[i:])
    raise ValueError(f"no list under the heading of {version}")


def main(argv):
    if len(argv) != 2 or not re.fullmatch(r"\d+\.\d+\.\d+", argv[1]):
        print("usage: release_summary.py X.Y.Z < notes.md", file=sys.stderr)
        return 2
    notes = sys.stdin.read()
    path = ROOT / ".github" / "release-notes" / f"{argv[1]}.md"
    if path.is_file():
        try:
            notes = with_summary(notes, argv[1], path.read_text(encoding="utf-8"), sections())
        except ValueError as e:
            print(f"release_summary.py: {e}", file=sys.stderr)
            return 1
    sys.stdout.write(notes)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))

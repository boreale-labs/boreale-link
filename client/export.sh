#!/bin/sh
# Copies the relay client into a folder: everything another homebrew needs to
# talk to the agent (docs/relay.md), and nothing else. Usage: export.sh <folder>
# Copyright (C) 2026 JigSawFr.  GPLv3-or-later (see LICENSE).
set -eu
[ $# -eq 1 ] || { echo "usage: $0 <folder>" >&2; exit 2; }
root=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
mkdir -p "$1"
for f in bl_relay.h bl_relay.c bl_relay_nx.h bl_relay_nx.c bl_app.h bl_app.c bl_kv.h bl_kv.c bl_link_conf.h; do
    cp "$root/source/$f" "$1/$f"
done
cp "$root/LICENSE" "$1/LICENSE"

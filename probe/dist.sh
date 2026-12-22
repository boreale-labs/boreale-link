#!/bin/sh
# The probe's manifest, out/boreale-probe.json, for the .nro files in out/ (one per
# console: make, make PLATFORM=switch2), in the shape of the agent's
# (agent/dist.sh): version, the kit and the commit it was built from, its files.
# A build of one console lists that one; a release puts both in out/ first.
#
#   PROBE_VERSION=1.2.0 probe/dist.sh        (after `make -C probe PROBE_VERSION=1.2.0`)
#
# COMMIT: the commit of this library it was built from (the checkout's when unset).
set -eu

cd "$(dirname "$0")"
: "${PROBE_VERSION:?PROBE_VERSION is the version the release carries (1.2.0)}"
COMMIT="${COMMIT:-$(git rev-parse HEAD 2>/dev/null || true)}"
KIT=$(tr -d '[:space:]' < ../agent/KIT_REF)

FILES=
add() { # platform, file name
    [ -f "out/$2" ] || return 0
    sum=$(sha256sum "out/$2" | cut -d' ' -f1)
    size=$(wc -c < "out/$2" | tr -d ' ')
    FILES="${FILES:+$FILES,
}    { \"platform\": \"$1\", \"name\": \"$2\", \"size\": $size, \"sha256\": \"$sum\" }"
}
add switch boreale-probe.nro
add switch2 boreale-probe-switch2.nro
[ -n "$FILES" ] || { echo "dist.sh: no .nro in probe/out: build the probe first (make)" >&2; exit 1; }

# Schema 1, as boreale-link.json: a key added keeps it.
cat > out/boreale-probe.json <<EOF
{
  "schema": 1,
  "name": "boreale-probe",
  "version": "$PROBE_VERSION",
  "kit": "$KIT",
  "commit": "$COMMIT",
  "files": [
$FILES
  ]
}
EOF
ls -l out

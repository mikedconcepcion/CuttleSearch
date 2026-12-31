#!/usr/bin/env bash
# Serve a rows file or a CuttleDB snapshot on this machine:  scripts/run.sh docs.rows [PORT]   (snap:FILE works too)
set -euo pipefail
root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
[ $# -ge 1 ] || { echo "usage: scripts/run.sh <docs.rows | snap:FILE> [PORT]" >&2; exit 1; }
case "$1" in snap:*) names="cuttlesearch-host" ;; *) names="cuttlesearch-host-nodb cuttlesearch-host" ;; esac
for n in $names; do
    for f in "$root/trine/build/$n" "$root/trine/build/$n.exe"; do
        [ ! -x "$f" ] || exec "$f" "$1" --http "${2:-8787}"
    done
done
echo "not built yet: see Build in README.md" >&2
exit 1

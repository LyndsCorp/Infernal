#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
if [ ! -x /bin/bash ]; then
    echo "SKIP: /bin/bash no existe"; exit 0
fi
strip_ansi() { local e; e=$(printf '\033'); sed "s/${e}\[[0-9;]*m//g"; }
out=$(./infernal --shell=/bin/bash -c 'print("hola")' 2>&1 | strip_ansi)
[ "$out" = "hola" ] || { echo "FAIL: --shell=/bin/bash => '$out'"; exit 1; }
echo "OK: --shell=/bin/bash"

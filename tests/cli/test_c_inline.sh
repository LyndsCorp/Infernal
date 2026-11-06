#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
strip_ansi() { local e; e=$(printf '\033'); sed "s/${e}\[[0-9;]*m//g"; }
out=$(./infernal -c 'print(1 + 2)' 2>&1 | strip_ansi)
[ "$out" = "3" ] || { echo "FAIL: -c 'print(1+2)' => '$out'"; exit 1; }
echo "OK: -c"

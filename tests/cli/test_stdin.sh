#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
strip_ansi() { local e; e=$(printf '\033'); sed "s/${e}\[[0-9;]*m//g"; }
out=$(echo "hola" | ./infernal -c 'print(input("> "))' 2>&1 | strip_ansi)
[ "$out" = "> hola" ] || { echo "FAIL: input() pipe => '$out'"; exit 1; }
echo "OK: input() pipe"

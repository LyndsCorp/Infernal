#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
strip_ansi() { local e; e=$(printf '\033'); sed "s/${e}\[[0-9;]*m//g"; }

code='int a = 5
int b = 3
print($a + $b)
print($a * $b)'

out=$(./infernal -c "$code" 2>&1 | strip_ansi)
expected=$(printf '8\n15')
[ "$out" = "$expected" ] || {
    echo "FAIL: -c multiline"
    echo "--- got ---"; printf '%s\n' "$out"
    echo "--- want ---"; printf '%s\n' "$expected"
    exit 1
}
echo "OK: -c multiline"

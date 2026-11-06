#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
strip_ansi() { local e; e=$(printf '\033'); sed "s/${e}\[[0-9;]*m//g"; }

raw=$(./infernal tests/fixtures/flags_demo.inf --name Alice --verbose 2>&1)
code=$?
out=$(printf '%s\n' "$raw" | strip_ansi)

if [ "$code" -ne 0 ]; then
    echo "FAIL: exit=$code"
    echo "--- raw ---"
    printf '%s\n' "$raw"
    exit 1
fi
if ! printf '%s\n' "$out" | grep -qx 'verbose'; then
    echo "FAIL: falta la línea 'verbose'"
    echo "--- raw ---"
    printf '%s\n' "$raw"
    echo "--- stripped ---"
    printf '%s\n' "$out"
    exit 1
fi
if ! printf '%s\n' "$out" | grep -qx 'nombre: Alice'; then
    echo "FAIL: falta la línea 'nombre: Alice'"
    echo "--- raw ---"
    printf '%s\n' "$raw"
    echo "--- stripped ---"
    printf '%s\n' "$out"
    exit 1
fi
echo "OK: flags"

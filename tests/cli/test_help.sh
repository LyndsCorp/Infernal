#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
out=$(./infernal --help 2>&1)
[ -n "$out" ] || { echo "FAIL: --help sin salida"; exit 1; }
echo "OK: --help"

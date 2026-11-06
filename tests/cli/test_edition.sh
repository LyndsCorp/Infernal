#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
out=$(./infernal --edition 2>&1)
[ -n "$out" ] || { echo "FAIL: --edition sin salida"; exit 1; }
echo "OK: --edition"

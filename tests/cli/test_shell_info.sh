#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
./infernal --shell >/dev/null 2>&1
code=$?
[ "$code" -eq 0 ] || { echo "FAIL: --shell exit=$code"; exit 1; }
echo "OK: --shell"

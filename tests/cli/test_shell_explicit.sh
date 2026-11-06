#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
out=$(./infernal --shell=/bin/sh -c 'echo hola' 2>&1)
[ "$out" = "hola" ] || { echo "FAIL: --shell=/bin/sh + echo => '$out'"; exit 1; }
echo "OK: --shell=/bin/sh"

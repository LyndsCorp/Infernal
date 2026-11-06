#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
./infernal --lint tests/language/basic_arith.inf >/dev/null 2>&1
code=$?
[ "$code" -eq 0 ] || { echo "FAIL: --lint script válido exit=$code"; exit 1; }
echo "OK: --lint válido"

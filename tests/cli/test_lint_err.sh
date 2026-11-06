#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
./infernal --lint tests/errors/missing_fi.inf >/dev/null 2>&1
code=$?
[ "$code" -ne 0 ] || { echo "FAIL: --lint script inválido NO falló"; exit 1; }
echo "OK: --lint inválido falla"

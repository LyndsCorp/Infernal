#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
out=$(./infernal 2>&1)
code=$?
[ "$code" -eq 0 ] || { echo "FAIL: sin argumentos exit=$code"; exit 1; }
[ -n "$out" ] || { echo "FAIL: sin argumentos sin salida"; exit 1; }
echo "OK: sin argumentos"

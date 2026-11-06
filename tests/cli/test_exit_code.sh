#!/usr/bin/env bash
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"; cd "$ROOT" || exit 1
./infernal -c 'exit(42)' >/dev/null 2>&1
code=$?
[ "$code" -eq 42 ] || { echo "FAIL: exit(42) => $code"; exit 1; }
echo "OK: exit(42)"

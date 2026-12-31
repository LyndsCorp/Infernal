#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

actual=$(./infernal -c 'import bytes; import math; import random; print(bytes.length("hola")); print(math.pi()); print(random.randint(1, 1))' 2>&1 | sed -E $'s/\033\\[[0-9;]*[[:alpha:]]//g')
expected=$(cat <<'EOF_EXPECTED'
4
3.14159265358979
1
EOF_EXPECTED
)

if [[ "$actual" != "$expected" ]]; then
    printf 'Salida inesperada:\n%s\n' "$actual" >&2
    exit 1
fi

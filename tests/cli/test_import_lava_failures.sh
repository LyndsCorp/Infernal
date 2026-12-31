#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT"

TMPDIR_TEST="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_TEST"' EXIT

"${CC:-gcc}" -Wall -Wextra -fPIC -shared -I "$ROOT/lava" \
    -o "$TMPDIR_TEST/failed_registration.lava" \
    "$ROOT/tests/modules/failed_registration.c"

program=$(cat <<EOF_PROGRAM
try
    import "$TMPDIR_TEST/failed_registration.lava" as broken
catch
    print("registro capturado")
fi
try
    import "$TMPDIR_TEST/failed_registration.lava" as broken
catch
    print("segundo intento capturado")
fi
print("ejecución intacta")
EOF_PROGRAM
)

actual=$(./infernal -c "$program" 2>&1 | sed -E $'s/\033\\[[0-9;]*[[:alpha:]]//g')
expected=$(cat <<'EOF_EXPECTED'
registro capturado
segundo intento capturado
ejecución intacta
EOF_EXPECTED
)

if [[ "$actual" != "$expected" ]]; then
    printf 'Salida inesperada:\n%s\n' "$actual" >&2
    exit 1
fi

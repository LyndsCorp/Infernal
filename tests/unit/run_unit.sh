#!/usr/bin/env bash
# Compila y ejecuta los tests unitarios en C. Devuelve 0 si todo pasa.
set -u
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
cd "$ROOT" || exit 1

CC=${CC:-gcc}
CFLAGS="-Wall -Wextra -g -std=c11 -D_GNU_SOURCE -Isrc"
OUTDIR="build/tests-unit"
mkdir -p "$OUTDIR" || exit 1

overall=0

run_one() {
    local name="$1"; shift
    local src="tests/unit/${name}.c"
    local bin="$OUTDIR/${name}"
    if ! $CC $CFLAGS "$src" "$@" -o "$bin" -ldl -lm; then
        echo "  FAIL compile: $name"
        overall=1
        return
    fi
    if ! "$bin"; then
        echo "  FAIL run: $name"
        overall=1
        return
    fi
    echo "  OK: $name"
}

# Bigint enlaza con su .o
run_one test_bigint build/core/bigint.o
# Utf8 es solo headers
run_one test_utf8
# Keywords enlaza con su .o
run_one test_lexer_keywords build/lexer/keywords.o

exit $overall

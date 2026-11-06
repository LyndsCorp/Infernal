#!/usr/bin/env bash
# tests/run_tests.sh - ejecuta unitarios, CLI, language, errores y demos.
# Uso: bash tests/run_tests.sh [--verbose]
set -u
set -o pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT" || exit 1

VERBOSE=0
[ "${1:-}" = "--verbose" ] && VERBOSE=1

PASS=0
FAIL=0
FAILED_NAMES=()

red()    { printf "\033[1;31m%s\033[0m" "$1"; }
green()  { printf "\033[1;32m%s\033[0m" "$1"; }
cyan()   { printf "\033[1;36m%s\033[0m" "$1"; }
dim()    { printf "\033[2m%s\033[0m" "$1"; }

section() { printf "\n%s\n" "$(cyan "== $1 ==")"; }
ok()  { PASS=$((PASS+1)); printf "  %s %s\n" "$(green OK)"   "$1"; }
bad() { FAIL=$((FAIL+1)); FAILED_NAMES+=("$1"); printf "  %s %s\n" "$(red FAIL)" "$1"; }

strip_ansi() {
    local esc
    esc=$(printf '\033')
    sed "s/${esc}\[[0-9;]*m//g"
}

# ------------------------------------------------------------------ 1. unit C
section "Unitarios (C)"
if [ -x tests/unit/run_unit.sh ]; then
    if bash tests/unit/run_unit.sh; then
        ok "unitarios"
    else
        bad "unitarios"
    fi
else
    bad "tests/unit/run_unit.sh no ejecutable"
fi

# ------------------------------------------------------------------ 2. CLI
section "CLI"
for t in tests/cli/test_*.sh; do
    [ -e "$t" ] || continue
    name=$(basename "$t")
    if out=$(bash "$t" 2>&1); then
        ok "$name"
    else
        bad "$name"
        # Sin --verbose mostramos sólo un resumen compacto de la salida
        # del test, para poder diagnosticar sin re-ejecutar.
        if [ "$VERBOSE" = "1" ]; then
            printf '%s\n' "$out" | sed 's/^/    /'
        else
            printf '%s\n' "$out" | head -10 | sed 's/^/    /'
            [ "$(printf '%s\n' "$out" | wc -l)" -gt 10 ] && \
                printf "    %s\n" "$(dim "(... usa --verbose para la salida completa)")"
        fi
    fi
done

# ------------------------------------------------------------------ 3. Lenguaje
section "Lenguaje (scripts .inf)"
if [ -d tests/language ] && [ -d tests/expected ]; then
    for f in tests/language/*.inf; do
        [ -e "$f" ] || continue
        name=$(basename "$f" .inf)
        expected_file="tests/expected/${name}.out"
        if [ ! -f "$expected_file" ]; then
            bad "$name (falta $expected_file)"
            continue
        fi
        raw=$("./infernal" "$f" 2>&1)
        actual=$(printf '%s\n' "$raw" | strip_ansi)
        expected=$(cat "$expected_file")
        if [ "$actual" = "$expected" ]; then
            ok "$name"
        else
            bad "$name"
            if [ "$VERBOSE" = "1" ]; then
                diff <(printf '%s\n' "$actual") <(printf '%s\n' "$expected") | head -40 | sed 's/^/    /'
            else
                diff <(printf '%s\n' "$actual") <(printf '%s\n' "$expected") | head -6 | sed 's/^/    /'
                printf "    %s\n" "$(dim "(... usa --verbose para el diff completo)")"
            fi
        fi
    done
fi

# ------------------------------------------------------------------ 4. Errores
section "Errores esperados"
if [ -d tests/errors ]; then
    for f in tests/errors/*.inf; do
        [ -e "$f" ] || continue
        name=$(basename "$f" .inf)
        expected_file="tests/errors/${name}.expected"
        needle=""
        [ -f "$expected_file" ] && needle=$(cat "$expected_file")

        raw=$("./infernal" "$f" 2>&1)
        code=$?
        actual=$(printf '%s\n' "$raw" | strip_ansi)

        if [ "$code" -eq 0 ]; then
            bad "$name (no falló, esperaba exit != 0)"
            [ "$VERBOSE" = "1" ] && printf '%s\n' "$actual" | sed 's/^/    /'
            continue
        fi
        if [ -n "$needle" ] && ! printf '%s' "$actual" | grep -qF -- "$needle"; then
            bad "$name (mensaje no contiene: '$needle')"
            [ "$VERBOSE" = "1" ] && printf '%s\n' "$actual" | sed 's/^/    /'
            continue
        fi
        ok "$name"
    done
fi

# ------------------------------------------------------------------ 5. Demos
section "Demos"
if [ -d demos ]; then
    for f in demos/*.inf; do
        [ -e "$f" ] || continue
        name="demos/$(basename "$f")"
        ./infernal "$f" >/dev/null 2>&1
        code=$?
        if [ "$code" -eq 0 ]; then
            ok "$name"
        else
            bad "$name (exit=$code)"
        fi
    done
fi

# ------------------------------------------------------------------ resumen
printf "\n"
if [ "$FAIL" -eq 0 ]; then
    printf "%s  %d/%d tests OK\n" "$(green "✓ hardtest pasado")" "$PASS" "$((PASS+FAIL))"
    exit 0
else
    printf "%s  %d/%d tests OK, %d fallos\n" "$(red "✗ hardtest falló")" \
        "$PASS" "$((PASS+FAIL))" "$FAIL"
    for n in "${FAILED_NAMES[@]}"; do printf "    - %s\n" "$n"; done
    exit 1
fi

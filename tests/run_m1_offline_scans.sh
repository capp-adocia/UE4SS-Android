#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOL_DIR="$ROOT_DIR/build/tests"
TOOL="$TOOL_DIR/address_rule_offline_test"
mkdir -p "$TOOL_DIR"

c++ -std=c++17 -O2 -Wall -Wextra -Werror -I"$ROOT_DIR" \
    "$ROOT_DIR/tests/address_rule_offline_test.cpp" \
    "$ROOT_DIR/zygisk/aarch64_scanner.cpp" \
    "$ROOT_DIR/zygisk/static_find_object_rule.cpp" \
    -o "$TOOL"

declare -a RESULTS=()
SCAN_INDEX=0
FAILED=0

run_scan() {
    local label="$1"
    shift
    printf '\nM1_SCAN_BEGIN sample="%s"\n' "$label"
    if "$@" 2>&1 | tee "$TOOL_DIR/m1-scan-$SCAN_INDEX.log"; then
        RESULTS+=("PASS $label")
    else
        RESULTS+=("FAIL $label")
        FAILED=$((FAILED + 1))
    fi
    SCAN_INDEX=$((SCAN_INDEX + 1))
}

run_optional_scan() {
    local label="$1"
    shift
    printf '\nM1_SCAN_BEGIN sample="%s"\n' "$label"
    if "$@" 2>&1 | tee "$TOOL_DIR/m1-scan-$SCAN_INDEX.log"; then
        RESULTS+=("PASS $label")
    else
        RESULTS+=("UNSUPPORTED $label")
    fi
    SCAN_INDEX=$((SCAN_INDEX + 1))
}

run_scan "UE4.26 baseline unstripped" \
    "$TOOL" "$ROOT_DIR/game_samples/uetest_4_26/baseline/libUE4.unstripped.so" 0 0x6730c34
run_scan "UE4.26 baseline stripped" \
    "$TOOL" "$ROOT_DIR/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so" 0
run_scan "UE4.26 independent Snowbreak (NDK r27 controlled variant)" \
    "$TOOL" "$ROOT_DIR/game_samples/snowbreak/libUE4.so" 1
run_scan "UE4.26 independent Tower of Fantasy" \
    "$TOOL" "$ROOT_DIR/game_samples/tower_of_fantasy/libUE4.so" 0

printf '\nM1_SCAN_SUMMARY\n'
printf '%s\n' "${RESULTS[@]}"
exit "$FAILED"

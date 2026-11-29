#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOL_DIR="${ROOT_DIR}/build/M10RemainingMatrix"
TOOL="${TOOL_DIR}/ue426_symbol_rules_offline_test"
mkdir -p "${TOOL_DIR}"

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/ue426_symbol_rules_offline_test.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    "${ROOT_DIR}/zygisk/ue426_symbol_rules.cpp" \
    -o "${TOOL}"

FAILED=0

scan_positive() {
    local label="$1"
    local sample="$2"
    local actor="$3"
    local uobject="$4"
    local tick="$5"
    local log="${TOOL_DIR}/${label}.log"
    if "${TOOL}" "${sample}" "${actor}" "${uobject}" "${tick}" 0 >"${log}" 2>&1; then
        printf 'M10_REMAINING_PASS sample=%s\n' "${label}"
        rg '^world_tick rule=' "${log}"
    else
        printf 'M10_REMAINING_FAILED sample=%s\n' "${label}"
        cat "${log}"
        FAILED=$((FAILED + 1))
    fi
}

scan_negative() {
    local label="$1"
    local sample="$2"
    local log="${TOOL_DIR}/${label}.log"
    if "${TOOL}" "${sample}" 0 0 0 1 >"${log}" 2>&1; then
        printf 'M10_REMAINING_NEGATIVE_PASS sample=%s\n' "${label}"
    else
        printf 'M10_REMAINING_NEGATIVE_FAILED sample=%s\n' "${label}"
        cat "${log}"
        FAILED=$((FAILED + 1))
    fi
}

scan_positive "uetest-unstripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.unstripped.so" \
    0x811ab78 0x66fa8c8 0x85ac418
scan_positive "uetest-apk-stripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so" \
    0x811ab78 0x66fa8c8 0x85ac418
scan_positive "uetest-different-link" \
    "${ROOT_DIR}/game_samples/uetest_4_26/pre_contract/libUE4.apk-stripped.so" \
    0x81185e4 0x66f8334 0x85a9e84
scan_positive "tower-of-fantasy" \
    "${ROOT_DIR}/game_samples/tower_of_fantasy/libUE4.so" \
    0x9f8c738 0x8b01440 0xa3af30c
scan_positive "snowbreak" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so" \
    0x84149d4 0x6f5d5b8 0x87f7680

scan_negative "strinova-release-4.25" "${ROOT_DIR}/game_samples/strinova/libUE4.so"
scan_negative "delta-force-release-4.24" "${ROOT_DIR}/game_samples/delta_force_mobile/libUE4.so"
scan_negative "high-energy-heroes-version-unknown" \
    "${ROOT_DIR}/game_samples/high_energy_heroes/libUE4.so"

printf 'M10_REMAINING_MATRIX_RESULT failures=%d\n' "${FAILED}"
exit "${FAILED}"

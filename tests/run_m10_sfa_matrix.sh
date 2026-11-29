#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOL_DIR="${ROOT_DIR}/build/M10SfaMatrix"
TOOL="${TOOL_DIR}/address_rule_offline_test"
UE427_SAMPLE="${UE427_SAMPLE:-${ROOT_DIR}/game_samples/uetest_4_27/baseline/libUE4.so}"
mkdir -p "${TOOL_DIR}"

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/address_rule_offline_test.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    "${ROOT_DIR}/zygisk/static_find_object_rule.cpp" \
    -o "${TOOL}"

FAILED=0

scan_positive() {
    local label="$1"
    local sample="$2"
    local known_entry="${3:-}"
    local pass_count=0
    local pass_variant=""

    for rule_index in 0 1; do
        local log="${TOOL_DIR}/${label}-rule-${rule_index}.log"
        if [[ -n "${known_entry}" ]]; then
            "${TOOL}" "${sample}" "${rule_index}" "${known_entry}" >"${log}" 2>&1 || true
        else
            "${TOOL}" "${sample}" "${rule_index}" >"${log}" 2>&1 || true
        fi
        if grep -q '^OFFLINE_SCAN_PASS ' "${log}"; then
            pass_count=$((pass_count + 1))
            pass_variant="$(sed -n 's/.*variant=\([^ ]*\).*/\1/p' "${log}" | tail -n 1)"
        fi
    done

    if [[ "${pass_count}" -eq 1 ]]; then
        printf 'M10_SFA_PASS sample=%s variant=%s\n' "${label}" "${pass_variant}"
    else
        printf 'M10_SFA_FAILED sample=%s reason=variant_count pass_count=%d\n' \
            "${label}" "${pass_count}"
        FAILED=$((FAILED + 1))
    fi
}

scan_negative() {
    local label="$1"
    local sample="$2"
    local pass_count=0

    for rule_index in 0 1; do
        local log="${TOOL_DIR}/${label}-rule-${rule_index}.log"
        "${TOOL}" "${sample}" "${rule_index}" >"${log}" 2>&1 || true
        if grep -q '^OFFLINE_SCAN_PASS ' "${log}"; then
            pass_count=$((pass_count + 1))
        fi
    done

    if [[ "${pass_count}" -eq 0 ]]; then
        printf 'M10_NEGATIVE_PASS sample=%s stopped=1\n' "${label}"
    else
        printf 'M10_NEGATIVE_FAILED sample=%s reason=unexpected_match pass_count=%d\n' \
            "${label}" "${pass_count}"
        FAILED=$((FAILED + 1))
    fi
}

scan_positive "uetest-4.26.1-unstripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.unstripped.so" "0x6730c34"
scan_positive "uetest-4.26.1-apk-stripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so"
scan_positive "uetest-4.26.1-different-link" \
    "${ROOT_DIR}/game_samples/uetest_4_26/pre_contract/libUE4.unstripped.so"
scan_positive "tower-of-fantasy-release-4.26" \
    "${ROOT_DIR}/game_samples/tower_of_fantasy/libUE4.so"
scan_positive "snowbreak-release-4.26" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so"

scan_negative "strinova-release-4.25" \
    "${ROOT_DIR}/game_samples/strinova/libUE4.so"
scan_negative "delta-force-release-4.24" \
    "${ROOT_DIR}/game_samples/delta_force_mobile/libUE4.so"
scan_negative "high-energy-heroes-version-unknown" \
    "${ROOT_DIR}/game_samples/high_energy_heroes/libUE4.so"

expected_result() {
    local label="$1"
    local sample="$2"
    local rule_index="$3"
    local expected="$4"
    local log="${TOOL_DIR}/${label}.log"
    "${TOOL}" "${sample}" "${rule_index}" >"${log}" 2>&1 || true
    local matched=0
    if grep -q '^OFFLINE_SCAN_PASS ' "${log}"; then matched=1; fi
    if [[ "${expected}" == "pass" && "${matched}" -eq 1 ]]; then
        printf 'M10_REGRESSION_PASS sample=%s rule_index=%s\n' "${label}" "${rule_index}"
    elif [[ "${expected}" == "fail" && "${matched}" -eq 0 ]]; then
        printf 'M10_REGRESSION_STOPPED sample=%s rule_index=%s\n' "${label}" "${rule_index}"
    else
        printf 'M10_REGRESSION_FAILED sample=%s expected=%s matched=%d\n' \
            "${label}" "${expected}" "${matched}"
        FAILED=$((FAILED + 1))
    fi
}

expected_result "uetest-4.27.2-regression" \
    "${UE427_SAMPLE}" \
    2 pass
expected_result "crystal-of-atlan-seria-4.27-commercial" \
    "${ROOT_DIR}/game_samples/crystal_of_atlan/libUE4.so" 2 fail

printf 'M10_SFA_MATRIX_RESULT failures=%d\n' "${FAILED}"
exit "${FAILED}"

#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOL_DIR="${ROOT_DIR}/build/M10GObjects"
SCANNER="${TOOL_DIR}/scan_aarch64_sequence"
SCANNER_TEST="${TOOL_DIR}/aarch64_scanner_test"
mkdir -p "${TOOL_DIR}"

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/scan_aarch64_sequence.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    -o "${SCANNER}"

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/aarch64_scanner_test.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    "${ROOT_DIR}/zygisk/static_find_object_rule.cpp" \
    -o "${SCANNER_TEST}"

"${SCANNER_TEST}"
printf 'M10_GOBJECTS_DUPLICATE_REFERENCE_PASS\n'

FAILED=0

scan_positive() {
    local label="$1"
    local sample="$2"
    local expected_slot="$3"
    local expected_target="$4"
    local log="${TOOL_DIR}/${label}.log"
    "${SCANNER}" "${sample}" --gobjects >"${log}"

    local eligible
    eligible="$(awk '
        /^gobjects_candidate=/ {
            for (fieldIndex = 1; fieldIndex <= NF; ++fieldIndex) {
                split($fieldIndex, field, "=")
                value[field[1]] = field[2]
            }
            if (value["accesses"] >= 32) {
                print value["slot"], value["accesses"], value["loaded"]
            }
        }' "${log}")"
    if [[ -z "${eligible}" ]]; then
        printf 'M10_GOBJECTS_SCAN_FAILED sample=%s eligible=0\n' "${label}"
        FAILED=$((FAILED + 1))
        return
    fi

    local slot accesses loaded
    local expected_loaded_seen=0
    local total_accesses=0
    declare -A target_groups=()
    while read -r slot accesses loaded; do
        if ! python3 "${ROOT_DIR}/tests/validate_gobject_relocation.py" \
            "${sample}" "${slot}" "${loaded}" "${expected_target}" >/dev/null; then
            printf 'M10_GOBJECTS_RELOCATION_FAILED sample=%s slot=%s loaded=%s target=%s\n' \
                "${label}" "${slot}" "${loaded}" "${expected_target}"
            FAILED=$((FAILED + 1))
            unset target_groups
            return
        fi
        target_groups["${expected_target}"]=1
        total_accesses=$((total_accesses + accesses))
        if [[ "${loaded}" -eq 1 && "${slot}" == "${expected_slot}" ]]; then
            expected_loaded_seen=1
        fi
    done <<<"${eligible}"

    if [[ "${#target_groups[@]}" -ne 1 || "${expected_loaded_seen}" -ne 1 ]]; then
        printf 'M10_GOBJECTS_SCAN_FAILED sample=%s targets=%s got_slot=%s expected=%s\n' \
            "${label}" "${#target_groups[@]}" "${expected_loaded_seen}" "${expected_slot}"
        FAILED=$((FAILED + 1))
        unset target_groups
        return
    fi
    unset target_groups

    printf 'M10_GOBJECTS_PASS sample=%s slot=%s accesses=%s target=%s\n' \
        "${label}" "${expected_slot}" "${total_accesses}" "${expected_target}"
}

scan_negative() {
    local label="$1"
    local sample="$2"
    local log="${TOOL_DIR}/${label}.log"
    "${SCANNER}" "${sample}" --gobjects >"${log}" 2>&1 || true
    local candidates
    candidates="$(awk -F'[ =]' '
        /^gobjects_candidate=/ {
            for (fieldIndex = 1; fieldIndex <= NF; ++fieldIndex) {
                split($fieldIndex, field, "=")
                value[field[1]] = field[2]
            }
            if (value["accesses"] >= 32) count++
        }
        END { print count + 0 }' "${log}")"
    if [[ "${candidates}" -eq 0 ]]; then
        printf 'M10_GOBJECTS_NEGATIVE_PASS sample=%s stopped=1\n' "${label}"
    else
        printf 'M10_GOBJECTS_NEGATIVE_FAILED sample=%s candidates=%s\n' \
            "${label}" "${candidates}"
        FAILED=$((FAILED + 1))
    fi
}

scan_positive "uetest-unstripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.unstripped.so" \
    0xa2ea090 0xa4864e0
scan_positive "uetest-apk-stripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so" \
    0xa2ea090 0xa4864e0
scan_positive "uetest-different-link" \
    "${ROOT_DIR}/game_samples/uetest_4_26/pre_contract/libUE4.apk-stripped.so" \
    0xa2e7610 0xa482de0
scan_positive "tower-of-fantasy" \
    "${ROOT_DIR}/game_samples/tower_of_fantasy/libUE4.so" \
    0xf053b90 0xf2a6d70
scan_positive "snowbreak" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so" \
    0xb098278 0xb44f940

scan_negative "high-energy-heroes-version-unknown" \
    "${ROOT_DIR}/game_samples/high_energy_heroes/libUE4.so"

printf 'M10_GOBJECTS_MATRIX_RESULT failures=%d\n' "${FAILED}"
exit "${FAILED}"

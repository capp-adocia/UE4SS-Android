#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
TOOL_DIR="${ROOT_DIR}/build/M10FNameMatrix"
TOOL="${TOOL_DIR}/scan_aarch64_sequence"
mkdir -p "${TOOL_DIR}"

c++ -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/scan_aarch64_sequence.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    -o "${TOOL}"

COMMON_PATTERN=(
    0xd101c3ff 0xf9001bf7 0xa90457f6 0xa9054ff4 0xa9067bfd 0x910183fd
    0xd53bd056 0xf94016c8 0x90000017:0x9f00001f 0x90000015:0x9f00001f
    0xaa0103f3 0xf90017e8 0x394002e8:0xffc003ff 0xaa0003f4
)
STACK_PROTECTOR_PATTERN=(
    0xd101c3ff:0xffc003ff 0xa9037bfd:0xffc07fff 0xf90023f7:0xffc003ff
    0xa90557f6:0xffc07fff 0xa9064ff4:0xffc07fff 0x9100c3fd:0xffc003ff
    0xd53bd056 0xd0023397:0x9f00001f 0xaa0103f3 0xf94016c8:0xffc003ff
    0xaa0003f5 0xf00232f4:0x9f00001f 0x911f0294:0xffc003ff
    0xf81f83a8:0xffc003ff 0x397e02e8:0xffc003ff
)

FAILED=0

scan_expected() {
    local label="$1"
    local sample="$2"
    local expected="$3"
    shift 3
    local log="${TOOL_DIR}/${label}.log"
    "${TOOL}" "${sample}" "$@" >"${log}" 2>&1 || true
    local candidates
    candidates="$(grep -c '^candidate=' "${log}" || true)"
    if [[ "${candidates}" -eq "${expected}" ]] && ! grep -q 'truncated=1' "${log}"; then
        printf 'M10_FNAME_SCAN_PASS sample=%s candidates=%d expected=%d\n' \
            "${label}" "${candidates}" "${expected}"
    else
        printf 'M10_FNAME_SCAN_FAILED sample=%s candidates=%d expected=%d\n' \
            "${label}" "${candidates}" "${expected}"
        FAILED=$((FAILED + 1))
    fi
}

check_callers() {
    local label="$1"
    local sample="$2"
    local target="$3"
    local minimum="$4"
    local maximum="$5"
    local log="${TOOL_DIR}/${label}-callers.log"
    "${TOOL}" "${sample}" --callers "${target}" >"${log}"
    local callers
    callers="$(sed -n 's/^callers=\([0-9][0-9]*\).*/\1/p' "${log}")"
    if [[ "${callers}" -ge "${minimum}" && "${callers}" -le "${maximum}" ]]; then
        printf 'M10_FNAME_CALLERS_PASS sample=%s callers=%d range=%d..%d\n' \
            "${label}" "${callers}" "${minimum}" "${maximum}"
    else
        printf 'M10_FNAME_CALLERS_FAILED sample=%s callers=%s range=%d..%d\n' \
            "${label}" "${callers:-unknown}" "${minimum}" "${maximum}"
        FAILED=$((FAILED + 1))
    fi
}

scan_expected "uetest-unstripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.unstripped.so" 1 \
    "${COMMON_PATTERN[@]}"
scan_expected "uetest-stripped" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so" 1 \
    "${COMMON_PATTERN[@]}"
scan_expected "uetest-different-link" \
    "${ROOT_DIR}/game_samples/uetest_4_26/pre_contract/libUE4.unstripped.so" 1 \
    "${COMMON_PATTERN[@]}"
scan_expected "tower-of-fantasy" \
    "${ROOT_DIR}/game_samples/tower_of_fantasy/libUE4.so" 1 \
    "${COMMON_PATTERN[@]}"
scan_expected "snowbreak-stack-protector" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so" 1 \
    "${STACK_PROTECTOR_PATTERN[@]}"

scan_expected "snowbreak-common" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so" 0 \
    "${COMMON_PATTERN[@]}"

check_callers "uetest" \
    "${ROOT_DIR}/game_samples/uetest_4_26/baseline/libUE4.apk-stripped.so" \
    0x64f7bd0 6 9
check_callers "tower-of-fantasy" \
    "${ROOT_DIR}/game_samples/tower_of_fantasy/libUE4.so" 0x895dd7c 6 9
check_callers "snowbreak" \
    "${ROOT_DIR}/game_samples/snowbreak/libUE4.so" 0x6dd5268 6 9

printf 'M10_FNAME_MATRIX_RESULT failures=%d\n' "${FAILED}"
exit "${FAILED}"

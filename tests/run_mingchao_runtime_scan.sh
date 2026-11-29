#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
NDK_DIR="${ANDROID_NDK_ROOT:-$HOME/Android/Sdk/ndk/21.4.7075529}"
OUTPUT_DIR="${ROOT_DIR}/build/M10Mingchao"
TOOL="${OUTPUT_DIR}/runtime_symbol_scan"
mkdir -p "${OUTPUT_DIR}"

"${NDK_DIR}/toolchains/llvm/prebuilt/linux-x86_64/bin/aarch64-linux-android24-clang++" \
    -std=c++17 -O2 -Wall -Wextra -Werror \
    -I"${ROOT_DIR}" \
    "${ROOT_DIR}/tests/runtime_symbol_scan.cpp" \
    "${ROOT_DIR}/zygisk/aarch64_scanner.cpp" \
    "${ROOT_DIR}/zygisk/static_find_object_rule.cpp" \
    "${ROOT_DIR}/zygisk/ue426_symbol_rules.cpp" \
    -static-libstdc++ -o "${TOOL}"

PID_VALUE="$(adb shell pidof com.kurogame.mingchao | tr -d '\r')"
if [[ -z "${PID_VALUE}" ]]; then
    printf '鸣潮进程未运行\n' >&2
    exit 2
fi

adb push "${TOOL}" /data/local/tmp/runtime_symbol_scan >/dev/null
adb shell chmod 755 /data/local/tmp/runtime_symbol_scan
adb shell su -c "/data/local/tmp/runtime_symbol_scan ${PID_VALUE}"

#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
OUTPUT_DIR="${ROOT}/build/M8HostTests"
TEST_BINARY="${OUTPUT_DIR}/m8_relocator_test"
FIXTURE="${OUTPUT_DIR}/M8Relocation.bin"
OBJECT="${OUTPUT_DIR}/M8Relocation.o"
DISASSEMBLY="${OUTPUT_DIR}/M8Relocation.disassembly.txt"

mkdir -p "${OUTPUT_DIR}"

g++ -std=c++14 -D_GNU_SOURCE -Wall -Wextra -Werror \
    -I"${ROOT}/zygisk" \
    "${ROOT}/tests/m8_relocator_test.cpp" \
    "${ROOT}/zygisk/aarch64_relocator.cpp" \
    "${ROOT}/zygisk/hook_engine.cpp" \
    -ldl -pthread \
    -o "${TEST_BINARY}"

"${TEST_BINARY}" "${FIXTURE}"

llvm-objcopy -I binary -O elf64-littleaarch64 -B aarch64 \
    --rename-section .data=.text,alloc,load,readonly,code \
    "${FIXTURE}" "${OBJECT}"

llvm-objdump -d --adjust-vma=0x100001000 "${OBJECT}" > "${DISASSEMBLY}"

grep -Eq 'adrp[[:space:]]+x0, 0x100000000' "${DISASSEMBLY}"
grep -Eq 'add[[:space:]]+x0, x0, #0x20' "${DISASSEMBLY}"
grep -Eq 'b[[:space:]]+0x100000010|b[[:space:]]+#?0x100000010' "${DISASSEMBLY}"
grep -Eq 'ldr[[:space:]]+x1, 0x100000014' "${DISASSEMBLY}"

printf 'M8_RELOCATOR_DISASSEMBLY_PASS file=%s\n' "${DISASSEMBLY}"

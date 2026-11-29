#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

import struct
import sys
from pathlib import Path


def fail(reason: str) -> int:
    print(f"GOBJECTS_RELOCATION_FAILED reason={reason}")
    return 1


def main() -> int:
    if len(sys.argv) != 5:
        print(
            "usage: validate_gobject_relocation.py"
            " <libUE4.so> <slot-or-direct-target> <loaded> <target>"
        )
        return 2

    image = Path(sys.argv[1]).read_bytes()
    slot = int(sys.argv[2], 0)
    loaded = sys.argv[3] == "1"
    expected_target = int(sys.argv[4], 0)
    if image[:4] != b"\x7fELF":
        return fail("elf")

    program_offset = struct.unpack_from("<Q", image, 32)[0]
    program_entry_size = struct.unpack_from("<H", image, 54)[0]
    program_count = struct.unpack_from("<H", image, 56)[0]
    program_headers = []
    for index in range(program_count):
        header = struct.unpack_from(
            "<IIQQQQQQ", image, program_offset + index * program_entry_size
        )
        program_headers.append(header)

    section_offset = struct.unpack_from("<Q", image, 40)[0]
    section_entry_size = struct.unpack_from("<H", image, 58)[0]
    section_count = struct.unpack_from("<H", image, 60)[0]
    section_string_index = struct.unpack_from("<H", image, 62)[0]
    sections = []
    for index in range(section_count):
        section = struct.unpack_from(
            "<IIQQQQIIQQ", image, section_offset + index * section_entry_size
        )
        sections.append(section)

    section_names = image[
        sections[section_string_index][4] :
        sections[section_string_index][4] + sections[section_string_index][5]
    ]
    relocation_target = None
    if loaded:
        for section in sections:
            section_name = section_names[section[0] :].split(b"\0", 1)[0]
            if section_name != b".rela.dyn":
                continue
            for relocation_offset in range(section[4], section[4] + section[5], 24):
                relocation_address, relocation_info, addend = struct.unpack_from(
                    "<QQq", image, relocation_offset
                )
                if relocation_address != slot:
                    continue
                if relocation_info & 0xFFFFFFFF != 1027:
                    return fail("relocation_type")
                relocation_target = addend
                break
        if relocation_target is None:
            return fail("relocation_missing")
    else:
        relocation_target = slot

    if relocation_target != expected_target:
        return fail(
            f"relocation_target observed=0x{relocation_target:x}"
            f" expected=0x{expected_target:x}"
        )

    writable_segment = None
    for header in program_headers:
        program_type, flags, _, virtual_address, _, _, memory_size, _ = header
        if (
            program_type == 1
            and flags & 0x2
            and not flags & 0x1
            and virtual_address <= relocation_target
            and relocation_target - virtual_address < memory_size
        ):
            writable_segment = header
            break
    if writable_segment is None:
        return fail("target_not_writable")

    for header in program_headers:
        program_type, flags, _, virtual_address, _, _, memory_size, _ = header
        if (
            program_type == 0x6474E552
            and virtual_address <= relocation_target
            and relocation_target - virtual_address < memory_size
        ):
            return fail("target_relro")

    print(
        f"GOBJECTS_RELOCATION_PASS slot=0x{slot:x}"
        f" target=0x{relocation_target:x} loaded={int(loaded)} writable=1 relro=0"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

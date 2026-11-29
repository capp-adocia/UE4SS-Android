// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "aarch64_relocator.h"

namespace RC::Android
{
    namespace
    {
        auto signExtend(const uint64_t& value, const uint32_t& bitCount) -> int64_t
        {
            return static_cast<int64_t>(static_cast<int32_t>(value << (32 - bitCount))) >> (32 - bitCount);
        }

        auto isAligned(const uintptr_t& address) -> bool
        {
            return address && (address % sizeof(uint32_t)) == 0;
        }

        auto calculateTarget(
            const uintptr_t& instructionAddress, const uint64_t& immediate, const uint32_t& bitCount) -> uintptr_t
        {
            const int64_t displacement = signExtend(immediate, bitCount) * 4;
            const int64_t result = static_cast<int64_t>(instructionAddress) + displacement;
            return result < 0 ? 0 : static_cast<uintptr_t>(result);
        }

        auto encodeRelative(
            const uint32_t& instruction,
            const uint32_t& immediateMask,
            const uint32_t& immediateShift,
            const uint32_t& bitCount,
            const uintptr_t& originalTarget,
            const uintptr_t& relocatedAddress,
            InstructionRelocation& relocation) -> bool
        {
            const int64_t displacement = static_cast<int64_t>(originalTarget) - static_cast<int64_t>(relocatedAddress);
            if (displacement % 4 != 0)
            {
                relocation.m_failure = InstructionRelocationFailure::INVALID_ENCODING;
                return false;
            }

            const int64_t scaled = displacement / 4;
            const int64_t minimum = -(static_cast<int64_t>(1) << (bitCount - 1));
            const int64_t maximum = (static_cast<int64_t>(1) << (bitCount - 1)) - 1;
            if (scaled < minimum || scaled > maximum)
            {
                relocation.m_failure = InstructionRelocationFailure::OUT_OF_RANGE;
                return false;
            }

            const uint32_t encoded = static_cast<uint32_t>(scaled) & immediateMask;
            relocation.m_instruction = (instruction & ~(immediateMask << immediateShift)) | (encoded << immediateShift);
            relocation.m_target = originalTarget;
            relocation.m_pcRelative = true;
            return true;
        }

        auto relocateAdrp(const uint32_t& instruction, const uintptr_t& originalAddress,
            const uintptr_t& relocatedAddress, InstructionRelocation& relocation) -> bool
        {
            const uint32_t immediateLow = (instruction >> 29) & 0x3u;
            const uint32_t immediateHigh = (instruction >> 5) & 0x7ffffu;
            const int64_t pageDelta = signExtend(immediateLow | (immediateHigh << 2), 21) * 4096;
            const int64_t originalPage = static_cast<int64_t>(originalAddress & ~static_cast<uintptr_t>(0xfff));
            const int64_t targetPage = originalPage + pageDelta;
            if (targetPage < 0)
            {
                relocation.m_failure = InstructionRelocationFailure::INVALID_ENCODING;
                return false;
            }

            const int64_t relocatedPage = static_cast<int64_t>(relocatedAddress & ~static_cast<uintptr_t>(0xfff));
            const int64_t newPageDelta = targetPage - relocatedPage;
            if (newPageDelta % 4096 != 0)
            {
                relocation.m_failure = InstructionRelocationFailure::INVALID_ENCODING;
                return false;
            }

            const int64_t newImmediate = newPageDelta / 4096;
            const int64_t minimum = -(static_cast<int64_t>(1) << 20);
            const int64_t maximum = (static_cast<int64_t>(1) << 20) - 1;
            if (newImmediate < minimum || newImmediate > maximum)
            {
                relocation.m_failure = InstructionRelocationFailure::OUT_OF_RANGE;
                return false;
            }

            const uint32_t encoded = static_cast<uint32_t>(newImmediate) & 0x1fffffu;
            relocation.m_instruction = instruction & 0x9f00001fu;
            relocation.m_instruction |= ((encoded & 0x3u) << 29) | ((encoded >> 2) << 5);
            relocation.m_target = static_cast<uintptr_t>(targetPage);
            relocation.m_pcRelative = true;
            return true;
        }

        auto relocateAdr(const uint32_t& instruction, const uintptr_t& originalAddress,
            const uintptr_t& relocatedAddress, InstructionRelocation& relocation) -> bool
        {
            const uint32_t immediateLow = (instruction >> 29) & 0x3u;
            const uint32_t immediateHigh = (instruction >> 5) & 0x7ffffu;
            const int64_t target = static_cast<int64_t>(originalAddress) +
                signExtend(immediateLow | (immediateHigh << 2), 21);
            const int64_t newDelta = target - static_cast<int64_t>(relocatedAddress);
            const int64_t minimum = -(static_cast<int64_t>(1) << 20);
            const int64_t maximum = (static_cast<int64_t>(1) << 20) - 1;
            if (target < 0 || newDelta < minimum || newDelta > maximum)
            {
                relocation.m_failure = InstructionRelocationFailure::OUT_OF_RANGE;
                return false;
            }

            const uint32_t encoded = static_cast<uint32_t>(newDelta) & 0x1fffffu;
            relocation.m_instruction = instruction & 0x9f00001fu;
            relocation.m_instruction |= ((encoded & 0x3u) << 29) | ((encoded >> 2) << 5);
            relocation.m_target = static_cast<uintptr_t>(target);
            relocation.m_pcRelative = true;
            return true;
        }
    }

    auto relocateInstruction(const uint32_t& instruction, const uintptr_t& originalAddress,
        const uintptr_t& relocatedAddress) -> InstructionRelocation
    {
        InstructionRelocation relocation;
        relocation.m_instruction = instruction;
        if (!isAligned(originalAddress) || !isAligned(relocatedAddress))
        {
            relocation.m_failure = InstructionRelocationFailure::INVALID_ADDRESS;
            return relocation;
        }

        // 无条件 B/BL 使用 26 位字偏移。
        if ((instruction & 0x7c000000u) == 0x14000000u)
        {
            encodeRelative(instruction, 0x03ffffffu, 0, 26,
                calculateTarget(originalAddress, instruction & 0x03ffffffu, 26), relocatedAddress, relocation);
            return relocation;
        }

        // B.cond 使用 19 位字偏移。
        if ((instruction & 0xff000010u) == 0x54000000u)
        {
            encodeRelative(instruction, 0x7ffffu, 5, 19,
                calculateTarget(originalAddress, (instruction >> 5) & 0x7ffffu, 19), relocatedAddress, relocation);
            return relocation;
        }

        // CBZ/CBNZ 使用 19 位字偏移。
        if ((instruction & 0x7e000000u) == 0x34000000u)
        {
            encodeRelative(instruction, 0x7ffffu, 5, 19,
                calculateTarget(originalAddress, (instruction >> 5) & 0x7ffffu, 19), relocatedAddress, relocation);
            return relocation;
        }

        // TBZ/TBNZ 使用 14 位字偏移。
        if ((instruction & 0x7e000000u) == 0x36000000u)
        {
            encodeRelative(instruction, 0x3fffu, 5, 14,
                calculateTarget(originalAddress, (instruction >> 5) & 0x3fffu, 14), relocatedAddress, relocation);
            return relocation;
        }

        // LDR literal 和 PRFM literal 使用 19 位字偏移。
        if ((instruction & 0x3b000000u) == 0x18000000u)
        {
            encodeRelative(instruction, 0x7ffffu, 5, 19,
                calculateTarget(originalAddress, (instruction >> 5) & 0x7ffffu, 19), relocatedAddress, relocation);
            return relocation;
        }

        if ((instruction & 0x9f000000u) == 0x90000000u)
        {
            relocateAdrp(instruction, originalAddress, relocatedAddress, relocation);
            return relocation;
        }

        if ((instruction & 0x9f000000u) == 0x10000000u)
        {
            relocateAdr(instruction, originalAddress, relocatedAddress, relocation);
            return relocation;
        }

        relocation.m_pcRelative = false;
        return relocation;
    }

    auto getInstructionRelocationFailureName(const InstructionRelocationFailure& failure) -> const char*
    {
        switch (failure)
        {
        case InstructionRelocationFailure::NONE: return "none";
        case InstructionRelocationFailure::INVALID_ADDRESS: return "invalid_address";
        case InstructionRelocationFailure::UNSUPPORTED_PC_RELATIVE: return "unsupported_pc_relative";
        case InstructionRelocationFailure::OUT_OF_RANGE: return "out_of_range";
        case InstructionRelocationFailure::INVALID_ENCODING: return "invalid_encoding";
        }
        return "unknown";
    }
}

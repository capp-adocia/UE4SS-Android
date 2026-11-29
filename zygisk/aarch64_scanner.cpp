// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "aarch64_scanner.h"

#include <cstring>

namespace RC::Android
{
    namespace
    {
        auto readInstruction(const uint8_t* data, const size_t& offset, uint32_t& instruction) -> bool
        {
            std::memcpy(&instruction, data + offset, sizeof(instruction));
            return true;
        }

        auto signExtend(const uint32_t& value, const uint32_t& bits) -> int64_t
        {
            return static_cast<int64_t>(static_cast<int32_t>(value << (32 - bits))) >> (32 - bits);
        }

        auto decodeUnsignedLoad(const uint32_t& instruction, const bool& is64Bit,
            uint32_t& destination, uint32_t& base, uint32_t& offset) -> bool
        {
            const uint32_t expected = is64Bit ? 0xf9400000u : 0xb9400000u;
            if ((instruction & 0xffc00000u) != expected) return false;
            destination = instruction & 0x1fu;
            base = (instruction >> 5) & 0x1fu;
            offset = ((instruction >> 10) & 0xfffu) * (is64Bit ? sizeof(uint64_t) : sizeof(uint32_t));
            return true;
        }

        auto decodeAdrp(const uint32_t& instruction, const uintptr_t& instructionAddress,
            uint32_t& destination, uintptr_t& pageAddress) -> bool
        {
            if ((instruction & 0x9f000000u) != 0x90000000u) return false;
            destination = instruction & 0x1fu;
            const uint32_t immediateLow = (instruction >> 29) & 0x3u;
            const uint32_t immediateHigh = (instruction >> 5) & 0x7ffffu;
            const int64_t pageDelta =
                signExtend(immediateLow | (immediateHigh << 2), 21) * 4096;
            pageAddress = (instructionAddress & ~static_cast<uintptr_t>(0xfff)) +
                static_cast<uintptr_t>(pageDelta);
            return true;
        }

        auto addObjectArrayReference(ObjectArrayReferenceScan& result, const uintptr_t& slotAddress,
            const bool& loaded) -> void
        {
            ++result.m_accessCount;
            for (size_t index = 0; index < result.m_candidateCount; ++index)
            {
                auto& candidate = result.m_candidates[index];
                if (candidate.m_slotAddress != slotAddress || candidate.m_loaded != loaded) continue;
                ++candidate.m_accessCount;
                return;
            }

            if (result.m_candidateCount == g_maxObjectArrayReferenceCandidates)
            {
                result.m_overflow = true;
                return;
            }

            auto& candidate = result.m_candidates[result.m_candidateCount++];
            candidate.m_slotAddress = slotAddress;
            candidate.m_accessCount = 1;
            candidate.m_loaded = loaded;
        }
    }

    auto matchInstructionSequence(const uint8_t* data, const size_t& size,
        const InstructionPattern* pattern, const size_t& patternCount) -> bool
    {
        if (!data || !pattern || patternCount == 0) return false;
        const size_t patternSize = patternCount * sizeof(uint32_t);
        if (size < patternSize) return false;

        for (size_t index = 0; index < patternCount; ++index)
        {
            uint32_t instruction = 0;
            readInstruction(data, index * sizeof(instruction), instruction);
            if ((instruction & pattern[index].m_mask) !=
                (pattern[index].m_expected & pattern[index].m_mask)) return false;
        }
        return true;
    }

    auto findUniqueInstructionSequence(const uint8_t* data, const size_t& size,
        const InstructionPattern* pattern, const size_t& patternCount, uintptr_t& address,
        size_t& candidateCount) -> bool
    {
        address = 0;
        candidateCount = 0;
        if (!data || !pattern || patternCount == 0) return false;

        const size_t patternSize = patternCount * sizeof(uint32_t);
        if (size < patternSize) return false;

        const size_t lastOffset = size - patternSize;
        for (size_t offset = 0; offset <= lastOffset; offset += sizeof(uint32_t))
        {
            if (!matchInstructionSequence(data + offset, size - offset, pattern, patternCount)) continue;
            if (candidateCount == 0) address = offset;
            ++candidateCount;
            if (candidateCount > 1) return false;
        }
        return candidateCount == 1;
    }

    auto countDirectBranchCallers(const uint8_t* data, const size_t& size,
        const uintptr_t& baseAddress, const uintptr_t& target) -> size_t
    {
        if (!data || !target) return 0;

        size_t callerCount = 0;
        for (size_t offset = 0; offset + sizeof(uint32_t) <= size; offset += sizeof(uint32_t))
        {
            uint32_t instruction = 0;
            readInstruction(data, offset, instruction);
            if ((instruction & 0xfc000000u) != 0x94000000u) continue;

            const int64_t displacement = signExtend(instruction & 0x03ffffffu, 26) * 4;
            const uintptr_t instructionAddress = baseAddress + offset;
            if (instructionAddress + displacement == target) ++callerCount;
        }
        return callerCount;
    }

    auto resolveAdrpAddOrLdr(const uint32_t& adrp, const uint32_t& second,
        const uintptr_t& instructionAddress, PageRelativeTarget& target) -> bool
    {
        target = {};
        uint32_t destination = 0;
        uintptr_t page = 0;
        if (!decodeAdrp(adrp, instructionAddress, destination, page)) return false;

        if ((second & 0xff800000u) == 0x91000000u && (second & 0x1fu) == destination &&
            ((second >> 5) & 0x1fu) == destination)
        {
            const uint32_t shift = ((second >> 22) & 0x1u) ? 12 : 0;
            target.m_address = page + (((second >> 10) & 0xfffu) << shift);
            return true;
        }

        if ((second & 0xffc00000u) == 0xf9400000u && ((second >> 5) & 0x1fu) == destination)
        {
            target.m_address = page + (((second >> 10) & 0xfffu) * 8);
            target.m_loaded = true;
            return true;
        }
        return false;
    }

    auto resolveUnconditionalBranch(const uint32_t& instruction, const uintptr_t& instructionAddress,
        uintptr_t& target) -> bool
    {
        target = 0;
        if ((instruction & 0xfc000000u) != 0x14000000u) return false;
        const int64_t displacement = signExtend(instruction & 0x03ffffffu, 26) * 4;
        target = instructionAddress + static_cast<uintptr_t>(displacement);
        return true;
    }

    auto scanObjectArrayReferences(const uint8_t* data, const size_t& size,
        const uintptr_t& baseAddress, ObjectArrayReferenceScan& result) -> void
    {
        result = {};
        if (!data || size < sizeof(uint32_t) * 2) return;

        const size_t wordCount = size / sizeof(uint32_t);
        constexpr size_t accessWindow = 6;
        constexpr size_t globalLoadLookback = 16;
        constexpr uint32_t numElementsOffset = 0x24;
        constexpr uint32_t objectsOffset = 0x10;

        for (size_t index = 0; index + accessWindow < wordCount; ++index)
        {
            uint32_t numElementsDestination = 0;
            uint32_t objectArrayBase = 0;
            uint32_t numElementsOffsetValue = 0;
            if (!decodeUnsignedLoad(reinterpret_cast<const uint32_t*>(data)[index], false,
                numElementsDestination, objectArrayBase, numElementsOffsetValue) ||
                objectArrayBase == 31 || numElementsOffsetValue != numElementsOffset)
            {
                continue;
            }

            bool objectsAccessFound = false;
            for (size_t lookahead = 1; lookahead <= accessWindow; ++lookahead)
            {
                uint32_t objectsDestination = 0;
                uint32_t objectsBase = 0;
                uint32_t objectsOffsetValue = 0;
                if (!decodeUnsignedLoad(reinterpret_cast<const uint32_t*>(data)[index + lookahead], true,
                    objectsDestination, objectsBase, objectsOffsetValue))
                {
                    continue;
                }
                if (objectsBase == objectArrayBase && objectsOffsetValue == objectsOffset)
                {
                    objectsAccessFound = true;
                    break;
                }
            }
            if (!objectsAccessFound) continue;

            const size_t firstLookback = index > globalLoadLookback ? index - globalLoadLookback : 0;
            bool referenceAdded = false;
            for (size_t adrpIndex = firstLookback; adrpIndex < index && !referenceAdded; ++adrpIndex)
            {
                const uint32_t adrp = reinterpret_cast<const uint32_t*>(data)[adrpIndex];
                const uintptr_t adrpAddress = baseAddress + adrpIndex * sizeof(uint32_t);
                uint32_t adrpDestination = 0;
                uintptr_t page = 0;
                if (!decodeAdrp(adrp, adrpAddress, adrpDestination, page) ||
                    adrpDestination != objectArrayBase)
                {
                    continue;
                }

                for (size_t loadIndex = adrpIndex + 1;
                    loadIndex <= index && loadIndex < adrpIndex + accessWindow + 1; ++loadIndex)
                {
                    const uint32_t load = reinterpret_cast<const uint32_t*>(data)[loadIndex];
                    PageRelativeTarget target{};
                    if (!resolveAdrpAddOrLdr(adrp, load, baseAddress + adrpIndex * sizeof(uint32_t), target) ||
                        !target.m_address)
                    {
                        continue;
                    }
                    addObjectArrayReference(result, target.m_address, target.m_loaded);
                    referenceAdded = true;
                    break;
                }
            }
        }
    }
}

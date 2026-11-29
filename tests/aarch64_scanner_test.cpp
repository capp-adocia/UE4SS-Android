// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/aarch64_scanner.h"
#include "zygisk/static_find_object_rule.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace
{
    using namespace RC::Android;
}

auto main(void) -> int
{
    constexpr uint32_t fixed = 0xffffffffu;
    constexpr uint32_t addSubImmediate = 0xffc003ffu;
    constexpr uint32_t pairMemory = 0xffc07fffu;
    const std::array<InstructionPattern, 14> entry = { {
        { 0xd10203ff, addSubImmediate }, { 0xf9001bf9, addSubImmediate },
        { 0xa9045ff8, pairMemory }, { 0xa90557f6, pairMemory },
        { 0xa9064ff4, pairMemory }, { 0xa9077bfd, pairMemory },
        { 0x9101c3fd, addSubImmediate }, { 0xd53bd059, fixed },
        { 0xf9401728, addSubImmediate }, { 0x2a0303f3, fixed },
        { 0xaa0203f6, fixed }, { 0xaa0103f4, fixed },
        { 0xf90017e8, addSubImmediate }, { 0xf001ddc8, 0x9f00001fu },
    } };

    std::array<uint32_t, 64> instructions{};
    for (size_t index = 0; index < entry.size(); ++index)
    {
        instructions[index] = entry[index].m_expected;
    }

    uintptr_t address = 1;
    size_t candidateCount = 0;
    const auto* bytes = reinterpret_cast<const uint8_t*>(instructions.data());
    assert(findUniqueInstructionSequence(bytes, instructions.size() * sizeof(uint32_t),
        entry.data(), entry.size(), address, candidateCount));
    assert(address == 0);
    assert(candidateCount == 1);

    for (size_t index = 0; index < entry.size(); ++index)
    {
        instructions[index + 20] = entry[index].m_expected;
    }
    assert(!findUniqueInstructionSequence(bytes, instructions.size() * sizeof(uint32_t),
        entry.data(), entry.size(), address, candidateCount));
    assert(candidateCount == 2);

    PageRelativeTarget target{};
    assert(resolveAdrpAddOrLdr(0xd001b6c8, 0xf945fd08, 0x31f9218, target));
    assert(target.m_loaded);
    assert(target.m_address == 0x68d3bf8);

    const std::array<uint32_t, 7> objectArrayReference = { {
        0x9001e02a, 0xf940494a, 0xb940254b, 0x540001cd, 0xf9400948,
        0xd34dfd2a, 0x927d3d4a,
    } };
    std::array<uint32_t, 64> objectArrayBytes{};
    std::copy(objectArrayReference.begin(), objectArrayReference.end(), objectArrayBytes.begin());
    ObjectArrayReferenceScan objectArrayScan{};
    scanObjectArrayReferences(reinterpret_cast<const uint8_t*>(objectArrayBytes.data()),
        objectArrayBytes.size() * sizeof(uint32_t), 0x1000, objectArrayScan);
    assert(objectArrayScan.m_candidateCount == 1);
    assert(objectArrayScan.m_accessCount == 1);
    assert(objectArrayScan.m_candidates[0].m_loaded);
    assert(!objectArrayScan.m_overflow);

    std::fill(objectArrayBytes.begin(), objectArrayBytes.end(), 0);
    const std::array<uint32_t, 7> directObjectArrayReference = { {
        0x9001e02a, 0x9100014a, 0xb940254b, 0x540001cd, 0xf9400948,
        0xd34dfd2a, 0x927d3d4a,
    } };
    std::copy(directObjectArrayReference.begin(), directObjectArrayReference.end(),
        objectArrayBytes.begin());
    scanObjectArrayReferences(reinterpret_cast<const uint8_t*>(objectArrayBytes.data()),
        objectArrayBytes.size() * sizeof(uint32_t), 0x1000, objectArrayScan);
    assert(objectArrayScan.m_candidateCount == 1);
    assert(objectArrayScan.m_accessCount == 1);
    assert(!objectArrayScan.m_candidates[0].m_loaded);

    std::fill(objectArrayBytes.begin(), objectArrayBytes.end(), 0);
    std::copy(objectArrayReference.begin(), objectArrayReference.end(), objectArrayBytes.begin());
    std::copy(objectArrayReference.begin(), objectArrayReference.end(), objectArrayBytes.begin() + 20);
    scanObjectArrayReferences(reinterpret_cast<const uint8_t*>(objectArrayBytes.data()),
        objectArrayBytes.size() * sizeof(uint32_t), 0x1000, objectArrayScan);
    assert(objectArrayScan.m_candidateCount == 1);
    assert(objectArrayScan.m_accessCount == 2);
    assert(objectArrayScan.m_candidates[0].m_accessCount == 2);

    std::array<uint32_t, 1200> splitObjectArrayReferences{};
    std::copy(objectArrayReference.begin(), objectArrayReference.end(),
        splitObjectArrayReferences.begin());
    std::copy(objectArrayReference.begin(), objectArrayReference.end(),
        splitObjectArrayReferences.begin() + 1100);
    scanObjectArrayReferences(reinterpret_cast<const uint8_t*>(splitObjectArrayReferences.data()),
        splitObjectArrayReferences.size() * sizeof(uint32_t), 0x1000, objectArrayScan);
    assert(objectArrayScan.m_candidateCount == 2);
    assert(objectArrayScan.m_accessCount == 2);

    target = {};
    assert(resolveAdrpAddOrLdr(0x90000008, 0x91002108, 0x1000, target));
    assert(!target.m_loaded);
    assert(target.m_address == 0x1008);

    target = {};
    assert(resolveAdrpAddOrLdr(0x90fdc142, 0x91082042, 0x6f846d4, target));
    assert(!target.m_loaded);
    assert(target.m_address == 0x27ac208);

    const std::array<uint32_t, 2> backwardCall = { { 0xd503201f, 0x97ffffff } };
    assert(countDirectBranchCallers(reinterpret_cast<const uint8_t*>(backwardCall.data()),
        backwardCall.size() * sizeof(uint32_t), 0x1000, 0x1000) == 1);

    uintptr_t branchTarget = 0;
    assert(resolveUnconditionalBranch(0x14000004, 0x1000, branchTarget));
    assert(branchTarget == 0x1010);

    assert(getStaticFindObjectRuleCount() == 3);
    const auto* rules = getStaticFindObjectRules();
    assert(std::strcmp(rules[0].m_id, "SFA-UE4.26-A64-v1.0-stable") == 0);
    assert(std::strcmp(rules[0].m_variant, "common-arm64-shipping") == 0);
    assert(std::strcmp(rules[1].m_id, "SFA-UE4.26-A64-v1.0-stable") == 0);
    assert(std::strcmp(rules[1].m_variant, "ndk-r27-stack-protector") == 0);

    const auto& stackProtectorEntry = rules[1].m_anchors[0];
    std::fill(instructions.begin(), instructions.end(), 0);
    for (size_t index = 0; index < stackProtectorEntry.m_patternCount; ++index)
    {
        instructions[index] = stackProtectorEntry.m_pattern[index].m_expected;
        instructions[index + 24] = stackProtectorEntry.m_pattern[index].m_expected;
    }
    assert(!findUniqueInstructionSequence(bytes, instructions.size() * sizeof(uint32_t),
        stackProtectorEntry.m_pattern, stackProtectorEntry.m_patternCount, address, candidateCount));
    assert(candidateCount == 2);

    std::fill(instructions.begin(), instructions.end(), 0);
    assert(!findUniqueInstructionSequence(bytes, instructions.size() * sizeof(uint32_t),
        stackProtectorEntry.m_pattern, stackProtectorEntry.m_patternCount, address, candidateCount));
    assert(candidateCount == 0);
    assert(stackProtectorEntry.m_pattern[0].m_expected == 0xd10203ff);
    return 0;
}

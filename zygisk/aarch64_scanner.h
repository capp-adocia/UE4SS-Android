// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_AARCH64_SCANNER_H
#define UE4SS_ANDROID_AARCH64_SCANNER_H

#include <cstddef>
#include <cstdint>

namespace RC::Android
{
    struct InstructionPattern
    {
        uint32_t m_expected{ 0 };
        uint32_t m_mask{ 0 };
    };

    struct PageRelativeTarget
    {
        uintptr_t m_address{ 0 };
        bool m_loaded{ false };
    };

    struct ObjectArrayReferenceCandidate
    {
        uintptr_t m_slotAddress{ 0 };
        size_t m_accessCount{ 0 };
        bool m_loaded{ false };
    };

    constexpr size_t g_maxObjectArrayReferenceCandidates = 64;

    struct ObjectArrayReferenceScan
    {
        ObjectArrayReferenceCandidate m_candidates[g_maxObjectArrayReferenceCandidates]{};
        size_t m_candidateCount{ 0 };
        size_t m_accessCount{ 0 };
        bool m_overflow{ false };
    };

    // 扫描器只解释指令和目标页，不依赖 ELF 基址或具体构建地址。
    auto matchInstructionSequence(const uint8_t* data, const size_t& size,
        const InstructionPattern* pattern, const size_t& patternCount) -> bool;
    auto findUniqueInstructionSequence(const uint8_t* data, const size_t& size,
        const InstructionPattern* pattern, const size_t& patternCount, uintptr_t& address,
        size_t& candidateCount) -> bool;
    auto countDirectBranchCallers(const uint8_t* data, const size_t& size,
        const uintptr_t& baseAddress, const uintptr_t& target) -> size_t;
    auto resolveAdrpAddOrLdr(const uint32_t& adrp, const uint32_t& second,
        const uintptr_t& instructionAddress, PageRelativeTarget& target) -> bool;
    auto resolveUnconditionalBranch(const uint32_t& instruction, const uintptr_t& instructionAddress,
        uintptr_t& target) -> bool;

    // UE4SS 的 GUObjectArray resolver 直接识别全局引用；这里按同一原则收集全部引用槽。
    auto scanObjectArrayReferences(const uint8_t* data, const size_t& size,
        const uintptr_t& baseAddress, ObjectArrayReferenceScan& result) -> void;
}

#endif

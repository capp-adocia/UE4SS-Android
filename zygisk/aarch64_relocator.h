// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_AARCH64_RELOCATOR_H
#define UE4SS_ANDROID_AARCH64_RELOCATOR_H

#include <cstdint>

namespace RC::Android
{
    enum class InstructionRelocationFailure
    {
        NONE,
        INVALID_ADDRESS,
        UNSUPPORTED_PC_RELATIVE,
        OUT_OF_RANGE,
        INVALID_ENCODING
    };

    struct InstructionRelocation
    {
        uint32_t m_instruction{ 0 };
        uintptr_t m_target{ 0 };
        bool m_pcRelative{ false };
        InstructionRelocationFailure m_failure{ InstructionRelocationFailure::NONE };
    };

    auto relocateInstruction(const uint32_t& instruction, const uintptr_t& originalAddress,
        const uintptr_t& relocatedAddress) -> InstructionRelocation;
    auto getInstructionRelocationFailureName(const InstructionRelocationFailure& failure) -> const char*;
}

#endif

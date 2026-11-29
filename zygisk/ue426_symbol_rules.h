// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_UE426_SYMBOL_RULES_H
#define UE4SS_ANDROID_UE426_SYMBOL_RULES_H

#include "aarch64_scanner.h"

#include <cstddef>
#include <cstdint>

namespace RC::Android
{
    struct ProcessEventRule
    {
        const char* m_id{ nullptr };
        const char* m_variant{ nullptr };
        const InstructionPattern* m_actorBody{ nullptr };
        size_t m_actorBodyCount{ 0 };
        uint32_t m_actorBodyOffset{ 0 };
        uint32_t m_tailBranchOffset{ 0 };
        uint32_t m_functionSpan{ 0 };
        uint32_t m_nextFunctionPrologue{ 0 };
    };

    struct WorldTickRule
    {
        const char* m_id{ nullptr };
        const char* m_variant{ nullptr };
        const InstructionPattern* m_entry{ nullptr };
        size_t m_entryCount{ 0 };
        uint32_t m_functionSpan{ 0 };
        const InstructionPattern* m_tail{ nullptr };
        size_t m_tailCount{ 0 };
        size_t m_minCallers{ 0 };
        size_t m_maxCallers{ 0 };
        bool m_validateSecondString{ false };
    };

    auto getProcessEventRule(void) -> const ProcessEventRule&;
    auto getWorldTickRules(void) -> const WorldTickRule*;
    auto getWorldTickRuleCount(void) -> size_t;
}

#endif

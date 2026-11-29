// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_STATIC_FIND_OBJECT_RULE_H
#define UE4SS_ANDROID_STATIC_FIND_OBJECT_RULE_H

#include "aarch64_scanner.h"

#include <cstddef>
#include <cstdint>

namespace RC::Android
{
    struct InstructionAnchor
    {
        const char* m_name{ nullptr };
        const InstructionPattern* m_pattern{ nullptr };
        size_t m_patternCount{ 0 };
        uint32_t m_minOffset{ 0 };
        uint32_t m_maxOffset{ 0 };
        bool m_resolvePageReference{ false };
    };

    struct StaticFindObjectRule
    {
        const char* m_id{ nullptr };
        const char* m_variant{ nullptr };
        const char* m_engineFamily{ nullptr };
        uint32_t m_minCoreSpan{ 0 };
        uint32_t m_maxCoreSpan{ 0 };
        uint32_t m_minFunctionSpan{ 0 };
        uint32_t m_maxFunctionSpan{ 0 };
        size_t m_minDirectCallers{ 0 };
        size_t m_maxDirectCallers{ 0 };
        const InstructionAnchor* m_anchors{ nullptr };
        size_t m_anchorCount{ 0 };
    };

    auto getStaticFindObjectRules(void) -> const StaticFindObjectRule*;
    auto getStaticFindObjectRuleCount(void) -> size_t;
}

#endif

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "ue426_symbol_rules.h"

namespace RC::Android
{
    namespace
    {
        constexpr uint32_t g_fixed = 0xffffffffu;
        constexpr uint32_t g_conditionalBranch = 0xff00001fu;
        constexpr uint32_t g_branch = 0xfc000000u;

        // AActor 的公共函数体在自有、幻塔和尘白上保持相同，函数入口随编译器栈帧前移 0x10。
        constexpr InstructionPattern g_processEventActorBody[] = {
            { 0x3942c428, g_fixed }, { 0xaa0203f3, g_fixed },
            { 0xaa0103f4, g_fixed }, { 0xaa0003f5, g_fixed },
            { 0x37100068, 0xfff8001fu }, { 0xb9406a88, g_fixed },
            { 0x34000248, g_conditionalBranch },
        };

        constexpr ProcessEventRule g_processEventRule{
            "PROCEVENT-UE4.26-A64-v1.0-stable",
            "actor-tailcall",
            g_processEventActorBody,
            sizeof(g_processEventActorBody) / sizeof(g_processEventActorBody[0]),
            0x10,
            0x98,
            0x9c,
            0xd101c3ff,
        };

        // 通用 Shipping 入口，自有与幻塔共享函数头，但尾部寄存器保存数量不同。
        constexpr InstructionPattern g_worldTickCommonEntry[] = {
            { 0xd10483ff, g_fixed }, { 0x6d0b23e9, g_fixed },
            { 0xa90c6ffc, g_fixed }, { 0xa90d67fa, g_fixed },
            { 0xa90e5ff8, g_fixed }, { 0xa90f57f6, g_fixed },
            { 0xa9104ff4, g_fixed }, { 0xa9117bfd, g_fixed },
            { 0x910443fd, g_fixed }, { 0xd53bd048, g_fixed },
            { 0xf90007e8, g_fixed }, { 0xf9401508, g_fixed },
            { 0xaa0003f7, g_fixed }, { 0x4ea01c08, g_fixed },
            { 0x2a0103f3, g_fixed },
        };

        // 尘白编译器调整了寄存器保存顺序和浮点传送形式，但保留 0x120 栈帧及完整调用链。
        constexpr InstructionPattern g_worldTickStackVariantEntry[] = {
            { 0xd10483ff, g_fixed }, { 0x6d0b23e9, g_fixed },
            { 0xa90c7bfd, g_fixed }, { 0xa90d6ffc, g_fixed },
            { 0xa90e67fa, g_fixed }, { 0xa90f5ff8, g_fixed },
            { 0xa91057f6, g_fixed }, { 0xa9114ff4, g_fixed },
            { 0x910303fd, g_fixed }, { 0xd53bd048, g_fixed },
            { 0xaa0003f4, g_fixed }, { 0x1e204008, g_fixed },
            { 0xf9000be8, g_fixed }, { 0x2a0103f3, g_fixed },
            { 0xf9401508, g_fixed }, { 0xf81e03a8, g_fixed },
            { 0x91046c08, g_fixed },
        };

        constexpr InstructionPattern g_worldTickCommonTail[] = {
            { 0xa9517bfd, g_fixed }, { 0xa9504ff4, g_fixed },
            { 0xa94f57f6, g_fixed }, { 0xa94e5ff8, g_fixed },
            { 0xa94d67fa, g_fixed }, { 0xa94c6ffc, g_fixed },
            { 0x6d4b23e9, g_fixed },
            { 0x910483ff, g_fixed }, { 0xd65f03c0, g_fixed },
            { 0x94000000, g_branch },
        };

        constexpr InstructionPattern g_worldTickStackVariantTail[] = {
            { 0xa9514ff4, g_fixed }, { 0xa95057f6, g_fixed },
            { 0xa94f5ff8, g_fixed }, { 0xa94e67fa, g_fixed },
            { 0xa94d6ffc, g_fixed }, { 0xa94c7bfd, g_fixed },
            { 0x6d4b23e9, g_fixed },
            { 0x910483ff, g_fixed }, { 0xd65f03c0, g_fixed },
            { 0x94000000, g_branch },
        };

        constexpr WorldTickRule g_worldTickRules[] = {
            {
                "UTICK-UE4.26-A64-v1.0-stable", "common-arm64-shipping",
                g_worldTickCommonEntry,
                sizeof(g_worldTickCommonEntry) / sizeof(g_worldTickCommonEntry[0]),
                0x10c8,
                g_worldTickCommonTail,
                sizeof(g_worldTickCommonTail) / sizeof(g_worldTickCommonTail[0]),
                3, 128, true,
            },
            {
                "UTICK-UE4.26-A64-v1.0-stable", "tower-arm64-shipping",
                g_worldTickCommonEntry,
                sizeof(g_worldTickCommonEntry) / sizeof(g_worldTickCommonEntry[0]),
                0x10cc,
                g_worldTickCommonTail,
                sizeof(g_worldTickCommonTail) / sizeof(g_worldTickCommonTail[0]),
                3, 128, true,
            },
            {
                "UTICK-UE4.26-A64-v1.0-stable", "register-stack-variant",
                g_worldTickStackVariantEntry,
                sizeof(g_worldTickStackVariantEntry) / sizeof(g_worldTickStackVariantEntry[0]),
                0x1034,
                g_worldTickStackVariantTail,
                sizeof(g_worldTickStackVariantTail) / sizeof(g_worldTickStackVariantTail[0]),
                3, 16, false,
            },
        };
    }

    auto getProcessEventRule(void) -> const ProcessEventRule&
    {
        return g_processEventRule;
    }

    auto getWorldTickRules(void) -> const WorldTickRule*
    {
        return g_worldTickRules;
    }

    auto getWorldTickRuleCount(void) -> size_t
    {
        return sizeof(g_worldTickRules) / sizeof(g_worldTickRules[0]);
    }
}

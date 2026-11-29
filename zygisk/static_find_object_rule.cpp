// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "static_find_object_rule.h"

namespace RC::Android
{
    namespace
    {
        constexpr uint32_t g_fixed = 0xffffffffu;
        constexpr uint32_t g_branch = 0xfc000000u;
        constexpr uint32_t g_conditionalBranch = 0xff00001fu;
        constexpr uint32_t g_adrp = 0x9f00001fu;
        constexpr uint32_t g_addSubImm = 0xffc003ffu;
        constexpr uint32_t g_pairMemory = 0xffc07fffu;

        // 4.26 的入口少一次全局对象加载，栈帧和寄存器保存顺序也与 4.27 不同。
        constexpr InstructionPattern g_ue426Entry[] = {
            { 0xd10203ff, g_addSubImm }, { 0xf9001bf9, g_addSubImm },
            { 0xa9045ff8, g_pairMemory }, { 0xa90557f6, g_pairMemory },
            { 0xa9064ff4, g_pairMemory }, { 0xa9077bfd, g_pairMemory },
            { 0x9101c3fd, g_addSubImm }, { 0xd53bd059, g_fixed },
            { 0xf9401728, g_addSubImm }, { 0x2a0303f3, g_fixed },
            { 0xaa0203f6, g_fixed }, { 0xaa0103f4, g_fixed },
            { 0xf90017e8, g_addSubImm }, { 0xf001ddc8, g_adrp },
        };

        // 4.27 Shipping 入口形态，保留原有预览规则约束。
        constexpr InstructionPattern g_ue427Entry[] = {
            { 0xd10003ff, g_addSubImm }, { 0xa9006ffc, g_pairMemory },
            { 0xa90067fa, g_pairMemory }, { 0xa9005ff8, g_pairMemory },
            { 0xa90057f6, g_pairMemory }, { 0xa9004ff4, g_pairMemory },
            { 0xa9007bfd, g_pairMemory }, { 0x910003fd, g_addSubImm },
            { 0xd53bd059, g_fixed }, { 0xf9400328, g_addSubImm },
            { 0x9000001a, g_adrp }, { 0x2a0303f3, g_fixed },
            { 0xaa0203f6, g_fixed }, { 0xf90003e8, g_addSubImm },
        };

        // 4.26 的 Outer 保存在 x20，后续 UTF-16 扫描和 ResolveName 调用路径仍保持相同结构。
        constexpr InstructionPattern g_ue426ResolveName[] = {
            { 0xb100069f, g_fixed }, { 0x9a9403f7, g_fixed },
            { 0xf90003f7, g_addSubImm }, { 0x54000000, g_conditionalBranch },
            { 0xa9007fff, g_pairMemory }, { 0xb4000016, g_conditionalBranch },
            { 0x794002c8, g_fixed }, { 0x34000008, g_conditionalBranch },
            { 0x52800037, g_fixed }, { 0x78777ac8, g_fixed },
            { 0x910006f7, g_fixed }, { 0x35000008, g_conditionalBranch },
            { 0x710006ff, g_fixed }, { 0x5400000b, g_conditionalBranch },
            { 0x910003e0, g_addSubImm }, { 0x2a1703e1, g_fixed },
            { 0x94000000, g_branch }, { 0x294027e8, g_pairMemory },
            { 0x0b17010a, g_fixed }, { 0x6b09015f, g_fixed },
            { 0xb90003ea, g_addSubImm }, { 0x5400000d, g_conditionalBranch },
            { 0x2a0803e1, g_fixed }, { 0x910003e0, g_addSubImm },
            { 0x94000000, g_branch }, { 0xf94003e0, g_addSubImm },
            { 0x93407ee8, g_fixed }, { 0xd37ff902, g_fixed },
            { 0xaa1603e1, g_fixed }, { 0x94000000, g_branch },
            { 0x910003e0, g_addSubImm }, { 0x910003e1, g_addSubImm },
            { 0x2a1f03e2, g_fixed }, { 0x2a1f03e3, g_fixed },
            { 0x2a1f03e4, g_fixed }, { 0xaa1f03e5, g_fixed },
            { 0x94000000, g_branch },
        };

        // 4.27 的 Outer 保存在 x21，和 4.26 相比只改变了两个寄存器操作数。
        constexpr InstructionPattern g_ue427ResolveName[] = {
            { 0xb10006bf, g_fixed }, { 0x9a9503f7, g_fixed },
            { 0xf90003f7, g_addSubImm }, { 0x54000000, g_conditionalBranch },
            { 0xa9007fff, g_pairMemory }, { 0xb4000016, g_conditionalBranch },
            { 0x794002c8, g_fixed }, { 0x34000008, g_conditionalBranch },
            { 0x52800037, g_fixed }, { 0x78777ac8, g_fixed },
            { 0x910006f7, g_fixed }, { 0x35000008, g_conditionalBranch },
            { 0x710006ff, g_fixed }, { 0x5400000b, g_conditionalBranch },
            { 0x910003e0, g_addSubImm }, { 0x2a1703e1, g_fixed },
            { 0x94000000, g_branch }, { 0x294027e8, g_pairMemory },
            { 0x0b17010a, g_fixed }, { 0x6b09015f, g_fixed },
            { 0xb90003ea, g_addSubImm }, { 0x5400000d, g_conditionalBranch },
            { 0x2a0803e1, g_fixed }, { 0x910003e0, g_addSubImm },
            { 0x94000000, g_branch }, { 0xf94003e0, g_addSubImm },
            { 0x93407ee8, g_fixed }, { 0xd37ff902, g_fixed },
            { 0xaa1603e1, g_fixed }, { 0x94000000, g_branch },
            { 0x910003e0, g_addSubImm }, { 0x910003e1, g_addSubImm },
            { 0x2a1f03e2, g_fixed }, { 0x2a1f03e3, g_fixed },
            { 0x2a1f03e4, g_fixed }, { 0xaa1f03e5, g_fixed },
            { 0x94000000, g_branch },
        };

        // 4.26 最终调用 StaticFindObjectFast，参数寄存器比 4.27 的内部入口少一组。
        constexpr InstructionPattern g_ue426Lookup[] = {
            { 0xb100069f, g_fixed }, { 0x1a9f17e4, g_fixed },
            { 0x12000263, g_fixed }, { 0xaa1503e0, g_fixed },
            { 0xaa1703e1, g_fixed }, { 0xaa1603e2, g_fixed },
            { 0x2a1f03e5, g_fixed }, { 0x2a1f03e6, g_fixed },
            { 0x94000000, g_branch },
        };

        // 4.27 先经全局对象虚调用取得过滤标志，再调用 StaticFindObjectFastInternal。
        constexpr InstructionPattern g_ue427Lookup[] = {
            { 0x90000008, g_adrp }, { 0xf9400108, g_addSubImm },
            { 0xb10006bf, g_fixed }, { 0x1a9f17f5, g_fixed },
            { 0xf9400108, g_fixed }, { 0xd63f0100, g_fixed },
            { 0x7200001f, g_fixed }, { 0x52a10008, g_fixed },
            { 0x1a8813e6, g_fixed }, { 0x12000263, g_fixed },
            { 0xaa1403e0, g_fixed }, { 0xaa1703e1, g_fixed },
            { 0xaa1603e2, g_fixed }, { 0x2a1503e4, g_fixed },
            { 0x2a1f03e5, g_fixed }, { 0x94000000, g_branch },
        };

        constexpr InstructionPattern g_ue426Epilogue[] = {
            { 0xa9477bfd, g_pairMemory }, { 0xa9464ff4, g_pairMemory },
            { 0xa94557f6, g_pairMemory }, { 0xa9445ff8, g_pairMemory },
            { 0xf9401bf9, g_addSubImm }, { 0x910203ff, g_addSubImm },
            { 0xd65f03c0, g_fixed },
        };

        constexpr InstructionPattern g_ue427Epilogue[] = {
            { 0xa9487bfd, g_pairMemory }, { 0xa9474ff4, g_pairMemory },
            { 0xa94657f6, g_pairMemory }, { 0xa9455ff8, g_pairMemory },
            { 0xa94467fa, g_pairMemory }, { 0xa9436ffc, g_pairMemory },
            { 0x910243ff, g_addSubImm }, { 0xd65f03c0, g_fixed },
        };

        // 冷分支尾部锚点确定完整函数跨度，主返回路径锚点只描述正常出口。
        constexpr InstructionPattern g_ue426Tail[] = {
            { 0x2a1f03e9, g_fixed }, { 0x2a1f03e8, g_fixed },
            { 0x0b18010a, g_fixed }, { 0x6b09015f, g_fixed },
            { 0xb90003ea, g_addSubImm }, { 0x5400000c, g_conditionalBranch },
            { 0x17000000, g_branch },
        };

        constexpr InstructionPattern g_ue427Tail[] = {
            { 0x2a1f03e9, g_fixed }, { 0x2a1f03e8, g_fixed },
            { 0x0b18010a, g_fixed }, { 0x6b09015f, g_fixed },
            { 0xb90003ea, g_addSubImm }, { 0x5400000c, g_conditionalBranch },
            { 0x17000000, g_branch },
        };

        // 尘白的 NDK r27c Shipping 入口使用 0x80 栈帧、帧指针和显式栈保护槽。
        constexpr InstructionPattern g_ue426StackProtectorEntry[] = {
            { 0xd10203ff, g_addSubImm }, { 0xa9037bfd, g_pairMemory },
            { 0xa90467fa, g_pairMemory }, { 0xa9055ff8, g_pairMemory },
            { 0xa90657f6, g_pairMemory }, { 0xa9074ff4, g_pairMemory },
            { 0x9100c3fd, g_addSubImm }, { 0xd53bd059, g_fixed },
            { 0x2a0303f3, g_fixed }, { 0xaa0203f6, g_fixed },
            { 0xf9401728, g_addSubImm }, { 0xaa0103f5, g_fixed },
            { 0xaa0003f4, g_fixed }, { 0xf81f83a8, g_addSubImm },
            { 0xf0022648, g_adrp },
        };

        // FName 路径使用指针递增扫描，锚点整体前移到 +0xb4。
        constexpr InstructionPattern g_ue426StackProtectorResolveName[] = {
            { 0xb10006bf, g_fixed }, { 0x9a9503f7, g_fixed },
            { 0xf81f03b7, g_addSubImm }, { 0x54000300, g_conditionalBranch },
            { 0xa9017fff, g_pairMemory }, { 0xb4000796, g_conditionalBranch },
            { 0x794002c8, g_fixed }, { 0x34000748, g_conditionalBranch },
            { 0xaa1f03f8, g_fixed }, { 0x8b1806c8, g_fixed },
            { 0x91000718, g_addSubImm }, { 0x79400508, g_fixed },
            { 0x35ffffa8, g_conditionalBranch }, { 0x51000b08, g_fixed },
            { 0x91000717, g_addSubImm }, { 0x3100091f, g_fixed },
            { 0x5400044b, g_conditionalBranch }, { 0x910043e0, g_addSubImm },
            { 0x2a1703e1, g_fixed }, { 0x94000000, g_branch },
        };

        constexpr InstructionPattern g_ue426StackProtectorLookup[] = {
            { 0xb10006bf, g_fixed }, { 0x12000263, g_fixed },
            { 0xaa1403e0, g_fixed }, { 0x1a9f17e4, g_fixed },
            { 0xaa1703e1, g_fixed }, { 0xaa1603e2, g_fixed },
            { 0x2a1f03e5, g_fixed }, { 0x2a1f03e6, g_fixed },
            { 0x94000000, g_branch },
        };

        constexpr InstructionPattern g_ue426StackProtectorEpilogue[] = {
            { 0xa9474ff4, g_pairMemory }, { 0xa94657f6, g_pairMemory },
            { 0xa9455ff8, g_pairMemory }, { 0xa94467fa, g_pairMemory },
            { 0xa9437bfd, g_pairMemory }, { 0x910203ff, g_addSubImm },
            { 0xd65f03c0, g_fixed },
        };

        constexpr InstructionPattern g_ue426StackProtectorTail[] = {
            { 0xd65f03c0, g_fixed }, { 0x94000000, g_branch },
        };

        constexpr InstructionAnchor g_ue426Anchors[] = {
            { "entry", g_ue426Entry, sizeof(g_ue426Entry) / sizeof(g_ue426Entry[0]), 0, 0, false },
            { "resolve_name", g_ue426ResolveName,
                sizeof(g_ue426ResolveName) / sizeof(g_ue426ResolveName[0]), 0x84, 0xb8, false },
            { "lookup", g_ue426Lookup, sizeof(g_ue426Lookup) / sizeof(g_ue426Lookup[0]), 0x1f8, 0x22c, false },
            { "epilogue", g_ue426Epilogue, sizeof(g_ue426Epilogue) / sizeof(g_ue426Epilogue[0]), 0x22c, 0x260, false },
            { "tail", g_ue426Tail, sizeof(g_ue426Tail) / sizeof(g_ue426Tail[0]), 0x288, 0x2bc, false },
        };

        constexpr InstructionAnchor g_ue426StackProtectorAnchors[] = {
            { "entry", g_ue426StackProtectorEntry,
                sizeof(g_ue426StackProtectorEntry) / sizeof(g_ue426StackProtectorEntry[0]), 0, 0, false },
            { "resolve_name", g_ue426StackProtectorResolveName,
                sizeof(g_ue426StackProtectorResolveName) / sizeof(g_ue426StackProtectorResolveName[0]),
                0xb4, 0xb4, false },
            { "lookup", g_ue426StackProtectorLookup,
                sizeof(g_ue426StackProtectorLookup) / sizeof(g_ue426StackProtectorLookup[0]),
                0x29c, 0x29c, false },
            { "epilogue", g_ue426StackProtectorEpilogue,
                sizeof(g_ue426StackProtectorEpilogue) / sizeof(g_ue426StackProtectorEpilogue[0]),
                0x2d0, 0x2d0, false },
            { "tail", g_ue426StackProtectorTail,
                sizeof(g_ue426StackProtectorTail) / sizeof(g_ue426StackProtectorTail[0]),
                0x2e8, 0x2e8, false },
        };

        constexpr InstructionAnchor g_ue427Anchors[] = {
            { "entry", g_ue427Entry, sizeof(g_ue427Entry) / sizeof(g_ue427Entry[0]), 0, 0, false },
            { "resolve_name", g_ue427ResolveName,
                sizeof(g_ue427ResolveName) / sizeof(g_ue427ResolveName[0]), 0xb8, 0xbc, false },
            { "lookup", g_ue427Lookup, sizeof(g_ue427Lookup) / sizeof(g_ue427Lookup[0]), 0x280, 0x284, true },
            { "epilogue", g_ue427Epilogue, sizeof(g_ue427Epilogue) / sizeof(g_ue427Epilogue[0]), 0x2d0, 0x2d0, false },
            { "tail", g_ue427Tail, sizeof(g_ue427Tail) / sizeof(g_ue427Tail[0]), 0x330, 0x330, false },
        };

        constexpr StaticFindObjectRule g_rules[] = {
            {
                "SFA-UE4.26-A64-v1.0-stable", "common-arm64-shipping",
                "UE4.26", 0x22c, 0x260, 0x2a4, 0x2d8, 100, 141,
                g_ue426Anchors, sizeof(g_ue426Anchors) / sizeof(g_ue426Anchors[0]),
            },
            {
                "SFA-UE4.26-A64-v1.0-stable", "ndk-r27-stack-protector",
                "UE4.26", 0x2d0, 0x2d0, 0x2f0, 0x2f0, 100, 180,
                g_ue426StackProtectorAnchors,
                sizeof(g_ue426StackProtectorAnchors) / sizeof(g_ue426StackProtectorAnchors[0]),
            },
            {
                "SFA-UE4.27-A64-v0.2-preview", "seria-4.27",
                "UE4.27", 0x2d0, 0x2d0, 0x34c, 0x34c, 32, 256,
                g_ue427Anchors, sizeof(g_ue427Anchors) / sizeof(g_ue427Anchors[0]),
            },
        };
    }

    auto getStaticFindObjectRules(void) -> const StaticFindObjectRule*
    {
        return g_rules;
    }

    auto getStaticFindObjectRuleCount(void) -> size_t
    {
        return sizeof(g_rules) / sizeof(g_rules[0]);
    }
}

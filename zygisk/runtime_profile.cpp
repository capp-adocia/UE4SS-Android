// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "runtime_profile.h"

#include <link.h>

namespace RC::Android
{
    namespace
    {
        constexpr uintptr_t g_ue427TickValue = 0x04ca2944;
        constexpr uintptr_t g_ue427GameThreadIdValue = 0x069ba438;
        constexpr uintptr_t g_ue427FNameToStringValue = 0x03043a84;
        constexpr uintptr_t g_ue427GuObjectArrayValue = 0x06a13308;
        constexpr uintptr_t g_ue427ProcessEventValue = 0x031e11cc;
        constexpr uintptr_t g_ue427FIntPropertyStaticClassValue = 0x031b1c5c;
        constexpr uint32_t g_ue427TickPrologue = 0xd104c3ff;

        constexpr CodeProbe g_ue427CodeProbes[] = {
            { "UWorld::Tick", g_ue427TickValue, g_ue427TickPrologue, 0xffffffff },
            { "FName::ToString(TCHAR*,uint32)", g_ue427FNameToStringValue, 0xd101c3ff, 0xffc003ff },
            { "UObject::ProcessEvent", g_ue427ProcessEventValue, 0xa9bb67fa, 0xffffffff },
            { "FIntProperty::StaticClass", g_ue427FIntPropertyStaticClassValue, 0xf81e0ff3, 0xffffffff },
        };

        constexpr DataProbe g_ue427DataProbes[] = {
            { "GGameThreadId", g_ue427GameThreadIdValue, sizeof(uint32_t), PF_R | PF_W },
            { "GUObjectArray", g_ue427GuObjectArrayValue, 0x20, PF_R | PF_W },
        };

        auto makeUe427RuntimeProfile(void) -> RuntimeProfile
        {
            RuntimeProfile profile{};
            profile.m_id = "ue4_27_arm64_shipping_bootstrap";
            profile.m_ruleVersion = "SFA-UE4.27-A64-v0.2-preview";
            profile.m_tickValue = g_ue427TickValue;
            profile.m_gameThreadIdValue = g_ue427GameThreadIdValue;
            profile.m_fNameToStringValue = g_ue427FNameToStringValue;
            profile.m_guObjectArrayValue = g_ue427GuObjectArrayValue;
            profile.m_processEventValue = g_ue427ProcessEventValue;
            profile.m_fIntPropertyStaticClassValue = g_ue427FIntPropertyStaticClassValue;
            profile.m_tickPrologue = g_ue427TickPrologue;
            profile.m_codeProbes = g_ue427CodeProbes;
            profile.m_codeProbeCount = sizeof(g_ue427CodeProbes) / sizeof(g_ue427CodeProbes[0]);
            profile.m_dataProbes = g_ue427DataProbes;
            profile.m_dataProbeCount = sizeof(g_ue427DataProbes) / sizeof(g_ue427DataProbes[0]);

            // 4.27 Shipping 关闭 WITH_EDITORONLY_DATA，FName 为 8 字节。
            profile.m_abi.m_fNameSize = 8;
            profile.m_abi.m_objectFlagsOffset = 0x08;
            profile.m_abi.m_objectInternalIndexOffset = 0x0c;
            profile.m_abi.m_objectClassOffset = 0x10;
            profile.m_abi.m_objectNameOffset = 0x18;
            profile.m_abi.m_objectOuterOffset = 0x20;
            profile.m_abi.m_ustructSuperStructOffset = 0x40;
            profile.m_abi.m_ustructChildrenOffset = 0x48;
            profile.m_abi.m_ustructChildPropertiesOffset = 0x50;
            profile.m_abi.m_ufieldNextOffset = 0x28;
            profile.m_abi.m_ffieldNextOffset = 0x20;
            profile.m_abi.m_ffieldNameOffset = 0x28;
            profile.m_abi.m_fpropertyClassOffset = 0x08;
            profile.m_abi.m_fpropertyArrayDimOffset = 0x34;
            profile.m_abi.m_fpropertyElementSizeOffset = 0x38;
            profile.m_abi.m_fpropertyFlagsOffset = 0x40;
            profile.m_abi.m_fpropertyOffsetInternalOffset = 0x4c;
            profile.m_abi.m_ufunctionFlagsOffset = 0xb0;
            profile.m_abi.m_ufunctionNumParmsOffset = 0xb4;
            profile.m_abi.m_ufunctionParmsSizeOffset = 0xb6;
            profile.m_abi.m_ufunctionReturnValueOffset = 0xb8;
            profile.m_abi.m_uobjectArrayObjectsOffset = 0x10;
            profile.m_abi.m_uobjectArrayNumElementsOffset = 0x24;
            profile.m_abi.m_uobjectArrayNumChunksOffset = 0x2c;
            profile.m_abi.m_uobjectItemSize = 0x18;
            profile.m_abi.m_objectsPerChunk = 64 * 1024;
            profile.m_abi.m_propertyFlagParm = 0x0000000000000080ull;
            profile.m_abi.m_propertyFlagOutParm = 0x0000000000000100ull;
            profile.m_abi.m_propertyFlagReturnParm = 0x0000000000000400ull;
            profile.m_abi.m_propertyFlagReferenceParm = 0x0000000008000000ull;
            profile.m_abi.m_objectFlagClassDefault = 0x00000010;
            profile.m_abi.m_objectFlagArchetype = 0x00000020;
            return profile;
        }

        const RuntimeProfile g_ue427RuntimeProfile = makeUe427RuntimeProfile();
        const std::vector<const RuntimeProfile*> g_runtimeProfiles = { &g_ue427RuntimeProfile };
    }

    auto getRuntimeProfiles(void) -> const std::vector<const RuntimeProfile*>&
    {
        return g_runtimeProfiles;
    }

    auto getDefaultRuntimeProfile(void) -> const RuntimeProfile&
    {
        return g_ue427RuntimeProfile;
    }
}

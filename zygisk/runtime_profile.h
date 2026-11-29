// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_RUNTIME_PROFILE_H
#define UE4SS_ANDROID_RUNTIME_PROFILE_H

#include <cstddef>
#include <cstdint>
#include <vector>

namespace RC::Android
{
    // 用于验证引导地址确实落在预期函数入口。
    struct CodeProbe
    {
        const char* m_name{ nullptr };
        uintptr_t m_relativeAddress{ 0 };
        uint32_t m_instruction{ 0 };
        uint32_t m_instructionMask{ 0 };
    };

    // 数据符号目前只能校验模块归属、PT_LOAD 权限和最低可读大小。
    struct DataProbe
    {
        const char* m_name{ nullptr };
        uintptr_t m_relativeAddress{ 0 };
        size_t m_size{ 0 };
        unsigned m_requiredFlags{ 0 };
    };

    // 同一引擎版本仍可能因 Shipping 宏、编辑数据开关或平台 ABI 改变布局。
    struct RuntimeAbiLayout
    {
        size_t m_fNameSize{ 0 };
        uintptr_t m_objectFlagsOffset{ 0 };
        uintptr_t m_objectInternalIndexOffset{ 0 };
        uintptr_t m_objectClassOffset{ 0 };
        uintptr_t m_objectNameOffset{ 0 };
        uintptr_t m_objectOuterOffset{ 0 };
        uintptr_t m_ustructSuperStructOffset{ 0 };
        uintptr_t m_ustructChildrenOffset{ 0 };
        uintptr_t m_ustructChildPropertiesOffset{ 0 };
        uintptr_t m_ufieldNextOffset{ 0 };
        uintptr_t m_ffieldNextOffset{ 0 };
        uintptr_t m_ffieldNameOffset{ 0 };
        uintptr_t m_fpropertyClassOffset{ 0 };
        uintptr_t m_fpropertyArrayDimOffset{ 0 };
        uintptr_t m_fpropertyElementSizeOffset{ 0 };
        uintptr_t m_fpropertyFlagsOffset{ 0 };
        uintptr_t m_fpropertyOffsetInternalOffset{ 0 };
        uintptr_t m_ufunctionFlagsOffset{ 0 };
        uintptr_t m_ufunctionNumParmsOffset{ 0 };
        uintptr_t m_ufunctionParmsSizeOffset{ 0 };
        uintptr_t m_ufunctionReturnValueOffset{ 0 };
        uintptr_t m_uobjectArrayObjectsOffset{ 0 };
        uintptr_t m_uobjectArrayNumElementsOffset{ 0 };
        uintptr_t m_uobjectArrayNumChunksOffset{ 0 };
        size_t m_uobjectItemSize{ 0 };
        size_t m_objectsPerChunk{ 0 };
        uint64_t m_propertyFlagParm{ 0 };
        uint64_t m_propertyFlagOutParm{ 0 };
        uint64_t m_propertyFlagReturnParm{ 0 };
        uint64_t m_propertyFlagReferenceParm{ 0 };
        uint32_t m_objectFlagClassDefault{ 0 };
        uint32_t m_objectFlagArchetype{ 0 };
    };

    struct RuntimeProfile
    {
        const char* m_id{ nullptr };
        const char* m_ruleVersion{ nullptr };

        // 这些地址是已验证构建的引导值。通用扫描器完成后由扫描结果替代。
        uintptr_t m_tickValue{ 0 };
        uintptr_t m_gameThreadIdValue{ 0 };
        uintptr_t m_fNameToStringValue{ 0 };
        uintptr_t m_guObjectArrayValue{ 0 };
        uintptr_t m_processEventValue{ 0 };
        uintptr_t m_fIntPropertyStaticClassValue{ 0 };
        uint32_t m_tickPrologue{ 0 };

        const CodeProbe* m_codeProbes{ nullptr };
        size_t m_codeProbeCount{ 0 };
        const DataProbe* m_dataProbes{ nullptr };
        size_t m_dataProbeCount{ 0 };
        RuntimeAbiLayout m_abi{};
    };

    auto getRuntimeProfiles(void) -> const std::vector<const RuntimeProfile*>&;
    auto getDefaultRuntimeProfile(void) -> const RuntimeProfile&;
}

#endif

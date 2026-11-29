// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_ADDRESS_LOCATOR_H
#define UE4SS_ANDROID_ADDRESS_LOCATOR_H

#include "static_find_object_rule.h"

#include <cstddef>
#include <cstdint>
#include <link.h>

namespace RC::Android
{
    constexpr size_t g_maxFeatureAnchors = 8;

    enum class AddressLocationFailure
    {
        NONE,
        NO_EXECUTABLE_SEGMENT,
        DLSYM_OWNER,
        DLSYM_MISMATCH,
        ANCHOR_MISSING,
        ANCHOR_AMBIGUOUS,
        ANCHOR_OFFSET,
        MAP_PERMISSIONS,
        PAGE_REFERENCE,
        CORE_SPAN,
        DIRECT_CALLERS,
        AMBIGUOUS_RULE,
    };

    struct AnchorLocation
    {
        const char* m_name{ nullptr };
        uintptr_t m_address{ 0 };
        uintptr_t m_relativeAddress{ 0 };
        size_t m_candidateCount{ 0 };
    };

    struct StaticFindObjectLocation
    {
        const StaticFindObjectRule* m_rule{ nullptr };
        AddressLocationFailure m_failure{ AddressLocationFailure::NONE };
        const char* m_failureAnchor{ nullptr };
        uintptr_t m_failureOffset{ 0 };
        uintptr_t m_loadBias{ 0 };
        uintptr_t m_functionAddress{ 0 };
        uintptr_t m_relativeAddress{ 0 };
        uintptr_t m_dlsymAddress{ 0 };
        uintptr_t m_pageReferenceAddress{ 0 };
        uint64_t m_coreSpan{ 0 };
        uint64_t m_functionSpan{ 0 };
        size_t m_directCallerCount{ 0 };
        bool m_dlsymPresent{ false };
        AnchorLocation m_anchors[g_maxFeatureAnchors]{};
        size_t m_anchorCount{ 0 };
    };

    auto locateStaticFindObject(const dl_phdr_info& module, StaticFindObjectLocation& location) -> bool;
    auto getAddressLocationFailureName(const AddressLocationFailure& failure) -> const char*;

    struct ProcessEventLocation
    {
        const char* m_rule{ nullptr };
        const char* m_variant{ nullptr };
        uintptr_t m_uobjectEntry{ 0 };
        uintptr_t m_actorEntry{ 0 };
        uint32_t m_functionSpan{ 0 };
    };
    struct NameToStringLocation
    {
        const char* m_rule{ nullptr };
        const char* m_variant{ nullptr };
        size_t m_callers{ 0 };
    };
#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
    struct WorldTickLocation
    {
        const char* m_rule{ nullptr };
        const char* m_variant{ nullptr };
        uintptr_t m_tick{ 0 };
        uintptr_t m_gameThreadId{ 0 };
        uintptr_t m_hasBegunPlay{ 0 };
        uintptr_t m_getController{ 0 };
        uintptr_t m_isLocalController{ 0 };
        uintptr_t m_actorGetWorld{ 0 };
        uintptr_t m_allocateSerial{ 0 };
#ifdef UE4SS_ANDROID_HOOK_PROBE
        uintptr_t m_frameCounter{ 0 };
#endif
        size_t m_callers{ 0 };
        uint32_t m_functionSpan{ 0 };
        uint32_t m_prologue{ 0 };
    };
#endif

    struct ObjectSymbolLocation
    {
        const char* m_objectArrayRule{ nullptr };
        uintptr_t m_objectArray{ 0 };
        uintptr_t m_objectArraySlot{ 0 };
        uintptr_t m_objectArrayChunks{ 0 };
        uintptr_t m_objectArrayFirstChunk{ 0 };
        uintptr_t m_nameToString{ 0 };
        uintptr_t m_imageBase{ 0 };
        const char* m_failure{ nullptr };
        size_t m_candidateCount{ 0 };
        size_t m_objectArrayAccessCount{ 0 };
        uint32_t m_objectArrayMaxElements{ 0 };
        uint32_t m_objectArrayNumElements{ 0 };
        uint32_t m_objectArrayMaxChunks{ 0 };
        uint32_t m_objectArrayNumChunks{ 0 };
#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
        ProcessEventLocation m_processEvent{};
        NameToStringLocation m_nameToStringRule{};
#endif
#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
        WorldTickLocation m_worldTick{};
#endif
    };

    auto locateObjectSymbols(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool;
    auto readMappingPermissions(const uintptr_t& address, const size_t& size, char (&permissions)[5],
        uintptr_t* mappingStart = nullptr) -> bool;
}

#endif

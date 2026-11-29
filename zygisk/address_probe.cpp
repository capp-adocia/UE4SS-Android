// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "address_probe.h"
#include "address_locator.h"
#ifdef UE4SS_ANDROID_OBJECT_PROBE
#include "object_probe.h"
#endif

#include <android/log.h>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <link.h>
#include <pthread.h>
#include <unistd.h>

#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_AddressProbe", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_AddressProbe", __VA_ARGS__)

namespace RC::Android
{
    namespace
    {
        using StaticFindObjectFunction = auto (*)(void*, void*, const char16_t*, bool) -> void*;

        struct ProbeLocation
        {
            StaticFindObjectLocation m_staticFindObject{};
#if defined(UE4SS_ANDROID_OBJECT_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
            ObjectSymbolLocation m_objectSymbols{};
#endif
        };

        auto isEnginePath(const char* path) -> bool
        {
            if (!path) return false;
            const char* slash = std::strrchr(path, '/');
            return std::strcmp(slash ? slash + 1 : path, "libUE4.so") == 0;
        }

        auto logScanResult(const StaticFindObjectLocation& location) -> void
        {
            LOG_INFO("SYMBOL_SCAN_RESULT symbol=StaticFindObject family=%s rule=%s variant=%s load_bias=0x%" PRIxPTR
                " address=0x%" PRIxPTR " relative=0x%" PRIxPTR " direct_callers=%zu dlsym_present=%d"
                " dlsym_address=0x%" PRIxPTR " data_reference=0x%" PRIxPTR " core_span=0x%" PRIx64
                " function_span=0x%" PRIx64,
                location.m_rule->m_engineFamily, location.m_rule->m_id, location.m_rule->m_variant,
                location.m_loadBias,
                location.m_functionAddress, location.m_relativeAddress, location.m_directCallerCount,
                location.m_dlsymPresent, location.m_dlsymAddress, location.m_pageReferenceAddress,
                location.m_coreSpan, location.m_functionSpan);

            for (size_t index = 0; index < location.m_anchorCount; ++index)
            {
                const auto& anchor = location.m_anchors[index];
                LOG_INFO("SYMBOL_SCAN_ANCHOR name=%s candidates=%zu address=0x%" PRIxPTR
                    " relative=0x%" PRIxPTR, anchor.m_name, anchor.m_candidateCount, anchor.m_address,
                    anchor.m_relativeAddress);
            }
        }

        auto logScanFailure(const StaticFindObjectLocation& location) -> void
        {
            LOG_ERROR("SYMBOL_SCAN_FAILED symbol=StaticFindObject reason=%s rule=%s variant=%s anchor=%s candidate=%zu"
                " offset=0x%" PRIxPTR " callers=%zu load_bias=0x%" PRIxPTR " function=0x%" PRIxPTR,
                getAddressLocationFailureName(location.m_failure),
                location.m_rule ? location.m_rule->m_id : "(unknown)",
                location.m_rule ? location.m_rule->m_variant : "(unknown)",
                location.m_failureAnchor ? location.m_failureAnchor : "(none)",
                location.m_anchorCount ? location.m_anchors[location.m_anchorCount - 1].m_candidateCount : 0,
                location.m_failureOffset, location.m_directCallerCount, location.m_loadBias,
                location.m_functionAddress);
        }

        auto queryDefaultObject(const uintptr_t& functionAddress) -> void*
        {
            const auto function = reinterpret_cast<StaticFindObjectFunction>(functionAddress);
            constexpr const char16_t objectPath[] = u"/Script/CoreUObject.Default__Object";

            // sleep 可能被进程信号提前打断，分段等待确保对象系统完成初始化。
#ifdef UE4SS_ANDROID_SYMBOL_PROBE
            constexpr unsigned initialWaitSeconds = 10;
#else
            constexpr unsigned initialWaitSeconds = 120;
#endif
            for (unsigned second = 0; second < initialWaitSeconds; ++second)
            {
                for (unsigned slice = 0; slice < 5; ++slice) usleep(200000);
            }
            constexpr unsigned queryLimit = 12;
            for (unsigned attempt = 1; attempt <= queryLimit; ++attempt)
            {
                void* object = function(nullptr, nullptr, objectPath, false);
                if (object)
                {
                    LOG_INFO("SYMBOL_PROBE_QUERY attempt=%u path=/Script/CoreUObject.Default__Object object=%p",
                        attempt, object);
                    return object;
                }
                LOG_INFO("SYMBOL_PROBE_PENDING attempt=%u reason=object_system_not_ready"
                    " path=/Script/CoreUObject.Default__Object", attempt);
                for (unsigned second = 0; second < 10; ++second)
                {
                    for (unsigned slice = 0; slice < 5; ++slice) usleep(200000);
                }
            }
            return nullptr;
        }

#ifdef UE4SS_ANDROID_SYMBOL_PROBE
        auto queryDefaultActor(const uintptr_t& functionAddress) -> void*
        {
            const auto function = reinterpret_cast<StaticFindObjectFunction>(functionAddress);
            constexpr const char16_t actorPath[] = u"/Script/Engine.Default__Actor";
            constexpr unsigned queryLimit = 12;
            for (unsigned attempt = 1; attempt <= queryLimit; ++attempt)
            {
                void* object = function(nullptr, nullptr, actorPath, false);
                if (object)
                {
                    LOG_INFO("SYMBOL_PROBE_ACTOR_QUERY attempt=%u"
                        " path=/Script/Engine.Default__Actor object=%p", attempt, object);
                    return object;
                }
                LOG_INFO("SYMBOL_PROBE_PENDING attempt=%u reason=actor_not_ready"
                    " path=/Script/Engine.Default__Actor", attempt);
                for (unsigned second = 0; second < 10; ++second)
                {
                    for (unsigned slice = 0; slice < 5; ++slice) usleep(200000);
                }
            }
            return nullptr;
        }

        auto readVtableEntry(const char* symbol, const void* object, uintptr_t& entry) -> bool
        {
            entry = 0;
            if (!object) return false;
            char permissions[5]{};
            const uintptr_t vtable = *static_cast<const uintptr_t*>(object);
            if (!vtable ||
                !readMappingPermissions(vtable, 0x10 + 0x220 + sizeof(uintptr_t), permissions) ||
                !readMappingPermissions(vtable + 0x220, sizeof(entry), permissions))
            {
                return false;
            }
            std::memcpy(&entry, reinterpret_cast<const void*>(vtable + 0x220), sizeof(entry));
            LOG_INFO("SYMBOL_PROBE_VTABLE symbol=%s object=%p vtable=0x%" PRIxPTR
                " slot=68 entry=0x%" PRIxPTR, symbol, object, vtable, entry);
            if (!entry || !readMappingPermissions(entry, sizeof(uint32_t), permissions) ||
                permissions[2] != 'x')
            {
                return false;
            }
            return true;
        }

        auto validateObjectArrayLookup(const ObjectSymbolLocation& symbols, const void* object) -> bool
        {
            if (!object || !symbols.m_objectArray || !symbols.m_objectArrayChunks ||
                !symbols.m_objectArrayNumChunks)
            {
                return false;
            }

            uint32_t objectIndex = 0;
            std::memcpy(&objectIndex, static_cast<const uint8_t*>(object) + 0xc,
                sizeof(objectIndex));
            constexpr uint32_t itemsPerChunk = 65536;
            constexpr size_t itemSize = 0x18;
            const uint32_t chunkIndex = objectIndex / itemsPerChunk;
            const uint32_t withinChunkIndex = objectIndex % itemsPerChunk;
            if (objectIndex == UINT32_MAX || chunkIndex >= symbols.m_objectArrayNumChunks)
                return false;

            char permissions[5]{};
            uintptr_t chunk = 0;
            const uintptr_t chunkEntry = symbols.m_objectArrayChunks +
                static_cast<uintptr_t>(chunkIndex) * sizeof(uintptr_t);
            if (!readMappingPermissions(chunkEntry, sizeof(chunk), permissions) ||
                permissions[1] != 'w')
            {
                return false;
            }
            std::memcpy(&chunk, reinterpret_cast<const void*>(chunkEntry), sizeof(chunk));
            if (!chunk) return false;

            uintptr_t objectInSlot = 0;
            const uintptr_t item = chunk + static_cast<uintptr_t>(withinChunkIndex) * itemSize;
            if (!readMappingPermissions(item, itemSize, permissions) || permissions[1] != 'w')
                return false;
            std::memcpy(&objectInSlot, reinterpret_cast<const void*>(item), sizeof(objectInSlot));
            if (objectInSlot != reinterpret_cast<uintptr_t>(object))
            {
                return false;
            }

            LOG_INFO("SYMBOL_PROBE_ARRAY_LOOKUP object=%p index=%u chunk=%u slot=%u item=0x%" PRIxPTR,
                object, objectIndex, chunkIndex, withinChunkIndex, item);
            return true;
        }
#endif

        auto inspectEngine(dl_phdr_info* module, size_t, void* data) -> int
        {
            if (!isEnginePath(module->dlpi_name)) return 0;

            auto& location = *static_cast<ProbeLocation*>(data);
            if (!locateStaticFindObject(*module, location.m_staticFindObject)) return 1;
#if defined(UE4SS_ANDROID_OBJECT_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
            if (std::strcmp(location.m_staticFindObject.m_rule->m_engineFamily, "UE4.26") == 0)
                locateObjectSymbols(*module, location.m_objectSymbols);
            else
                location.m_objectSymbols.m_failure = "engine_family";
#endif
            return 1;
        }

        auto waitForEngine(void*) -> void*
        {
            // 扫描包含完整可执行段，等待窗口与探针调用时间分开计算。
#ifdef UE4SS_ANDROID_SYMBOL_PROBE
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(180);
#else
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(30);
#endif
            ProbeLocation probe{};
            do
            {
                // 枚举回调持有链接器锁，必须退出枚举后再等待对象系统初始化。
                if (dl_iterate_phdr(inspectEngine, &probe) != 0)
                {
                    const auto& location = probe.m_staticFindObject;
                    if (location.m_failure != AddressLocationFailure::NONE)
                    {
                        logScanFailure(location);
                        return nullptr;
                    }

                    logScanResult(location);
#if defined(UE4SS_ANDROID_OBJECT_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
                    if (probe.m_objectSymbols.m_failure)
                    {
                        if (std::strcmp(probe.m_objectSymbols.m_failure,
                            "object_array_not_initialized") == 0)
                        {
                            usleep(1000000);
                            continue;
                        }
#ifdef UE4SS_ANDROID_SYMBOL_PROBE
                        LOG_ERROR("SYMBOL_PROBE_FAILED reason=%s candidates=%zu",
                            probe.m_objectSymbols.m_failure, probe.m_objectSymbols.m_candidateCount);
#else
                        LOG_ERROR("OBJECT_PROBE_FAILED reason=%s candidates=%zu",
                            probe.m_objectSymbols.m_failure, probe.m_objectSymbols.m_candidateCount);
#endif
                        return nullptr;
                    }
#endif
#if defined(UE4SS_ANDROID_OBJECT_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
                    LOG_INFO("M10_SYMBOL_RULE symbol=GUObjectArray rule=%s"
                        " slot=0x%" PRIxPTR " address=0x%" PRIxPTR " access_count=%zu"
                        " num_elements=%u/%u num_chunks=%u/%u chunks=0x%" PRIxPTR
                        " first_chunk=0x%" PRIxPTR,
                        probe.m_objectSymbols.m_objectArrayRule,
                        probe.m_objectSymbols.m_objectArraySlot,
                        probe.m_objectSymbols.m_objectArray,
                        probe.m_objectSymbols.m_objectArrayAccessCount,
                        probe.m_objectSymbols.m_objectArrayNumElements,
                        probe.m_objectSymbols.m_objectArrayMaxElements,
                        probe.m_objectSymbols.m_objectArrayNumChunks,
                        probe.m_objectSymbols.m_objectArrayMaxChunks,
                        probe.m_objectSymbols.m_objectArrayChunks,
                        probe.m_objectSymbols.m_objectArrayFirstChunk);
#endif
#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
                    LOG_INFO("M10_SYMBOL_RULE symbol=UObject/AActor::ProcessEvent rule=%s"
                        " variant=%s actor=0x%" PRIxPTR " uobject=0x%" PRIxPTR
                        " function_span=0x%x",
                        probe.m_objectSymbols.m_processEvent.m_rule,
                        probe.m_objectSymbols.m_processEvent.m_variant,
                        probe.m_objectSymbols.m_processEvent.m_actorEntry,
                        probe.m_objectSymbols.m_processEvent.m_uobjectEntry,
                        probe.m_objectSymbols.m_processEvent.m_functionSpan);
#endif
#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
                    LOG_INFO("M10_SYMBOL_RULE symbol=UWorld::Tick rule=%s variant=%s"
                        " address=0x%" PRIxPTR " callers=%zu prologue=0x%x",
                        probe.m_objectSymbols.m_worldTick.m_rule,
                        probe.m_objectSymbols.m_worldTick.m_variant,
                        probe.m_objectSymbols.m_worldTick.m_tick,
                        probe.m_objectSymbols.m_worldTick.m_callers,
                        probe.m_objectSymbols.m_worldTick.m_prologue);
#endif
#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
                    LOG_INFO("M10_SYMBOL_RULE symbol=FName::ToString rule=%s variant=%s"
                        " address=0x%" PRIxPTR " callers=%zu",
                        probe.m_objectSymbols.m_nameToStringRule.m_rule,
                        probe.m_objectSymbols.m_nameToStringRule.m_variant,
                        probe.m_objectSymbols.m_nameToString,
                        probe.m_objectSymbols.m_nameToStringRule.m_callers);
#endif
#ifdef UE4SS_ANDROID_HOOK_PROBE
                    if (!startM8HookProbe(probe.m_objectSymbols,
                        reinterpret_cast<StaticFindObjectFunction>(location.m_functionAddress)))
                        LOG_ERROR("M8_FAILED reason=hook_probe_start");
                    return nullptr;
#elif defined(UE4SS_ANDROID_TICK_PROBE)
                    startUe426TickProbe(probe.m_objectSymbols,
                        reinterpret_cast<StaticFindObjectFunction>(location.m_functionAddress));
                    return nullptr;
#else
                    const void* defaultObject = queryDefaultObject(location.m_functionAddress);
                    if (!defaultObject)
                    {
                        LOG_ERROR("SYMBOL_PROBE_FAILED reason=object_query symbol=StaticFindObject");
                        return nullptr;
                    }
                    LOG_INFO("SYMBOL_SCAN_PASS symbol=StaticFindObject rule=%s", location.m_rule->m_id);
#ifdef UE4SS_ANDROID_SYMBOL_PROBE
                    const void* defaultActor = queryDefaultActor(location.m_functionAddress);
                    uintptr_t uobjectVtableEntry = 0;
                    uintptr_t actorVtableEntry = 0;
                    if (!readVtableEntry("UObject::ProcessEvent", defaultObject, uobjectVtableEntry) ||
                        !readVtableEntry("AActor::ProcessEvent", defaultActor, actorVtableEntry))
                    {
                        LOG_ERROR("SYMBOL_PROBE_FAILED reason=process_event_vtable");
                        return nullptr;
                    }
                    if (uobjectVtableEntry != probe.m_objectSymbols.m_processEvent.m_uobjectEntry ||
                        actorVtableEntry != probe.m_objectSymbols.m_processEvent.m_actorEntry)
                    {
                        LOG_ERROR("SYMBOL_PROBE_FAILED reason=process_event_vtable_mismatch"
                            " uobject_vtable=0x%" PRIxPTR " actor_vtable=0x%" PRIxPTR,
                            uobjectVtableEntry, actorVtableEntry);
                        return nullptr;
                    }
                    LOG_INFO("SYMBOL_PROBE_PROCESS_EVENT_PASS symbol=ProcessEvent");
                    if (!validateObjectArrayLookup(probe.m_objectSymbols, defaultObject))
                    {
                        LOG_ERROR("SYMBOL_PROBE_FAILED reason=object_array_lookup");
                        return nullptr;
                    }
                    LOG_INFO("SYMBOL_PROBE_ARRAY_PASS symbol=GUObjectArray");
#endif
#ifdef UE4SS_ANDROID_OBJECT_PROBE
                    runUe426ObjectProbe(probe.m_objectSymbols,
                        reinterpret_cast<StaticFindObjectFunction>(location.m_functionAddress), defaultObject);
#endif
                    return nullptr;
#endif
                }
                usleep(100000);
            } while (std::chrono::steady_clock::now() < deadline);
            LOG_ERROR("SYMBOL_SCAN_FAILED reason=module libUE4.so");
            return nullptr;
        }
    }

    auto startStaticFindObjectProbe(void) -> void
    {
        pthread_t worker{};
        const int result = pthread_create(&worker, nullptr, waitForEngine, nullptr);
        if (result != 0)
        {
            LOG_ERROR("pthread_create failed: %s", std::strerror(result));
            return;
        }
        pthread_detach(worker);
        LOG_INFO("waiting for libUE4.so before StaticFindObject scan");
    }
}

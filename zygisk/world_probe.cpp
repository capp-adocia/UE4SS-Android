// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "world_probe.h"
#include "address_locator.h"
#include "runtime_profile.h"

#include <android/log.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <link.h>
#include <sys/mman.h>
#include <sys/system_properties.h>
#include <pthread.h>
#include <set>
#include <utility>
#include <vector>
#include <unistd.h>

#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_WorldProbe", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_WorldProbe", __VA_ARGS__)

namespace RC::Android
{
    namespace
    {
        constexpr uint32_t g_nameBufferSize = 1035;
        constexpr uint32_t g_nameTextSize = 1035;
        constexpr uint32_t g_maxClassDepth = 64;
        constexpr uint32_t g_maxOuterDepth = 8;
        constexpr uint32_t g_maxFieldCount = 4096;
        constexpr uint32_t g_maxParameterBytes = 256;
        constexpr uintptr_t g_branchRange = 1u << 27;
        constexpr char g_disablePluginScriptProperty[] = "debug.ue4ss.disable_plugin_script";
        constexpr char g_runZygiskHealthCheckProperty[] = "debug.ue4ss.zygisk_healthcheck";

        using TickFunction = void (*)(void*, int32_t, float);
        using StaticFindObjectFunction = auto (*)(void*, void*, const char16_t*, bool) -> void*;
        using FNameToStringFunction = auto (*)(const void*, char16_t*, uint32_t) -> uint32_t;
        using ProcessEventFunction = auto (*)(void*, void*, void*) -> void;
        using FIntPropertyStaticClassFunction = auto (*)(void) -> void*;

        // 兼容 8 字节和 12 字节 Shipping FName，实际读取长度由 profile 决定。
        struct RawFName
        {
            uint32_t m_comparisonIndex{ 0 };
            uint32_t m_number{ 0 };
            uint32_t m_displayIndex{ 0 };
        };

        static_assert(sizeof(RawFName) == 12, "RawFName buffer is too small");

        struct ObjectSnapshot
        {
            uint32_t m_flags{ 0 };
            int32_t m_internalIndex{ -1 };
            uintptr_t m_classAddress{ 0 };
            RawFName m_name{};
            uintptr_t m_outerAddress{ 0 };
        };

        struct HookState
        {
            const RuntimeProfile* m_profile{ nullptr };
            uintptr_t m_gameThreadIdAddress{ 0 };
            uintptr_t m_guObjectArrayAddress{ 0 };
            StaticFindObjectFunction m_staticFindObject{ nullptr };
            FNameToStringFunction m_fNameToString{ nullptr };
            ProcessEventFunction m_processEvent{ nullptr };
            FIntPropertyStaticClassFunction m_fIntPropertyStaticClass{ nullptr };
            std::atomic<TickFunction> m_originalTick{ nullptr };
            std::set<std::pair<uintptr_t, int32_t>> m_seenWorlds;
            std::vector<std::pair<uintptr_t, uintptr_t>> m_readableRanges;
            bool m_runZygiskHealthCheck{ false };
        };

        HookState g_hookState;

        auto getAbi(void) -> const RuntimeAbiLayout&
        {
            return g_hookState.m_profile->m_abi;
        }

        auto isEnginePath(const char* path) -> bool
        {
            if (!path) return false;
            const char* slash = std::strrchr(path, '/');
            return std::strcmp(slash ? slash + 1 : path, "libUE4.so") == 0;
        }

        auto findMap(const uintptr_t address, uintptr_t& start, uintptr_t& end, char (&permissions)[5]) -> bool
        {
            FILE* maps = std::fopen("/proc/self/maps", "r");
            if (!maps) return false;
            char line[1024]{};
            while (std::fgets(line, sizeof(line), maps))
            {
                uintptr_t candidateStart = 0;
                uintptr_t candidateEnd = 0;
                char candidatePermissions[5]{};
                if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &candidateStart, &candidateEnd,
                    candidatePermissions) == 3 && candidateStart <= address && address < candidateEnd)
                {
                    start = candidateStart;
                    end = candidateEnd;
                    std::memcpy(permissions, candidatePermissions, sizeof(candidatePermissions));
                    std::fclose(maps);
                    return true;
                }
            }
            std::fclose(maps);
            return false;
        }

        auto readMapped(const uintptr_t& address, void* output, const size_t& size) -> bool
        {
            uintptr_t start = 0;
            uintptr_t end = 0;
            char permissions[5]{};
            if (!findMap(address, start, end, permissions) || permissions[0] != 'r' ||
                address > end || size > end - address) return false;
            std::memcpy(output, reinterpret_cast<const void*>(address), size);
            return true;
        }

        auto formatName(const char16_t* source, const uint32_t& sourceLength,
            char (&output)[g_nameTextSize]) -> bool
        {
            if (sourceLength >= g_nameTextSize) return false;
            for (uint32_t index = 0; index < sourceLength; ++index)
                output[index] = source[index] < 0x80 ? static_cast<char>(source[index]) : '?';
            output[sourceLength] = '\0';
            return true;
        }

        auto isSystemPropertyEnabled(const char* name) -> bool
        {
            char value[PROP_VALUE_MAX]{};
            return __system_property_get(name, value) > 0 &&
                (std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0);
        }

        auto readMappedCached(const uintptr_t& address, void* output, const size_t& size) -> bool
        {
            for (const auto& range : g_hookState.m_readableRanges)
            {
                if (range.first > address || address > range.second || size > range.second - address) continue;
                std::memcpy(output, reinterpret_cast<const void*>(address), size);
                return true;
            }
            return false;
        }

        auto refreshReadableRanges(void) -> bool
        {
            FILE* maps = std::fopen("/proc/self/maps", "r");
            if (!maps) return false;

            g_hookState.m_readableRanges.clear();
            char line[1024]{};
            while (std::fgets(line, sizeof(line), maps))
            {
                uintptr_t start = 0;
                uintptr_t end = 0;
                char permissions[5]{};
                if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &start, &end, permissions) == 3 &&
                    permissions[0] == 'r' && start < end)
                    g_hookState.m_readableRanges.emplace_back(start, end);
            }
            std::fclose(maps);
            return !g_hookState.m_readableRanges.empty();
        }

        auto readBytes(const uintptr_t& address, void* output, const size_t& size) -> bool
        {
            if (!g_hookState.m_readableRanges.empty())
                return readMappedCached(address, output, size);
            return readMapped(address, output, size);
        }

        template<typename T>
        auto readValue(const uintptr_t& address, T& value) -> bool
        {
            return readBytes(address, &value, sizeof(value));
        }

        auto readRawFName(const uintptr_t& address, RawFName& value) -> bool
        {
            value = {};
            const size_t nameSize = getAbi().m_fNameSize;
            return nameSize > 0 && nameSize <= sizeof(value) && readBytes(address, &value, nameSize);
        }

        auto decodeFName(const FNameToStringFunction& function, const uintptr_t& address,
            char (&output)[g_nameTextSize], uint32_t& length) -> bool
        {
            if (!function || !address) return false;
            RawFName rawName{};
            if (!readRawFName(address, rawName)) return false;

            char16_t wideName[g_nameBufferSize]{};
            length = function(&rawName, wideName, g_nameBufferSize);
            if (length >= g_nameBufferSize) return false;
            return formatName(wideName, length, output);
        }

        auto nameAtEquals(const FNameToStringFunction& function, const uintptr_t& address,
            const char* expected) -> bool
        {
            char text[g_nameTextSize]{};
            uint32_t length = 0;
            return decodeFName(function, address, text, length) && std::strcmp(text, expected) == 0;
        }

        auto readObjectSnapshot(const uintptr_t& objectAddress, ObjectSnapshot& snapshot) -> bool
        {
            const auto& abi = getAbi();
            return readValue(objectAddress + abi.m_objectFlagsOffset, snapshot.m_flags) &&
                readValue(objectAddress + abi.m_objectInternalIndexOffset, snapshot.m_internalIndex) &&
                readValue(objectAddress + abi.m_objectClassOffset, snapshot.m_classAddress) &&
                readRawFName(objectAddress + abi.m_objectNameOffset, snapshot.m_name) &&
                readValue(objectAddress + abi.m_objectOuterOffset, snapshot.m_outerAddress);
        }

        auto decodeObjectName(const FNameToStringFunction& function, const uintptr_t& objectAddress,
            char (&output)[g_nameTextSize], uint32_t& length, RawFName& rawName) -> bool
        {
            if (!function || !objectAddress) return false;
            if (!readRawFName(objectAddress + getAbi().m_objectNameOffset, rawName)) return false;

            char16_t wideName[g_nameBufferSize]{};
            length = function(&rawName, wideName, g_nameBufferSize);
            if (length >= g_nameBufferSize) return false;
            return formatName(wideName, length, output);
        }

        auto classChainContains(const uintptr_t& classAddress, const uintptr_t& expectedClass) -> bool
        {
            const auto& abi = getAbi();
            uintptr_t current = classAddress;
            for (uint32_t depth = 0; current && depth < g_maxClassDepth; ++depth)
            {
                if (current == expectedClass) return true;
                uintptr_t next = 0;
                if (!readValue(current + abi.m_ustructSuperStructOffset, next)) return false;
                current = next;
            }
            return false;
        }

        auto objectBelongsToWorld(const uintptr_t& objectAddress, const uintptr_t& worldAddress) -> bool
        {
            const auto& abi = getAbi();
            uintptr_t current = objectAddress;
            for (uint32_t depth = 0; current && depth < g_maxOuterDepth; ++depth)
            {
                uintptr_t outer = 0;
                if (!readValue(current + abi.m_objectOuterOffset, outer)) return false;
                if (outer == worldAddress) return true;
                current = outer;
            }
            return false;
        }

        auto findFirstOf(const uintptr_t& worldAddress, const uintptr_t& classAddress) -> uintptr_t
        {
            const auto& abi = getAbi();
            uintptr_t objects = 0;
            int32_t objectCount = 0;
            int32_t chunkCount = 0;
            if (!readValue(g_hookState.m_guObjectArrayAddress + abi.m_uobjectArrayObjectsOffset, objects) ||
                !readValue(g_hookState.m_guObjectArrayAddress + abi.m_uobjectArrayNumElementsOffset, objectCount) ||
                !readValue(g_hookState.m_guObjectArrayAddress + abi.m_uobjectArrayNumChunksOffset, chunkCount) ||
                !objects || objectCount <= 0 || chunkCount <= 0) return 0;

            for (int32_t index = 0; index < objectCount; ++index)
            {
                const size_t chunkIndex = static_cast<size_t>(index) / abi.m_objectsPerChunk;
                if (chunkIndex >= static_cast<size_t>(chunkCount)) break;

                uintptr_t chunk = 0;
                if (!readValue(objects + chunkIndex * sizeof(uintptr_t), chunk) || !chunk) continue;
                const uintptr_t itemAddress = chunk +
                    static_cast<uintptr_t>(index % static_cast<int32_t>(abi.m_objectsPerChunk)) *
                        abi.m_uobjectItemSize;
                uintptr_t objectAddress = 0;
                if (!readValue(itemAddress, objectAddress) || !objectAddress) continue;

                ObjectSnapshot snapshot{};
                if (!readObjectSnapshot(objectAddress, snapshot) || snapshot.m_internalIndex != index ||
                    (snapshot.m_flags & (abi.m_objectFlagClassDefault | abi.m_objectFlagArchetype)) != 0) continue;
                if (!classChainContains(snapshot.m_classAddress, classAddress) ||
                    !objectBelongsToWorld(objectAddress, worldAddress)) continue;

                LOG_INFO("OBJECT_PROBE_FIND_FIRST source=zygisk class=UEtestCharacter object=0x%" PRIxPTR
                    " internal_index=%d class_address=0x%" PRIxPTR " outer=0x%" PRIxPTR,
                    objectAddress, snapshot.m_internalIndex, snapshot.m_classAddress, snapshot.m_outerAddress);
                return objectAddress;
            }
            return 0;
        }

        auto findIntProperty(const uintptr_t& classAddress, const char* propertyName, uintptr_t& propertyAddress,
            int32_t& propertyOffset) -> bool
        {
            const auto& abi = getAbi();
            uintptr_t currentClass = classAddress;
            for (uint32_t classDepth = 0; currentClass && classDepth < g_maxClassDepth; ++classDepth)
            {
                uintptr_t property = 0;
                if (!readValue(currentClass + abi.m_ustructChildPropertiesOffset, property)) return false;
                for (uint32_t fieldIndex = 0; property && fieldIndex < g_maxFieldCount; ++fieldIndex)
                {
                    if (nameAtEquals(g_hookState.m_fNameToString, property + abi.m_ffieldNameOffset, propertyName))
                    {
                        uintptr_t propertyClass = 0;
                        int32_t arrayDim = 0;
                        int32_t elementSize = 0;
                        int32_t offset = 0;
                        if (!readValue(property + abi.m_fpropertyClassOffset, propertyClass) ||
                            !readValue(property + abi.m_fpropertyArrayDimOffset, arrayDim) ||
                            !readValue(property + abi.m_fpropertyElementSizeOffset, elementSize) ||
                            !readValue(property + abi.m_fpropertyOffsetInternalOffset, offset)) return false;
                        if (propertyClass != reinterpret_cast<uintptr_t>(
                            g_hookState.m_fIntPropertyStaticClass()))
                        {
                            LOG_ERROR("OBJECT_PROBE_GET_MEMBER status=unsupported property=%s property_address=0x%"
                                PRIxPTR " expected_class=0x%" PRIxPTR " actual_class=0x%" PRIxPTR,
                                propertyName, property, reinterpret_cast<uintptr_t>(
                                    g_hookState.m_fIntPropertyStaticClass()), propertyClass);
                            return false;
                        }
                        if (arrayDim != 1 || elementSize != static_cast<int32_t>(sizeof(int32_t)))
                        {
                            LOG_ERROR("OBJECT_PROBE_GET_MEMBER status=unsupported property=%s property_address=0x%"
                                PRIxPTR " array_dim=%d element_size=%d",
                                propertyName, property, arrayDim, elementSize);
                            return false;
                        }
                        propertyAddress = property;
                        propertyOffset = offset;
                        return true;
                    }

                    uintptr_t next = 0;
                    if (!readValue(property + abi.m_ffieldNextOffset, next)) return false;
                    property = next;
                }

                uintptr_t nextClass = 0;
                if (!readValue(currentClass + abi.m_ustructSuperStructOffset, nextClass)) return false;
                currentClass = nextClass;
            }
            return false;
        }

        auto findFunction(const uintptr_t& classAddress, const char* functionName) -> uintptr_t
        {
            const auto& abi = getAbi();
            uintptr_t currentClass = classAddress;
            for (uint32_t classDepth = 0; currentClass && classDepth < g_maxClassDepth; ++classDepth)
            {
                uintptr_t field = 0;
                if (!readValue(currentClass + abi.m_ustructChildrenOffset, field)) return 0;
                for (uint32_t fieldIndex = 0; field && fieldIndex < g_maxFieldCount; ++fieldIndex)
                {
                    uintptr_t functionClass = 0;
                    if (nameAtEquals(g_hookState.m_fNameToString, field + abi.m_objectNameOffset, functionName) &&
                        readValue(field + abi.m_objectClassOffset, functionClass) &&
                        nameAtEquals(g_hookState.m_fNameToString, functionClass + abi.m_objectNameOffset, "Function"))
                    {
                        return field;
                    }

                    uintptr_t next = 0;
                    if (!readValue(field + abi.m_ufieldNextOffset, next)) return 0;
                    field = next;
                }

                uintptr_t nextClass = 0;
                if (!readValue(currentClass + abi.m_ustructSuperStructOffset, nextClass)) return 0;
                currentClass = nextClass;
            }
            return 0;
        }

        auto readIntMember(const uintptr_t& objectAddress, const int32_t& propertyOffset, int32_t& value) -> bool
        {
            return readValue(objectAddress + static_cast<uintptr_t>(propertyOffset), value);
        }

        auto runZygiskHealthCheck(const uintptr_t& worldAddress) -> void
        {
            const auto& abi = getAbi();
            if (!refreshReadableRanges())
            {
                LOG_ERROR("OBJECT_PROBE_FIND_FIRST source=zygisk status=memory_map_unavailable");
                return;
            }
            if (!g_hookState.m_fIntPropertyStaticClass ||
                !g_hookState.m_fIntPropertyStaticClass())
            {
                LOG_ERROR("OBJECT_PROBE_GET_MEMBER source=zygisk status=fint_property_class_unavailable");
                return;
            }

            constexpr const char16_t* characterClassPath = u"/Script/UEtest.UEtestCharacter";
            void* classObject = g_hookState.m_staticFindObject(nullptr, nullptr, characterClassPath, false);
            const uintptr_t classAddress = reinterpret_cast<uintptr_t>(classObject);
            if (!classAddress)
            {
                LOG_ERROR("OBJECT_PROBE_FIND_FIRST source=zygisk class=UEtestCharacter status=class_missing");
                return;
            }

            const uintptr_t objectAddress = findFirstOf(worldAddress, classAddress);
            if (!objectAddress)
            {
                LOG_ERROR("OBJECT_PROBE_FIND_FIRST source=zygisk class=UEtestCharacter status=missing world=0x%"
                    PRIxPTR, worldAddress);
                return;
            }

            ObjectSnapshot object{};
            if (!readObjectSnapshot(objectAddress, object)) return;

            uintptr_t healthProperty = 0;
            int32_t healthOffset = 0;
            if (!findIntProperty(object.m_classAddress, "TestHealth", healthProperty, healthOffset))
            {
                LOG_ERROR("OBJECT_PROBE_GET_MEMBER source=zygisk property=TestHealth status=missing");
                return;
            }

            int32_t before = 0;
            if (!readIntMember(objectAddress, healthOffset, before))
            {
                LOG_ERROR("OBJECT_PROBE_GET_MEMBER source=zygisk property=TestHealth status=unreadable");
                return;
            }
            LOG_INFO("OBJECT_PROBE_GET_MEMBER source=zygisk property=TestHealth offset=0x%x value=%d property=0x%"
                PRIxPTR, healthOffset, before, healthProperty);

            constexpr const char16_t* addHealthPath = u"/Script/UEtest.UEtestCharacter:AddHealth";
            void* functionObject = g_hookState.m_staticFindObject(nullptr, nullptr, addHealthPath, false);
            const uintptr_t function = functionObject
                ? reinterpret_cast<uintptr_t>(functionObject)
                : findFunction(object.m_classAddress, "AddHealth");
            if (!function)
            {
                LOG_ERROR("CALL_FUNCTION_BEGIN source=zygisk function=AddHealth status=missing");
                return;
            }

            uint32_t functionFlags = 0;
            uint8_t numParms = 0;
            uint16_t parmsSize = 0;
            uint16_t returnValueOffset = 0;
            if (!readValue(function + abi.m_ufunctionFlagsOffset, functionFlags) ||
                !readValue(function + abi.m_ufunctionNumParmsOffset, numParms) ||
                !readValue(function + abi.m_ufunctionParmsSizeOffset, parmsSize) ||
                !readValue(function + abi.m_ufunctionReturnValueOffset, returnValueOffset))
            {
                LOG_ERROR("CALL_FUNCTION_BEGIN source=zygisk function=AddHealth status=metadata_unreadable");
                return;
            }

            uintptr_t parameterProperty = 0;
            if (!readValue(function + abi.m_ustructChildPropertiesOffset, parameterProperty)) return;
            int32_t parameterOffset = -1;
            uint32_t parameterCount = 0;
            for (uint32_t fieldIndex = 0; parameterProperty && fieldIndex < g_maxFieldCount; ++fieldIndex)
            {
                uint64_t propertyFlags = 0;
                if (!readValue(parameterProperty + abi.m_fpropertyFlagsOffset, propertyFlags)) return;
                if ((propertyFlags & abi.m_propertyFlagParm) != 0)
                {
                    if ((propertyFlags & (abi.m_propertyFlagOutParm | abi.m_propertyFlagReturnParm |
                        abi.m_propertyFlagReferenceParm)) != 0) return;

                    uintptr_t propertyClass = 0;
                    int32_t arrayDim = 0;
                    int32_t elementSize = 0;
                    int32_t offset = -1;
                    if (!readValue(parameterProperty + abi.m_fpropertyClassOffset, propertyClass) ||
                        !readValue(parameterProperty + abi.m_fpropertyArrayDimOffset, arrayDim) ||
                        !readValue(parameterProperty + abi.m_fpropertyElementSizeOffset, elementSize) ||
                        !readValue(parameterProperty + abi.m_fpropertyOffsetInternalOffset, offset) ||
                        propertyClass != reinterpret_cast<uintptr_t>(g_hookState.m_fIntPropertyStaticClass()) ||
                        arrayDim != 1 || elementSize != static_cast<int32_t>(sizeof(int32_t)))
                    {
                        return;
                    }
                    parameterOffset = offset;
                    ++parameterCount;
                }

                uintptr_t next = 0;
                if (!readValue(parameterProperty + abi.m_ffieldNextOffset, next)) return;
                parameterProperty = next;
            }

            if (numParms != 1 || parameterCount != 1 || returnValueOffset != 0xffff ||
                parmsSize < static_cast<uint16_t>(parameterOffset + sizeof(int32_t)) ||
                parmsSize > g_maxParameterBytes || parameterOffset < 0)
            {
                LOG_ERROR("CALL_FUNCTION_BEGIN source=zygisk function=AddHealth status=unsupported_params"
                    " num_parms=%u parsed=%u parms_size=%u return_offset=0x%x offset=%d",
                    numParms, parameterCount, parmsSize, returnValueOffset, parameterOffset);
                return;
            }

            LOG_INFO("CALL_FUNCTION_BEGIN source=zygisk object=0x%" PRIxPTR " function=0x%" PRIxPTR
                " name=AddHealth argument=25 function_flags=0x%x num_parms=%u parms_size=%u"
                " parameter_offset=0x%x",
                objectAddress, function, functionFlags, numParms, parmsSize, parameterOffset);

            alignas(16) std::array<uint8_t, g_maxParameterBytes> parameters{};
            const int32_t amount = 25;
            std::memcpy(parameters.data() + parameterOffset, &amount, sizeof(amount));
            g_hookState.m_processEvent(reinterpret_cast<void*>(objectAddress), reinterpret_cast<void*>(function),
                parameters.data());

            LOG_INFO("CALL_FUNCTION_COUNT source=zygisk function=AddHealth count=1 world=0x%" PRIxPTR, worldAddress);

            int32_t after = 0;
            if (!readIntMember(objectAddress, healthOffset, after))
            {
                LOG_ERROR("CALL_FUNCTION_RESULT source=zygisk function=AddHealth status=unreadable_after");
                return;
            }

            LOG_INFO("CALL_FUNCTION_RESULT source=zygisk function=AddHealth before=%d after=%d pass=%d",
                before, after, before == 100 && after == 125);
            LOG_INFO("OBJECT_PROBE_GET_MEMBER source=zygisk stage=after property=TestHealth offset=0x%x value=%d",
                healthOffset, after);
            LOG_INFO("OBJECT_PROBE_RESULT source=zygisk object=0x%" PRIxPTR
                " find_first=1 get_before=1 call_count=1 get_after=1 pass=%d",
                objectAddress, before == 100 && after == 125);
        }

        auto runObjectProbe(const void* world, const pid_t& tid) -> void
        {
            const auto& findObject = g_hookState.m_staticFindObject;
            const auto& nameToString = g_hookState.m_fNameToString;
            constexpr const char16_t* objectPath = u"/Script/CoreUObject.Default__Object";
            LOG_INFO("OBJECT_QUERY tid=%d path=/Script/CoreUObject.Default__Object", tid);

            void* object = findObject(nullptr, nullptr, objectPath, false);
            const uintptr_t objectAddress = reinterpret_cast<uintptr_t>(object);
            if (!objectAddress)
            {
                LOG_ERROR("OBJECT_PROBE_RESULT tid=%d world=%p found=0 path=/Script/CoreUObject.Default__Object",
                    tid, world);
                return;
            }

            ObjectSnapshot snapshot{};
            if (!readObjectSnapshot(objectAddress, snapshot))
            {
                LOG_ERROR("OBJECT_PROBE_RESULT tid=%d world=%p found=1 object=0x%" PRIxPTR " fields_readable=0",
                    tid, world, objectAddress);
                return;
            }

            LOG_INFO("OBJECT_FIELDS object=0x%" PRIxPTR " flags=0x%x internal_index=%d class=0x%" PRIxPTR
                " outer=0x%" PRIxPTR " name_comparison=0x%x name_number=0x%x",
                objectAddress, snapshot.m_flags, snapshot.m_internalIndex, snapshot.m_classAddress,
                snapshot.m_outerAddress, snapshot.m_name.m_comparisonIndex, snapshot.m_name.m_number);

            char objectName[g_nameTextSize]{};
            char className[g_nameTextSize]{};
            char outerName[g_nameTextSize]{};
            uint32_t objectNameLength = 0;
            uint32_t classNameLength = 0;
            uint32_t outerNameLength = 0;
            RawFName decodedObjectName{};
            RawFName decodedClassName{};
            RawFName decodedOuterName{};
            const bool objectNameReady = decodeObjectName(nameToString, objectAddress, objectName,
                objectNameLength, decodedObjectName);
            const bool classNameReady = decodeObjectName(nameToString, snapshot.m_classAddress, className,
                classNameLength, decodedClassName);
            const bool outerNameReady = decodeObjectName(nameToString, snapshot.m_outerAddress, outerName,
                outerNameLength, decodedOuterName);

            if (objectNameReady)
                LOG_INFO("OBJECT_NAME role=object text=%s length=%u", objectName, objectNameLength);
            if (classNameReady)
                LOG_INFO("OBJECT_NAME role=class text=%s length=%u", className, classNameLength);
            if (outerNameReady)
                LOG_INFO("OBJECT_NAME role=outer text=%s length=%u", outerName, outerNameLength);

            const bool nameMatch = objectNameReady && std::strcmp(objectName, "Default__Object") == 0;
            const bool classMatch = classNameReady && std::strcmp(className, "Object") == 0;
            const bool outerMatch = outerNameReady && std::strcmp(outerName, "/Script/CoreUObject") == 0;
            const bool pass = snapshot.m_internalIndex >= 0 && objectNameReady && classNameReady &&
                outerNameReady && nameMatch && classMatch && outerMatch;
            LOG_INFO("OBJECT_PROBE_RESULT tid=%d world=%p found=1 object=0x%" PRIxPTR
                " internal_index=%d name_match=%d class_match=%d outer_match=%d pass=%d",
                tid, world, objectAddress, snapshot.m_internalIndex, nameMatch, classMatch, outerMatch, pass);
        }

        auto encodeBranch(const uintptr_t& from, const uintptr_t& to, uint32_t& instruction) -> bool
        {
            const int64_t delta = static_cast<int64_t>(to) - static_cast<int64_t>(from);
            if (delta < -static_cast<int64_t>(g_branchRange) || delta >= static_cast<int64_t>(g_branchRange) ||
                delta % 4 != 0) return false;
            instruction = 0x14000000u | (static_cast<uint32_t>(delta / 4) & 0x03ffffffu);
            return true;
        }

        auto mapRelayNear(const uintptr_t& page, const size_t& pageSize) -> void*
        {
            // 两端各留一页，确保入口分支和跳板内的返回分支都可编码。
            const uintptr_t reach = g_branchRange - pageSize;
            const uintptr_t lower = page > reach ? page - reach : pageSize;
            const uintptr_t upper = page + reach;
            FILE* maps = std::fopen("/proc/self/maps", "r");
            if (!maps) return MAP_FAILED;

            uintptr_t cursor = lower;
            char line[1024]{};
            while (cursor < upper)
            {
                uintptr_t start = upper;
                uintptr_t end = upper;
                const bool hasLine = std::fgets(line, sizeof(line), maps) != nullptr;
                if (hasLine && std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR, &start, &end) != 2) continue;
                const auto gapEnd = std::min(start, upper);
                if (cursor < gapEnd && gapEnd - cursor >= pageSize)
                {
                    const uintptr_t hint = gapEnd <= page ? gapEnd - pageSize : cursor;
                    void* mapping = mmap(reinterpret_cast<void*>(hint), pageSize, PROT_READ | PROT_WRITE,
                        MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                    if (mapping != MAP_FAILED)
                    {
                        const auto address = reinterpret_cast<uintptr_t>(mapping);
                        if (address >= lower && address < upper)
                        {
                            std::fclose(maps);
                            return mapping;
                        }
                        munmap(mapping, pageSize);
                    }
                }
                if (!hasLine || start >= upper) break;
                cursor = std::max(cursor, end);
            }
            std::fclose(maps);
            return MAP_FAILED;
        }
    }

    auto installWorldTickHook(const uintptr_t& target, const uintptr_t& replacement,
        const uint32_t& tickPrologue, std::atomic<WorldTickFunction>& originalTick) -> bool
    {
        const long pageSizeValue = sysconf(_SC_PAGESIZE);
        if (pageSizeValue <= 0) return false;
        const auto pageSize = static_cast<size_t>(pageSizeValue);
        const uintptr_t page = target & ~(pageSize - 1);
        auto* entry = reinterpret_cast<uint32_t*>(target);
        if (__atomic_load_n(entry, __ATOMIC_RELAXED) != tickPrologue)
        {
            LOG_ERROR("unexpected Tick entry instruction");
            return false;
        }

        void* mapping = mapRelayNear(page, pageSize);
        if (mapping == MAP_FAILED)
        {
            LOG_ERROR("cannot allocate relay within Tick branch range");
            return false;
        }
        const auto relay = reinterpret_cast<uintptr_t>(mapping);
        auto* code = static_cast<uint32_t*>(mapping);
        constexpr size_t trampolineOffset = 16;
        uint32_t branch = 0;
        if (!encodeBranch(target, relay, branch) ||
            !encodeBranch(relay + trampolineOffset + 8, target + 4, code[6]))
        {
            munmap(mapping, pageSize);
            LOG_ERROR("Tick relay branches out of range");
            return false;
        }

        code[0] = 0x58000050; // 从字面量槽读取代理地址。
        code[1] = 0xd61f0200; // 通过 x16 跳到代理。
        std::memcpy(code + 2, &replacement, sizeof(replacement));
        code[4] = 0xd503245f; // 为间接调用保留 BTI c 落点。
        code[5] = tickPrologue;
        auto* bytes = static_cast<char*>(mapping);
        __builtin___clear_cache(bytes, bytes + trampolineOffset + 12);
        if (mprotect(mapping, pageSize, PROT_READ | PROT_EXEC) != 0)
        {
            LOG_ERROR("mprotect relay RX failed errno=%d", errno);
            munmap(mapping, pageSize);
            return false;
        }
        if (mprotect(reinterpret_cast<void*>(page), pageSize, PROT_READ | PROT_WRITE | PROT_EXEC) != 0)
        {
            LOG_ERROR("mprotect Tick RWX failed errno=%d", errno);
            munmap(mapping, pageSize);
            return false;
        }

        // 只替换一条对齐指令，避免其他线程看到半写入的多指令跳转。
        const auto original = reinterpret_cast<WorldTickFunction>(relay + trampolineOffset);
        originalTick.store(original, std::memory_order_release);
        __atomic_store_n(entry, branch, __ATOMIC_RELEASE);
        auto* patched = reinterpret_cast<char*>(target);
        __builtin___clear_cache(patched, patched + sizeof(branch));
        if (mprotect(reinterpret_cast<void*>(page), pageSize, PROT_READ | PROT_EXEC) != 0)
            LOG_ERROR("mprotect Tick restore RX failed errno=%d", errno);
        LOG_INFO("WORLD_PROBE_HOOK_INSTALLED tick=0x%" PRIxPTR " relay=%p trampoline=%p",
            target, mapping, reinterpret_cast<void*>(original));
        return true;
    }

    namespace
    {
        auto worldTickHook(void* world, int32_t tickType, float deltaSeconds) -> void
        {
            const auto original = g_hookState.m_originalTick.load(std::memory_order_acquire);
            const pid_t tid = gettid();
            const uint32_t expectedTid = *reinterpret_cast<const uint32_t*>(g_hookState.m_gameThreadIdAddress);
            const bool threadMatches = expectedTid != 0 && static_cast<uint32_t>(tid) == expectedTid;
            const auto worldAddress = reinterpret_cast<uintptr_t>(world);
            int32_t internalIndex = -1;
            bool indexReadable = false;
            if (threadMatches && world)
            {
                const uintptr_t field = worldAddress + getAbi().m_objectInternalIndexOffset;
                uintptr_t start = 0;
                uintptr_t end = 0;
                char permissions[5]{};
                if (findMap(field, start, end, permissions) && permissions[0] == 'r' &&
                    end - field >= sizeof(internalIndex))
                {
                    std::memcpy(&internalIndex, reinterpret_cast<const void*>(field), sizeof(internalIndex));
                    indexReadable = internalIndex >= 0;
                }
            }

            const bool ready = threadMatches && world && indexReadable;
            LOG_INFO("WORLD_TICK tid=%d expected_tid=%u thread_match=%d world=%p index_readable=%d internal_index=%d ready=%d",
                tid, expectedTid, threadMatches, world, indexReadable, internalIndex, ready);
            if (ready && g_hookState.m_seenWorlds.emplace(worldAddress, internalIndex).second)
            {
                LOG_INFO("WORLD_READY world=%p internal_index=%d tid=%d", world, internalIndex, tid);
                runObjectProbe(world, tid);
                if (g_hookState.m_runZygiskHealthCheck) runZygiskHealthCheck(worldAddress);
            }
            original(world, tickType, deltaSeconds);
        }

        auto validateAddress(const dl_phdr_info& module, const uintptr_t& value, const uintptr_t& size,
            const unsigned& requiredFlags, const char* symbol) -> uintptr_t
        {
            const uintptr_t bias = module.dlpi_addr;
            const uintptr_t address = bias + value;
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto& header = module.dlpi_phdr[index];
                if (header.p_type != PT_LOAD || (header.p_flags & requiredFlags) != requiredFlags ||
                    value < header.p_vaddr || value - header.p_vaddr >= header.p_memsz ||
                    size > header.p_memsz - (value - header.p_vaddr)) continue;

                Dl_info owner{};
                uintptr_t start = 0;
                uintptr_t end = 0;
                char permissions[5]{};
                if (!dladdr(reinterpret_cast<const void*>(address), &owner) || !owner.dli_fname ||
                    std::strcmp(owner.dli_fname, module.dlpi_name) != 0 ||
                    !findMap(address, start, end, permissions) || end - address < size ||
                    std::strcmp(permissions, requiredFlags & PF_X ? "r-xp" : "rw-p") != 0) break;

                LOG_INFO("WORLD_PROBE_ADDRESS symbol=%s load_bias=0x%" PRIxPTR
                    " address=0x%" PRIxPTR " relative=0x%08" PRIxPTR
                    " segment=PT_LOAD[%zu] flags=0x%x maps=0x%" PRIxPTR "-0x%" PRIxPTR " %s owner=%s",
                    symbol, bias, address, value, index, header.p_flags, start, end, permissions, owner.dli_fname);
                return address;
            }
            LOG_ERROR("address validation failed symbol=%s address=0x%" PRIxPTR, symbol, address);
            return 0;
        }

        auto readRelativeInstruction(const dl_phdr_info& module, const uintptr_t& value,
            uint32_t& instruction) -> bool
        {
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto& header = module.dlpi_phdr[index];
                if (header.p_type != PT_LOAD || !(header.p_flags & PF_R) ||
                    value < header.p_vaddr || value - header.p_vaddr > header.p_memsz ||
                    sizeof(instruction) > header.p_memsz - (value - header.p_vaddr)) continue;
                std::memcpy(&instruction, reinterpret_cast<const void*>(module.dlpi_addr + value),
                    sizeof(instruction));
                return true;
            }
            return false;
        }

        auto profileMatchesModule(const dl_phdr_info& module, const RuntimeProfile& profile) -> bool
        {
            for (size_t index = 0; index < profile.m_codeProbeCount; ++index)
            {
                const auto& probe = profile.m_codeProbes[index];
                uint32_t instruction = 0;
                if (!readRelativeInstruction(module, probe.m_relativeAddress, instruction) ||
                    (instruction & probe.m_instructionMask) !=
                        (probe.m_instruction & probe.m_instructionMask))
                {
                    return false;
                }
            }

            for (size_t index = 0; index < profile.m_dataProbeCount; ++index)
            {
                const auto& probe = profile.m_dataProbes[index];
                bool found = false;
                for (size_t headerIndex = 0; headerIndex < module.dlpi_phnum; ++headerIndex)
                {
                    const auto& header = module.dlpi_phdr[headerIndex];
                    if (header.p_type != PT_LOAD ||
                        (header.p_flags & probe.m_requiredFlags) != probe.m_requiredFlags ||
                        probe.m_relativeAddress < header.p_vaddr ||
                        probe.m_relativeAddress - header.p_vaddr >= header.p_memsz ||
                        probe.m_size > header.p_memsz - (probe.m_relativeAddress - header.p_vaddr))
                    {
                        continue;
                    }
                    found = true;
                    break;
                }
                if (!found) return false;
            }
            return true;
        }

        auto inspectEngine(dl_phdr_info* module, size_t, void*) -> int
        {
            if (!isEnginePath(module->dlpi_name)) return 0;

            const RuntimeProfile* selectedProfile = nullptr;
            for (const auto* profile : getRuntimeProfiles())
            {
                if (!profileMatchesModule(*module, *profile)) continue;
                if (selectedProfile)
                {
                    LOG_ERROR("SYMBOL_SCAN_FAILED reason=ambiguous_profile first=%s second=%s",
                        selectedProfile->m_id, profile->m_id);
                    return 1;
                }
                selectedProfile = profile;
            }

            if (!selectedProfile)
            {
                LOG_ERROR("SYMBOL_SCAN_FAILED reason=no_matching_profile profiles=%zu", getRuntimeProfiles().size());
                return 1;
            }

            g_hookState.m_profile = selectedProfile;
            LOG_INFO("WORLD_PROBE_PROFILE profile=%s rule=%s",
                selectedProfile->m_id, selectedProfile->m_ruleVersion);

            const uintptr_t tick = validateAddress(*module, selectedProfile->m_tickValue, sizeof(uint32_t),
                PF_R | PF_X, "UWorld::Tick");
            const uintptr_t gameThreadId = validateAddress(*module, selectedProfile->m_gameThreadIdValue,
                sizeof(uint32_t),
                PF_R | PF_W, "GGameThreadId");
            StaticFindObjectLocation staticFindObjectLocation{};
            if (!locateStaticFindObject(*module, staticFindObjectLocation))
            {
                LOG_ERROR("SYMBOL_SCAN_FAILED symbol=StaticFindObject reason=%s rule=%s anchor=%s"
                    " candidates=%zu offset=0x%" PRIxPTR " callers=%zu",
                    getAddressLocationFailureName(staticFindObjectLocation.m_failure),
                    staticFindObjectLocation.m_rule ? staticFindObjectLocation.m_rule->m_id : "(unknown)",
                    staticFindObjectLocation.m_failureAnchor ? staticFindObjectLocation.m_failureAnchor : "(none)",
                    staticFindObjectLocation.m_anchorCount ?
                        staticFindObjectLocation.m_anchors[staticFindObjectLocation.m_anchorCount - 1].m_candidateCount : 0,
                    staticFindObjectLocation.m_failureOffset, staticFindObjectLocation.m_directCallerCount);
                return 1;
            }
            if (!std::strstr(selectedProfile->m_ruleVersion,
                staticFindObjectLocation.m_rule->m_engineFamily))
            {
                LOG_ERROR("SYMBOL_SCAN_FAILED symbol=StaticFindObject reason=profile_mismatch profile=%s"
                    " rule=%s", selectedProfile->m_id, staticFindObjectLocation.m_rule->m_id);
                return 1;
            }
            const uintptr_t staticFindObject = staticFindObjectLocation.m_functionAddress;
            LOG_INFO("SYMBOL_SCAN_RESULT symbol=StaticFindObject family=%s rule=%s address=0x%" PRIxPTR
                " relative=0x%" PRIxPTR " direct_callers=%zu dlsym_present=%d data_reference=0x%" PRIxPTR
                " core_span=0x%" PRIx64 " function_span=0x%" PRIx64,
                staticFindObjectLocation.m_rule->m_engineFamily, staticFindObjectLocation.m_rule->m_id,
                staticFindObject, staticFindObjectLocation.m_relativeAddress,
                staticFindObjectLocation.m_directCallerCount, staticFindObjectLocation.m_dlsymPresent,
                staticFindObjectLocation.m_pageReferenceAddress, staticFindObjectLocation.m_coreSpan,
                staticFindObjectLocation.m_functionSpan);
            const uintptr_t fNameToString = validateAddress(*module, selectedProfile->m_fNameToStringValue,
                sizeof(uint32_t), PF_R | PF_X, "FName::ToString(TCHAR*,uint32)");
            const uintptr_t guObjectArray = validateAddress(*module, selectedProfile->m_guObjectArrayValue, 0x20,
                PF_R | PF_W, "GUObjectArray");
            const uintptr_t processEvent = validateAddress(*module, selectedProfile->m_processEventValue,
                sizeof(uint32_t), PF_R | PF_X, "UObject::ProcessEvent");
            const uintptr_t fIntPropertyStaticClass =
                validateAddress(*module, selectedProfile->m_fIntPropertyStaticClassValue,
                sizeof(uint32_t), PF_R | PF_X, "FIntProperty::StaticClass");
            if (!tick || !gameThreadId || !staticFindObject || !fNameToString || !guObjectArray || !processEvent ||
                !fIntPropertyStaticClass) return 1;
            g_hookState.m_gameThreadIdAddress = gameThreadId;
            g_hookState.m_guObjectArrayAddress = guObjectArray;
            g_hookState.m_staticFindObject = reinterpret_cast<StaticFindObjectFunction>(staticFindObject);
            g_hookState.m_fNameToString = reinterpret_cast<FNameToStringFunction>(fNameToString);
            g_hookState.m_processEvent = reinterpret_cast<ProcessEventFunction>(processEvent);
            g_hookState.m_fIntPropertyStaticClass =
                reinterpret_cast<FIntPropertyStaticClassFunction>(fIntPropertyStaticClass);
            g_hookState.m_runZygiskHealthCheck = isSystemPropertyEnabled(g_runZygiskHealthCheckProperty);
            LOG_INFO("HEALTH_CHECK_MODE zygisk_write=%d plugin_script_disabled=%d",
                g_hookState.m_runZygiskHealthCheck, isSystemPropertyEnabled(g_disablePluginScriptProperty));
            installWorldTickHook(tick, reinterpret_cast<uintptr_t>(&worldTickHook),
                g_hookState.m_profile->m_tickPrologue, g_hookState.m_originalTick);
            return 1;
        }

        auto waitForEngine(void*) -> void*
        {
            const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            do
            {
                if (dl_iterate_phdr(inspectEngine, nullptr) != 0) return nullptr;
                usleep(50000);
            } while (std::chrono::steady_clock::now() < deadline);
            LOG_ERROR("timed out waiting for libUE4.so");
            return nullptr;
        }
    }

    auto startWorldProbe(void) -> void
    {
        pthread_t worker{};
        const int result = pthread_create(&worker, nullptr, waitForEngine, nullptr);
        if (result != 0)
        {
            LOG_ERROR("pthread_create failed: %s", std::strerror(result));
            return;
        }
        pthread_detach(worker);
        LOG_INFO("waiting for libUE4.so and preparing UWorld::Tick hook");
    }
}

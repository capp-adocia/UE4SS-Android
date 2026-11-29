// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "object_probe.h"
#include "UE4SSAndroidWriteControl.h"

#include <android/log.h>
#include <atomic>
#include <cinttypes>
#include <cstring>
#if defined(UE4SS_ANDROID_HOOK_PROBE) || defined(UE4SS_ANDROID_MOD_RUNTIME)
#include "hook_engine.h"
#endif
#ifdef UE4SS_ANDROID_MOD_RUNTIME
#include "mod_config.h"
#include <array>
#include <list>
#endif
#ifdef UE4SS_ANDROID_HOOK_PROBE
#include <pthread.h>
#endif
#include <unistd.h>

#ifdef UE4SS_ANDROID_PROPERTY_PROBE
#include <UE4SSAndroidRuntime.h>
#endif
#ifdef UE4SS_ANDROID_BINDING_PROBE
#include "healthcheck_script.h"
#include <strings.h>
#endif
#ifdef UE4SS_ANDROID_TICK_PROBE
#include "world_probe.h"
#endif
#ifdef UE4SS_ANDROID_LUA_PROBE
#include "lua_probe.h"
#elif defined(UE4SS_ANDROID_TICK_PROBE)
#include <map>
#include <sys/system_properties.h>
#endif

#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_ObjectProbe", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_ObjectProbe", __VA_ARGS__)

namespace RC::Android
{
    namespace
    {
#ifdef UE4SS_ANDROID_BINDING_PROBE
#include "healthcheck_script.h"
#endif
        using NameToString = auto (*)(const void*, char16_t*, uint32_t) -> uint32_t;

        constexpr char16_t g_playerPath[] =
            u"/Game/FirstPersonCPP/Maps/FirstPersonExampleMap.FirstPersonExampleMap:PersistentLevel.FirstPersonCharacter_C_0";

        // 这些镜像布局来自自有 ARM64 Shipping 库的 DWARF，解码时只对本地副本取字段。
        struct AbiProfile
        {
            static constexpr size_t s_objectArrayOffset = 0x10;
            static constexpr uint32_t s_itemsPerChunk = 65536;
            static constexpr int32_t s_firstSerial = 1001;
            static constexpr uint32_t s_nameCapacity = 1024 + 1 + 10;
            static constexpr uint32_t s_invalidItemFlags = (1u << 28) | (1u << 29);
            static constexpr uint32_t s_defaultObject = 0x10;
            static constexpr uint32_t s_archetype = 0x20;
#ifdef UE4SS_ANDROID_BINDING_PROBE
            static constexpr uint32_t s_destroyedObjectFlags = 0x8000 | 0x10000;
#endif
#ifdef UE4SS_ANDROID_PROPERTY_PROBE
            static constexpr size_t s_superStruct = 0x40;
            static constexpr size_t s_childProperties = 0x50;
            static constexpr size_t s_propertiesSize = 0x58;
            static constexpr size_t s_fieldClass = 0x08;
            static constexpr size_t s_fieldOwner = 0x10;
            static constexpr size_t s_fieldOwnerIsObject = 0x18;
            static constexpr size_t s_fieldNext = 0x20;
            static constexpr size_t s_fieldName = 0x28;
            static constexpr size_t s_fieldClassName = 0x00;
            static constexpr size_t s_fieldClassId = 0x08;
            static constexpr size_t s_fieldClassCastFlags = 0x10;
            static constexpr size_t s_arrayDim = 0x34;
            static constexpr size_t s_elementSize = 0x38;
            static constexpr size_t s_propertyFlags = 0x40;
            static constexpr size_t s_propertyOffset = 0x4c;
            static constexpr uint64_t s_intPropertyId = 0x80;
            static constexpr uint64_t s_propertyCastFlag = 0x8000;
#endif
#ifdef UE4SS_ANDROID_FUNCTION_PROBE
            static constexpr size_t s_children = 0x48;
            static constexpr size_t s_uFieldNext = 0x28;
            static constexpr size_t s_functionFlags = 0xb0;
            static constexpr size_t s_numParms = 0xb4;
            static constexpr size_t s_parmsSize = 0xb6;
            static constexpr size_t s_returnOffset = 0xb8;
            static constexpr size_t s_processEventVtableOffset = 0x220;
            static constexpr uint32_t s_functionNative = 0x400;
            static constexpr uint32_t s_unsupportedFunctionFlags = 0x40 | 0x2000 | 0x400000;
            static constexpr uint64_t s_parameter = 0x80;
            static constexpr uint64_t s_unsupportedParameterFlags = 0x2 | 0x100 | 0x400 | 0x8000000;
            static constexpr uint64_t s_trivialParameterFlags = 0x200 | 0x40000000 | 0x1000000000;
#endif
#ifdef UE4SS_ANDROID_TICK_PROBE
            static constexpr size_t s_controllerPawn = 0x250;
            static constexpr size_t s_pawnController = 0x258;
            static constexpr size_t s_actorBeginPlay = 0x5c;
#endif
#if defined(UE4SS_ANDROID_HOOK_PROBE) || defined(UE4SS_ANDROID_MOD_RUNTIME)
            // 4.26.1 源码中的 FFrame 继承 FOutputDevice 后，Locals 位于 0x28。
            static constexpr size_t s_frameLocals = 0x28;
            // UFunction::Func 紧随 Blueprint fast-call 字段，自有 4.26.1 ABI 为 0xd8。
            static constexpr size_t s_functionFunc = 0xd8;
#endif
        };

        struct NameValue
        {
            uint32_t m_index{ 0 };
            uint32_t m_number{ 0 };
        };

        struct ObjectHeader
        {
            uintptr_t m_vtable{ 0 };
            uint32_t m_flags{ 0 };
            int32_t m_index{ -1 };
            uintptr_t m_class{ 0 };
            NameValue m_name{};
            uintptr_t m_outer{ 0 };
        };

        struct ObjectArray
        {
            uintptr_t m_chunks{ 0 };
            uintptr_t m_preallocated{ 0 };
            int32_t m_capacity{ 0 };
            int32_t m_count{ 0 };
            int32_t m_maxChunks{ 0 };
            int32_t m_chunkCount{ 0 };
        };

        struct ObjectItem
        {
            uintptr_t m_object{ 0 };
            uint32_t m_flags{ 0 };
            int32_t m_clusterRoot{ 0 };
            int32_t m_serial{ 0 };
        };

        static_assert(sizeof(NameValue) == 8 && offsetof(NameValue, m_number) == 4);
        static_assert(sizeof(ObjectHeader) == 0x28 && offsetof(ObjectHeader, m_flags) == 8 &&
            offsetof(ObjectHeader, m_index) == 0xc && offsetof(ObjectHeader, m_class) == 0x10 &&
            offsetof(ObjectHeader, m_name) == 0x18 && offsetof(ObjectHeader, m_outer) == 0x20);
        static_assert(sizeof(ObjectArray) == 0x20 && offsetof(ObjectArray, m_count) == 0x14 &&
            offsetof(ObjectArray, m_chunkCount) == 0x1c);
        static_assert(sizeof(ObjectItem) == 0x18 && offsetof(ObjectItem, m_serial) == 0x10);

        struct ObjectRecord
        {
            ObjectHeader m_header{};
            ObjectItem m_item{};
            char m_permissions[5]{};
        };

        struct NameResult
        {
            char m_text[AbiProfile::s_nameCapacity]{};
            uint32_t m_length{ 0 };
        };

        struct ObjectContract
        {
            const char* m_label{ nullptr };
            const char* m_name{ nullptr };
            const char* m_class{ nullptr };
            const char* const* m_outers{ nullptr };
            size_t m_outerCount{ 0 };
            bool m_isDefault{ false };
        };

        template<typename T>
        auto readValue(const uintptr_t& address, T& value, char (&permissions)[5]) -> bool
        {
            if (address % alignof(T) || !readMappingPermissions(address, sizeof(T), permissions)) return false;
            std::memcpy(&value, reinterpret_cast<const void*>(address), sizeof(T));
            return true;
        }

        template<typename T>
        auto readValue(const uintptr_t& address, T& value) -> bool
        {
            char permissions[5]{};
            return readValue(address, value, permissions);
        }

        auto readArray(const uintptr_t& address, ObjectArray& array) -> bool
        {
            if (!readValue(address, array) || !array.m_chunks || array.m_count <= 0 ||
                array.m_count > array.m_capacity || array.m_maxChunks <= 0 ||
                array.m_chunkCount <= 0 || array.m_chunkCount > array.m_maxChunks)
            {
                return false;
            }
            const auto itemsPerChunk = static_cast<int64_t>(AbiProfile::s_itemsPerChunk);
            char permissions[5]{};
            return array.m_capacity == itemsPerChunk * array.m_maxChunks &&
                array.m_count <= itemsPerChunk * array.m_chunkCount &&
                readMappingPermissions(array.m_chunks, static_cast<size_t>(array.m_maxChunks) * sizeof(uintptr_t),
                    permissions);
        }

        auto readItem(const ObjectArray& array, const int32_t& index, ObjectItem& item) -> bool
        {
            if (index < 0 || index >= array.m_count) return false;
            const auto chunkIndex = static_cast<uint32_t>(index) / AbiProfile::s_itemsPerChunk;
            const auto slotIndex = static_cast<uint32_t>(index) % AbiProfile::s_itemsPerChunk;
            uintptr_t chunk = 0;
            if (chunkIndex >= static_cast<uint32_t>(array.m_chunkCount) ||
                !readValue(array.m_chunks + chunkIndex * sizeof(uintptr_t), chunk) || !chunk) return false;
            const auto offset = slotIndex * sizeof(ObjectItem);
            if (offset > UINTPTR_MAX - chunk) return false;
            return readValue(chunk + offset, item);
        }

        auto readObject(const ObjectArray& array, const uintptr_t& address, ObjectRecord& record) -> bool
        {
            if (!readValue(address, record.m_header, record.m_permissions) ||
                !readItem(array, record.m_header.m_index, record.m_item) ||
                record.m_item.m_object != address || (record.m_item.m_flags & AbiProfile::s_invalidItemFlags) ||
                (record.m_item.m_serial != 0 && record.m_item.m_serial < AbiProfile::s_firstSerial))
            {
                return false;
            }
#ifdef UE4SS_ANDROID_BINDING_PROBE
            if (record.m_header.m_flags & AbiProfile::s_destroyedObjectFlags) return false;
#endif
            uintptr_t firstVirtual = 0;
            char permissions[5]{};
            return record.m_header.m_class && record.m_header.m_name.m_index &&
                readValue(record.m_header.m_vtable, firstVirtual) &&
                readMappingPermissions(firstVirtual, sizeof(uint32_t), permissions) && permissions[2] == 'x';
        }

        auto decodeName(NameToString toString, const NameValue& name, NameResult& result) -> bool
        {
            constexpr auto capacity = AbiProfile::s_nameCapacity;
            constexpr char16_t guard = 0x5a5a;
            char16_t buffer[capacity + 1]{};
            buffer[capacity] = guard;
            const auto length = toString(&name, buffer, capacity);
            if (!length || length >= capacity || buffer[length] || buffer[capacity] != guard) return false;
            // 自有验收路径都是 ASCII，逐字符校验可以发现宽字符 ABI 或名称不符。
            for (uint32_t index = 0; index < length; ++index)
            {
                if (!buffer[index] || buffer[index] > 0x7f) return false;
                result.m_text[index] = static_cast<char>(buffer[index]);
            }
            result.m_text[length] = '\0';
            result.m_length = length;
            return true;
        }

        auto failContract(const ObjectContract& contract, const char* reason) -> bool
        {
            LOG_ERROR("OBJECT_PROBE_FAILED target=%s reason=%s", contract.m_label, reason);
            return false;
        }

        auto inspectObject(const ObjectArray& array, NameToString toString,
            const uintptr_t& address, const ObjectContract& contract) -> bool
        {
            ObjectRecord object{};
            ObjectRecord objectClass{};
            if (!readObject(array, address, object) || !readObject(array, object.m_header.m_class, objectClass))
                return failContract(contract, "object_or_class_slot");
            const auto flags = object.m_header.m_flags;
            if (contract.m_isDefault ? !(flags & AbiProfile::s_defaultObject)
                                    : (flags & (AbiProfile::s_defaultObject | AbiProfile::s_archetype)))
                return failContract(contract, "object_flags");

            NameResult name{};
            NameResult className{};
            NameResult outerName{};
            if (!decodeName(toString, object.m_header.m_name, name) ||
                !decodeName(toString, objectClass.m_header.m_name, className) ||
                std::strcmp(name.m_text, contract.m_name) || std::strcmp(className.m_text, contract.m_class))
            {
                LOG_ERROR("OBJECT_PROBE_NAME_MISMATCH target=%s name=%s class_name=%s", contract.m_label,
                    name.m_text, className.m_text);
                return failContract(contract, "object_or_class_name");
            }

            auto outerAddress = object.m_header.m_outer;
            for (size_t depth = 0; depth < contract.m_outerCount; ++depth)
            {
                ObjectRecord outer{};
                NameResult currentName{};
                if (!readObject(array, outerAddress, outer) ||
                    !decodeName(toString, outer.m_header.m_name, currentName) ||
                    std::strcmp(currentName.m_text, contract.m_outers[depth]))
                {
                    LOG_ERROR("OBJECT_PROBE_OUTER_MISMATCH target=%s depth=%zu name=%s expected=%s", contract.m_label,
                        depth, currentName.m_text, contract.m_outers[depth]);
                    return failContract(contract, "outer_chain");
                }
                if (depth == 0) outerName = currentName;
                LOG_INFO("OBJECT_PROBE_OUTER target=%s depth=%zu address=0x%" PRIxPTR " name=%s",
                    contract.m_label, depth, outerAddress, currentName.m_text);
                outerAddress = outer.m_header.m_outer;
            }
            if (outerAddress) return failContract(contract, "outer_chain_not_terminated");

            ObjectItem last{};
            if (!readItem(array, object.m_header.m_index, last) || last.m_object != address ||
                last.m_serial != object.m_item.m_serial || (last.m_flags & AbiProfile::s_invalidItemFlags))
            {
                return failContract(contract, "object_slot_changed");
            }
            LOG_INFO("OBJECT_PROBE_RESULT target=%s address=0x%" PRIxPTR " index=%" PRId32
                " flags=0x%" PRIx32 " serial=%" PRId32 " vptr=0x%" PRIxPTR " name=%s class_name=%s outer_name=%s"
                " tid=%d segment=%s fname_length=%" PRIu32 " class_length=%" PRIu32 " outer_length=%" PRIu32
                " fname_capacity=%" PRIu32 " nul=1 guard=1",
                contract.m_label, address, object.m_header.m_index, flags, last.m_serial, object.m_header.m_vtable,
                name.m_text, className.m_text, outerName.m_text, gettid(), object.m_permissions, name.m_length,
                className.m_length, outerName.m_length, AbiProfile::s_nameCapacity);
            return true;
        }

        template<typename T>
        auto readAt(const uintptr_t& address, const size_t& offset, T& value) -> bool
        {
            return address && offset <= UINTPTR_MAX - address && readValue(address + offset, value);
        }

        auto isLiveInstance(const ObjectArray& array, const uintptr_t& address, ObjectRecord& object) -> bool
        {
            return readObject(array, address, object) &&
                !(object.m_header.m_flags & (AbiProfile::s_defaultObject | AbiProfile::s_archetype));
        }

#ifdef UE4SS_ANDROID_PROPERTY_PROBE
        struct PropertyContext
        {
            const ObjectArray& m_array;
            StaticFindObjectFunction m_findObject{ nullptr };
            NameToString m_toString{ nullptr };
            uintptr_t m_player{ 0 };
            unsigned m_findCalls{ 0 };
            unsigned m_validCalls{ 0 };
            unsigned m_memberCalls{ 0 };
            unsigned m_functionCalls{ 0 };
            bool m_playerFromWorld{ false };
        };

        auto findFirstOf(void* opaque, const char* className) -> UE4SSAndroidObject
        {
            auto& context = *static_cast<PropertyContext*>(opaque);
            ++context.m_findCalls;
            if (!className || std::strcmp(className, "UETestCharacter")) return 0;
            constexpr char16_t classPath[] = u"/Script/UETest4_26_1.UETestCharacter";
            const auto expectedClass = reinterpret_cast<uintptr_t>(context.m_findObject(nullptr, nullptr,
                classPath, false));

            // 验收场景只有一个已知本地角色，通过完整路径限定候选，再确认继承自请求的类。
            const auto candidate = context.m_playerFromWorld ? context.m_player :
                reinterpret_cast<uintptr_t>(context.m_findObject(nullptr, nullptr, g_playerPath, false));
            ObjectRecord object{};
            if (!expectedClass || candidate != context.m_player || !isLiveInstance(context.m_array, candidate, object))
                return 0;

            auto current = object.m_header.m_class;
            for (size_t depth = 0; current && depth < 64; ++depth)
            {
                ObjectRecord classRecord{};
                if (!readObject(context.m_array, current, classRecord)) return 0;
                if (current == expectedClass) return candidate;
                if (!readAt(current, AbiProfile::s_superStruct, current)) return 0;
            }
            return 0;
        }

        auto isValid(void* opaque, const UE4SSAndroidObject object) -> uint32_t
        {
            auto& context = *static_cast<PropertyContext*>(opaque);
            ++context.m_validCalls;
            ObjectRecord record{};
            return object == context.m_player && isLiveInstance(context.m_array, object, record);
        }

        auto isIntProperty(NameToString toString, const uintptr_t& field) -> bool
        {
            uintptr_t type = 0;
            uint64_t typeId = 0;
            uint64_t castFlags = 0;
            NameValue typeName{};
            NameResult decodedType{};
            return readAt(field, AbiProfile::s_fieldClass, type) &&
                readAt(type, AbiProfile::s_fieldClassId, typeId) &&
                readAt(type, AbiProfile::s_fieldClassCastFlags, castFlags) &&
                typeId == AbiProfile::s_intPropertyId && (castFlags & AbiProfile::s_propertyCastFlag) &&
                readAt(type, AbiProfile::s_fieldClassName, typeName) &&
                decodeName(toString, typeName, decodedType) && !std::strcmp(decodedType.m_text, "IntProperty");
        }

        auto readIntProperty(const PropertyContext& context, const uintptr_t& object, const uintptr_t& field,
            const int32_t& containerSize, const char* declaringClass, int32_t& value) -> uint32_t
        {
            int32_t arrayDim = 0;
            int32_t elementSize = 0;
            int32_t offset = 0;
            uint64_t flags = 0;
            if (!isIntProperty(context.m_toString, field) || !readAt(field, AbiProfile::s_arrayDim, arrayDim) ||
                !readAt(field, AbiProfile::s_elementSize, elementSize) ||
                !readAt(field, AbiProfile::s_propertyFlags, flags) ||
                !readAt(field, AbiProfile::s_propertyOffset, offset) ||
                arrayDim != 1 || elementSize != sizeof(int32_t) ||
                offset < static_cast<int32_t>(sizeof(ObjectHeader)) || containerSize < offset ||
                containerSize - offset < elementSize || !readAt(object, static_cast<size_t>(offset), value))
                return UE4SS_ANDROID_UNSUPPORTED;

            LOG_INFO("PROPERTY_PROBE_RESULT name=TestHealth type=FIntProperty ArrayDim=%" PRId32 " ElementSize=%" PRId32
                " Flags=0x%" PRIx64 " Offset=0x%" PRIx32 " value=%" PRId32 " object=0x%" PRIxPTR
                " field=0x%" PRIxPTR " declaring_class=%s tid=%d",
                arrayDim, elementSize, flags, static_cast<uint32_t>(offset),
                value, object, field, declaringClass, gettid());
            return UE4SS_ANDROID_INT32;
        }

        auto getMember(void* opaque, const UE4SSAndroidObject object, const char* member, int32_t* value) -> uint32_t
        {
            auto& context = *static_cast<PropertyContext*>(opaque);
            ++context.m_memberCalls;
            if (!member || std::strcmp(member, "TestHealth")) return UE4SS_ANDROID_MISSING;
            ObjectRecord record{};
            if (!value || object != context.m_player || !isLiveInstance(context.m_array, object, record))
                return UE4SS_ANDROID_INVALID_OBJECT;

            auto ownerClass = record.m_header.m_class;
            int32_t containerSize = 0;
            if (!readAt(ownerClass, AbiProfile::s_propertiesSize, containerSize)) return UE4SS_ANDROID_UNSUPPORTED;
            size_t fieldBudget = 4096;
            for (size_t depth = 0; ownerClass && depth < 64; ++depth)
            {
                ObjectRecord classRecord{};
                uintptr_t field = 0;
                if (!readObject(context.m_array, ownerClass, classRecord) ||
                    !readAt(ownerClass, AbiProfile::s_childProperties, field))
                    return UE4SS_ANDROID_UNSUPPORTED;
                while (field)
                {
                    uintptr_t fieldOwner = 0;
                    uint8_t ownerIsObject = 0;
                    NameValue name{};
                    NameResult decoded{};
                    if (!fieldBudget || !readAt(field, AbiProfile::s_fieldOwner, fieldOwner) ||
                        !readAt(field, AbiProfile::s_fieldOwnerIsObject, ownerIsObject) ||
                        fieldOwner != ownerClass || ownerIsObject != 1 ||
                        !readAt(field, AbiProfile::s_fieldName, name) || !decodeName(context.m_toString, name, decoded))
                        return UE4SS_ANDROID_UNSUPPORTED;
                    --fieldBudget;
                    if (!std::strcmp(decoded.m_text, member))
                    {
                        NameResult declaringClass{};
                        int32_t declaringSize = 0;
                        if (!decodeName(context.m_toString, classRecord.m_header.m_name, declaringClass) ||
                            !readAt(ownerClass, AbiProfile::s_propertiesSize, declaringSize))
                            return UE4SS_ANDROID_UNSUPPORTED;
                        const auto limit = declaringSize < containerSize ? declaringSize : containerSize;
                        return readIntProperty(context, object, field, limit, declaringClass.m_text, *value);
                    }
                    if (!readAt(field, AbiProfile::s_fieldNext, field)) return UE4SS_ANDROID_UNSUPPORTED;
                }
                if (!readAt(ownerClass, AbiProfile::s_superStruct, ownerClass)) return UE4SS_ANDROID_UNSUPPORTED;
            }
            return ownerClass ? UE4SS_ANDROID_UNSUPPORTED : UE4SS_ANDROID_MISSING;
        }

        auto callFunction(void* opaque, UE4SSAndroidObject, const char*, const int32_t*, uint32_t, int32_t*) -> uint32_t
        {
            auto& context = *static_cast<PropertyContext*>(opaque);
            ++context.m_functionCalls;
            return UE4SS_ANDROID_UNSUPPORTED;
        }

        auto logPropertyEntry(const char* name, const uintptr_t& entry, const unsigned& count,
            const uintptr_t& probeMapping) -> bool
        {
            uintptr_t mappingStart = 0;
            char permissions[5]{};
            if (!readMappingPermissions(entry, sizeof(uint32_t), permissions, &mappingStart) ||
                permissions[2] != 'x' || mappingStart != probeMapping)
                return false;
            LOG_INFO("PROPERTY_PROBE_ENTRY api=%s source=zygisk address=0x%" PRIxPTR " calls=%u segment=%s"
                " map_start=0x%" PRIxPTR " map_offset=0x%" PRIxPTR,
                name, entry, count, permissions, mappingStart, entry - mappingStart);
            return true;
        }

        auto runPropertyProbe(const ObjectArray& array, StaticFindObjectFunction findObject, NameToString toString,
            const uintptr_t& player) -> bool
        {
            PropertyContext context{ array, findObject, toString, player };
            const UE4SSAndroidHostV1 host{ &context, findFirstOf, isValid, getMember, callFunction };
            uintptr_t probeMapping = 0;
            char permissions[5]{};
            // 设备上的 Zygisk 库可能没有链接器符号归属，使用当前探针的可执行映射核对同一组回调。
            if (!readMappingPermissions(reinterpret_cast<uintptr_t>(&runPropertyProbe), sizeof(uint32_t),
                permissions, &probeMapping) || permissions[2] != 'x')
            {
                LOG_ERROR("PROPERTY_PROBE_FAILED reason=probe_mapping");
                return false;
            }
            const auto object = host.findFirstOf(host.context, "UETestCharacter");
            const bool valid = object && host.isValid(host.context, object);
            int32_t value = 0;
            const auto result = valid ? host.getMember(host.context, object, "TestHealth", &value)
                                      : static_cast<uint32_t>(UE4SS_ANDROID_INVALID_OBJECT);
            const bool entriesValid =
                logPropertyEntry("findFirstOf", reinterpret_cast<uintptr_t>(host.findFirstOf), context.m_findCalls,
                    probeMapping) &&
                logPropertyEntry("isValid", reinterpret_cast<uintptr_t>(host.isValid), context.m_validCalls,
                    probeMapping) &&
                logPropertyEntry("getMember", reinterpret_cast<uintptr_t>(host.getMember), context.m_memberCalls,
                    probeMapping) &&
                logPropertyEntry("callFunction", reinterpret_cast<uintptr_t>(host.callFunction),
                    context.m_functionCalls, probeMapping);
            if (!entriesValid || !valid || result != UE4SS_ANDROID_INT32 || value != 100 ||
                context.m_findCalls != 1 || context.m_validCalls != 1 || context.m_memberCalls != 1 ||
                context.m_functionCalls != 0)
            {
                LOG_ERROR("PROPERTY_PROBE_FAILED reason=contract object=0x%" PRIx64 " valid=%d status=%" PRIu32
                    " value=%" PRId32 " entries=%d", object, valid, result, value, entriesValid);
                return false;
            }
            LOG_INFO("PROPERTY_PROBE_PASS family=UE4.26 property=TestHealth value=100 callFunction=0");
            return true;
        }

#ifdef UE4SS_ANDROID_FUNCTION_PROBE
        struct FunctionParameter
        {
            uint32_t m_functionFlags{ 0 };
            uint8_t m_numParms{ 0 };
            uint16_t m_parmsSize{ 0 };
            uint16_t m_returnOffset{ 0 };
            int32_t m_arrayDim{ 0 };
            int32_t m_elementSize{ 0 };
            int32_t m_offset{ -1 };
            uint64_t m_flags{ 0 };
            bool m_isInt32{ false };
        };

        enum class ArgumentType { INT32, FLOAT32 };
        enum class PreflightResult { READY, BAD_COUNT, BAD_TYPE, BAD_LAYOUT };

        auto findAddHealth(const ObjectArray& array, NameToString toString, uintptr_t owner) -> uintptr_t
        {
            size_t fieldBudget = 4096;
            for (size_t depth = 0; owner && depth < 64; ++depth)
            {
                ObjectRecord ownerRecord{};
                uintptr_t child = 0;
                if (!readObject(array, owner, ownerRecord) || !readAt(owner, AbiProfile::s_children, child)) return 0;
                while (child)
                {
                    ObjectRecord record{};
                    NameResult name{};
                    if (!fieldBudget || !readObject(array, child, record) || record.m_header.m_outer != owner ||
                        !decodeName(toString, record.m_header.m_name, name)) return 0;
                    --fieldBudget;
                    if (!std::strcmp(name.m_text, "AddHealth"))
                    {
                        ObjectRecord type{};
                        NameResult typeName{};
                        NameResult declaringClass{};
                        if (!readObject(array, record.m_header.m_class, type) ||
                            !decodeName(toString, type.m_header.m_name, typeName) ||
                            std::strcmp(typeName.m_text, "Function") ||
                            !decodeName(toString, ownerRecord.m_header.m_name, declaringClass) ||
                            std::strcmp(declaringClass.m_text, "UETestCharacter")) return 0;
                        return child;
                    }
                    if (!readAt(child, AbiProfile::s_uFieldNext, child)) return 0;
                }
                if (!readAt(owner, AbiProfile::s_superStruct, owner)) return 0;
            }
            return 0;
        }

        auto readFunctionParameter(NameToString toString, const uintptr_t& function,
            FunctionParameter& parameter) -> bool
        {
            uintptr_t field = 0;
            uintptr_t owner = 0;
            uintptr_t next = 0;
            uint8_t ownerIsObject = 0;
            NameValue name{};
            NameResult decoded{};
            if (!readAt(function, AbiProfile::s_functionFlags, parameter.m_functionFlags) ||
                !readAt(function, AbiProfile::s_numParms, parameter.m_numParms) ||
                !readAt(function, AbiProfile::s_parmsSize, parameter.m_parmsSize) ||
                !readAt(function, AbiProfile::s_returnOffset, parameter.m_returnOffset) ||
                !readAt(function, AbiProfile::s_childProperties, field) ||
                !readAt(field, AbiProfile::s_fieldOwner, owner) || owner != function ||
                !readAt(field, AbiProfile::s_fieldOwnerIsObject, ownerIsObject) || ownerIsObject != 1 ||
                !readAt(field, AbiProfile::s_fieldNext, next) || next ||
                !readAt(field, AbiProfile::s_fieldName, name) || !decodeName(toString, name, decoded) ||
                std::strcmp(decoded.m_text, "Amount") ||
                !readAt(field, AbiProfile::s_arrayDim, parameter.m_arrayDim) ||
                !readAt(field, AbiProfile::s_elementSize, parameter.m_elementSize) ||
                !readAt(field, AbiProfile::s_propertyFlags, parameter.m_flags) ||
                !readAt(field, AbiProfile::s_propertyOffset, parameter.m_offset)) return false;
            parameter.m_isInt32 = isIntProperty(toString, field);
            return true;
        }

        auto prepareParameters(const FunctionParameter& parameter, const size_t& argumentCount,
            const ArgumentType& argumentType, const int32_t& amount, int32_t& buffer) -> PreflightResult
        {
            if (parameter.m_numParms != 1 || argumentCount != parameter.m_numParms)
                return PreflightResult::BAD_COUNT;
            if (!parameter.m_isInt32 || argumentType != ArgumentType::INT32) return PreflightResult::BAD_TYPE;
            constexpr auto required = AbiProfile::s_parameter | AbiProfile::s_trivialParameterFlags;
            if (parameter.m_parmsSize != sizeof(buffer) || parameter.m_returnOffset != UINT16_MAX ||
                parameter.m_arrayDim != 1 || parameter.m_elementSize != sizeof(buffer) || parameter.m_offset != 0 ||
                (parameter.m_flags & required) != required ||
                (parameter.m_flags & AbiProfile::s_unsupportedParameterFlags) ||
                !(parameter.m_functionFlags & AbiProfile::s_functionNative) ||
                (parameter.m_functionFlags & AbiProfile::s_unsupportedFunctionFlags))
                return PreflightResult::BAD_LAYOUT;

            // 当前参数是可零初始化、可按字节复制且无需析构的标量，只构造本地缓冲区。
            buffer = 0;
            std::memcpy(&buffer, &amount, sizeof(amount));
            return PreflightResult::READY;
        }

        auto failFunctionProbe(const char* reason) -> bool
        {
            LOG_ERROR("FUNCTION_PROBE_FAILED reason=%s processEventCalls=0", reason);
            return false;
        }

        auto runFunctionProbe(const ObjectArray& array, NameToString toString,
            const uintptr_t& player, const ProcessEventLocation& processEvent) -> bool
        {
            ObjectRecord object{};
            NameResult objectName{};
            if (!isLiveInstance(array, player, object) || !decodeName(toString, object.m_header.m_name, objectName))
                return failFunctionProbe("object_identity");
            uintptr_t dispatchEntry = 0;
            if (!readAt(object.m_header.m_vtable, AbiProfile::s_processEventVtableOffset, dispatchEntry) ||
                !dispatchEntry || dispatchEntry != processEvent.m_actorEntry || !processEvent.m_uobjectEntry)
                return failFunctionProbe("process_event_vtable");

            const auto function = findAddHealth(array, toString, object.m_header.m_class);
            FunctionParameter parameter{};
            if (!function || !readFunctionParameter(toString, function, parameter))
                return failFunctionProbe("add_health_metadata");

            LOG_INFO("FUNCTION_PROBE_METADATA function=AddHealth address=0x%" PRIxPTR " owner=UETestCharacter"
                " FunctionFlags=0x%" PRIx32 " NumParms=%u ParmsSize=%u ReturnValueOffset=0x%x"
                " parameter=Amount type=%s ArrayDim=%" PRId32 " ElementSize=%" PRId32
                " ParameterFlags=0x%" PRIx64 " Offset=%" PRId32
                " ProcessEvent=0x%" PRIxPTR " UObjectProcessEvent=0x%" PRIxPTR " slot=%zu"
                " object=0x%" PRIxPTR " name=%s index=%" PRId32 " serial=%" PRId32 " tid=%d",
                function, parameter.m_functionFlags, static_cast<unsigned>(parameter.m_numParms),
                static_cast<unsigned>(parameter.m_parmsSize), static_cast<unsigned>(parameter.m_returnOffset),
                parameter.m_isInt32 ? "FIntProperty" : "unsupported", parameter.m_arrayDim, parameter.m_elementSize,
                parameter.m_flags, parameter.m_offset, dispatchEntry, processEvent.m_uobjectEntry,
                AbiProfile::s_processEventVtableOffset / sizeof(uintptr_t), player, objectName.m_text,
                object.m_header.m_index, object.m_item.m_serial, gettid());

            int32_t buffer = -1;
            if (prepareParameters(parameter, 0, ArgumentType::INT32, 25, buffer) != PreflightResult::BAD_COUNT ||
                prepareParameters(parameter, 2, ArgumentType::INT32, 25, buffer) != PreflightResult::BAD_COUNT ||
                buffer != -1) return failFunctionProbe("negative_count");
            LOG_INFO("FUNCTION_PROBE_REJECT reason=argument_count tested=0,2 expected=1 buffer_unchanged=1");
            if (prepareParameters(parameter, 1, ArgumentType::FLOAT32, 25, buffer) != PreflightResult::BAD_TYPE ||
                buffer != -1) return failFunctionProbe("negative_type");
            LOG_INFO("FUNCTION_PROBE_REJECT reason=argument_type supplied=float32 expected=int32 buffer_unchanged=1");

            if (prepareParameters(parameter, 1, ArgumentType::INT32, 25, buffer) != PreflightResult::READY ||
                buffer != 25) return failFunctionProbe("parameter_buffer");
            // M4 仅输出预检结果，ProcessEvent 地址只作证据。
            LOG_INFO("FUNCTION_PROBE_PASS family=UE4.26 function=AddHealth amount=%" PRId32
                " buffer_size=%zu processEventCalls=0", buffer, sizeof(buffer));
            return true;
        }
#endif
#endif
#ifdef UE4SS_ANDROID_TICK_PROBE
        using ObjectPredicate = auto (*)(const void*) -> bool;
        using AllocateSerial = auto (*)(void*, int32_t) -> int32_t;
#ifndef UE4SS_ANDROID_LUA_PROBE
        using ObjectGetter = auto (*)(const void*) -> void*;
        using ProcessEventFunction = auto (*)(void*, void*, void*) -> void;

        enum class WorldStatus { WAITING, EXECUTING, SUCCESS, FAILURE };

        struct WorldRun
        {
            WorldStatus m_status{ WorldStatus::WAITING };
            unsigned m_calls{ 0 };
            unsigned m_completedChecks{ 0 };
#ifdef UE4SS_ANDROID_BINDING_PROBE
            uintptr_t m_world{ 0 };
#endif
        };
#endif

        struct TickProbe
        {
            ObjectSymbolLocation m_symbols{};
            std::atomic<WorldTickFunction> m_original{ nullptr };
#ifndef UE4SS_ANDROID_LUA_PROBE
            StaticFindObjectFunction m_find{ nullptr };
            std::map<std::pair<int32_t, int32_t>, WorldRun> m_worlds{};
#endif
            uint64_t m_frames{ 0 };
        };

        TickProbe g_tickProbe{};

#ifndef UE4SS_ANDROID_LUA_PROBE
        auto pluginScriptDisabled(void) -> bool
        {
            char value[PROP_VALUE_MAX]{};
            return __system_property_get("debug.ue4ss.disable_plugin_script", value) == 1 && value[0] == '1';
        }

#ifdef UE4SS_ANDROID_HOOK_PROBE
        using NativeFunction = auto (*)(void*, void*, void*) -> void;

        enum class M8Stage
        {
            WAITING_WORLD,
            RUNNING,
            FUNCTION_PASS,
            TICK_RETIRED,
            FAILED,
            PASS
        };

        struct M8HookState
        {
            ObjectArray m_array{};
            StaticFindObjectFunction m_find{ nullptr };
            NameToString m_nameToString{ nullptr };
            uintptr_t m_world{ 0 };
            uintptr_t m_pawn{ 0 };
            uintptr_t m_gameThreadId{ 0 };
            uintptr_t m_frameCounter{ 0 };
            HookId m_tickHook{ 0 };
            HookId m_functionHook{ 0 };
            std::atomic<uint64_t>* m_tickCounter{ nullptr };
            std::atomic<uint64_t>* m_functionCounter{ nullptr };
            std::atomic<WorldTickFunction> m_originalTick{ nullptr };
            std::atomic<NativeFunction> m_originalFunction{ nullptr };
            std::atomic<M8Stage> m_stage{ M8Stage::WAITING_WORLD };
            std::atomic<bool> m_parameterRead{ false };
            std::atomic<int32_t> m_parameterAmount{ 0 };
            uint64_t m_frameCounterAtRetire{ 0 };
            uint64_t m_tickCallsAtRetire{ 0 };
            int32_t m_before{ 0 };
            int32_t m_afterHook{ 0 };
            int32_t m_afterRestore{ 0 };
        };

        M8HookState g_m8HookState{};

        auto m8Fail(const char* reason) -> bool
        {
            g_m8HookState.m_stage.store(M8Stage::FAILED, std::memory_order_release);
            LOG_ERROR("M8_FAILED reason=%s tick_calls=%" PRIu64 " function_calls=%" PRIu64,
                reason,
                g_m8HookState.m_tickCounter ?
                    g_m8HookState.m_tickCounter->load(std::memory_order_relaxed) : 0,
                g_m8HookState.m_functionCounter ?
                    g_m8HookState.m_functionCounter->load(std::memory_order_relaxed) : 0);
            if (g_m8HookState.m_functionHook)
            {
                g_hookEngine.disable(g_m8HookState.m_functionHook);
                g_hookEngine.uninstall(g_m8HookState.m_functionHook);
                g_m8HookState.m_functionHook = 0;
            }
            return false;
        }

        auto retireTickHook(void) -> bool
        {
            const HookId id = g_m8HookState.m_tickHook;
            if (!id) return true;
            if (!g_hookEngine.disable(id)) return m8Fail("tick_disable");
            g_m8HookState.m_tickCallsAtRetire = g_m8HookState.m_tickCounter ?
                g_m8HookState.m_tickCounter->load(std::memory_order_relaxed) : 0;
            if (!g_hookEngine.uninstall(id)) return m8Fail("tick_uninstall");
            g_m8HookState.m_tickHook = 0;
            g_m8HookState.m_stage.store(M8Stage::TICK_RETIRED, std::memory_order_release);
            return true;
        }

        auto invokeAddHealth(const uintptr_t& pawn, const uintptr_t& function,
            const FunctionParameter& parameter, const int32_t& amount) -> bool
        {
            ObjectRecord object{};
            FunctionParameter checked{};
            int32_t buffer = 0;
            uintptr_t dispatch = 0;
            if (!parameter.m_isInt32 || parameter.m_offset != 0 ||
                !readObject(g_m8HookState.m_array, pawn, object) ||
                !readAt(object.m_header.m_vtable, AbiProfile::s_processEventVtableOffset, dispatch) ||
                dispatch != g_tickProbe.m_symbols.m_processEvent.m_actorEntry ||
                prepareParameters(parameter, 1, ArgumentType::INT32, amount, buffer) != PreflightResult::READY)
                return false;
            reinterpret_cast<ProcessEventFunction>(dispatch)(
                reinterpret_cast<void*>(pawn), reinterpret_cast<void*>(function), &buffer);
            return true;
        }

        auto m8FunctionHook(void* object, void* frame, void* result) -> void
        {
            if (g_m8HookState.m_functionCounter)
                ++(*g_m8HookState.m_functionCounter);

            void* locals = nullptr;
            int32_t amount = 0;
            const auto frameAddress = reinterpret_cast<uintptr_t>(frame);
            const auto original = g_m8HookState.m_originalFunction.load(std::memory_order_acquire);
            if (readAt(frameAddress, AbiProfile::s_frameLocals, locals) &&
                locals && readAt(reinterpret_cast<uintptr_t>(locals), 0, amount))
            {
                g_m8HookState.m_parameterRead.store(true, std::memory_order_release);
                g_m8HookState.m_parameterAmount.store(amount, std::memory_order_release);
                LOG_INFO("M8_FUNCTION_HOOK tid=%d count=%" PRIu64 " object=0x%" PRIxPTR
                    " frame=0x%" PRIxPTR " locals=0x%" PRIxPTR " amount=%" PRId32
                    " frame_locals_offset=0x%zx",
                    gettid(),
                    g_m8HookState.m_functionCounter ?
                        g_m8HookState.m_functionCounter->load(std::memory_order_relaxed) : 0,
                    reinterpret_cast<uintptr_t>(object), frameAddress, reinterpret_cast<uintptr_t>(locals),
                    amount, AbiProfile::s_frameLocals);
            }
            else
            {
                LOG_ERROR("M8_FUNCTION_HOOK_PARAMETER_FAILED frame=0x%" PRIxPTR
                    " frame_locals_offset=0x%zx", frameAddress, AbiProfile::s_frameLocals);
            }

            if (original) original(object, frame, result);
        }

        auto runM8FunctionHookTest(const uintptr_t& pawn) -> bool
        {
            const auto& symbols = g_tickProbe.m_symbols;
            auto& state = g_m8HookState;
            ObjectRecord pawnRecord{};
            if (!isLiveInstance(state.m_array, pawn, pawnRecord)) return m8Fail("pawn_invalid");
            const uintptr_t function =
                findAddHealth(state.m_array, state.m_nameToString, pawnRecord.m_header.m_class);
            if (!function) return m8Fail("add_health_function");

            FunctionParameter parameter{};
            if (!readFunctionParameter(state.m_nameToString, function, parameter))
                return m8Fail("add_health_parameter");
            uintptr_t nativeFunction = 0;
            if (!readAt(function, AbiProfile::s_functionFunc, nativeFunction) || !nativeFunction)
                return m8Fail("function_ptr");

            PropertyContext propertyContext{ state.m_array, state.m_find, state.m_nameToString, pawn };
            propertyContext.m_playerFromWorld = true;
            if (!isValid(&propertyContext, pawn) ||
                getMember(&propertyContext, pawn, "TestHealth", &state.m_before) != UE4SS_ANDROID_INT32)
                return m8Fail("before_read");

            HookInstallRequest request;
            request.m_target = nativeFunction;
            request.m_replacement = reinterpret_cast<uintptr_t>(&m8FunctionHook);
            request.m_functionSize = 0xa8;
            request.m_expectedInstruction = 0xd10103ffu;
            request.m_name = "AUETestCharacter::execAddHealth";
            const HookInstallResult installed = g_hookEngine.install(request);
            if (installed.m_failure != HookFailure::NONE)
            {
                LOG_ERROR("M8_FUNCTION_HOOK_INSTALL_FAILED reason=%s target=0x%" PRIxPTR,
                    getHookFailureName(installed.m_failure), nativeFunction);
                return m8Fail("function_hook_install");
            }

            state.m_functionHook = installed.m_id;
            uintptr_t trampoline = 0;
            std::atomic<uint64_t>* counter = nullptr;
            if (!g_hookEngine.getTrampoline(state.m_functionHook, trampoline) ||
                !g_hookEngine.getCallCounter(state.m_functionHook, counter))
                return m8Fail("function_hook_enable");
            state.m_originalFunction.store(reinterpret_cast<NativeFunction>(trampoline), std::memory_order_release);
            state.m_functionCounter = counter;
            if (!g_hookEngine.enable(state.m_functionHook)) return m8Fail("function_hook_enable");

            if (!invokeAddHealth(pawn, function, parameter, -25)) return m8Fail("hooked_call");
            if (getMember(&propertyContext, pawn, "TestHealth", &state.m_afterHook) != UE4SS_ANDROID_INT32)
                return m8Fail("after_hook_read");
            if (!g_hookEngine.disable(state.m_functionHook)) return m8Fail("function_hook_disable");
            if (!g_hookEngine.uninstall(state.m_functionHook)) return m8Fail("function_hook_uninstall");
            state.m_functionHook = 0;
            const uint64_t callsAfterUninstall = counter->load(std::memory_order_relaxed);

            if (!invokeAddHealth(pawn, function, parameter, 5)) return m8Fail("restored_call");
            if (getMember(&propertyContext, pawn, "TestHealth", &state.m_afterRestore) != UE4SS_ANDROID_INT32)
                return m8Fail("after_restore_read");
            const uint64_t callsAfterRestoredCall = counter->load(std::memory_order_relaxed);
            const bool pass = state.m_before == 100 && state.m_afterHook == 75 &&
                state.m_afterRestore == 80 && callsAfterUninstall == 1 && callsAfterRestoredCall == 1 &&
                state.m_parameterRead.load(std::memory_order_acquire) &&
                state.m_parameterAmount.load(std::memory_order_acquire) == -25;
            LOG_INFO("M8_FUNCTION_HOOK_RESULT target=0x%" PRIxPTR " calls=%" PRIu64
                " calls_after_restore=%" PRIu64 " before=%" PRId32 " hooked_after=%" PRId32
                " restored_after=%" PRId32 " parameter=%" PRId32 " result=%d",
                nativeFunction, callsAfterUninstall, callsAfterRestoredCall, state.m_before,
                state.m_afterHook, state.m_afterRestore,
                state.m_parameterAmount.load(std::memory_order_acquire), pass);
            if (!pass) return m8Fail("function_hook_result");
            state.m_stage.store(M8Stage::FUNCTION_PASS, std::memory_order_release);
            return true;
        }

        auto m8Monitor(void*) -> void*
        {
            usleep(1500000);
            const uint64_t tickCalls = g_m8HookState.m_tickCounter ?
                g_m8HookState.m_tickCounter->load(std::memory_order_relaxed) : 0;
            const uint64_t functionCalls = g_m8HookState.m_functionCounter ?
                g_m8HookState.m_functionCounter->load(std::memory_order_relaxed) : 0;
            const uint64_t frameCounter = __atomic_load_n(
                reinterpret_cast<const uint64_t*>(g_m8HookState.m_frameCounter), __ATOMIC_RELAXED);
            const bool tickStopped = tickCalls == g_m8HookState.m_tickCallsAtRetire;
            const bool functionStopped = functionCalls == 1;
            const bool gameAdvanced = frameCounter > g_m8HookState.m_frameCounterAtRetire;
            LOG_INFO("M8_TICK_RESTORED frame_before=%" PRIu64 " frame_after=%" PRIu64
                " game_advanced=%d tick_calls=%" PRIu64 " tick_stopped=%d"
                " function_calls=%" PRIu64 " function_stopped=%d",
                g_m8HookState.m_frameCounterAtRetire, frameCounter, gameAdvanced,
                tickCalls, tickStopped, functionCalls, functionStopped);
            if (tickStopped && functionStopped && gameAdvanced)
            {
                g_m8HookState.m_stage.store(M8Stage::PASS, std::memory_order_release);
                LOG_INFO("M8_PASS tick_hook=1 function_hook=1 parameter_hook=1 uninstall_restore=1"
                    " frame_advanced=1");
            }
            else
            {
                m8Fail("post_uninstall_behavior");
            }
            return nullptr;
        }

        auto tryRunM8Tests(void* world) -> void
        {
            auto& state = g_m8HookState;
            M8Stage expected = M8Stage::WAITING_WORLD;
            if (!state.m_stage.compare_exchange_strong(expected, M8Stage::RUNNING)) return;

            state.m_world = reinterpret_cast<uintptr_t>(world);
            const auto& tick = g_tickProbe.m_symbols.m_worldTick;
            if (!reinterpret_cast<ObjectPredicate>(tick.m_hasBegunPlay)(world))
            {
                state.m_stage.store(M8Stage::WAITING_WORLD);
                return;
            }

            const auto controller = reinterpret_cast<ObjectGetter>(tick.m_getController)(world);
            if (!controller)
            {
                state.m_stage.store(M8Stage::WAITING_WORLD);
                return;
            }

            const auto controllerAddress = reinterpret_cast<uintptr_t>(controller);
            ObjectRecord controllerRecord{};
            uintptr_t pawn = 0;
            const auto getWorld = reinterpret_cast<ObjectGetter>(tick.m_actorGetWorld);
            if (!isLiveInstance(state.m_array, controllerAddress, controllerRecord) ||
                !readAt(controllerAddress, AbiProfile::s_controllerPawn, pawn))
            {
                m8Fail("controller_invalid");
                return;
            }
            if (!reinterpret_cast<ObjectPredicate>(tick.m_isLocalController)(controller) ||
                getWorld(controller) != world || !pawn)
            {
                state.m_stage.store(M8Stage::WAITING_WORLD);
                return;
            }

            ObjectRecord pawnRecord{};
            uintptr_t pawnController = 0;
            uint8_t beginPlay = 0;
            if (!isLiveInstance(state.m_array, pawn, pawnRecord) ||
                !readAt(pawn, AbiProfile::s_pawnController, pawnController) ||
                !readAt(pawn, AbiProfile::s_actorBeginPlay, beginPlay))
            {
                m8Fail("pawn_read");
                return;
            }
            if (pawnController != controllerAddress || getWorld(reinterpret_cast<void*>(pawn)) != world ||
                (beginPlay & 0x60) != 0x40)
            {
                state.m_stage.store(M8Stage::WAITING_WORLD);
                return;
            }

            state.m_pawn = pawn;
            LOG_INFO("M8_WORLD_READY world=0x%" PRIxPTR " controller=0x%" PRIxPTR
                " pawn=0x%" PRIxPTR " tid=%d", state.m_world, controllerAddress, pawn, gettid());
            if (!runM8FunctionHookTest(pawn))
            {
                retireTickHook();
                return;
            }

            state.m_frameCounterAtRetire = __atomic_load_n(
                reinterpret_cast<const uint64_t*>(state.m_frameCounter), __ATOMIC_RELAXED);
            if (!retireTickHook()) return;
            pthread_t worker{};
            if (pthread_create(&worker, nullptr, m8Monitor, nullptr) != 0)
            {
                m8Fail("monitor_thread");
                return;
            }
            pthread_detach(worker);
        }

        auto m8TickHook(void* world, int32_t tickType, float deltaSeconds) -> void
        {
            const auto original = g_m8HookState.m_originalTick.load(std::memory_order_acquire);
            if (original) original(world, tickType, deltaSeconds);
            if (!g_m8HookState.m_tickCounter) return;
            const uint64_t callCount = ++(*g_m8HookState.m_tickCounter);
            const auto expectedTid = *reinterpret_cast<const uint32_t*>(g_m8HookState.m_gameThreadId);
            const bool gameThread = expectedTid != 0 && static_cast<uint32_t>(gettid()) == expectedTid;
            if (callCount <= 3)
            {
                LOG_INFO("M8_TICK_HOOK tid=%d count=%" PRIu64 " world=0x%" PRIxPTR
                    " tick_type=%" PRId32 " delta=%.6f game_thread=%d",
                    gettid(), callCount, reinterpret_cast<uintptr_t>(world), tickType, deltaSeconds, gameThread);
            }
            if (!gameThread || !world) return;
            ObjectArray array{};
            if (!readArray(g_tickProbe.m_symbols.m_objectArray + AbiProfile::s_objectArrayOffset, array)) return;
            g_m8HookState.m_array = array;
            tryRunM8Tests(world);
        }
#endif

#ifndef UE4SS_ANDROID_BINDING_PROBE
        auto healthFailure(const char* reason, const WorldRun& run) -> bool
        {
            LOG_ERROR("M5_FAILED reason=%s CALL_FUNCTION_COUNT=%u pass=0", reason, run.m_calls);
            return false;
        }

        auto runWorldHealth(const ObjectArray& array, const uintptr_t& pawn, WorldRun& run) -> bool
        {
            const auto& symbols = g_tickProbe.m_symbols;
            const auto name = reinterpret_cast<NameToString>(symbols.m_nameToString);
            PropertyContext context{ array, g_tickProbe.m_find, name, pawn };
            context.m_playerFromWorld = true;
            const auto object = findFirstOf(&context, "UETestCharacter");
            LOG_INFO("M5_STEP api=findFirstOf source=zygisk object=0x%" PRIx64 " calls=%u", object, context.m_findCalls);
            if (!object || !isValid(&context, object)) return healthFailure("object", run);

            int32_t before = 0;
            const auto beforeStatus = getMember(&context, object, "TestHealth", &before);
            LOG_INFO("M5_STEP api=getMember phase=before source=zygisk value=%" PRId32 " calls=%u",
                before, context.m_memberCalls);
            if (beforeStatus != UE4SS_ANDROID_INT32 || before != 100) return healthFailure("before_value", run);

            ObjectRecord record{};
            uintptr_t dispatch = 0;
            if (!readObject(array, pawn, record) ||
                !readAt(record.m_header.m_vtable, AbiProfile::s_processEventVtableOffset, dispatch) ||
                dispatch != symbols.m_processEvent.m_actorEntry)
                return healthFailure("process_event_slot", run);
            const auto function = findAddHealth(array, name, record.m_header.m_class);
            FunctionParameter parameter{};
            int32_t buffer = 0;
            if (!function || !readFunctionParameter(name, function, parameter) ||
                prepareParameters(parameter, 1, ArgumentType::INT32, 25, buffer) != PreflightResult::READY ||
                !pluginScriptDisabled())
                return healthFailure("preflight", run);

            ++run.m_calls;
            LOG_INFO("M5_STEP api=callFunction source=zygisk function=AddHealth amount=%" PRId32
                " function_object=0x%" PRIxPTR " ProcessEvent=0x%" PRIxPTR " CALL_FUNCTION_COUNT=%u",
                buffer, function, dispatch, run.m_calls);
            reinterpret_cast<ProcessEventFunction>(dispatch)(reinterpret_cast<void*>(pawn),
                reinterpret_cast<void*>(function), &buffer);

            int32_t after = 0;
            const auto afterStatus = getMember(&context, object, "TestHealth", &after);
            LOG_INFO("M5_STEP api=getMember phase=after source=zygisk value=%" PRId32 " calls=%u",
                after, context.m_memberCalls);
            const bool pass = afterStatus == UE4SS_ANDROID_INT32 && after == 125 && run.m_calls == 1;
            LOG_INFO("M5_RESULT before=%" PRId32 " after=%" PRId32 " CALL_FUNCTION_COUNT=%u pass=%d",
                before, after, run.m_calls, pass);
            return pass;
        }
#endif
#endif

#ifdef UE4SS_ANDROID_BINDING_PROBE
        enum class HandleKind { OBJECT, CLASS, FUNCTION };

        struct ObjectHandle
        {
            UE4SSAndroidObject m_token{ 0 };
            uintptr_t m_address{ 0 };
            int32_t m_index{ -1 };
            int32_t m_serial{ 0 };
            uintptr_t m_class{ 0 };
            HandleKind m_kind{ HandleKind::OBJECT };
        };

        struct BindingRun
        {
            PropertyContext m_reflection;
            WorldRun& m_run;
            uintptr_t m_world{ 0 };
            int32_t m_worldIndex{ -1 };
            int32_t m_worldSerial{ 0 };
            uint32_t m_tid{ 0 };
            uint64_t m_id{ 0 };
            ObjectHandle m_handles[3]{};
            UE4SSAndroidObject m_function{ 0 };
            int32_t m_before{ 0 };
            int32_t m_after{ 0 };
            bool m_printedPass{ false };
#ifdef UE4SS_ANDROID_MOD_RUNTIME
            const ModSource* m_mod{ nullptr };
#endif
        };

        UE4SSAndroidRunBindingsV2 g_runBindings{ nullptr };
        uint64_t g_executionId{ 0 };
        UE4SSAndroidObject g_nextHandle{ 0 };

        auto bindingLog(const BindingRun& context, const char* api, const char* status, const int64_t& value) -> void
        {
            LOG_INFO("M7_CALLBACK source=zygisk pid=%d tid=%d world=0x%" PRIxPTR " world_index=%" PRId32
                " world_serial=%" PRId32 " exec=%" PRIu64 " api=%s status=%s value=%" PRId64,
                getpid(), gettid(), context.m_world, context.m_worldIndex, context.m_worldSerial, context.m_id,
                api, status, value);
        }

        auto validateWorld(const BindingRun& context) -> uint32_t
        {
            const auto& tick = g_tickProbe.m_symbols.m_worldTick;
            if (static_cast<uint32_t>(gettid()) != context.m_tid ||
                __atomic_load_n(reinterpret_cast<const uint32_t*>(tick.m_gameThreadId), __ATOMIC_RELAXED) != context.m_tid)
                return UE4SS_ANDROID_WRONG_THREAD;
            ObjectRecord world{};
            if (!isLiveInstance(context.m_reflection.m_array, context.m_world, world) ||
                world.m_header.m_index != context.m_worldIndex || world.m_item.m_serial != context.m_worldSerial)
                return UE4SS_ANDROID_INVALID_OBJECT;
            return UE4SS_ANDROID_VOID;
        }

        auto issueHandle(BindingRun& context, const uintptr_t& address, const HandleKind& kind) -> UE4SSAndroidObject
        {
            ObjectRecord record{};
            if (!readObject(context.m_reflection.m_array, address, record)) return 0;
            const size_t slot = static_cast<size_t>(kind);
            auto& handle = context.m_handles[slot];
            if (handle.m_token && handle.m_address == address && handle.m_index == record.m_header.m_index &&
                handle.m_serial == record.m_item.m_serial && handle.m_class == record.m_header.m_class)
                return handle.m_token;
            handle = { ++g_nextHandle, address, record.m_header.m_index, record.m_item.m_serial,
                record.m_header.m_class, kind };
            const char* names[]{ "UObject", "UClass", "UFunction" };
            LOG_INFO("M7_HANDLE pid=%d tid=%d world=0x%" PRIxPTR " exec=%" PRIu64
                " kind=%s token=%" PRIu64 " address=0x%" PRIxPTR " class=0x%" PRIxPTR
                " outer=0x%" PRIxPTR " flags=0x%" PRIx32 " index=%" PRId32 " serial=%" PRId32,
                getpid(), gettid(), context.m_world, context.m_id, names[slot], handle.m_token, address,
                handle.m_class, record.m_header.m_outer, record.m_header.m_flags, handle.m_index, handle.m_serial);
            return handle.m_token;
        }

        auto resolveHandle(const BindingRun& context, const UE4SSAndroidObject& token,
            const ObjectHandle*& handle) -> uint32_t
        {
            const auto status = validateWorld(context);
            if (status != UE4SS_ANDROID_VOID) return status;
            for (const auto& candidate : context.m_handles)
            {
                if (!token || candidate.m_token != token) continue;
                ObjectRecord current{};
                if (!readObject(context.m_reflection.m_array, candidate.m_address, current) ||
                    current.m_header.m_index != candidate.m_index || current.m_item.m_serial != candidate.m_serial ||
                    current.m_header.m_class != candidate.m_class)
                    return UE4SS_ANDROID_INVALID_OBJECT;
                if (candidate.m_kind == HandleKind::OBJECT)
                {
                    const auto getWorld = reinterpret_cast<ObjectGetter>(g_tickProbe.m_symbols.m_worldTick.m_actorGetWorld);
                    if (candidate.m_address != context.m_reflection.m_player ||
                        (current.m_header.m_flags & (AbiProfile::s_defaultObject | AbiProfile::s_archetype)) ||
                        reinterpret_cast<uintptr_t>(getWorld(reinterpret_cast<void*>(candidate.m_address))) != context.m_world)
                        return UE4SS_ANDROID_INVALID_OBJECT;
                }
                handle = &candidate;
                return UE4SS_ANDROID_VOID;
            }
            return UE4SS_ANDROID_INVALID_OBJECT;
        }

        auto bindingFind(void* opaque, const char* name) -> UE4SSAndroidObject
        {
            auto& context = *static_cast<BindingRun*>(opaque);
            const auto status = validateWorld(context);
            UE4SSAndroidObject handle = 0;
            if (status == UE4SS_ANDROID_VOID && name)
            {
                if (!strcasecmp(name, "UETestCharacter") || !strcasecmp(name, "Pawn") ||
                    !strcasecmp(name, "CurrentPawn"))
                    handle = issueHandle(context, findFirstOf(&context.m_reflection, "UETestCharacter"), HandleKind::OBJECT);
                else if (name[0] == '/')
                {
                    // 完整路径只解析本轮 Pawn、它的类及已确认的 AddHealth。
                    char16_t path[512]{};
                    const size_t length = strnlen(name, sizeof(path) / sizeof(*path));
                    if (length < sizeof(path) / sizeof(*path))
                    {
                        for (size_t index = 0; index < length; ++index)
                            path[index] = static_cast<unsigned char>(name[index]);
                        const auto found = reinterpret_cast<uintptr_t>(
                            context.m_reflection.m_findObject(nullptr, nullptr, path, false));
                        const auto pawn = context.m_reflection.m_player;
                        ObjectRecord record{};
                        if (found && found == pawn)
                            handle = issueHandle(context, pawn, HandleKind::OBJECT);
                        else if (found && readObject(context.m_reflection.m_array, pawn, record))
                        {
                            if (found == record.m_header.m_class ||
                                !strcmp(name, "/Script/UETest4_26_1.UETestCharacter"))
                                handle = issueHandle(context, found, HandleKind::CLASS);
                            else if (found == findAddHealth(context.m_reflection.m_array,
                                context.m_reflection.m_toString, record.m_header.m_class))
                                handle = issueHandle(context, found, HandleKind::FUNCTION);
                        }
                    }
                }
            }
            bindingLog(context, "findFirstOf", handle ? "ok" :
                (status == UE4SS_ANDROID_WRONG_THREAD ? "wrong_thread" : "invalid_object"), handle);
            return handle;
        }

        auto bindingValid(void* opaque, const UE4SSAndroidObject token) -> uint32_t
        {
            auto& context = *static_cast<BindingRun*>(opaque);
            const ObjectHandle* handle = nullptr;
            const auto status = resolveHandle(context, token, handle);
            bindingLog(context, "isValid", status == UE4SS_ANDROID_VOID ? "ok" :
                (status == UE4SS_ANDROID_WRONG_THREAD ? "wrong_thread" : "invalid_object"), token);
            return status == UE4SS_ANDROID_VOID;
        }

        auto bindingMember(void* opaque, const UE4SSAndroidObject token, const char* name, int32_t* value) -> uint32_t
        {
            auto& context = *static_cast<BindingRun*>(opaque);
            const ObjectHandle* handle = nullptr;
            const auto status = resolveHandle(context, token, handle);
            if (status != UE4SS_ANDROID_VOID || handle->m_kind != HandleKind::OBJECT)
            {
                bindingLog(context, "getMember", status == UE4SS_ANDROID_WRONG_THREAD ? "wrong_thread" :
                    "invalid_object", token);
                return status == UE4SS_ANDROID_VOID ? UE4SS_ANDROID_INVALID_OBJECT : status;
            }
            if (name && !strcmp(name, "AddHealth"))
            {
                const auto function = findAddHealth(context.m_reflection.m_array, context.m_reflection.m_toString,
                    handle->m_class);
                context.m_function = issueHandle(context, function, HandleKind::FUNCTION);
                bindingLog(context, "getMember", context.m_function ? "function" : "reflection_error", context.m_function);
                return context.m_function ? UE4SS_ANDROID_FUNCTION : UE4SS_ANDROID_UNSUPPORTED;
            }
            const auto result = getMember(&context.m_reflection, handle->m_address, name, value);
            if (result == UE4SS_ANDROID_INT32)
            {
                if (!context.m_run.m_calls) context.m_before = *value;
                else context.m_after = *value;
                bindingLog(context, "getMember", "ok", *value);
            }
            else bindingLog(context, "getMember", "reflection_error", 0);
            return result;
        }

        auto bindingCall(void* opaque, const UE4SSAndroidObject token, const char* name, const int32_t* arguments,
            const uint32_t count, int32_t*) -> uint32_t
        {
            auto& context = *static_cast<BindingRun*>(opaque);
            const ObjectHandle* object = nullptr;
            const ObjectHandle* function = nullptr;
            const auto status = resolveHandle(context, token, object);
            if (status != UE4SS_ANDROID_VOID || object->m_kind != HandleKind::OBJECT)
            {
                bindingLog(context, "callFunction", status == UE4SS_ANDROID_WRONG_THREAD ? "wrong_thread" :
                    "invalid_object", token);
                return status == UE4SS_ANDROID_VOID ? UE4SS_ANDROID_INVALID_OBJECT : status;
            }
            if (!name || strcmp(name, "AddHealth")) return UE4SS_ANDROID_MISSING;
            if (!arguments || count != 1) return UE4SS_ANDROID_BAD_ARGUMENT_COUNT;

            FunctionParameter parameter{};
            int32_t buffer = 0;
            ObjectRecord record{};
            uintptr_t dispatch = 0;
            if (!g_writePathEnabled || context.m_run.m_calls || context.m_before != 100 ||
                arguments[0] != 25 || !pluginScriptDisabled() ||
                resolveHandle(context, context.m_function, function) != UE4SS_ANDROID_VOID ||
                function->m_kind != HandleKind::FUNCTION ||
                !readObject(context.m_reflection.m_array, object->m_address, record) ||
                !readAt(record.m_header.m_vtable, AbiProfile::s_processEventVtableOffset, dispatch) ||
                dispatch != g_tickProbe.m_symbols.m_processEvent.m_actorEntry ||
                !readFunctionParameter(context.m_reflection.m_toString, function->m_address, parameter) ||
                prepareParameters(parameter, count, ArgumentType::INT32, arguments[0], buffer) != PreflightResult::READY)
            {
                bindingLog(context, "callFunction", "reflection_error", 0);
                return UE4SS_ANDROID_UNSUPPORTED;
            }
            ++context.m_run.m_calls;
            bindingLog(context, "callFunction", "ok", buffer);
            reinterpret_cast<ProcessEventFunction>(dispatch)(reinterpret_cast<void*>(object->m_address),
                reinterpret_cast<void*>(function->m_address), &buffer);
            return UE4SS_ANDROID_VOID;
        }

        auto bindingPrint(void* opaque, const char* message) -> void
        {
            auto& context = *static_cast<BindingRun*>(opaque);
            if (!strcmp(message, "HealthCheck PASS")) context.m_printedPass = true;
#ifdef UE4SS_ANDROID_MOD_RUNTIME
            if (context.m_mod)
            {
                LOG_INFO("M9_MOD_PRINT mod=%s world=0x%" PRIxPTR " %s",
                    context.m_mod->m_name.c_str(), context.m_world, message);
                return;
            }
#endif
            LOG_INFO("M7_LUA_PRINT pid=%d tid=%d world=0x%" PRIxPTR " exec=%" PRIu64 " %s",
                getpid(), gettid(), context.m_world, context.m_id, message);
        }

        auto failWorldBindings(WorldRun& run, const int32_t& worldIndex, const int32_t& serial,
            const char* reason) -> void
        {
            run.m_status = WorldStatus::FAILURE;
            LOG_ERROR("M7_FAILED reason=%s pid=%d tid=%d world=0x%" PRIxPTR
                " world_index=%" PRId32 " world_serial=%" PRId32,
                reason, getpid(), gettid(), run.m_world, worldIndex, serial);
        }

        auto checkWaitingBindingWorlds(const ObjectArray& array) -> void
        {
            // 换图后旧 World 可能不再收到 Tick，用槽位和序列号判定等待中的 World 是否还有效。
            for (auto& entry : g_tickProbe.m_worlds)
            {
                auto& run = entry.second;
                if (run.m_status != WorldStatus::WAITING) continue;
                const auto& identity = entry.first;
                ObjectRecord world{};
                if (!isLiveInstance(array, run.m_world, world) || world.m_header.m_index != identity.first ||
                    world.m_item.m_serial != identity.second)
                    failWorldBindings(run, identity.first, identity.second, "invalid_world");
            }
        }

#ifdef UE4SS_ANDROID_MOD_RUNTIME
        struct RunningMod
        {
            BindingRun m_binding;
            void* m_session{ nullptr };
        };

        struct ModRuntime
        {
            ModConfig m_config;
            UE4SSAndroidModEntry m_entry{ nullptr };
            ObjectArray m_array{};
            std::list<RunningMod> m_running;
            uintptr_t m_world{ 0 };
            uintptr_t m_pawn{ 0 };
            uint32_t m_tid{ 0 };
            unsigned m_ticks{ 0 };
            HookId m_execHook{ 0 };
            using Exec = auto (*)(void*, void*, void*) -> void;
            std::atomic<Exec> m_originalExec{ nullptr };
            std::array<int32_t, 32> m_healthEvents{};
            size_t m_healthCount{ 0 };
            bool m_overflow{ false };
        };

        ModRuntime g_modRuntime;

        auto onModExecHealth(void* object, void* frame, void* result) -> void
        {
            auto& runtime = g_modRuntime;
            const auto gameTid = __atomic_load_n(
                reinterpret_cast<const uint32_t*>(g_tickProbe.m_symbols.m_worldTick.m_gameThreadId), __ATOMIC_RELAXED);
            if (static_cast<uint32_t>(gettid()) == gameTid && runtime.m_tid == gameTid &&
                runtime.m_pawn == reinterpret_cast<uintptr_t>(object))
            {
                uintptr_t locals = 0;
                int32_t amount = 0;
                if (readAt(reinterpret_cast<uintptr_t>(frame), AbiProfile::s_frameLocals, locals) &&
                    readAt(locals, 0, amount))
                {
                    // 由后续 Tick 分发，避免 AddHealth 从 Lua 调用时重入同一状态。
                    if (runtime.m_healthCount < runtime.m_healthEvents.size())
                        runtime.m_healthEvents[runtime.m_healthCount++] = amount;
                    else runtime.m_overflow = true;
                }
                else LOG_ERROR("M9_HOOK_ERROR target=execAddHealth reason=parameter_read");
            }
            runtime.m_originalExec.load(std::memory_order_acquire)(object, frame, result);
        }

        auto prepareModHook(void* opaque, uint32_t target) -> uint32_t
        {
            auto& runtime = g_modRuntime;
            auto& context = *static_cast<BindingRun*>(opaque);
            if (validateWorld(context) != UE4SS_ANDROID_VOID) return 0;
            if (target == UE4SS_MOD_TICK) return 1;
            if (target != UE4SS_MOD_ADD_HEALTH) return 0;
            if (!g_writePathEnabled)
            {
                LOG_ERROR("M9_HOOK_ERROR target=execAddHealth reason=write_path_disabled");
                return 0;
            }
            if (runtime.m_execHook) return 1;

            ObjectRecord pawn{};
            if (!isLiveInstance(runtime.m_array, runtime.m_pawn, pawn)) return 0;
            const auto function = findAddHealth(runtime.m_array, context.m_reflection.m_toString, pawn.m_header.m_class);
            FunctionParameter parameter{};
            uintptr_t address = 0;
            if (!function || !readFunctionParameter(context.m_reflection.m_toString, function, parameter) ||
                !readAt(function, AbiProfile::s_functionFunc, address)) return 0;
            const HookInstallRequest request{ address, reinterpret_cast<uintptr_t>(&onModExecHealth),
                0xa8, 0xd10103ffu, "AUETestCharacter::execAddHealth" };
            const auto installed = g_hookEngine.install(request);
            if (installed.m_failure != HookFailure::NONE)
            {
                LOG_ERROR("M9_HOOK_ERROR target=execAddHealth reason=%s", getHookFailureName(installed.m_failure));
                return 0;
            }
            uintptr_t trampoline = 0;
            if (g_hookEngine.getTrampoline(installed.m_id, trampoline))
            {
                runtime.m_originalExec.store(reinterpret_cast<ModRuntime::Exec>(trampoline), std::memory_order_release);
                if (g_hookEngine.enable(installed.m_id))
                {
                    runtime.m_execHook = installed.m_id;
                    return 1;
                }
            }
            g_hookEngine.uninstall(installed.m_id);
            return 0;
        }

        auto runModOperation(RunningMod& mod, const uint32_t& op, const int32_t& argument = 0,
            const float& delta = 0) -> bool
        {
            auto& binding = mod.m_binding;
            const auto& source = *binding.m_mod;
            const UE4SSAndroidBindingHostV2 host{ sizeof(host), binding.m_tid,
                { &binding, bindingFind, bindingValid, bindingMember, bindingCall }, bindingPrint };
            const auto chunk = op == UE4SS_MOD_START ? "@" + source.m_path : std::string{};
            const UE4SSAndroidModRequest request{ sizeof(request), op, &mod.m_session, &host,
                source.m_script.data(), source.m_script.size(), chunk.c_str(), prepareModHook, argument, delta };
            UE4SSAndroidBindingResultV2 result{};
            if (g_modRuntime.m_entry(&request, &result)) return true;
            LOG_ERROR("M9_MOD_ERROR mod=%s path=%s operation=%u status=%u lua_status=%d message=%s",
                source.m_name.c_str(), source.m_path.c_str(), op, result.status, result.lua_status, result.message);
            return false;
        }

        auto stopMods(const char* reason) -> void
        {
            auto& runtime = g_modRuntime;
            for (auto item = runtime.m_running.rbegin(); item != runtime.m_running.rend(); ++item)
            {
                if (runModOperation(*item, UE4SS_MOD_STOP))
                    LOG_INFO("M9_MOD_UNLOAD mod=%s reason=%s ticks=%u",
                        item->m_binding.m_mod->m_name.c_str(), reason, runtime.m_ticks);
            }
            runtime.m_running.clear();
            if (runtime.m_execHook)
            {
                if (g_hookEngine.uninstall(runtime.m_execHook)) runtime.m_execHook = 0;
                else LOG_ERROR("M9_HOOK_ERROR target=execAddHealth reason=uninstall_failed");
            }
            runtime.m_world = 0;
            runtime.m_pawn = 0;
            runtime.m_healthCount = 0;
            runtime.m_overflow = false;
        }

        auto notifyMods(const uint32_t& op, const int32_t& argument, const float& delta) -> void
        {
            auto& mods = g_modRuntime.m_running;
            for (auto item = mods.begin(); item != mods.end();)
            {
                if (runModOperation(*item, op, argument, delta))
                {
                    ++item;
                    continue;
                }
                if (runModOperation(*item, UE4SS_MOD_STOP))
                    LOG_INFO("M9_MOD_UNLOAD mod=%s reason=callback_error", item->m_binding.m_mod->m_name.c_str());
                item = mods.erase(item);
            }
        }

        auto tickMods(const uintptr_t& world, const int32_t& tickType, const float& delta) -> void
        {
            auto& runtime = g_modRuntime;
            if (!runtime.m_world) return;
            const auto& symbols = g_tickProbe.m_symbols;
            if (!readArray(symbols.m_objectArray + AbiProfile::s_objectArrayOffset, runtime.m_array)) return;
            if (!pluginScriptDisabled() || runtime.m_running.empty() ||
                validateWorld(runtime.m_running.front().m_binding) != UE4SS_ANDROID_VOID)
            {
                stopMods("world_invalid_or_disabled");
                return;
            }
            if (runtime.m_world != world) return;

            const auto pending = runtime.m_healthEvents;
            const auto count = runtime.m_healthCount;
            runtime.m_healthCount = 0;
            if (runtime.m_overflow)
            {
                LOG_ERROR("M9_HOOK_ERROR target=execAddHealth reason=event_queue_full");
                runtime.m_overflow = false;
            }
            for (size_t index = 0; index < count; ++index)
                notifyMods(UE4SS_MOD_ADD_HEALTH, pending[index], 0);
            notifyMods(UE4SS_MOD_TICK, tickType, delta);
            ++runtime.m_ticks;
            if (runtime.m_running.empty() ||
                (runtime.m_config.m_unloadAfterTicks && runtime.m_ticks >= runtime.m_config.m_unloadAfterTicks))
                stopMods(runtime.m_running.empty() ? "all_mods_stopped" : "configured_tick_limit");
        }

        auto startMods(const ObjectArray& array, const uintptr_t& world, const uintptr_t& pawn,
            const int32_t& worldIndex, const int32_t& serial, const uint32_t& tid, WorldRun& run) -> bool
        {
            auto& runtime = g_modRuntime;
            const auto& symbols = g_tickProbe.m_symbols;
            runtime.m_array = array;
            runtime.m_world = world;
            runtime.m_pawn = pawn;
            runtime.m_tid = tid;
            runtime.m_ticks = 0;

            for (const auto& source : runtime.m_config.m_mods)
            {
                runtime.m_running.push_back({ { { runtime.m_array, g_tickProbe.m_find,
                    reinterpret_cast<NameToString>(symbols.m_nameToString), pawn },
                    run, world, worldIndex, serial, tid, ++g_executionId } });
                auto& mod = runtime.m_running.back();
                mod.m_binding.m_reflection.m_playerFromWorld = true;
                mod.m_binding.m_mod = &source;
                LOG_INFO("M9_MOD_START mod=%s path=%s pid=%d tid=%u world=0x%" PRIxPTR " exec=%" PRIu64,
                    source.m_name.c_str(), source.m_path.c_str(), getpid(), tid, world, mod.m_binding.m_id);
                const bool ready = runModOperation(mod, UE4SS_MOD_START);
                if (source.m_name == "HealthCheck")
                {
                    const auto& binding = mod.m_binding;
                    const bool pass = ready && binding.m_printedPass && binding.m_before == 100 &&
                        binding.m_after == 125 && run.m_calls == 1;
                    LOG_INFO("M9_HEALTHCHECK world=0x%" PRIxPTR " exec=%" PRIu64
                        " before=%d after=%d CALL_FUNCTION_COUNT=%u pass=%d",
                        world, binding.m_id, binding.m_before, binding.m_after, run.m_calls, pass);
                }
                if (ready) LOG_INFO("M9_MOD_READY mod=%s", source.m_name.c_str());
                else
                {
                    if (mod.m_session) runModOperation(mod, UE4SS_MOD_STOP);
                    runtime.m_running.pop_back();
                }
            }
            if (!runtime.m_running.empty()) return true;
            stopMods("startup_failed");
            return false;
        }
#else
        auto runWorldBindings(const ObjectArray& array, const uintptr_t& world, const uintptr_t& pawn,
            const int32_t& worldIndex, const int32_t& serial, const uint32_t& tid, WorldRun& run) -> bool
        {
            const auto& symbols = g_tickProbe.m_symbols;
            BindingRun context{ { array, g_tickProbe.m_find, reinterpret_cast<NameToString>(symbols.m_nameToString),
                pawn }, run, world, worldIndex, serial, tid, ++g_executionId };
            context.m_reflection.m_playerFromWorld = true;
            const UE4SSAndroidBindingHostV2 host{ sizeof(host), tid,
                { &context, bindingFind, bindingValid, bindingMember, bindingCall }, bindingPrint };
            UE4SSAndroidBindingResultV2 result{};
            LOG_INFO("M7_SCRIPT_START source=zygisk pid=%d tid=%u world=0x%" PRIxPTR
                " world_index=%" PRId32 " world_serial=%" PRId32 " exec=%" PRIu64 " sha256=%s plugin_script_disabled=1",
                getpid(), tid, world, worldIndex, serial, context.m_id, g_healthcheckSha256);
            const auto rc = g_runBindings(&host, reinterpret_cast<const char*>(g_healthcheckScript),
                sizeof(g_healthcheckScript), "@HealthCheck/Scripts/main.lua", &result);
            const bool pass = rc == 1 && context.m_printedPass && context.m_before == 100 &&
                context.m_after == 125 && run.m_calls == 1;
            LOG_INFO("M7_RESULT pid=%d tid=%u world=0x%" PRIxPTR " exec=%" PRIu64 " rc=%d status=%u lua_status=%d"
                " before=%" PRId32 " after=%" PRId32 " CALL_FUNCTION_COUNT=%u pass=%d message=%s",
                getpid(), tid, world, context.m_id, rc, result.status, result.lua_status,
                context.m_before, context.m_after, run.m_calls, pass, result.message);
            return pass;
        }
#endif
#endif

        auto onWorldTick(void* world, int32_t tickType, float delta) -> void
        {
            g_tickProbe.m_original.load(std::memory_order_acquire)(world, tickType, delta);
            const auto& symbols = g_tickProbe.m_symbols;
            const auto& tick = symbols.m_worldTick;
            const auto tid = static_cast<uint32_t>(gettid());
            // 线程号在 Tick 安装前由引擎初始化，由已校验的数据符号读取。
            const auto gameTid = __atomic_load_n(reinterpret_cast<const uint32_t*>(tick.m_gameThreadId),
                __ATOMIC_RELAXED);
            if (!gameTid || tid != gameTid || !world) return;

#ifdef UE4SS_ANDROID_MOD_RUNTIME
            tickMods(reinterpret_cast<uintptr_t>(world), tickType, delta);
#endif
            const auto frame = ++g_tickProbe.m_frames;
#ifndef UE4SS_ANDROID_LUA_PROBE
            if (frame <= 3 || frame % 120 == 0)
                LOG_INFO("M5_WORLD_TICK frame=%" PRIu64 " world=%p tid=%u GGameThreadId=%u after_original=1",
                    frame, world, tid, gameTid);
            // 每十帧检查一次对象映射和就绪条件，避免在游戏线程上逐帧解析 maps。
            if (frame % 10 != 0 || !pluginScriptDisabled()) return;
#else
            if (frame % 10 != 0) return;
#endif

            const auto worldAddress = reinterpret_cast<uintptr_t>(world);
            ObjectArray array{};
            ObjectRecord worldRecord{};
            if (!readArray(symbols.m_objectArray + AbiProfile::s_objectArrayOffset, array)) return;
#ifdef UE4SS_ANDROID_BINDING_PROBE
            checkWaitingBindingWorlds(array);
#endif
            if (!isLiveInstance(array, worldAddress, worldRecord) ||
                !reinterpret_cast<ObjectPredicate>(tick.m_hasBegunPlay)(world)) return;
            const auto worldIndex = worldRecord.m_header.m_index;
            auto serial = worldRecord.m_item.m_serial;
            if (!serial)
            {
                // 由引擎分配弱对象序列号，保证旧 World 槽位回收后不会复用完成状态。
                serial = reinterpret_cast<AllocateSerial>(tick.m_allocateSerial)(
                    reinterpret_cast<void*>(symbols.m_objectArray), worldIndex);
                ObjectItem slot{};
                if (serial < AbiProfile::s_firstSerial || !readItem(array, worldIndex, slot) ||
                    slot.m_object != worldAddress || slot.m_serial != serial) return;
            }
#ifdef UE4SS_ANDROID_LUA_PROBE
            runLuaWorldTask(worldIndex, serial, gameTid);
#elif defined(UE4SS_ANDROID_BINDING_PROBE)
#ifdef UE4SS_ANDROID_MOD_RUNTIME
            if (!g_modRuntime.m_entry || g_modRuntime.m_world) return;
#else
            if (!g_runBindings) return;
#endif
            auto& run = g_tickProbe.m_worlds[{ worldIndex, serial }];
            if (run.m_status != WorldStatus::WAITING) return;
            run.m_world = worldAddress;

            // 等待本地玩家完成占有和 BeginPlay，期间不进入脚本执行状态。
            const auto controller = reinterpret_cast<ObjectGetter>(tick.m_getController)(world);
            if (!controller) return;

            const auto controllerAddress = reinterpret_cast<uintptr_t>(controller);
            const auto getWorld = reinterpret_cast<ObjectGetter>(tick.m_actorGetWorld);
            ObjectRecord controllerRecord{};
            uintptr_t pawn = 0;
            if (!isLiveInstance(array, controllerAddress, controllerRecord) ||
                !readAt(controllerAddress, AbiProfile::s_controllerPawn, pawn))
            {
                failWorldBindings(run, worldIndex, serial, "invalid_controller");
                return;
            }
            if (!reinterpret_cast<ObjectPredicate>(tick.m_isLocalController)(controller) ||
                getWorld(controller) != world || !pawn) return;

            ObjectRecord pawnRecord{};
            uintptr_t pawnController = 0;
            uint8_t beginPlay = 0;
            if (!isLiveInstance(array, pawn, pawnRecord) ||
                !readAt(pawn, AbiProfile::s_pawnController, pawnController) ||
                !readAt(pawn, AbiProfile::s_actorBeginPlay, beginPlay))
            {
                failWorldBindings(run, worldIndex, serial, "invalid_pawn");
                return;
            }
            if (pawnController != controllerAddress || getWorld(reinterpret_cast<void*>(pawn)) != world ||
                (beginPlay & 0x60) != 0x40) return;

            run.m_status = WorldStatus::EXECUTING;
#ifdef UE4SS_ANDROID_MOD_RUNTIME
            run.m_status = startMods(array, worldAddress, pawn, worldIndex, serial, tid, run)
#else
            run.m_status = runWorldBindings(array, worldAddress, pawn, worldIndex, serial, tid, run)
#endif
                ? WorldStatus::SUCCESS : WorldStatus::FAILURE;
#else
            auto& run = g_tickProbe.m_worlds[{ worldIndex, serial }];
            if (run.m_status != WorldStatus::WAITING)
            {
                if (run.m_status == WorldStatus::SUCCESS &&
                    (++run.m_completedChecks == 3 || run.m_completedChecks == 12))
                    LOG_INFO("M5_WORLD_ONCE world_index=%" PRId32 " world_serial=%" PRId32
                        " subsequent_checks=%u frame=%" PRIu64 " CALL_FUNCTION_COUNT=%u",
                        worldIndex, serial, run.m_completedChecks, frame,
                        run.m_calls);
                return;
            }

            void* controller = reinterpret_cast<ObjectGetter>(tick.m_getController)(world);
            const auto controllerAddress = reinterpret_cast<uintptr_t>(controller);
            ObjectRecord controllerRecord{};
            ObjectRecord pawnRecord{};
            uintptr_t pawn = 0;
            uintptr_t pawnController = 0;
            uint8_t beginPlay = 0;
            const auto getWorld = reinterpret_cast<ObjectGetter>(tick.m_actorGetWorld);
            if (!isLiveInstance(array, controllerAddress, controllerRecord) ||
                !reinterpret_cast<ObjectPredicate>(tick.m_isLocalController)(controller) ||
                !readAt(controllerAddress, AbiProfile::s_controllerPawn, pawn) ||
                !isLiveInstance(array, pawn, pawnRecord) ||
                !readAt(pawn, AbiProfile::s_pawnController, pawnController) || pawnController != controllerAddress ||
                !readAt(pawn, AbiProfile::s_actorBeginPlay, beginPlay) || (beginPlay & 0x60) != 0x40 ||
                getWorld(controller) != world || getWorld(reinterpret_cast<void*>(pawn)) != world) return;

            run.m_status = WorldStatus::EXECUTING;
            LOG_INFO("M5_WORLD_READY world=%p world_index=%" PRId32 " world_serial=%" PRId32
                " controller=%p pawn=0x%" PRIxPTR " pawn_begin_play=1 same_world=1 plugin_script_disabled=1 tid=%u",
                world, worldIndex, serial, controller, pawn, tid);
            run.m_status = runWorldHealth(array, pawn, run) ? WorldStatus::SUCCESS : WorldStatus::FAILURE;
#endif
        }
#endif
    }

#ifdef UE4SS_ANDROID_BINDING_PROBE
#ifdef UE4SS_ANDROID_MOD_RUNTIME
    auto setModRuntime(const UE4SSAndroidModEntry entry, ModConfig&& config) -> void
    {
        g_modRuntime.m_entry = entry;
        g_modRuntime.m_config = std::move(config);
    }
#endif

    auto setBindingProbeRunner(const UE4SSAndroidRunBindingsV2 runner) -> void
    {
        g_runBindings = runner;
    }
#endif

    auto runUe426ObjectProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject,
        const void* defaultObject) -> bool
    {
        const char* const defaultOuters[]{ "/Script/CoreUObject" };
        const char* const playerOuters[]{ "PersistentLevel", "FirstPersonExampleMap",
            "/Game/FirstPersonCPP/Maps/FirstPersonExampleMap" };
        const ObjectContract cdo{ "default_object", "Default__Object", "Object", defaultOuters, 1, true };
        const ObjectContract player{ "local_character", "FirstPersonCharacter_C_0", "FirstPersonCharacter_C",
            playerOuters, 3, false };
        ObjectArray array{};
        if (!readArray(symbols.m_objectArray + AbiProfile::s_objectArrayOffset, array))
        {
            LOG_ERROR("OBJECT_PROBE_FAILED reason=object_array_layout");
            return false;
        }
        LOG_INFO("OBJECT_PROBE_ARRAY relative=0x%" PRIxPTR " address=0x%" PRIxPTR
            " elements=%" PRId32 " capacity=%" PRId32 " chunks=%" PRId32 " max_chunks=%" PRId32 " stride=%zu",
            symbols.m_objectArray - symbols.m_imageBase, symbols.m_objectArray, array.m_count, array.m_capacity,
            array.m_chunkCount, array.m_maxChunks, sizeof(ObjectItem));
        LOG_INFO("OBJECT_PROBE_NAME_FUNCTION relative=0x%" PRIxPTR " address=0x%" PRIxPTR,
            symbols.m_nameToString - symbols.m_imageBase, symbols.m_nameToString);
        const auto toString = reinterpret_cast<NameToString>(symbols.m_nameToString);
        if (!inspectObject(array, toString, reinterpret_cast<uintptr_t>(defaultObject), cdo)) return false;
        const auto playerAddress = reinterpret_cast<uintptr_t>(findObject(nullptr, nullptr, g_playerPath, false));
        if (!playerAddress) return failContract(player, "path_not_found");
        if (!inspectObject(array, toString, playerAddress, player)) return false;
        LOG_INFO("OBJECT_PROBE_PASS family=UE4.26 objects=2");
#ifdef UE4SS_ANDROID_PROPERTY_PROBE
        if (!runPropertyProbe(array, findObject, toString, playerAddress)) return false;
#endif
#ifdef UE4SS_ANDROID_FUNCTION_PROBE
        if (!runFunctionProbe(array, toString, playerAddress, symbols.m_processEvent)) return false;
#endif
        return true;
    }

#ifdef UE4SS_ANDROID_HOOK_PROBE
    auto startM8HookProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject) -> bool
    {
        if (!pluginScriptDisabled())
        {
            LOG_ERROR("M8_FAILED reason=plugin_script_not_disabled");
            return false;
        }

        const auto& tick = symbols.m_worldTick;
        g_tickProbe.m_find = findObject;
        g_tickProbe.m_symbols = symbols;
        g_m8HookState.m_find = findObject;
        g_m8HookState.m_nameToString = reinterpret_cast<NameToString>(symbols.m_nameToString);
        g_m8HookState.m_gameThreadId = tick.m_gameThreadId;
        g_m8HookState.m_frameCounter = tick.m_frameCounter;
        if (!g_m8HookState.m_gameThreadId || !g_m8HookState.m_frameCounter)
        {
            LOG_ERROR("M8_FAILED reason=missing_runtime_symbols");
            return false;
        }

        HookInstallRequest request;
        request.m_target = tick.m_tick;
        request.m_replacement = reinterpret_cast<uintptr_t>(&m8TickHook);
        request.m_functionSize = tick.m_functionSpan;
        request.m_expectedInstruction = tick.m_prologue;
        request.m_name = "UWorld::Tick";

        HookInstallRequest invalidBoundary = request;
        invalidBoundary.m_target += 2;
        if (g_hookEngine.validate(invalidBoundary) != HookFailure::INVALID_BOUNDARY)
        {
            LOG_ERROR("M8_FAILED reason=invalid_boundary_not_rejected");
            return false;
        }
        HookInstallRequest shortFunction = request;
        shortFunction.m_functionSize = sizeof(uint32_t);
        if (g_hookEngine.validate(shortFunction) != HookFailure::FUNCTION_TOO_SHORT)
        {
            LOG_ERROR("M8_FAILED reason=short_function_not_rejected");
            return false;
        }
        LOG_INFO("M8_REJECT_PASS boundary_unaligned=1 short_function=1");

        const HookInstallResult installed = g_hookEngine.install(request);
        if (installed.m_failure != HookFailure::NONE)
        {
            LOG_ERROR("M8_TICK_HOOK_INSTALL_FAILED reason=%s", getHookFailureName(installed.m_failure));
            return false;
        }
        g_m8HookState.m_tickHook = installed.m_id;
        uintptr_t trampoline = 0;
        std::atomic<uint64_t>* counter = nullptr;
        if (!g_hookEngine.getTrampoline(installed.m_id, trampoline) ||
            !g_hookEngine.getCallCounter(installed.m_id, counter))
        {
            LOG_ERROR("M8_FAILED reason=tick_hook_query");
            return false;
        }
        g_m8HookState.m_originalTick.store(
            reinterpret_cast<WorldTickFunction>(trampoline), std::memory_order_release);
        g_m8HookState.m_tickCounter = counter;
        if (!g_hookEngine.enable(installed.m_id))
        {
            LOG_ERROR("M8_FAILED reason=tick_hook_enable");
            return false;
        }

        LOG_INFO("M8_TICK_HOOK_READY target=0x%" PRIxPTR " trampoline=0x%" PRIxPTR
            " function_size=0x%x prologue=0x%08x game_thread_id=%u frame_counter=0x%" PRIxPTR,
            tick.m_tick, trampoline, tick.m_functionSpan, tick.m_prologue,
            *reinterpret_cast<const uint32_t*>(tick.m_gameThreadId), tick.m_frameCounter);
        return true;
    }
#endif

#ifdef UE4SS_ANDROID_TICK_PROBE
    auto startUe426TickProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject) -> bool
    {
#ifndef UE4SS_ANDROID_LUA_PROBE
        if (!pluginScriptDisabled())
        {
            LOG_ERROR("M5_FAILED reason=plugin_script_not_disabled");
            return false;
        }
        g_tickProbe.m_find = findObject;
#else
        (void)findObject;
#endif
        g_tickProbe.m_symbols = symbols;
        const auto& tick = symbols.m_worldTick;
#ifdef UE4SS_ANDROID_LUA_PROBE
        constexpr const char* stage = "M6";
#else
        constexpr const char* stage = "M5";
#endif
        LOG_INFO("%s_TICK_LOCATED relative=0x%" PRIxPTR " size=0x%x direct_callers=%zu"
            " GGameThreadId=0x%" PRIxPTR, stage, tick.m_tick - symbols.m_imageBase,
            tick.m_functionSpan, tick.m_callers, tick.m_gameThreadId);
#ifdef UE4SS_ANDROID_MOD_RUNTIME
        const HookInstallRequest request{ tick.m_tick, reinterpret_cast<uintptr_t>(&onWorldTick),
            tick.m_functionSpan, tick.m_prologue, "UWorld::Tick" };
        const auto installed = g_hookEngine.install(request);
        if (installed.m_failure == HookFailure::NONE)
        {
            uintptr_t trampoline = 0;
            if (g_hookEngine.getTrampoline(installed.m_id, trampoline))
            {
                g_tickProbe.m_original.store(reinterpret_cast<WorldTickFunction>(trampoline), std::memory_order_release);
                if (g_hookEngine.enable(installed.m_id)) return true;
            }
            g_hookEngine.uninstall(installed.m_id);
        }
        LOG_ERROR("M9_HOOK_ERROR target=UWorld::Tick reason=%s", getHookFailureName(installed.m_failure));
#else
        if (installWorldTickHook(tick.m_tick, reinterpret_cast<uintptr_t>(&onWorldTick), tick.m_prologue,
            g_tickProbe.m_original)) return true;
#endif
        LOG_ERROR("%s_FAILED reason=tick_hook", stage);
        return false;
    }
#endif
}

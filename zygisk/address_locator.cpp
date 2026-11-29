// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "address_locator.h"
#include "ue426_symbol_rules.h"

#include <algorithm>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <dlfcn.h>
#include <elf.h>
#include <iterator>
#include <limits>

namespace RC::Android
{
    namespace
    {
        constexpr char g_staticFindObjectSymbol[] = "_Z16StaticFindObjectP6UClassP7UObjectPKDsb";

        struct MapRange
        {
            uintptr_t m_start{ 0 };
            uintptr_t m_end{ 0 };
            bool m_readable{ false };
            bool m_executable{ false };
            char m_permissions[5]{};
        };

        enum class DlsymLookup
        {
            ABSENT,
            PRESENT,
            OWNER_MISMATCH,
        };

        auto isEnginePath(const char* path) -> bool
        {
            if (!path) return false;
            const char* slash = std::strrchr(path, '/');
            return std::strcmp(slash ? slash + 1 : path, "libUE4.so") == 0;
        }

        auto findMapRange(const uintptr_t& address, MapRange& result) -> bool
        {
            FILE* maps = std::fopen("/proc/self/maps", "r");
            if (!maps) return false;

            char line[1024]{};
            while (std::fgets(line, sizeof(line), maps))
            {
                uintptr_t start = 0;
                uintptr_t end = 0;
                char permissions[5]{};
                if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &start, &end, permissions) != 3 ||
                    address < start || address >= end)
                {
                    continue;
                }

                result.m_start = start;
                result.m_end = end;
                result.m_readable = permissions[0] == 'r';
                result.m_executable = permissions[2] == 'x';
                std::memcpy(result.m_permissions, permissions, sizeof(permissions));
                std::fclose(maps);
                return true;
            }

            std::fclose(maps);
            return false;
        }

        auto findLoadSegment(const dl_phdr_info& module, const uintptr_t& relativeAddress,
            bool executable, const ElfW(Phdr)** result) -> bool
        {
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto* header = module.dlpi_phdr + index;
                if (header->p_type != PT_LOAD || !(header->p_flags & PF_R) ||
                    (executable && !(header->p_flags & PF_X)))
                {
                    continue;
                }
                if (relativeAddress < header->p_vaddr ||
                    relativeAddress - header->p_vaddr >= header->p_memsz)
                {
                    continue;
                }
                *result = header;
                return true;
            }
            return false;
        }

        auto scanModulePattern(const dl_phdr_info& module, const InstructionAnchor& anchor,
            AnchorLocation& result) -> bool
        {
            result = {};
            result.m_name = anchor.m_name;

            uintptr_t firstAddress = 0;
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto* header = module.dlpi_phdr + index;
                if (header->p_type != PT_LOAD || (header->p_flags & (PF_R | PF_X)) != (PF_R | PF_X) ||
                    header->p_filesz < sizeof(uint32_t))
                {
                    continue;
                }

                const uint8_t* data = reinterpret_cast<const uint8_t*>(module.dlpi_addr + header->p_vaddr);
                const size_t size = static_cast<size_t>(header->p_filesz);
                uintptr_t candidateOffset = 0;
                size_t candidates = 0;
                findUniqueInstructionSequence(data, size, anchor.m_pattern, anchor.m_patternCount,
                    candidateOffset, candidates);
                if (candidates == 0) continue;
                if (result.m_candidateCount == 0) firstAddress = module.dlpi_addr + header->p_vaddr + candidateOffset;
                result.m_candidateCount += candidates;
                if (result.m_candidateCount > 1) break;
            }

            result.m_address = firstAddress;
            result.m_relativeAddress = firstAddress ? firstAddress - module.dlpi_addr : 0;
            return result.m_candidateCount == 1;
        }

        auto scanModulePatternAtOffset(const dl_phdr_info& module, const InstructionAnchor& anchor,
            const uintptr_t& functionAddress, AnchorLocation& result) -> bool
        {
            result = {};
            result.m_name = anchor.m_name;

            const uintptr_t firstAddress = functionAddress + anchor.m_minOffset;
            const uintptr_t lastAddress = functionAddress + anchor.m_maxOffset;
            const size_t patternSize = anchor.m_patternCount * sizeof(uint32_t);
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto* header = module.dlpi_phdr + index;
                if (header->p_type != PT_LOAD || (header->p_flags & (PF_R | PF_X)) != (PF_R | PF_X) ||
                    header->p_filesz < patternSize)
                {
                    continue;
                }

                const uintptr_t segmentStart = module.dlpi_addr + header->p_vaddr;
                const uintptr_t segmentEnd = segmentStart + header->p_filesz;
                if (firstAddress < segmentStart || lastAddress >= segmentEnd ||
                    segmentEnd - lastAddress < patternSize)
                {
                    continue;
                }

                const auto* data = reinterpret_cast<const uint8_t*>(segmentStart);
                for (uintptr_t address = firstAddress; address <= lastAddress; address += sizeof(uint32_t))
                {
                    const size_t offset = static_cast<size_t>(address - segmentStart);
                    if (!matchInstructionSequence(data + offset, static_cast<size_t>(segmentEnd - address),
                        anchor.m_pattern, anchor.m_patternCount))
                    {
                        continue;
                    }
                    if (result.m_candidateCount == 0) result.m_address = address;
                    ++result.m_candidateCount;
                    if (result.m_candidateCount > 1) break;
                }
                if (result.m_candidateCount > 1) break;
            }

            result.m_relativeAddress = result.m_address ? result.m_address - module.dlpi_addr : 0;
            return result.m_candidateCount == 1;
        }

        auto countModuleCallers(const dl_phdr_info& module, const uintptr_t& target) -> size_t
        {
            size_t count = 0;
            for (size_t index = 0; index < module.dlpi_phnum; ++index)
            {
                const auto* header = module.dlpi_phdr + index;
                if (header->p_type != PT_LOAD || (header->p_flags & (PF_R | PF_X)) != (PF_R | PF_X) ||
                    header->p_filesz < sizeof(uint32_t))
                {
                    continue;
                }
                const auto* data = reinterpret_cast<const uint8_t*>(module.dlpi_addr + header->p_vaddr);
                count += countDirectBranchCallers(data, static_cast<size_t>(header->p_filesz),
                    module.dlpi_addr + header->p_vaddr, target);
            }
            return count;
        }

        auto findDlsymAddress(const dl_phdr_info& module, uintptr_t& address) -> DlsymLookup
        {
            address = 0;
            dlerror();
            void* symbol = dlsym(RTLD_DEFAULT, g_staticFindObjectSymbol);
            if (!symbol) return DlsymLookup::ABSENT;
            address = reinterpret_cast<uintptr_t>(symbol);

            Dl_info owner{};
            if (!dladdr(symbol, &owner) || !owner.dli_fname ||
                std::strcmp(owner.dli_fname, module.dlpi_name) != 0)
            {
                return DlsymLookup::OWNER_MISMATCH;
            }

            return DlsymLookup::PRESENT;
        }

        auto validateAddressMap(const uintptr_t& address, const bool& executable) -> bool
        {
            MapRange range{};
            return findMapRange(address, range) && range.m_readable && (!executable || range.m_executable);
        }

        auto matchesAsciiString(const uintptr_t& address, const char* expected) -> bool
        {
            if (!address || !expected) return false;
            const size_t size = std::strlen(expected) + 1;
            char permissions[5]{};
            return readMappingPermissions(address, size, permissions) &&
                std::memcmp(reinterpret_cast<const void*>(address), expected, size) == 0;
        }

        auto setFailure(StaticFindObjectLocation& location, const AddressLocationFailure& failure,
            const InstructionAnchor* anchor, const uintptr_t& offset = 0) -> bool
        {
            location.m_failure = failure;
            location.m_failureAnchor = anchor ? anchor->m_name : nullptr;
            location.m_failureOffset = offset;
            return false;
        }

        auto attemptRule(const dl_phdr_info& module, const StaticFindObjectRule& rule,
            const bool& dlsymPresent, const uintptr_t& dlsymAddress, StaticFindObjectLocation& location) -> bool
        {
            location = {};
            location.m_rule = &rule;
            location.m_loadBias = module.dlpi_addr;
            location.m_dlsymPresent = dlsymPresent;
            location.m_dlsymAddress = dlsymAddress;

            if (rule.m_anchorCount < 2 || rule.m_anchorCount > g_maxFeatureAnchors)
            {
                return setFailure(location, AddressLocationFailure::ANCHOR_MISSING, nullptr);
            }

            const InstructionAnchor& entryAnchor = rule.m_anchors[0];
            AnchorLocation& entry = location.m_anchors[0];
            location.m_anchorCount = 1;
            if (!scanModulePattern(module, entryAnchor, entry))
            {
                return setFailure(location,
                    entry.m_candidateCount ? AddressLocationFailure::ANCHOR_AMBIGUOUS :
                        AddressLocationFailure::ANCHOR_MISSING,
                    &entryAnchor);
            }
            if (entryAnchor.m_minOffset != 0 || entryAnchor.m_maxOffset != 0)
            {
                return setFailure(location, AddressLocationFailure::ANCHOR_OFFSET, &entryAnchor);
            }
            if (dlsymPresent && dlsymAddress != entry.m_address)
            {
                return setFailure(location, AddressLocationFailure::DLSYM_MISMATCH, &entryAnchor);
            }

            location.m_functionAddress = entry.m_address;
            location.m_relativeAddress = entry.m_relativeAddress;
            if (!validateAddressMap(location.m_functionAddress, true))
            {
                return setFailure(location, AddressLocationFailure::MAP_PERMISSIONS, &entryAnchor);
            }

            const InstructionAnchor* epilogueAnchor = nullptr;
            const AnchorLocation* epilogue = nullptr;
            const InstructionAnchor* tailAnchor = nullptr;
            const AnchorLocation* tail = nullptr;
            for (size_t index = 1; index < rule.m_anchorCount; ++index)
            {
                const InstructionAnchor& anchor = rule.m_anchors[index];
                AnchorLocation& anchorLocation = location.m_anchors[index];
                location.m_anchorCount = index + 1;
                if (!scanModulePatternAtOffset(module, anchor, location.m_functionAddress, anchorLocation))
                {
                    return setFailure(location,
                        anchorLocation.m_candidateCount ? AddressLocationFailure::ANCHOR_AMBIGUOUS :
                            AddressLocationFailure::ANCHOR_MISSING,
                        &anchor);
                }

                const uintptr_t offset = anchorLocation.m_address - location.m_functionAddress;
                if (offset < anchor.m_minOffset || offset > anchor.m_maxOffset)
                {
                    return setFailure(location, AddressLocationFailure::ANCHOR_OFFSET, &anchor, offset);
                }
                if (!validateAddressMap(anchorLocation.m_address, true))
                {
                    return setFailure(location, AddressLocationFailure::MAP_PERMISSIONS, &anchor, offset);
                }

                if (anchor.m_resolvePageReference)
                {
                    uint32_t first = 0;
                    uint32_t second = 0;
                    std::memcpy(&first, reinterpret_cast<const void*>(anchorLocation.m_address), sizeof(first));
                    std::memcpy(&second, reinterpret_cast<const void*>(anchorLocation.m_address + sizeof(first)),
                        sizeof(second));
                    PageRelativeTarget target{};
                    const ElfW(Phdr)* dataSegment = nullptr;
                    if (!resolveAdrpAddOrLdr(first, second, anchorLocation.m_address, target) ||
                        target.m_address < module.dlpi_addr ||
                        !findLoadSegment(module, target.m_address - module.dlpi_addr, false, &dataSegment) ||
                        !validateAddressMap(target.m_address, false))
                    {
                        return setFailure(location, AddressLocationFailure::PAGE_REFERENCE, &anchor, offset);
                    }
                    location.m_pageReferenceAddress = target.m_address;
                }

                if (std::strcmp(anchor.m_name, "epilogue") == 0)
                {
                    epilogueAnchor = &anchor;
                    epilogue = &anchorLocation;
                }
                if (std::strcmp(anchor.m_name, "tail") == 0)
                {
                    tailAnchor = &anchor;
                    tail = &anchorLocation;
                }
            }

            if (!epilogue || !epilogueAnchor)
            {
                return setFailure(location, AddressLocationFailure::ANCHOR_MISSING, nullptr);
            }
            location.m_coreSpan = epilogue->m_address - location.m_functionAddress;
            if (location.m_coreSpan < rule.m_minCoreSpan || location.m_coreSpan > rule.m_maxCoreSpan)
            {
                return setFailure(location, AddressLocationFailure::CORE_SPAN, epilogueAnchor,
                    static_cast<uintptr_t>(location.m_coreSpan));
            }
            if (!tail || !tailAnchor)
            {
                return setFailure(location, AddressLocationFailure::ANCHOR_MISSING, nullptr);
            }
            location.m_functionSpan = tail->m_address + tailAnchor->m_patternCount * sizeof(uint32_t) -
                location.m_functionAddress;
            if (location.m_functionSpan < rule.m_minFunctionSpan ||
                location.m_functionSpan > rule.m_maxFunctionSpan)
            {
                return setFailure(location, AddressLocationFailure::CORE_SPAN, tailAnchor,
                    static_cast<uintptr_t>(location.m_functionSpan));
            }

            location.m_directCallerCount = countModuleCallers(module, location.m_functionAddress);
            if (location.m_directCallerCount < rule.m_minDirectCallers ||
                location.m_directCallerCount > rule.m_maxDirectCallers)
            {
                return setFailure(location, AddressLocationFailure::DIRECT_CALLERS, nullptr);
            }

            location.m_failure = AddressLocationFailure::NONE;
            location.m_failureAnchor = nullptr;
            location.m_failureOffset = 0;
            return true;
        }
    }

    auto readMappingPermissions(const uintptr_t& address, const size_t& size, char (&permissions)[5],
        uintptr_t* mappingStart) -> bool
    {
        MapRange range{};
        if (!address || !size || !findMapRange(address, range) || !range.m_readable ||
            size > range.m_end - address) return false;
        std::memcpy(permissions, range.m_permissions, sizeof(permissions));
        if (mappingStart) *mappingStart = range.m_start;
        return true;
    }

#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
    static auto locateProcessEvent(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool;
#endif
#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
    static auto locateWorldTick(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool;
#endif

    auto locateObjectSymbols(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool
    {
        // UE4SS 的 GUObjectArray resolver 直接匹配全局引用；对象访问函数只是该引用的使用者。
        constexpr uint32_t exact = 0xffffffffu;
        constexpr size_t minimumObjectArrayReferences = 32;
        constexpr InstructionPattern formatName[]{
            { 0xd101c3ff, exact }, { 0xf9001bf7, exact }, { 0xa90457f6, exact },
            { 0xa9054ff4, exact }, { 0xa9067bfd, exact }, { 0x910183fd, exact },
            { 0xd53bd056, exact }, { 0xf94016c8, exact }, { 0x90000017, 0x9f00001f },
            { 0x90000015, 0x9f00001f }, { 0xaa0103f3, exact }, { 0xf90017e8, exact },
            { 0x394002e8, 0xffc003ff }, { 0xaa0003f4, exact },
        };
        constexpr InstructionPattern formatNameStackProtector[]{
            { 0xd101c3ff, 0xffc003ff }, { 0xa9037bfd, 0xffc07fff },
            { 0xf90023f7, 0xffc003ff }, { 0xa90557f6, 0xffc07fff },
            { 0xa9064ff4, 0xffc07fff }, { 0x9100c3fd, 0xffc003ff },
            { 0xd53bd056, exact }, { 0xd0023397, 0x9f00001f },
            { 0xaa0103f3, exact }, { 0xf94016c8, 0xffc003ff },
            { 0xaa0003f5, exact }, { 0xf00232f4, 0x9f00001f },
            { 0x911f0294, 0xffc003ff }, { 0xf81f83a8, 0xffc003ff },
            { 0x397e02e8, 0xffc003ff },
        };
        const InstructionAnchor nameAnchors[]{
            { "FNameToString", formatName, std::size(formatName) },
            { "FNameToString", formatNameStackProtector, std::size(formatNameStackProtector) },
        };
        const char* const nameVariants[]{
            "common-arm64-shipping",
            "ndk-r27-stack-protector",
        };

        location = {};
        location.m_imageBase = module.dlpi_addr;
        location.m_failure = "object_array_reference";
        ObjectArrayReferenceScan objectReferences{};
        for (size_t index = 0; index < module.dlpi_phnum; ++index)
        {
            const auto* header = module.dlpi_phdr + index;
            if (header->p_type != PT_LOAD || (header->p_flags & (PF_R | PF_X)) != (PF_R | PF_X) ||
                header->p_filesz < sizeof(uint32_t))
            {
                continue;
            }

            const auto* data = reinterpret_cast<const uint8_t*>(module.dlpi_addr + header->p_vaddr);
            ObjectArrayReferenceScan segmentReferences{};
            scanObjectArrayReferences(data, static_cast<size_t>(header->p_filesz),
                module.dlpi_addr + header->p_vaddr, segmentReferences);
            objectReferences.m_accessCount += segmentReferences.m_accessCount;
            objectReferences.m_overflow |= segmentReferences.m_overflow;
            for (size_t referenceIndex = 0; referenceIndex < segmentReferences.m_candidateCount;
                ++referenceIndex)
            {
                const auto& candidate = segmentReferences.m_candidates[referenceIndex];
                size_t mergedIndex = 0;
                for (; mergedIndex < objectReferences.m_candidateCount; ++mergedIndex)
                {
                    if (objectReferences.m_candidates[mergedIndex].m_slotAddress ==
                            candidate.m_slotAddress &&
                        objectReferences.m_candidates[mergedIndex].m_loaded == candidate.m_loaded)
                    {
                        objectReferences.m_candidates[mergedIndex].m_accessCount +=
                            candidate.m_accessCount;
                        break;
                    }
                }
                if (mergedIndex != objectReferences.m_candidateCount) continue;
                if (objectReferences.m_candidateCount == g_maxObjectArrayReferenceCandidates)
                {
                    objectReferences.m_overflow = true;
                    break;
                }
                objectReferences.m_candidates[objectReferences.m_candidateCount++] = candidate;
            }
        }

        location.m_candidateCount = objectReferences.m_candidateCount;
        if (objectReferences.m_overflow) return false;

        size_t validatedTargets = 0;
        uintptr_t validatedObjectArray = 0;
        bool representativeLoaded = false;
        bool objectArrayNotInitialized = false;
        const ElfW(Phdr)* segment = nullptr;
        char permissions[5]{};
        for (size_t index = 0; index < objectReferences.m_candidateCount; ++index)
        {
            const auto& candidate = objectReferences.m_candidates[index];
            if (candidate.m_accessCount < minimumObjectArrayReferences) continue;
            uintptr_t objectArray = candidate.m_slotAddress;
            if (candidate.m_slotAddress < module.dlpi_addr)
            {
                continue;
            }
            if (candidate.m_loaded)
            {
                if (!findLoadSegment(module, candidate.m_slotAddress - module.dlpi_addr, false,
                    &segment) || (segment->p_flags & PF_X) ||
                    !readMappingPermissions(candidate.m_slotAddress, sizeof(uintptr_t), permissions))
                {
                    continue;
                }
                objectArray = 0;
                std::memcpy(&objectArray, reinterpret_cast<const void*>(candidate.m_slotAddress),
                    sizeof(objectArray));
            }
            if (!objectArray || objectArray < module.dlpi_addr ||
                !findLoadSegment(module, objectArray - module.dlpi_addr, false, &segment) ||
                (segment->p_flags & (PF_W | PF_X)) != PF_W ||
                !readMappingPermissions(objectArray, 0x30, permissions) || permissions[1] != 'w')
            {
                continue;
            }

            uintptr_t chunks = 0;
            uint32_t maxElements = 0;
            uint32_t numElements = 0;
            uint32_t maxChunks = 0;
            uint32_t numChunks = 0;
            std::memcpy(&chunks, reinterpret_cast<const void*>(objectArray + 0x10), sizeof(chunks));
            std::memcpy(&maxElements, reinterpret_cast<const void*>(objectArray + 0x20),
                sizeof(maxElements));
            std::memcpy(&numElements, reinterpret_cast<const void*>(objectArray + 0x24),
                sizeof(numElements));
            std::memcpy(&maxChunks, reinterpret_cast<const void*>(objectArray + 0x28),
                sizeof(maxChunks));
            std::memcpy(&numChunks, reinterpret_cast<const void*>(objectArray + 0x2c),
                sizeof(numChunks));
            if (!maxElements || !numElements || !maxChunks || !numChunks)
            {
                objectArrayNotInitialized = true;
                continue;
            }

            constexpr uint32_t itemsPerChunk = 65536;
            constexpr uint32_t maximumElementCount = 8 * 1024 * 1024;
            constexpr uint32_t maximumChunkCount = maximumElementCount / itemsPerChunk;
            const uint32_t requiredChunks = (numElements + itemsPerChunk - 1) / itemsPerChunk;
            if (numElements > maxElements || numChunks > maxChunks ||
                maxElements > maximumElementCount || maxChunks > maximumChunkCount ||
                numChunks < requiredChunks || !chunks ||
                !readMappingPermissions(chunks, static_cast<size_t>(numChunks) * sizeof(uintptr_t),
                    permissions) || permissions[1] != 'w')
            {
                continue;
            }

            uintptr_t firstChunk = 0;
            std::memcpy(&firstChunk, reinterpret_cast<const void*>(chunks), sizeof(firstChunk));
            if (!firstChunk || !readMappingPermissions(firstChunk, 0x18, permissions) ||
                permissions[1] != 'w')
            {
                continue;
            }

            if (!validatedTargets || validatedObjectArray != objectArray)
            {
                ++validatedTargets;
                if (validatedTargets != 1) continue;
                validatedObjectArray = objectArray;
                representativeLoaded = candidate.m_loaded;
                location.m_objectArray = objectArray;
                location.m_objectArraySlot = candidate.m_slotAddress;
                location.m_objectArrayAccessCount = candidate.m_accessCount;
                location.m_objectArrayChunks = chunks;
                location.m_objectArrayFirstChunk = firstChunk;
                location.m_objectArrayMaxElements = maxElements;
                location.m_objectArrayNumElements = numElements;
                location.m_objectArrayMaxChunks = maxChunks;
                location.m_objectArrayNumChunks = numChunks;
                continue;
            }

            location.m_objectArrayAccessCount += candidate.m_accessCount;
            if (candidate.m_loaded && !representativeLoaded)
            {
                representativeLoaded = true;
                location.m_objectArraySlot = candidate.m_slotAddress;
            }
        }
        location.m_candidateCount = validatedTargets;
        if (!validatedTargets && objectArrayNotInitialized)
        {
            location.m_failure = "object_array_not_initialized";
            return false;
        }
        if (validatedTargets != 1) return false;
        location.m_objectArrayRule = "GOBJECTS-UE4.26-A64-v1.0-stable";

        location.m_failure = "name_to_string_anchor";
        size_t nameSuccessCount = 0;
        AnchorLocation nameMatch{};
        const char* nameVariant = nullptr;
        for (size_t index = 0; index < std::size(nameAnchors); ++index)
        {
            AnchorLocation candidate{};
            if (!scanModulePattern(module, nameAnchors[index], candidate)) continue;
            if (!validateAddressMap(candidate.m_address, true))
            {
                location.m_failure = "name_to_string_segment";
                return false;
            }
            nameMatch = candidate;
            nameVariant = nameVariants[index];
            ++nameSuccessCount;
        }
        location.m_candidateCount = nameMatch.m_candidateCount;
        if (nameSuccessCount != 1)
        {
            location.m_failure = nameSuccessCount ? "name_to_string_ambiguous_rule" : "name_to_string_anchor";
            return false;
        }
        location.m_nameToString = nameMatch.m_address;
        location.m_nameToStringRule.m_rule = "FNAME-UE4.26-A64-v1.0-stable";
        location.m_nameToStringRule.m_variant = nameVariant;
        location.m_nameToStringRule.m_callers = countModuleCallers(module, nameMatch.m_address);
        if (location.m_nameToStringRule.m_callers < 6 || location.m_nameToStringRule.m_callers > 9)
        {
            location.m_failure = "name_to_string_callers";
            return false;
        }
#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
        if (!locateProcessEvent(module, location)) return false;
#endif
#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
        if (!locateWorldTick(module, location)) return false;
#endif
        location.m_failure = nullptr;
        return true;
    }

#if defined(UE4SS_ANDROID_FUNCTION_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
    static auto locateProcessEvent(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool
    {
        const auto& rule = getProcessEventRule();
        const InstructionAnchor actorBody{
            "AActor_ProcessEvent_body", rule.m_actorBody, rule.m_actorBodyCount
        };
        AnchorLocation match{};
        location.m_failure = "process_event_body";
        const bool unique = scanModulePattern(module, actorBody, match);
        location.m_candidateCount = match.m_candidateCount;
        if (!unique || match.m_address < module.dlpi_addr + rule.m_actorBodyOffset) return false;

        const uintptr_t actorEntry = match.m_address - rule.m_actorBodyOffset;
        if (!validateAddressMap(actorEntry, true)) return false;
        const ElfW(Phdr)* actorSegment = nullptr;
        if (!findLoadSegment(module, actorEntry - module.dlpi_addr, true, &actorSegment) ||
            rule.m_functionSpan > actorSegment->p_memsz -
                (actorEntry - module.dlpi_addr - actorSegment->p_vaddr))
        {
            return false;
        }
        uint32_t nextFunctionPrologue = 0;
        std::memcpy(&nextFunctionPrologue,
            reinterpret_cast<const void*>(actorEntry + rule.m_functionSpan),
            sizeof(nextFunctionPrologue));
        if (nextFunctionPrologue != rule.m_nextFunctionPrologue) return false;
        uint32_t branch = 0;
        std::memcpy(&branch, reinterpret_cast<const void*>(actorEntry + rule.m_tailBranchOffset),
            sizeof(branch));
        uintptr_t uobjectEntry = 0;
        location.m_failure = "process_event_uobject_tail";
        if (!resolveUnconditionalBranch(branch, actorEntry + rule.m_tailBranchOffset,
            uobjectEntry) || !validateAddressMap(uobjectEntry, true))
        {
            return false;
        }

        location.m_processEvent.m_rule = rule.m_id;
        location.m_processEvent.m_variant = rule.m_variant;
        location.m_processEvent.m_actorEntry = actorEntry;
        location.m_processEvent.m_uobjectEntry = uobjectEntry;
        location.m_processEvent.m_functionSpan = rule.m_functionSpan;
        return true;
    }
#endif

#if defined(UE4SS_ANDROID_TICK_PROBE) || defined(UE4SS_ANDROID_SYMBOL_PROBE)
    namespace
    {
        struct ElfExports
        {
            uintptr_t m_hash{ 0 };
            uintptr_t m_names{ 0 };
            uintptr_t m_symbols{ 0 };
            size_t m_namesSize{ 0 };
        };

        auto inImage(const dl_phdr_info& module, const uintptr_t& address, const size_t& size,
            const unsigned& flags) -> bool
        {
            if (address < module.dlpi_addr) return false;
            const auto relative = address - module.dlpi_addr;
            const ElfW(Phdr)* segment = nullptr;
            return findLoadSegment(module, relative, (flags & PF_X) != 0, &segment) &&
                (segment->p_flags & flags) == flags && size <= segment->p_memsz - (relative - segment->p_vaddr);
        }

        auto readExports(const dl_phdr_info& module, ElfExports& exports) -> bool
        {
            for (size_t i = 0; i < module.dlpi_phnum; ++i)
            {
                const auto& header = module.dlpi_phdr[i];
                if (header.p_type != PT_DYNAMIC) continue;
                const auto address = module.dlpi_addr + header.p_vaddr;
                if (!inImage(module, address, header.p_memsz, PF_R)) return false;
                const auto* entries = reinterpret_cast<const ElfW(Dyn)*>(address);
                for (size_t j = 0; j < header.p_memsz / sizeof(*entries); ++j)
                {
                    const auto& entry = entries[j];
                    if (entry.d_tag == DT_NULL) break;
                    const auto value = entry.d_un.d_ptr;
                    const auto pointer = inImage(module, value, 1, PF_R) ? value : module.dlpi_addr + value;
                    switch (entry.d_tag)
                    {
                    case DT_HASH: exports.m_hash = pointer; break;
                    case DT_STRTAB: exports.m_names = pointer; break;
                    case DT_SYMTAB: exports.m_symbols = pointer; break;
                    case DT_STRSZ: exports.m_namesSize = value; break;
                    default: break;
                    }
                }
                return exports.m_namesSize && inImage(module, exports.m_names, exports.m_namesSize, PF_R) &&
                    inImage(module, exports.m_hash, sizeof(uint32_t) * 2, PF_R);
            }
            return false;
        }

        auto exportSymbol(const dl_phdr_info& module, const ElfExports& exports, const char* name,
            const unsigned& flags, size_t* size = nullptr) -> uintptr_t
        {
            const auto* table = reinterpret_cast<const uint32_t*>(exports.m_hash);
            const size_t buckets = table[0];
            const size_t count = table[1];
            if (!buckets || !count ||
                !inImage(module, exports.m_hash, (2 + buckets + count) * sizeof(uint32_t), PF_R) ||
                !inImage(module, exports.m_symbols, count * sizeof(ElfW(Sym)), PF_R)) return 0;
            uint32_t hash = 0;
            for (const auto* c = reinterpret_cast<const unsigned char*>(name); *c; ++c)
            {
                hash = (hash << 4) + *c;
                hash ^= (hash & 0xf0000000u) >> 24;
                hash &= 0x0fffffffu;
            }
            const auto* symbols = reinterpret_cast<const ElfW(Sym)*>(exports.m_symbols);
            const size_t length = std::strlen(name) + 1;
            auto i = table[2 + hash % buckets];
            for (size_t remaining = count; i && i < count && remaining; --remaining)
            {
                const auto& symbol = symbols[i];
                if (symbol.st_shndx != SHN_UNDEF && symbol.st_name < exports.m_namesSize &&
                    length <= exports.m_namesSize - symbol.st_name &&
                    std::memcmp(reinterpret_cast<const void*>(exports.m_names + symbol.st_name), name, length) == 0)
                {
                    const auto address = module.dlpi_addr + symbol.st_value;
                    if (!symbol.st_size || !inImage(module, address, symbol.st_size, flags)) return 0;
                    if (size) *size = symbol.st_size;
                    return address;
                }
                i = table[2 + buckets + i];
            }
            return 0;
        }
    }

    static auto locateWorldTick(const dl_phdr_info& module, ObjectSymbolLocation& location) -> bool
    {
        auto& result = location.m_worldTick;
        location.m_failure = "world_tick_anchor";
        const WorldTickRule* successfulRule = nullptr;
        size_t successfulCount = 0;
        size_t totalCandidates = 0;
        struct SuccessfulMatch
        {
            uintptr_t m_entry{ 0 };
            size_t m_callers{ 0 };
        } successful{};

        for (size_t index = 0; index < getWorldTickRuleCount(); ++index)
        {
            const auto& rule = getWorldTickRules()[index];
            const InstructionAnchor anchor{ "UWorld_Tick", rule.m_entry, rule.m_entryCount };
            AnchorLocation match{};
            const bool unique = scanModulePattern(module, anchor, match);
            totalCandidates += match.m_candidateCount;
            if (!unique || !validateAddressMap(match.m_address, true)) continue;

            const ElfW(Phdr)* segment = nullptr;
            if (!findLoadSegment(module, match.m_address - module.dlpi_addr, true, &segment) ||
                rule.m_functionSpan > segment->p_memsz -
                    (match.m_address - module.dlpi_addr - segment->p_vaddr))
            {
                location.m_failure = "world_tick_extent";
                continue;
            }

            const size_t tailSize = rule.m_tailCount * sizeof(uint32_t);
            if (!matchInstructionSequence(reinterpret_cast<const uint8_t*>(
                match.m_address + rule.m_functionSpan - tailSize), tailSize,
                rule.m_tail, rule.m_tailCount))
            {
                location.m_failure = "world_tick_tail";
                continue;
            }

            uint32_t firstStringInstructions[2]{};
            uint32_t secondStringInstructions[2]{};
            std::memcpy(firstStringInstructions,
                reinterpret_cast<const void*>(match.m_address + 0x44),
                sizeof(firstStringInstructions));
            std::memcpy(secondStringInstructions,
                reinterpret_cast<const void*>(match.m_address + 0x54),
                sizeof(secondStringInstructions));
            PageRelativeTarget firstString{};
            PageRelativeTarget secondString{};
            location.m_failure = "world_tick_callchain";
            if (!resolveAdrpAddOrLdr(firstStringInstructions[0], firstStringInstructions[1],
                match.m_address + 0x44, firstString) ||
                !resolveAdrpAddOrLdr(secondStringInstructions[0], secondStringInstructions[1],
                    match.m_address + 0x54, secondString) ||
                !matchesAsciiString(firstString.m_address, "WorldTickMisc") ||
                (rule.m_validateSecondString &&
                    !matchesAsciiString(secondString.m_address, "EventWait/WorldTickMisc")))
            {
                continue;
            }

            const size_t callers = countModuleCallers(module, match.m_address);
            location.m_failure = "world_tick_callers";
            if (callers < rule.m_minCallers || callers > rule.m_maxCallers) continue;

            ++successfulCount;
            successfulRule = &rule;
            successful.m_entry = match.m_address;
            successful.m_callers = callers;
        }

        location.m_candidateCount = successfulCount == 1 ? 1 : totalCandidates;
        if (successfulCount != 1 || !successfulRule) return false;
        result.m_rule = successfulRule->m_id;
        result.m_variant = successfulRule->m_variant;
        result.m_tick = successful.m_entry;
        result.m_callers = successful.m_callers;
        result.m_functionSpan = successfulRule->m_functionSpan;
        result.m_prologue = successfulRule->m_entry[0].m_expected;

#ifdef UE4SS_ANDROID_TICK_PROBE
        ElfExports exports{};
        size_t exportedTickSize = 0;
        location.m_failure = "world_tick_extent";
        const uintptr_t exportedTick = readExports(module, exports) ?
            exportSymbol(module, exports, "_ZN6UWorld4TickE10ELevelTickf", PF_R | PF_X,
                &exportedTickSize) : 0;
        if (exportedTick && (exportedTick != successful.m_entry ||
            exportedTickSize != successfulRule->m_functionSpan)) return false;

        constexpr unsigned rx = PF_R | PF_X;
        result.m_gameThreadId = exportSymbol(module, exports, "GGameThreadId", PF_R | PF_W);
        result.m_hasBegunPlay = exportSymbol(module, exports, "_ZNK6UWorld12HasBegunPlayEv", rx);
        result.m_allocateSerial = exportSymbol(module, exports,
            "_ZN13FUObjectArray20AllocateSerialNumberEi", rx);
#ifdef UE4SS_ANDROID_HOOK_PROBE
        result.m_frameCounter = exportSymbol(module, exports, "GFrameCounter", PF_R | PF_W);
#endif
        location.m_failure = "world_tick_dependencies";
#ifdef UE4SS_ANDROID_LUA_PROBE
        return result.m_gameThreadId && result.m_hasBegunPlay && result.m_allocateSerial;
#else
        result.m_getController = exportSymbol(module, exports, "_ZNK6UWorld24GetFirstPlayerControllerEv", rx);
        result.m_isLocalController = exportSymbol(module, exports, "_ZNK17APlayerController17IsLocalControllerEv", rx);
        result.m_actorGetWorld = exportSymbol(module, exports, "_ZNK6AActor8GetWorldEv", rx);
        return result.m_gameThreadId && result.m_hasBegunPlay && result.m_getController &&
            result.m_isLocalController && result.m_actorGetWorld && result.m_allocateSerial
#ifdef UE4SS_ANDROID_HOOK_PROBE
            && result.m_frameCounter
#endif
            ;
#endif
#endif
        return true;
    }
#endif

    auto locateStaticFindObject(const dl_phdr_info& module, StaticFindObjectLocation& location) -> bool
    {
        location = {};
        if (!isEnginePath(module.dlpi_name))
        {
            location.m_failure = AddressLocationFailure::NO_EXECUTABLE_SEGMENT;
            return false;
        }

        uintptr_t dlsymAddress = 0;
        const DlsymLookup dlsymLookup = findDlsymAddress(module, dlsymAddress);
        if (dlsymLookup == DlsymLookup::OWNER_MISMATCH)
        {
            location.m_failure = AddressLocationFailure::DLSYM_OWNER;
            location.m_dlsymPresent = true;
            location.m_dlsymAddress = dlsymAddress;
            return false;
        }
        // 已剥离库没有动态符号是正常路径，扫描器仍必须独立完成验证。
        const bool dlsymPresent = dlsymLookup == DlsymLookup::PRESENT;

        StaticFindObjectLocation successful{};
        StaticFindObjectLocation bestFailure{};
        size_t successCount = 0;
        size_t bestAnchorCount = 0;
        const StaticFindObjectRule* rules = getStaticFindObjectRules();
        for (size_t index = 0; index < getStaticFindObjectRuleCount(); ++index)
        {
            StaticFindObjectLocation attempt{};
            if (attemptRule(module, rules[index], dlsymPresent, dlsymAddress, attempt))
            {
                successful = attempt;
                ++successCount;
                continue;
            }
            if (attempt.m_anchorCount >= bestAnchorCount)
            {
                bestFailure = attempt;
                bestAnchorCount = attempt.m_anchorCount;
            }
        }

        if (successCount == 1)
        {
            location = successful;
            return true;
        }
        if (successCount > 1)
        {
            location = successful;
            location.m_failure = AddressLocationFailure::AMBIGUOUS_RULE;
            return false;
        }

        location = bestFailure;
        if (location.m_failure == AddressLocationFailure::NONE)
        {
            location.m_failure = AddressLocationFailure::ANCHOR_MISSING;
        }
        return false;
    }

    auto getAddressLocationFailureName(const AddressLocationFailure& failure) -> const char*
    {
        switch (failure)
        {
        case AddressLocationFailure::NONE:
            return "none";
        case AddressLocationFailure::NO_EXECUTABLE_SEGMENT:
            return "executable_segment";
        case AddressLocationFailure::DLSYM_OWNER:
            return "dlsym_owner";
        case AddressLocationFailure::DLSYM_MISMATCH:
            return "dlsym_mismatch";
        case AddressLocationFailure::ANCHOR_MISSING:
            return "missing";
        case AddressLocationFailure::ANCHOR_AMBIGUOUS:
            return "ambiguous";
        case AddressLocationFailure::ANCHOR_OFFSET:
            return "offset";
        case AddressLocationFailure::MAP_PERMISSIONS:
            return "maps";
        case AddressLocationFailure::PAGE_REFERENCE:
            return "data_reference";
        case AddressLocationFailure::CORE_SPAN:
            return "length";
        case AddressLocationFailure::DIRECT_CALLERS:
            return "callsite";
        case AddressLocationFailure::AMBIGUOUS_RULE:
            return "ambiguous_rule";
        }
        return "unknown";
    }
}

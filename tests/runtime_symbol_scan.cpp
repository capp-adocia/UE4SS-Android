// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/aarch64_scanner.h"
#include "zygisk/static_find_object_rule.h"
#include "zygisk/ue426_symbol_rules.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fstream>
#include <string>
#include <sys/uio.h>
#include <unistd.h>
#include <vector>

namespace
{
    using namespace RC::Android;

    struct Region
    {
        uintptr_t m_start{ 0 };
        uintptr_t m_end{ 0 };
        uintptr_t m_offset{ 0 };
        char m_permissions[5]{};
        std::string m_path;
        std::vector<uint8_t> m_bytes;
    };

    struct SfaResult
    {
        const StaticFindObjectRule* m_rule{ nullptr };
        uintptr_t m_entry{ 0 };
        uintptr_t m_relative{ 0 };
        size_t m_callers{ 0 };
        uint64_t m_coreSpan{ 0 };
        uint64_t m_functionSpan{ 0 };
    };

    auto parseNumber(const char* text, uintptr_t& value) -> bool
    {
        char* end = nullptr;
        errno = 0;
        const unsigned long long parsed = std::strtoull(text, &end, 0);
        if (errno || !end || *end) return false;
        value = static_cast<uintptr_t>(parsed);
        return true;
    }

    auto readTarget(const int& memory, const uintptr_t& address, void* buffer, const size_t& size) -> bool
    {
        const ssize_t result = pread(memory, buffer, size, static_cast<off_t>(address));
        return result == static_cast<ssize_t>(size);
    }

    auto loadRegions(const int& pid, std::vector<Region>& regions, uintptr_t& loadBias) -> bool
    {
        std::ifstream maps("/proc/" + std::to_string(pid) + "/maps");
        if (!maps) return false;

        std::string line;
        while (std::getline(maps, line))
        {
            Region region{};
            char permissions[5]{};
            unsigned long long start = 0;
            unsigned long long end = 0;
            unsigned long long offset = 0;
            char path[1024]{};
            const int fields = std::sscanf(line.c_str(),
                "%llx-%llx %4s %llx %*s %*s %1023s",
                &start, &end, permissions, &offset, path);
            if (fields < 4)
            {
                continue;
            }
            region.m_start = static_cast<uintptr_t>(start);
            region.m_end = static_cast<uintptr_t>(end);
            region.m_offset = static_cast<uintptr_t>(offset);
            std::memcpy(region.m_permissions, permissions, sizeof(permissions));
            region.m_path = path;
            const bool isEngine = region.m_path.find("/libUE4.so") != std::string::npos;
            const bool isAppExecutable = permissions[2] == 'x' &&
                (region.m_path.empty() ||
                    region.m_path.find("/com.kurogame.mingchao-") != std::string::npos);
            if (!isEngine && !isAppExecutable) continue;
            regions.push_back(region);
        }

        if (regions.empty()) return false;
        for (const auto& region : regions)
        {
            if (region.m_path.find("/libUE4.so") != std::string::npos && region.m_offset == 0)
            {
                loadBias = region.m_start;
                break;
            }
        }
        return true;
    }

    auto readExecutableRegions(const int& memory, std::vector<Region>& regions) -> bool
    {
        for (auto& region : regions)
        {
            if (region.m_permissions[2] != 'x') continue;
            region.m_bytes.resize(region.m_end - region.m_start);
            if (!readTarget(memory, region.m_start, region.m_bytes.data(), region.m_bytes.size()))
                return false;
        }
        return true;
    }

    auto findUnique(const std::vector<Region>& regions, const InstructionPattern* pattern,
        const size_t& count, uintptr_t& address, size_t& candidateCount) -> bool
    {
        address = 0;
        candidateCount = 0;
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty()) continue;
            uintptr_t offset = 0;
            size_t candidates = 0;
            findUniqueInstructionSequence(region.m_bytes.data(), region.m_bytes.size(),
                pattern, count, offset, candidates);
            if (!candidates) continue;
            if (!candidateCount) address = region.m_start + offset;
            candidateCount += candidates;
            if (candidateCount > 1) return false;
        }
        return candidateCount == 1;
    }

    auto matchAt(const std::vector<Region>& regions, const uintptr_t& address,
        const InstructionPattern* pattern, const size_t& count) -> bool
    {
        const size_t size = count * sizeof(uint32_t);
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty() || address < region.m_start ||
                address - region.m_start >= region.m_bytes.size())
            {
                continue;
            }
            const size_t offset = static_cast<size_t>(address - region.m_start);
            return region.m_bytes.size() - offset >= size &&
                matchInstructionSequence(region.m_bytes.data() + offset,
                    region.m_bytes.size() - offset, pattern, count);
        }
        return false;
    }

    auto countCallers(const std::vector<Region>& regions, const uintptr_t& target) -> size_t
    {
        size_t count = 0;
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty()) continue;
            count += countDirectBranchCallers(region.m_bytes.data(), region.m_bytes.size(),
                region.m_start, target);
        }
        return count;
    }

    auto scanPatternAtRange(const std::vector<Region>& regions, const uintptr_t& first,
        const uintptr_t& last, const InstructionPattern* pattern, const size_t& count,
        uintptr_t& address, size_t& candidateCount) -> bool
    {
        address = 0;
        candidateCount = 0;
        const size_t size = count * sizeof(uint32_t);
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty() || first < region.m_start ||
                last >= region.m_end || last + size > region.m_end)
            {
                continue;
            }
            for (uintptr_t current = first; current <= last; current += sizeof(uint32_t))
            {
                const size_t offset = static_cast<size_t>(current - region.m_start);
                if (!matchInstructionSequence(region.m_bytes.data() + offset,
                    region.m_bytes.size() - offset, pattern, count))
                {
                    continue;
                }
                if (!candidateCount) address = current;
                ++candidateCount;
                if (candidateCount > 1) return false;
            }
        }
        return candidateCount == 1;
    }

    auto locateSfa(const std::vector<Region>& regions, SfaResult& result) -> bool
    {
        size_t successCount = 0;
        for (size_t ruleIndex = 0; ruleIndex < getStaticFindObjectRuleCount(); ++ruleIndex)
        {
            const auto& rule = getStaticFindObjectRules()[ruleIndex];
            uintptr_t entry = 0;
            size_t candidates = 0;
            if (!findUnique(regions, rule.m_anchors[0].m_pattern,
                rule.m_anchors[0].m_patternCount, entry, candidates))
            {
                continue;
            }

            uintptr_t epilogue = 0;
            uintptr_t tail = 0;
            const size_t tailSize = rule.m_anchors[rule.m_anchorCount - 1].m_patternCount *
                sizeof(uint32_t);
            bool valid = true;
            for (size_t anchorIndex = 1; anchorIndex < rule.m_anchorCount; ++anchorIndex)
            {
                const auto& anchor = rule.m_anchors[anchorIndex];
                uintptr_t address = 0;
                size_t anchorCandidates = 0;
                if (!scanPatternAtRange(regions, entry + anchor.m_minOffset,
                    entry + anchor.m_maxOffset, anchor.m_pattern, anchor.m_patternCount,
                    address, anchorCandidates))
                {
                    valid = false;
                    break;
                }
                if (std::strcmp(anchor.m_name, "epilogue") == 0) epilogue = address;
                if (std::strcmp(anchor.m_name, "tail") == 0) tail = address;
            }
            if (!valid || !epilogue || !tail) continue;
            const uint64_t coreSpan = epilogue - entry;
            const uint64_t functionSpan = tail + tailSize - entry;
            const size_t callers = countCallers(regions, entry);
            if (coreSpan < rule.m_minCoreSpan || coreSpan > rule.m_maxCoreSpan ||
                functionSpan < rule.m_minFunctionSpan ||
                functionSpan > rule.m_maxFunctionSpan ||
                callers < rule.m_minDirectCallers || callers > rule.m_maxDirectCallers)
            {
                continue;
            }
            result = { &rule, entry, entry, callers, coreSpan, functionSpan };
            ++successCount;
        }
        return successCount == 1;
    }

    struct NameResult
    {
        const char* m_variant{ nullptr };
        uintptr_t m_address{ 0 };
        size_t m_callers{ 0 };
    };

    auto locateFname(const std::vector<Region>& regions, NameResult& result) -> bool
    {
        constexpr uint32_t exact = 0xffffffffu;
        constexpr InstructionPattern common[] = {
            { 0xd101c3ff, exact }, { 0xf9001bf7, exact }, { 0xa90457f6, exact },
            { 0xa9054ff4, exact }, { 0xa9067bfd, exact }, { 0x910183fd, exact },
            { 0xd53bd056, exact }, { 0xf94016c8, exact }, { 0x90000017, 0x9f00001f },
            { 0x90000015, 0x9f00001f }, { 0xaa0103f3, exact }, { 0xf90017e8, exact },
            { 0x394002e8, 0xffc003ff }, { 0xaa0003f4, exact },
        };
        constexpr InstructionPattern stackProtector[] = {
            { 0xd101c3ff, 0xffc003ff }, { 0xa9037bfd, 0xffc07fff },
            { 0xf90023f7, 0xffc003ff }, { 0xa90557f6, 0xffc07fff },
            { 0xa9064ff4, 0xffc07fff }, { 0x9100c3fd, 0xffc003ff },
            { 0xd53bd056, exact }, { 0xd0023397, 0x9f00001f },
            { 0xaa0103f3, exact }, { 0xf94016c8, 0xffc003ff },
            { 0xaa0003f5, exact }, { 0xf00232f4, 0x9f00001f },
            { 0x911f0294, 0xffc003ff }, { 0xf81f83a8, 0xffc003ff },
            { 0x397e02e8, 0xffc003ff },
        };
        const InstructionPattern* patterns[]{ common, stackProtector };
        const size_t counts[]{ std::size(common), std::size(stackProtector) };
        const char* variants[]{ "common-arm64-shipping", "ndk-r27-stack-protector" };
        size_t successCount = 0;
        for (size_t index = 0; index < 2; ++index)
        {
            uintptr_t address = 0;
            size_t candidates = 0;
            if (!findUnique(regions, patterns[index], counts[index], address, candidates))
                continue;
            const size_t callers = countCallers(regions, address);
            if (callers < 6 || callers > 9) continue;
            result = { variants[index], address, callers };
            ++successCount;
        }
        return successCount == 1;
    }

    struct ProcessResult
    {
        uintptr_t m_actor{ 0 };
        uintptr_t m_uobject{ 0 };
    };

    auto locateProcessEvent(const std::vector<Region>& regions, ProcessResult& result) -> bool
    {
        const auto& rule = getProcessEventRule();
        uintptr_t body = 0;
        size_t candidates = 0;
        if (!findUnique(regions, rule.m_actorBody, rule.m_actorBodyCount, body, candidates))
            return false;
        const uintptr_t actor = body - rule.m_actorBodyOffset;
        uint32_t nextPrologue = 0;
        bool nextPrologueRead = false;
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty() || actor + rule.m_functionSpan < region.m_start ||
                actor + rule.m_functionSpan - region.m_start + sizeof(uint32_t) >
                    region.m_bytes.size())
            {
                continue;
            }
            std::memcpy(&nextPrologue, region.m_bytes.data() +
                (actor + rule.m_functionSpan - region.m_start), sizeof(nextPrologue));
            nextPrologueRead = true;
            break;
        }
        if (!nextPrologueRead || nextPrologue != rule.m_nextFunctionPrologue)
            return false;
        const uint32_t* branch = nullptr;
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty() || actor + rule.m_tailBranchOffset < region.m_start ||
                actor + rule.m_tailBranchOffset - region.m_start >= region.m_bytes.size())
            {
                continue;
            }
            const size_t offset = static_cast<size_t>(actor + rule.m_tailBranchOffset -
                region.m_start);
            branch = reinterpret_cast<const uint32_t*>(region.m_bytes.data() + offset);
            break;
        }
        uintptr_t uobject = 0;
        if (!branch || !resolveUnconditionalBranch(*branch,
            actor + rule.m_tailBranchOffset, uobject))
        {
            return false;
        }
        result = { actor, uobject };
        return true;
    }

    struct TickResult
    {
        const WorldTickRule* m_rule{ nullptr };
        uintptr_t m_entry{ 0 };
        size_t m_callers{ 0 };
    };

    auto locateTick(const std::vector<Region>& regions, TickResult& result) -> bool
    {
        std::vector<uintptr_t> entries;
        size_t successCount = 0;
        for (size_t index = 0; index < getWorldTickRuleCount(); ++index)
        {
            const auto& rule = getWorldTickRules()[index];
            uintptr_t entry = 0;
            size_t candidates = 0;
            if (!findUnique(regions, rule.m_entry, rule.m_entryCount, entry, candidates))
                continue;
            if (std::find(entries.begin(), entries.end(), entry) == entries.end())
                entries.push_back(entry);
            const size_t tailSize = rule.m_tailCount * sizeof(uint32_t);
            if (!matchAt(regions, entry + rule.m_functionSpan - tailSize, rule.m_tail,
                rule.m_tailCount))
            {
                continue;
            }
            const size_t callers = countCallers(regions, entry);
            if (callers < rule.m_minCallers || callers > rule.m_maxCallers) continue;
            result = { &rule, entry, callers };
            ++successCount;
        }
        return entries.size() == 1 && successCount == 1;
    }

    auto isReadable(const std::vector<Region>& regions, const uintptr_t& address,
        const size_t& size, const bool& writable) -> bool
    {
        for (const auto& region : regions)
        {
            if (address < region.m_start || address - region.m_start >= region.m_end - region.m_start)
                continue;
            return size <= region.m_end - address && region.m_permissions[0] == 'r' &&
                (!writable || region.m_permissions[1] == 'w');
        }
        return false;
    }

    auto locateGuObjectArray(const std::vector<Region>& regions, const int& memory,
        uintptr_t& objectArray, int32_t& numElements, uint32_t& numChunks) -> bool
    {
        ObjectArrayReferenceScan references{};
        for (const auto& region : regions)
        {
            if (region.m_bytes.empty()) continue;
            ObjectArrayReferenceScan current{};
            scanObjectArrayReferences(region.m_bytes.data(), region.m_bytes.size(),
                region.m_start, current);
            references.m_accessCount += current.m_accessCount;
            references.m_overflow |= current.m_overflow;
            for (size_t index = 0; index < current.m_candidateCount; ++index)
            {
                const auto& candidate = current.m_candidates[index];
                size_t merged = 0;
                for (; merged < references.m_candidateCount; ++merged)
                {
                    auto& target = references.m_candidates[merged];
                    if (target.m_slotAddress == candidate.m_slotAddress &&
                        target.m_loaded == candidate.m_loaded)
                    {
                        target.m_accessCount += candidate.m_accessCount;
                        break;
                    }
                }
                if (merged != references.m_candidateCount) continue;
                if (references.m_candidateCount == g_maxObjectArrayReferenceCandidates)
                    return false;
                references.m_candidates[references.m_candidateCount++] = candidate;
            }
        }

        uintptr_t validatedTarget = 0;
        size_t validatedCount = 0;
        for (size_t index = 0; index < references.m_candidateCount; ++index)
        {
            const auto& candidate = references.m_candidates[index];
            if (candidate.m_accessCount < 32) continue;
            uintptr_t currentObjectArray = candidate.m_slotAddress;
            if (candidate.m_loaded &&
                !readTarget(memory, candidate.m_slotAddress, &currentObjectArray,
                    sizeof(currentObjectArray)))
            {
                continue;
            }
            if (!isReadable(regions, currentObjectArray, 0x30, true)) continue;

            uintptr_t chunks = 0;
            uint32_t maxElements = 0;
            uint32_t currentElements = 0;
            uint32_t maxChunks = 0;
            uint32_t currentChunks = 0;
            if (!readTarget(memory, currentObjectArray + 0x10, &chunks, sizeof(chunks)) ||
                !readTarget(memory, currentObjectArray + 0x20, &maxElements,
                    sizeof(maxElements)) ||
                !readTarget(memory, currentObjectArray + 0x24, &currentElements,
                    sizeof(currentElements)) ||
                !readTarget(memory, currentObjectArray + 0x28, &maxChunks,
                    sizeof(maxChunks)) ||
                !readTarget(memory, currentObjectArray + 0x2c, &currentChunks,
                    sizeof(currentChunks)))
            {
                continue;
            }
            constexpr uint32_t itemsPerChunk = 65536;
            constexpr uint32_t maximumElements = 8 * 1024 * 1024;
            const uint32_t requiredChunks =
                (currentElements + itemsPerChunk - 1) / itemsPerChunk;
            if (!currentElements || !maxElements || currentElements > maxElements ||
                maxElements > maximumElements || !currentChunks || currentChunks > maxChunks ||
                currentChunks < requiredChunks ||
                !isReadable(regions, chunks, currentChunks * sizeof(uintptr_t), true))
            {
                continue;
            }

            if (!validatedCount)
            {
                validatedTarget = currentObjectArray;
                objectArray = currentObjectArray;
                numElements = static_cast<int32_t>(currentElements);
                numChunks = currentChunks;
                ++validatedCount;
            }
            else if (validatedTarget == currentObjectArray)
            {
                ++validatedCount;
            }
            else
            {
                return false;
            }
        }
        return validatedCount > 0 && validatedTarget == objectArray;
    }
}

auto main(const int argc, char** argv) -> int
{
    if (argc != 2)
    {
        std::fprintf(stderr, "usage: %s <pid>\n", argv[0]);
        return 2;
    }
    uintptr_t pidValue = 0;
    if (!parseNumber(argv[1], pidValue)) return 2;
    const int pid = static_cast<int>(pidValue);
    const std::string memoryPath = "/proc/" + std::to_string(pid) + "/mem";
    const int memory = open(memoryPath.c_str(), O_RDONLY | O_CLOEXEC);
    if (memory < 0)
    {
        std::fprintf(stderr, "open %s failed: %s\n", memoryPath.c_str(), std::strerror(errno));
        return 1;
    }

    std::vector<Region> regions;
    uintptr_t loadBias = 0;
    if (!loadRegions(pid, regions, loadBias) || !readExecutableRegions(memory, regions))
    {
        std::fprintf(stderr, "cannot read libUE4 mappings: %s\n", std::strerror(errno));
        close(memory);
        return 1;
    }

    SfaResult sfa{};
    NameResult fname{};
    uintptr_t objectArray = 0;
    int32_t numElements = 0;
    uint32_t numChunks = 0;
    ProcessResult processEvent{};
    TickResult tick{};

    const bool sfaPass = locateSfa(regions, sfa);
    const bool fnamePass = locateFname(regions, fname);
    const bool guobjectPass = locateGuObjectArray(regions, memory, objectArray,
        numElements, numChunks);
    const bool processEventPass = locateProcessEvent(regions, processEvent);
    const bool tickPass = locateTick(regions, tick);

    size_t executableRegions = 0;
    size_t executableBytes = 0;
    for (const auto& region : regions)
    {
        if (region.m_bytes.empty()) continue;
        ++executableRegions;
        executableBytes += region.m_bytes.size();
    }

    std::printf("MINGCHAO_RUNTIME load_bias=0x%" PRIxPTR " pid=%d regions=%zu bytes=%zu\n",
        loadBias, pid, executableRegions, executableBytes);
    std::printf("MINGCHAO_SFA status=%s rule=%s variant=%s address=0x%" PRIxPTR
        " callers=%zu core_span=0x%" PRIx64 " function_span=0x%" PRIx64 "\n",
        sfaPass ? "PASS" : "UNSUPPORTED",
        sfaPass ? sfa.m_rule->m_id : "(none)",
        sfaPass ? sfa.m_rule->m_variant : "(none)", sfa.m_entry, sfa.m_callers,
        sfa.m_coreSpan, sfa.m_functionSpan);
    std::printf("MINGCHAO_FNAME status=%s variant=%s address=0x%" PRIxPTR
        " callers=%zu\n", fnamePass ? "PASS" : "UNSUPPORTED",
        fnamePass ? fname.m_variant : "(none)", fname.m_address, fname.m_callers);
    std::printf("MINGCHAO_GOBJECTS status=%s address=0x%" PRIxPTR
        " num_elements=%d num_chunks=%u\n", guobjectPass ? "PASS" : "UNSUPPORTED",
        objectArray, numElements, numChunks);
    std::printf("MINGCHAO_PROCEVENT status=%s actor=0x%" PRIxPTR
        " uobject=0x%" PRIxPTR "\n", processEventPass ? "PASS" : "UNSUPPORTED",
        processEvent.m_actor, processEvent.m_uobject);
    std::printf("MINGCHAO_UTICK status=%s variant=%s address=0x%" PRIxPTR
        " callers=%zu\n", tickPass ? "PASS" : "UNSUPPORTED",
        tickPass ? tick.m_rule->m_variant : "(none)", tick.m_entry, tick.m_callers);

    close(memory);
    const bool allPassed = sfaPass && fnamePass && guobjectPass && processEventPass && tickPass;
    std::printf("MINGCHAO_RUNTIME_RESULT status=%s passed=%d/5 reason=%s\n",
        allPassed ? "PASS" : "UNSUPPORTED",
        static_cast<int>(sfaPass) + static_cast<int>(fnamePass) +
            static_cast<int>(guobjectPass) + static_cast<int>(processEventPass) +
            static_cast<int>(tickPass),
        allPassed ? "none" : "in_game_stable_rules_no_match");
    return allPassed ? 0 : 1;
}

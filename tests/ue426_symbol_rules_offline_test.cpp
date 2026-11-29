// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/ue426_symbol_rules.h"

#include <elf.h>
#include <cerrno>
#include <cinttypes>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace
{
    using namespace RC::Android;

    struct Segment
    {
        const uint8_t* m_data{ nullptr };
        uintptr_t m_virtualAddress{ 0 };
        size_t m_size{ 0 };
        uint32_t m_flags{ 0 };
        void* m_mapping{ MAP_FAILED };
        size_t m_mappingSize{ 0 };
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

    auto loadSegments(const char* path, std::vector<Segment>& segments, int& file) -> bool
    {
        file = open(path, O_RDONLY | O_CLOEXEC);
        if (file < 0) return false;

        Elf64_Ehdr header{};
        if (pread(file, &header, sizeof(header), 0) != sizeof(header) ||
            std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
            header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_ident[EI_DATA] != ELFDATA2LSB ||
            header.e_machine != EM_AARCH64 || header.e_phnum == 0 ||
            header.e_phentsize != sizeof(Elf64_Phdr))
        {
            return false;
        }

        std::vector<Elf64_Phdr> headers(header.e_phnum);
        const ssize_t tableSize = static_cast<ssize_t>(headers.size() * sizeof(Elf64_Phdr));
        if (pread(file, headers.data(), static_cast<size_t>(tableSize),
            static_cast<off_t>(header.e_phoff)) != tableSize)
        {
            return false;
        }

        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0) return false;
        const uintptr_t pageMask = static_cast<uintptr_t>(pageSize) - 1;
        for (const auto& programHeader : headers)
        {
            if (programHeader.p_type != PT_LOAD || !(programHeader.p_flags & PF_R) ||
                programHeader.p_filesz == 0)
            {
                continue;
            }

            const uintptr_t fileOffset = programHeader.p_offset;
            const uintptr_t mappingOffset = fileOffset & ~pageMask;
            const size_t mappingSize = static_cast<size_t>((fileOffset & pageMask) +
                programHeader.p_filesz);
            void* mapping = mmap(nullptr, mappingSize, PROT_READ, MAP_PRIVATE, file,
                static_cast<off_t>(mappingOffset));
            if (mapping == MAP_FAILED) return false;

            Segment segment{};
            segment.m_data = reinterpret_cast<const uint8_t*>(mapping) +
                (fileOffset & pageMask);
            segment.m_virtualAddress = programHeader.p_vaddr;
            segment.m_size = static_cast<size_t>(programHeader.p_filesz);
            segment.m_flags = programHeader.p_flags;
            segment.m_mapping = mapping;
            segment.m_mappingSize = mappingSize;
            segments.push_back(segment);
        }
        return !segments.empty();
    }

    auto unloadSegments(std::vector<Segment>& segments) -> void
    {
        for (auto& segment : segments)
        {
            if (segment.m_mapping != MAP_FAILED)
                munmap(segment.m_mapping, segment.m_mappingSize);
        }
        segments.clear();
    }

    auto addressToPointer(const std::vector<Segment>& segments, const uintptr_t& address,
        const size_t& size) -> const uint8_t*
    {
        for (const auto& segment : segments)
        {
            if (address < segment.m_virtualAddress ||
                address - segment.m_virtualAddress >= segment.m_size)
            {
                continue;
            }
            const size_t offset = static_cast<size_t>(address - segment.m_virtualAddress);
            return size <= segment.m_size - offset ? segment.m_data + offset : nullptr;
        }
        return nullptr;
    }

    auto scanUnique(const std::vector<Segment>& segments, const InstructionPattern* pattern,
        const size_t& patternCount, uintptr_t& address, size_t& candidateCount) -> bool
    {
        address = 0;
        candidateCount = 0;
        for (const auto& segment : segments)
        {
            if (!(segment.m_flags & PF_X)) continue;
            uintptr_t offset = 0;
            size_t segmentCandidates = 0;
            findUniqueInstructionSequence(segment.m_data, segment.m_size, pattern,
                patternCount, offset, segmentCandidates);
            if (!segmentCandidates) continue;
            if (!candidateCount) address = segment.m_virtualAddress + offset;
            candidateCount += segmentCandidates;
            if (candidateCount > 1) return false;
        }
        return candidateCount == 1;
    }

    auto countCallers(const std::vector<Segment>& segments, const uintptr_t& target) -> size_t
    {
        size_t count = 0;
        for (const auto& segment : segments)
        {
            if (!(segment.m_flags & PF_X)) continue;
            count += countDirectBranchCallers(segment.m_data, segment.m_size,
                segment.m_virtualAddress, target);
        }
        return count;
    }

    auto resolveString(const std::vector<Segment>& segments, const uintptr_t& entry,
        const uintptr_t& offset, const char* expected) -> bool
    {
        const uint32_t* instructions = reinterpret_cast<const uint32_t*>(
            addressToPointer(segments, entry + offset, sizeof(uint32_t) * 2));
        if (!instructions) return false;
        PageRelativeTarget target{};
        if (!resolveAdrpAddOrLdr(instructions[0], instructions[1], entry + offset, target))
            return false;
        const size_t size = std::strlen(expected) + 1;
        const uint8_t* text = addressToPointer(segments, target.m_address, size);
        return text && std::memcmp(text, expected, size) == 0;
    }
}

auto main(const int argc, char** argv) -> int
{
    if (argc != 6)
    {
        std::fprintf(stderr, "usage: %s <libUE4.so> <actor> <uobject> <tick> <negative>\n",
            argv[0]);
        return 2;
    }

    uintptr_t knownActor = 0;
    uintptr_t knownUObject = 0;
    uintptr_t knownTick = 0;
    uintptr_t negative = 0;
    if (!parseNumber(argv[2], knownActor) || !parseNumber(argv[3], knownUObject) ||
        !parseNumber(argv[4], knownTick) || !parseNumber(argv[5], negative))
    {
        return 2;
    }

    std::vector<Segment> segments;
    int file = -1;
    if (!loadSegments(argv[1], segments, file))
    {
        std::fprintf(stderr, "cannot load ELF segments: %s\n", std::strerror(errno));
        if (file >= 0) close(file);
        return 1;
    }
    close(file);

    const auto& processRule = getProcessEventRule();
    uintptr_t processBody = 0;
    size_t processCandidates = 0;
    const bool processUnique = scanUnique(segments, processRule.m_actorBody,
        processRule.m_actorBodyCount, processBody, processCandidates);
    uintptr_t actor = 0;
    uintptr_t uobject = 0;
    if (processUnique)
    {
        actor = processBody - processRule.m_actorBodyOffset;
        const uint32_t* nextPrologue = reinterpret_cast<const uint32_t*>(
            addressToPointer(segments, actor + processRule.m_functionSpan, sizeof(uint32_t)));
        if (!nextPrologue || *nextPrologue != processRule.m_nextFunctionPrologue)
        {
            processCandidates = 0;
        }
        const uint32_t* branch = reinterpret_cast<const uint32_t*>(
            addressToPointer(segments, actor + processRule.m_tailBranchOffset, sizeof(uint32_t)));
        if (!branch || !resolveUnconditionalBranch(*branch,
            actor + processRule.m_tailBranchOffset, uobject))
        {
            processCandidates = 0;
        }
    }

    uintptr_t tick = 0;
    const WorldTickRule* tickRule = nullptr;
    size_t tickCandidates = 0;
    uintptr_t uniqueTickCandidate = 0;
    size_t successfulTicks = 0;
    const char* tickFailure = "none";
    for (size_t index = 0; index < getWorldTickRuleCount(); ++index)
    {
        const auto& rule = getWorldTickRules()[index];
        uintptr_t candidate = 0;
        size_t candidates = 0;
        if (!scanUnique(segments, rule.m_entry, rule.m_entryCount, candidate, candidates))
        {
            tickCandidates += candidates;
            continue;
        }
        if (!uniqueTickCandidate)
        {
            uniqueTickCandidate = candidate;
            tickCandidates = 1;
        }
        else if (uniqueTickCandidate != candidate)
        {
            ++tickCandidates;
        }

        const size_t tailSize = rule.m_tailCount * sizeof(uint32_t);
        const uint8_t* tail = addressToPointer(segments,
            candidate + rule.m_functionSpan - tailSize, tailSize);
        if (!tail || !matchInstructionSequence(tail, tailSize, rule.m_tail,
            rule.m_tailCount))
        {
            tickFailure = "tail";
            continue;
        }
        if (!resolveString(segments, candidate, 0x44, "WorldTickMisc"))
        {
            tickFailure = "first_string";
            continue;
        }
        if (rule.m_validateSecondString &&
            !resolveString(segments, candidate, 0x54, "EventWait/WorldTickMisc"))
        {
            tickFailure = "second_string";
            continue;
        }

        const size_t callers = countCallers(segments, candidate);
        if (callers < rule.m_minCallers || callers > rule.m_maxCallers)
        {
            tickFailure = "callers";
            continue;
        }
        tick = candidate;
        tickRule = &rule;
        ++successfulTicks;
    }

    const bool processPass = processCandidates == 1 && processUnique && actor == knownActor &&
        uobject == knownUObject;
    const bool tickPass = successfulTicks == 1 && tick == knownTick && tickRule;
    std::printf("process_event candidates=%zu actor=0x%" PRIxPTR " uobject=0x%" PRIxPTR
        " expected_actor=0x%" PRIxPTR " expected_uobject=0x%" PRIxPTR "\n",
        processCandidates, actor, uobject, knownActor, knownUObject);
    if (tickRule)
    {
        std::printf("world_tick rule=%s variant=%s candidates=%zu entry=0x%" PRIxPTR
            " callers=%zu span=0x%x\n", tickRule->m_id, tickRule->m_variant,
            tickCandidates, tick, countCallers(segments, tick), tickRule->m_functionSpan);
    }
    else
    {
        std::printf("world_tick candidates=%zu entry=0x%" PRIxPTR " failure=%s\n",
            tickCandidates, tick, tickFailure);
    }

    unloadSegments(segments);
    if (negative)
    {
        if (processCandidates || tickCandidates)
        {
            std::printf("OFFLINE_REMAINING_FAILED reason=unexpected_match\n");
            return 1;
        }
        std::printf("OFFLINE_REMAINING_NEGATIVE_PASS\n");
        return 0;
    }
    if (!processPass || !tickPass)
    {
        std::printf("OFFLINE_REMAINING_FAILED process=%d tick=%d\n",
            processPass, tickPass);
        return 1;
    }
    std::printf("OFFLINE_REMAINING_PASS\n");
    return 0;
}

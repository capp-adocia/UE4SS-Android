// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/aarch64_scanner.h"
#include "zygisk/static_find_object_rule.h"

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

    auto parseNumber(const char* value, uintptr_t& result) -> bool
    {
        char* end = nullptr;
        errno = 0;
        const unsigned long long parsed = std::strtoull(value, &end, 0);
        if (errno || !end || *end) return false;
        result = static_cast<uintptr_t>(parsed);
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

        std::vector<Elf64_Phdr> programHeaders(header.e_phnum);
        const off_t tableOffset = static_cast<off_t>(header.e_phoff);
        const ssize_t tableSize = static_cast<ssize_t>(programHeaders.size() * sizeof(Elf64_Phdr));
        if (pread(file, programHeaders.data(), static_cast<size_t>(tableSize), tableOffset) != tableSize)
            return false;

        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0) return false;
        for (const auto& programHeader : programHeaders)
        {
            if (programHeader.p_type != PT_LOAD || !(programHeader.p_flags & PF_R) ||
                programHeader.p_filesz == 0)
            {
                continue;
            }

            const uintptr_t pageMask = static_cast<uintptr_t>(pageSize) - 1;
            const uintptr_t fileOffset = programHeader.p_offset;
            const uintptr_t mappingOffset = fileOffset & ~pageMask;
            const size_t mappingSize = static_cast<size_t>((fileOffset & pageMask) + programHeader.p_filesz);
            void* mapping = mmap(nullptr, mappingSize, PROT_READ, MAP_PRIVATE, file,
                static_cast<off_t>(mappingOffset));
            if (mapping == MAP_FAILED) return false;

            Segment segment{};
            segment.m_data = reinterpret_cast<const uint8_t*>(mapping) + (fileOffset & pageMask);
            segment.m_virtualAddress = programHeader.p_vaddr;
            segment.m_size = static_cast<size_t>(programHeader.p_filesz);
            segment.m_flags = programHeader.p_flags;
            segment.m_mapping = mapping;
            segment.m_mappingSize = mappingSize;
            segments.push_back(segment);
        }
        return !segments.empty();
    }

    auto findAnchor(const std::vector<Segment>& segments, const InstructionAnchor& anchor,
        uintptr_t& virtualAddress, size_t& candidateCount) -> bool
    {
        virtualAddress = 0;
        candidateCount = 0;
        for (const auto& segment : segments)
        {
            if (!(segment.m_flags & PF_X)) continue;
            uintptr_t offset = 0;
            size_t segmentCandidates = 0;
            findUniqueInstructionSequence(segment.m_data, segment.m_size, anchor.m_pattern,
                anchor.m_patternCount, offset, segmentCandidates);
            if (segmentCandidates == 0) continue;
            if (candidateCount == 0) virtualAddress = segment.m_virtualAddress + offset;
            candidateCount += segmentCandidates;
            if (candidateCount > 1) return false;
        }
        return candidateCount == 1;
    }

    auto findAnchorAtOffset(const std::vector<Segment>& segments, const InstructionAnchor& anchor,
        const uintptr_t& functionAddress, uintptr_t& virtualAddress, size_t& candidateCount) -> bool
    {
        virtualAddress = 0;
        candidateCount = 0;
        const uintptr_t firstAddress = functionAddress + anchor.m_minOffset;
        const uintptr_t lastAddress = functionAddress + anchor.m_maxOffset;
        const size_t patternSize = anchor.m_patternCount * sizeof(uint32_t);
        for (const auto& segment : segments)
        {
            if (!(segment.m_flags & PF_X) || firstAddress < segment.m_virtualAddress ||
                lastAddress >= segment.m_virtualAddress + segment.m_size ||
                segment.m_virtualAddress + segment.m_size - lastAddress < patternSize)
            {
                continue;
            }

            for (uintptr_t address = firstAddress; address <= lastAddress; address += sizeof(uint32_t))
            {
                const auto* data = segment.m_data + (address - segment.m_virtualAddress);
                if (!matchInstructionSequence(data,
                    segment.m_size - static_cast<size_t>(address - segment.m_virtualAddress),
                    anchor.m_pattern, anchor.m_patternCount))
                {
                    continue;
                }
                if (candidateCount == 0) virtualAddress = address;
                ++candidateCount;
                if (candidateCount > 1) return false;
            }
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

    auto containsVirtualAddress(const std::vector<Segment>& segments, const uintptr_t& address) -> bool
    {
        for (const auto& segment : segments)
        {
            if (address >= segment.m_virtualAddress &&
                address - segment.m_virtualAddress < segment.m_size)
            {
                return true;
            }
        }
        return false;
    }

    auto addressToPointer(const std::vector<Segment>& segments, const uintptr_t& address) -> const uint8_t*
    {
        for (const auto& segment : segments)
        {
            if (address >= segment.m_virtualAddress &&
                address - segment.m_virtualAddress < segment.m_size)
            {
                return segment.m_data + (address - segment.m_virtualAddress);
            }
        }
        return nullptr;
    }

    auto unloadSegments(std::vector<Segment>& segments) -> void
    {
        for (auto& segment : segments)
        {
            if (segment.m_mapping != MAP_FAILED) munmap(segment.m_mapping, segment.m_mappingSize);
        }
        segments.clear();
    }
}

auto main(const int argc, char** argv) -> int
{
    if (argc < 3 || argc > 4)
    {
        std::fprintf(stderr, "usage: %s <libUE4.so> <rule-index> [known-entry]\n", argv[0]);
        return 2;
    }

    uintptr_t ruleIndex = 0;
    uintptr_t knownEntry = 0;
    if (!parseNumber(argv[2], ruleIndex) || ruleIndex >= getStaticFindObjectRuleCount() ||
        (argc == 4 && !parseNumber(argv[3], knownEntry)))
    {
        std::fprintf(stderr, "invalid rule index or known entry\n");
        return 2;
    }

    std::vector<Segment> segments;
    int file = -1;
    if (!loadSegments(argv[1], segments, file))
    {
        std::fprintf(stderr, "cannot load executable segments: %s\n", std::strerror(errno));
        if (file >= 0) close(file);
        unloadSegments(segments);
        return 1;
    }
    close(file);

    const auto& rule = getStaticFindObjectRules()[ruleIndex];
    uintptr_t functionAddress = 0;
    size_t entryCandidates = 0;
    if (!findAnchor(segments, rule.m_anchors[0], functionAddress, entryCandidates))
    {
        std::printf("OFFLINE_SCAN_FAILED rule=%s variant=%s reason=entry candidates=%zu\n",
            rule.m_id, rule.m_variant, entryCandidates);
        for (size_t index = 1; index < rule.m_anchorCount; ++index)
        {
            uintptr_t candidateAddress = 0;
            size_t candidates = 0;
            findAnchor(segments, rule.m_anchors[index], candidateAddress, candidates);
            std::printf("unbound_anchor=%s candidates=%zu address=0x%" PRIxPTR "\n",
                rule.m_anchors[index].m_name, candidates, candidateAddress);
        }
        unloadSegments(segments);
        return 1;
    }
    if (knownEntry && functionAddress != knownEntry)
    {
        std::printf("OFFLINE_SCAN_FAILED rule=%s reason=symbol entry=0x%" PRIxPTR
            " expected=0x%" PRIxPTR "\n", rule.m_id, functionAddress, knownEntry);
        unloadSegments(segments);
        return 1;
    }
    std::printf("entry=0x%" PRIxPTR "\n", functionAddress);

    uintptr_t epilogueAddress = 0;
    uintptr_t tailAddress = 0;
    const InstructionAnchor* tailAnchor = nullptr;
    for (size_t index = 0; index < rule.m_anchorCount; ++index)
    {
        const auto& anchor = rule.m_anchors[index];
        uintptr_t address = 0;
        size_t candidates = 0;
        const bool found = index == 0 ?
            findAnchor(segments, anchor, address, candidates) :
            findAnchorAtOffset(segments, anchor, functionAddress, address, candidates);
        if (!found)
        {
            std::printf("OFFLINE_SCAN_FAILED rule=%s reason=%s candidates=%zu\n",
                rule.m_id, anchor.m_name, candidates);
            unloadSegments(segments);
            return 1;
        }

        const uintptr_t offset = address - functionAddress;
        if (offset < anchor.m_minOffset || offset > anchor.m_maxOffset)
        {
            std::printf("OFFLINE_SCAN_FAILED rule=%s reason=offset anchor=%s offset=0x%" PRIxPTR
                " expected=0x%x..0x%x\n", rule.m_id, anchor.m_name, offset,
                anchor.m_minOffset, anchor.m_maxOffset);
            unloadSegments(segments);
            return 1;
        }

        if (anchor.m_resolvePageReference)
        {
            uint32_t first = 0;
            uint32_t second = 0;
            const uint8_t* instruction = addressToPointer(segments, address);
            if (!instruction)
            {
                std::printf("OFFLINE_SCAN_FAILED rule=%s reason=unmapped_anchor anchor=%s\n",
                    rule.m_id, anchor.m_name);
                unloadSegments(segments);
                return 1;
            }
            std::memcpy(&first, instruction, sizeof(first));
            std::memcpy(&second, instruction + sizeof(first), sizeof(second));
            PageRelativeTarget target{};
            if (!resolveAdrpAddOrLdr(first, second, address, target) ||
                !containsVirtualAddress(segments, target.m_address))
            {
                std::printf("OFFLINE_SCAN_FAILED rule=%s reason=data_reference anchor=%s\n",
                    rule.m_id, anchor.m_name);
                unloadSegments(segments);
                return 1;
            }
            std::printf("anchor=%s candidates=%zu offset=0x%" PRIxPTR " target=0x%" PRIxPTR "\n",
                anchor.m_name, candidates, offset, target.m_address);
        }
        else
        {
            std::printf("anchor=%s candidates=%zu offset=0x%" PRIxPTR "\n",
                anchor.m_name, candidates, offset);
        }

        if (std::strcmp(anchor.m_name, "epilogue") == 0) epilogueAddress = address;
        if (std::strcmp(anchor.m_name, "tail") == 0)
        {
            tailAddress = address;
            tailAnchor = &anchor;
        }
    }

    const uintptr_t coreSpan = epilogueAddress - functionAddress;
    const uintptr_t functionSpan = tailAnchor ?
        tailAddress + tailAnchor->m_patternCount * sizeof(uint32_t) - functionAddress : 0;
    const size_t callerCount = countCallers(segments, functionAddress);
    if (coreSpan < rule.m_minCoreSpan || coreSpan > rule.m_maxCoreSpan ||
        functionSpan < rule.m_minFunctionSpan || functionSpan > rule.m_maxFunctionSpan ||
        callerCount < rule.m_minDirectCallers || callerCount > rule.m_maxDirectCallers)
    {
        std::printf("OFFLINE_SCAN_FAILED rule=%s reason=validation core_span=0x%" PRIxPTR
            " function_span=0x%" PRIxPTR " callers=%zu\n", rule.m_id, coreSpan, functionSpan,
            callerCount);
        unloadSegments(segments);
        return 1;
    }

    std::printf("OFFLINE_SCAN_PASS rule=%s variant=%s family=%s entry=0x%" PRIxPTR
        " core_span=0x%" PRIxPTR " function_span=0x%" PRIxPTR " callers=%zu\n",
        rule.m_id, rule.m_variant, rule.m_engineFamily, functionAddress, coreSpan,
        functionSpan, callerCount);
    unloadSegments(segments);
    return 0;
}

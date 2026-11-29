// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/aarch64_scanner.h"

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
        void* m_mapping{ MAP_FAILED };
        size_t m_mappingSize{ 0 };
    };

    auto parseNumber(const char* text, uint32_t& value) -> bool
    {
        char* end = nullptr;
        errno = 0;
        const unsigned long parsed = std::strtoul(text, &end, 0);
        if (errno || !end || *end) return false;
        value = static_cast<uint32_t>(parsed);
        return true;
    }

    auto parsePattern(const char* text, InstructionPattern& pattern) -> bool
    {
        char value[32]{};
        std::snprintf(value, sizeof(value), "%s", text);
        char* separator = std::strchr(value, ':');
        if (separator) *separator++ = '\0';
        if (!parseNumber(value, pattern.m_expected)) return false;
        pattern.m_mask = 0xffffffffu;
        return !separator || parseNumber(separator, pattern.m_mask);
    }

    auto loadSegments(const char* path, std::vector<Segment>& segments, int& file) -> bool
    {
        file = open(path, O_RDONLY | O_CLOEXEC);
        if (file < 0) return false;

        Elf64_Ehdr header{};
        if (pread(file, &header, sizeof(header), 0) != sizeof(header) ||
            std::memcmp(header.e_ident, ELFMAG, SELFMAG) != 0 ||
            header.e_ident[EI_CLASS] != ELFCLASS64 || header.e_machine != EM_AARCH64 ||
            header.e_phnum == 0 || header.e_phentsize != sizeof(Elf64_Phdr))
        {
            return false;
        }

        std::vector<Elf64_Phdr> programHeaders(header.e_phnum);
        const ssize_t tableSize = static_cast<ssize_t>(programHeaders.size() * sizeof(Elf64_Phdr));
        if (pread(file, programHeaders.data(), static_cast<size_t>(tableSize),
            static_cast<off_t>(header.e_phoff)) != tableSize)
        {
            return false;
        }

        const long pageSize = sysconf(_SC_PAGESIZE);
        if (pageSize <= 0) return false;
        const uintptr_t pageMask = static_cast<uintptr_t>(pageSize) - 1;
        for (const auto& headerEntry : programHeaders)
        {
            if (headerEntry.p_type != PT_LOAD || !(headerEntry.p_flags & PF_R) ||
                !(headerEntry.p_flags & PF_X) || headerEntry.p_filesz == 0)
            {
                continue;
            }

            const uintptr_t mappingOffset = headerEntry.p_offset & ~pageMask;
            const size_t mappingSize = static_cast<size_t>((headerEntry.p_offset & pageMask) +
                headerEntry.p_filesz);
            void* mapping = mmap(nullptr, mappingSize, PROT_READ, MAP_PRIVATE, file,
                static_cast<off_t>(mappingOffset));
            if (mapping == MAP_FAILED) return false;

            Segment segment{};
            segment.m_data = reinterpret_cast<const uint8_t*>(mapping) +
                (headerEntry.p_offset & pageMask);
            segment.m_virtualAddress = headerEntry.p_vaddr;
            segment.m_size = static_cast<size_t>(headerEntry.p_filesz);
            segment.m_mapping = mapping;
            segment.m_mappingSize = mappingSize;
            segments.push_back(segment);
        }
        return !segments.empty();
    }
}

auto main(const int argc, char** argv) -> int
{
    const bool findXref = argc == 4 && std::strcmp(argv[2], "--xref") == 0;
    const bool countCallers = argc == 4 && std::strcmp(argv[2], "--callers") == 0;
    const bool scanGObjects = argc == 3 && std::strcmp(argv[2], "--gobjects") == 0;
    if (argc < 3)
    {
        std::fprintf(stderr, "usage: %s <libUE4.so> <word[:mask]>...\n"
            "       %s <libUE4.so> --xref <target-address>\n"
            "       %s <libUE4.so> --callers <target-address>\n"
            "       %s <libUE4.so> --gobjects\n",
            argv[0], argv[0], argv[0], argv[0]);
        return 2;
    }

    std::vector<InstructionPattern> pattern;
    uint32_t analysisTarget = 0;
    if (findXref || countCallers)
    {
        if (!parseNumber(argv[3], analysisTarget))
        {
            std::fprintf(stderr, "invalid analysis target: %s\n", argv[3]);
            return 2;
        }
    }
    else if (!scanGObjects)
    {
        pattern.resize(static_cast<size_t>(argc - 2));
        for (int index = 2; index < argc; ++index)
        {
            if (!parsePattern(argv[index], pattern[static_cast<size_t>(index - 2)]))
            {
                std::fprintf(stderr, "invalid pattern word: %s\n", argv[index]);
                return 2;
            }
        }
    }

    std::vector<Segment> segments;
    int file = -1;
    if (!loadSegments(argv[1], segments, file))
    {
        std::fprintf(stderr, "cannot load executable segments: %s\n", std::strerror(errno));
        if (file >= 0) close(file);
        return 1;
    }
    close(file);

    if (scanGObjects)
    {
        ObjectArrayReferenceScan result{};
        for (const auto& segment : segments)
        {
            ObjectArrayReferenceScan segmentResult{};
            scanObjectArrayReferences(segment.m_data, segment.m_size, segment.m_virtualAddress,
                segmentResult);
            result.m_accessCount += segmentResult.m_accessCount;
            result.m_overflow |= segmentResult.m_overflow;
            for (size_t index = 0; index < segmentResult.m_candidateCount; ++index)
            {
                const auto& candidate = segmentResult.m_candidates[index];
                size_t mergedIndex = 0;
                for (; mergedIndex < result.m_candidateCount; ++mergedIndex)
                {
                    if (result.m_candidates[mergedIndex].m_slotAddress == candidate.m_slotAddress)
                    {
                        if (result.m_candidates[mergedIndex].m_loaded == candidate.m_loaded)
                        {
                            result.m_candidates[mergedIndex].m_accessCount += candidate.m_accessCount;
                            break;
                        }
                    }
                }
                if (mergedIndex != result.m_candidateCount) continue;
                if (result.m_candidateCount == g_maxObjectArrayReferenceCandidates)
                {
                    result.m_overflow = true;
                    break;
                }
                result.m_candidates[result.m_candidateCount++] = candidate;
            }
        }
        for (size_t index = 0; index < result.m_candidateCount; ++index)
        {
            const auto& candidate = result.m_candidates[index];
            std::printf("gobjects_candidate=%zu slot=0x%" PRIxPTR " accesses=%zu loaded=%d\n",
                index + 1, candidate.m_slotAddress, candidate.m_accessCount,
                candidate.m_loaded);
        }
        std::printf("gobjects_candidates=%zu accesses=%zu overflow=%d\n",
            result.m_candidateCount, result.m_accessCount, result.m_overflow);
        for (auto& segment : segments) munmap(segment.m_mapping, segment.m_mappingSize);
        return result.m_candidateCount && !result.m_overflow ? 0 : 1;
    }

    if (findXref)
    {
        size_t xrefCount = 0;
        for (const auto& segment : segments)
        {
            constexpr size_t lookaheadInstructions = 8;
            if (segment.m_size < sizeof(uint32_t) * 2) continue;
            for (size_t offset = 0; offset <= segment.m_size - sizeof(uint32_t); offset += sizeof(uint32_t))
            {
                uint32_t first = 0;
                std::memcpy(&first, segment.m_data + offset, sizeof(first));
                if ((first & 0x9f000000u) != 0x90000000u) continue;

                bool found = false;
                for (size_t lookahead = 1; lookahead <= lookaheadInstructions; ++lookahead)
                {
                    const size_t secondOffset = offset + lookahead * sizeof(uint32_t);
                    if (secondOffset + sizeof(uint32_t) > segment.m_size) break;
                    uint32_t second = 0;
                    std::memcpy(&second, segment.m_data + secondOffset, sizeof(second));
                    PageRelativeTarget target{};
                    if (resolveAdrpAddOrLdr(first, second, segment.m_virtualAddress + offset, target) &&
                        target.m_address == analysisTarget)
                    {
                        found = true;
                        break;
                    }
                }
                if (!found) continue;
                std::printf("xref=%zu address=0x%" PRIxPTR " loaded=%d\n", ++xrefCount,
                    segment.m_virtualAddress + offset, 0);
            }
        }
        std::printf("xrefs=%zu target=0x%x\n", xrefCount, analysisTarget);
        for (auto& segment : segments) munmap(segment.m_mapping, segment.m_mappingSize);
        return xrefCount ? 0 : 1;
    }

    if (countCallers)
    {
        size_t callerCount = 0;
        for (const auto& segment : segments)
        {
            callerCount += countDirectBranchCallers(segment.m_data, segment.m_size,
                segment.m_virtualAddress, analysisTarget);
        }
        std::printf("callers=%zu target=0x%x\n", callerCount, analysisTarget);
        for (auto& segment : segments) munmap(segment.m_mapping, segment.m_mappingSize);
        return 0;
    }

    constexpr size_t maxCandidates = 64;
    size_t candidateCount = 0;
    bool truncated = false;
    for (const auto& segment : segments)
    {
        const size_t patternSize = pattern.size() * sizeof(uint32_t);
        if (segment.m_size < patternSize) continue;
        for (size_t offset = 0; offset <= segment.m_size - patternSize; offset += sizeof(uint32_t))
        {
            if (!matchInstructionSequence(segment.m_data + offset, segment.m_size - offset,
                pattern.data(), pattern.size()))
            {
                continue;
            }
            ++candidateCount;
            std::printf("candidate=%zu address=0x%" PRIxPTR "\n", candidateCount,
                segment.m_virtualAddress + offset);
            if (candidateCount == maxCandidates)
            {
                truncated = true;
                break;
            }
        }
        if (truncated) break;
    }
    std::printf("candidates=%zu words=%zu truncated=%d\n", candidateCount, pattern.size(),
        truncated);

    for (auto& segment : segments) munmap(segment.m_mapping, segment.m_mappingSize);
    return candidateCount ? 0 : 1;
}

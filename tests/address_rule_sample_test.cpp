// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "zygisk/aarch64_scanner.h"
#include "zygisk/static_find_object_rule.h"

#include <array>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace
{
    using namespace RC::Android;

    auto parseNumber(const char* value, uintptr_t& result) -> bool
    {
        char* end = nullptr;
        errno = 0;
        const unsigned long long parsed = std::strtoull(value, &end, 0);
        if (errno || !end || *end) return false;
        result = static_cast<uintptr_t>(parsed);
        return true;
    }
}

auto main(const int argc, char** argv) -> int
{
    if (argc != 4)
    {
        std::fprintf(stderr, "usage: %s <libUE4.so> <rule-index> <function-offset>\n", argv[0]);
        return 2;
    }

    uintptr_t ruleIndex = 0;
    uintptr_t functionOffset = 0;
    if (!parseNumber(argv[2], ruleIndex) || !parseNumber(argv[3], functionOffset) ||
        ruleIndex >= getStaticFindObjectRuleCount())
    {
        std::fprintf(stderr, "invalid rule index or function offset\n");
        return 2;
    }

    const auto& rule = getStaticFindObjectRules()[ruleIndex];
    constexpr size_t windowSize = 0x400;
    std::array<uint8_t, windowSize> data{};
    const int file = open(argv[1], O_RDONLY | O_CLOEXEC);
    if (file < 0 || pread(file, data.data(), data.size(), static_cast<off_t>(functionOffset)) !=
        static_cast<ssize_t>(data.size()))
    {
        std::fprintf(stderr, "cannot read function window: %s\n", std::strerror(errno));
        if (file >= 0) close(file);
        return 1;
    }
    close(file);

    std::printf("rule=%s variant=%s family=%s function=0x%zx\n",
        rule.m_id, rule.m_variant, rule.m_engineFamily,
        static_cast<size_t>(functionOffset));
    for (size_t index = 0; index < rule.m_anchorCount; ++index)
    {
        const auto& anchor = rule.m_anchors[index];
        uintptr_t address = 0;
        size_t candidateCount = 0;
        if (!findUniqueInstructionSequence(data.data(), data.size(), anchor.m_pattern,
            anchor.m_patternCount, address, candidateCount))
        {
            std::printf("anchor=%s fail candidates=%zu\n", anchor.m_name, candidateCount);
            return 1;
        }
        const uintptr_t offset = anchor.m_minOffset == anchor.m_maxOffset ?
            anchor.m_minOffset : address;
        std::printf("anchor=%s candidates=%zu offset=0x%zx\n", anchor.m_name, candidateCount,
            static_cast<size_t>(offset));
        for (size_t anchorIndex = 0; anchorIndex < rule.m_anchorCount; ++anchorIndex)
        {
            const auto& expected = rule.m_anchors[anchorIndex];
            if (std::strcmp(expected.m_name, anchor.m_name) == 0)
            {
                if (address < expected.m_minOffset || address > expected.m_maxOffset)
                {
                    std::printf("anchor=%s offset_out_of_range\n", anchor.m_name);
                    return 1;
                }
                break;
            }
        }
    }
    return 0;
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "aarch64_relocator.h"
#include "hook_engine.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sys/mman.h>
#include <unistd.h>

namespace
{
    using namespace RC::Android;

    auto fail(const char* message) -> int
    {
        std::fprintf(stderr, "M8_RELOCATOR_TEST_FAILED %s\n", message);
        return 1;
    }

    auto expectRelocation(
        const uint32_t& instruction,
        const uintptr_t& originalAddress,
        const uintptr_t& relocatedAddress,
        const uintptr_t& expectedTarget,
        uint32_t& relocatedInstruction) -> bool
    {
        const InstructionRelocation relocation =
            relocateInstruction(instruction, originalAddress, relocatedAddress);
        if (relocation.m_failure != InstructionRelocationFailure::NONE ||
            !relocation.m_pcRelative || relocation.m_target != expectedTarget) return false;
        relocatedInstruction = relocation.m_instruction;
        return true;
    }

    auto runValidationTests(void) -> bool
    {
        const long pageSizeValue = sysconf(_SC_PAGESIZE);
        if (pageSizeValue <= 0) return false;
        const auto pageSize = static_cast<size_t>(pageSizeValue);
        void* mapping = mmap(nullptr, pageSize, PROT_READ | PROT_WRITE,
            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
        if (mapping == MAP_FAILED) return false;
        const uint32_t firstInstruction = 0xd10483ffu;
        std::memcpy(mapping, &firstInstruction, sizeof(firstInstruction));
        if (mprotect(mapping, pageSize, PROT_READ | PROT_EXEC) != 0)
        {
            munmap(mapping, pageSize);
            return false;
        }

        const auto replacement = reinterpret_cast<uintptr_t>(mapping);
        HookInstallRequest request;
        request.m_target = replacement;
        request.m_replacement = replacement;
        request.m_functionSize = 64;
        request.m_expectedInstruction = firstInstruction;
        request.m_name = "validation_target";
        if (g_hookEngine.validate(request) != HookFailure::NONE)
        {
            std::fprintf(stderr, "valid request failure=%s\n", getHookFailureName(g_hookEngine.validate(request)));
            munmap(mapping, pageSize);
            return false;
        }

        request.m_target += 1;
        if (g_hookEngine.validate(request) != HookFailure::INVALID_BOUNDARY)
        {
            std::fprintf(stderr, "boundary failure=%s\n", getHookFailureName(g_hookEngine.validate(request)));
            munmap(mapping, pageSize);
            return false;
        }

        request.m_target -= 1;
        request.m_functionSize = sizeof(uint32_t);
        if (g_hookEngine.validate(request) != HookFailure::FUNCTION_TOO_SHORT)
        {
            std::fprintf(stderr, "short failure=%s\n", getHookFailureName(g_hookEngine.validate(request)));
            munmap(mapping, pageSize);
            return false;
        }

        request.m_functionSize = 64;
        request.m_expectedInstruction ^= 1u;
        const HookFailure unexpected = g_hookEngine.validate(request);
        if (unexpected != HookFailure::UNEXPECTED_INSTRUCTION)
        {
            std::fprintf(stderr, "unexpected failure=%s\n", getHookFailureName(unexpected));
            munmap(mapping, pageSize);
            return false;
        }
        munmap(mapping, pageSize);
        return true;
    }
}

auto main(const int argc, const char** argv) -> int
{
    if (argc != 2) return fail("expected output path");
    constexpr uintptr_t originalBase = 0x100000000;
    constexpr uintptr_t relocatedBase = 0x100001000;

    constexpr uint32_t adrp = 0x90000000u;
    constexpr uint32_t add = 0x91008000u;
    constexpr uint32_t branch = 0x14000002u;
    constexpr uint32_t loadLiteral = 0x58000041u;
    constexpr uint32_t returnInstruction = 0xd65f03c0u;
    constexpr uint32_t literalData = 0x12345678u;

    uint32_t relocatedAdrp = 0;
    uint32_t relocatedBranch = 0;
    uint32_t relocatedLoad = 0;
    if (!expectRelocation(adrp, originalBase, relocatedBase, originalBase, relocatedAdrp))
        return fail("ADRP relocation mismatch");
    if (!expectRelocation(branch, originalBase + 8, relocatedBase + 8,
        originalBase + 16, relocatedBranch)) return fail("B relocation mismatch");
    if (!expectRelocation(loadLiteral, originalBase + 12, relocatedBase + 12,
        originalBase + 20, relocatedLoad)) return fail("LDR literal relocation mismatch");

    const InstructionRelocation invalidAddress =
        relocateInstruction(branch, originalBase + 2, relocatedBase);
    if (invalidAddress.m_failure != InstructionRelocationFailure::INVALID_ADDRESS)
        return fail("unaligned instruction was accepted");

    const InstructionRelocation outOfRange =
        relocateInstruction(branch, originalBase, originalBase + 0x08000010);
    if (outOfRange.m_failure != InstructionRelocationFailure::OUT_OF_RANGE)
        return fail("out-of-range branch was accepted");

    if (!runValidationTests()) return fail("HookEngine rejection path mismatch");

    const uint32_t instructions[]{
        relocatedAdrp,
        add,
        relocatedBranch,
        relocatedLoad,
        returnInstruction,
        literalData
    };
    std::ofstream output(argv[1], std::ios::binary);
    if (!output) return fail("cannot create relocation fixture");
    output.write(reinterpret_cast<const char*>(instructions), sizeof(instructions));
    if (!output) return fail("cannot write relocation fixture");

    std::printf("M8_RELOCATOR_TEST_PASS adrp=0x%08x branch=0x%08x ldr=0x%08x\n",
        relocatedAdrp, relocatedBranch, relocatedLoad);
    return 0;
}

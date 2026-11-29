// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "hook_engine.h"
#include "aarch64_relocator.h"

#include <algorithm>
#include <cerrno>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <dlfcn.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>
#include <vector>

#ifdef __ANDROID__
#include <android/log.h>
#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_HookEngine", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_HookEngine", __VA_ARGS__)
#else
#include <cstdio>
#define LOG_INFO(...) std::printf(__VA_ARGS__)
#define LOG_ERROR(...) std::fprintf(stderr, __VA_ARGS__)
#endif

namespace RC::Android
{
    namespace
    {
        constexpr uintptr_t g_branchRange = 0x08000000;

        struct Mapping
        {
            uintptr_t m_start{ 0 };
            uintptr_t m_end{ 0 };
            int m_protection{ 0 };
            bool m_executable{ false };
        };

        auto parseProtection(const char* permissions) -> int
        {
            int protection = 0;
            if (permissions[0] == 'r') protection |= PROT_READ;
            if (permissions[1] == 'w') protection |= PROT_WRITE;
            if (permissions[2] == 'x') protection |= PROT_EXEC;
            return protection;
        }

        auto readMappings(void) -> std::vector<Mapping>
        {
            std::vector<Mapping> mappings;
            FILE* maps = std::fopen("/proc/self/maps", "r");
            if (!maps) return mappings;

            char line[1024]{};
            while (std::fgets(line, sizeof(line), maps))
            {
                uintptr_t start = 0;
                uintptr_t end = 0;
                char permissions[5]{};
                if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &start, &end, permissions) != 3) continue;
                mappings.push_back({ start, end, parseProtection(permissions), permissions[2] == 'x' });
            }
            std::fclose(maps);
            return mappings;
        }

        auto findMapping(const std::vector<Mapping>& mappings, const uintptr_t& address, const size_t& size) -> const Mapping*
        {
            for (const auto& mapping : mappings)
            {
                if (address >= mapping.m_start && address < mapping.m_end &&
                    size <= mapping.m_end - address) return &mapping;
            }
            return nullptr;
        }

        auto encodeBranch(const uintptr_t& from, const uintptr_t& to, uint32_t& instruction) -> bool
        {
            const int64_t delta = static_cast<int64_t>(to) - static_cast<int64_t>(from);
            if (delta < -static_cast<int64_t>(g_branchRange) ||
                delta >= static_cast<int64_t>(g_branchRange) || delta % 4 != 0) return false;
            instruction = 0x14000000u | (static_cast<uint32_t>(delta / 4) & 0x03ffffffu);
            return true;
        }

        auto mapRelayNear(const uintptr_t& target, const size_t& pageSize) -> void*
        {
            const auto mappings = readMappings();
            if (mappings.empty()) return MAP_FAILED;

            const int64_t reach = static_cast<int64_t>(g_branchRange) - static_cast<int64_t>(pageSize);
            const uintptr_t lower = target > static_cast<uintptr_t>(reach) ? target - static_cast<uintptr_t>(reach) : pageSize;
            const uintptr_t upper = target + static_cast<uintptr_t>(reach);
            uintptr_t cursor = lower;

            for (const auto& mapping : mappings)
            {
                const uintptr_t gapEnd = std::min(mapping.m_start, upper);
                if (cursor < gapEnd && gapEnd - cursor >= pageSize)
                {
                    const uintptr_t hints[]{ cursor, gapEnd - pageSize };
                    for (const auto& hint : hints)
                    {
                        void* mappingAddress = mmap(reinterpret_cast<void*>(hint), pageSize, PROT_READ | PROT_WRITE,
                            MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
                        if (mappingAddress == MAP_FAILED) continue;
                        const uintptr_t mapped = reinterpret_cast<uintptr_t>(mappingAddress);
                        if (mapped >= lower && mapped <= upper)
                        {
                            LOG_INFO("HOOK_RELAY mapped=0x%" PRIxPTR " target=0x%" PRIxPTR
                                " distance=0x%" PRIx64, reinterpret_cast<uintptr_t>(mappingAddress),
                                target, static_cast<uint64_t>(std::max(target, mapped) -
                                    std::min(target, mapped)));
                            return mappingAddress;
                        }
                        munmap(mappingAddress, pageSize);
                    }
                }
                if (mapping.m_start >= upper) break;
                cursor = std::max(cursor, mapping.m_end);
            }
            return MAP_FAILED;
        }

        auto getThreadCount(void) -> size_t
        {
            DIR* directory = opendir("/proc/self/task");
            if (!directory) return 0;
            size_t count = 0;
            while (dirent* entry = readdir(directory))
            {
                if (entry->d_name[0] != '.') ++count;
            }
            closedir(directory);
            return count;
        }
    }

    struct HookEngine::HookRecord
    {
        HookId m_id{ 0 };
        std::string m_name;
        uintptr_t m_target{ 0 };
        uintptr_t m_replacement{ 0 };
        size_t m_functionSize{ 0 };
        uint32_t m_originalInstruction{ 0 };
        uint32_t m_relocatedInstruction{ 0 };
        uint32_t m_entryBranch{ 0 };
        uintptr_t m_mapping{ 0 };
        size_t m_pageSize{ 0 };
        int m_targetProtection{ 0 };
        uintptr_t m_trampoline{ 0 };
        HookState m_state{ HookState::INSTALLED };
        std::atomic<uint64_t> m_callCount{ 0 };
    };

    HookEngine g_hookEngine;

    HookEngine::~HookEngine(void)
    {
        // 已启用记录不能在这里恢复，进程退出路径只依赖内核回收页面。
        for (const auto& entry : m_records)
            if (entry.second->m_mapping) munmap(reinterpret_cast<void*>(entry.second->m_mapping), entry.second->m_pageSize);
    }

    auto HookEngine::findEncodingForValidation(
        const HookInstallRequest& request, uint32_t& instruction) const -> HookFailure
    {
        if (!request.m_target || !request.m_replacement || !request.m_functionSize)
            return HookFailure::INVALID_ARGUMENT;
        if (request.m_target % sizeof(uint32_t) != 0) return HookFailure::INVALID_BOUNDARY;
        if (request.m_functionSize < sizeof(uint32_t)) return HookFailure::FUNCTION_TOO_SHORT;

        const long pageSizeValue = sysconf(_SC_PAGESIZE);
        if (pageSizeValue <= 0) return HookFailure::MAP_PROTECTION_FAILED;
        const auto mappings = readMappings();
        const Mapping* targetMapping = findMapping(mappings, request.m_target, request.m_functionSize);
        if (!targetMapping || !targetMapping->m_executable ||
            (targetMapping->m_protection & PROT_EXEC) == 0) return HookFailure::NON_EXECUTABLE;
        std::memcpy(&instruction, reinterpret_cast<const void*>(request.m_target), sizeof(instruction));
        if (instruction != request.m_expectedInstruction) return HookFailure::UNEXPECTED_INSTRUCTION;

        const bool terminalBranch = (instruction & 0x7c000000u) == 0x14000000u &&
            (instruction & 0x80000000u) == 0;
        if (!terminalBranch && request.m_functionSize < sizeof(uint32_t) * 2)
            return HookFailure::FUNCTION_TOO_SHORT;
        return HookFailure::NONE;
    }

    auto HookEngine::validate(const HookInstallRequest& request) const -> HookFailure
    {
        uint32_t instruction = 0;
        return findEncodingForValidation(request, instruction);
    }

    auto HookEngine::install(const HookInstallRequest& request) -> HookInstallResult
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        HookInstallResult result;
        uint32_t originalInstruction = 0;
        result.m_failure = findEncodingForValidation(request, originalInstruction);
        if (result.m_failure != HookFailure::NONE) return result;
        for (const auto& entry : m_records)
        {
            if (entry.second->m_target == request.m_target)
            {
                result.m_failure = HookFailure::DUPLICATE_TARGET;
                return result;
            }
        }

        const long pageSizeValue = sysconf(_SC_PAGESIZE);
        if (pageSizeValue <= 0)
        {
            result.m_failure = HookFailure::MAP_PROTECTION_FAILED;
            return result;
        }
        const auto pageSize = static_cast<size_t>(pageSizeValue);
        void* mapping = mapRelayNear(request.m_target, pageSize);
        if (mapping == MAP_FAILED)
        {
            result.m_failure = HookFailure::RELAY_ALLOCATION_FAILED;
            return result;
        }

        const auto mappingAddress = reinterpret_cast<uintptr_t>(mapping);
        auto* code = static_cast<uint32_t*>(mapping);
        constexpr size_t trampolineOffset = 20;
        const auto relocated = relocateInstruction(originalInstruction, request.m_target, mappingAddress + trampolineOffset);
        if (relocated.m_failure != InstructionRelocationFailure::NONE)
        {
            munmap(mapping, pageSize);
            LOG_ERROR("HOOK_INSTALL_FAILED name=%s target=0x%" PRIxPTR " reason=relocation:%s",
                request.m_name.c_str(), request.m_target, getInstructionRelocationFailureName(relocated.m_failure));
            result.m_failure = HookFailure::RELOCATION_FAILED;
            return result;
        }

        uint32_t entryBranch = 0;
        if (!encodeBranch(request.m_target, mappingAddress, entryBranch))
        {
            munmap(mapping, pageSize);
            result.m_failure = HookFailure::BRANCH_OUT_OF_RANGE;
            return result;
        }

        code[0] = 0x58000050u;
        code[1] = 0xd61f0200u;
        std::memcpy(code + 2, &request.m_replacement, sizeof(request.m_replacement));
        code[4] = 0xd503245fu;
        code[5] = relocated.m_instruction;

        const bool terminalBranch = (originalInstruction & 0x7c000000u) == 0x14000000u &&
            (originalInstruction & 0x80000000u) == 0;
        if (!terminalBranch)
        {
            if (!encodeBranch(mappingAddress + trampolineOffset + sizeof(uint32_t),
                request.m_target + sizeof(uint32_t), code[6]))
            {
                munmap(mapping, pageSize);
                result.m_failure = HookFailure::BRANCH_OUT_OF_RANGE;
                return result;
            }
        }

        auto* bytes = static_cast<char*>(mapping);
        __builtin___clear_cache(bytes, bytes + 28);
        if (mprotect(mapping, pageSize, PROT_READ | PROT_EXEC) != 0)
        {
            munmap(mapping, pageSize);
            result.m_failure = HookFailure::MAP_PROTECTION_FAILED;
            return result;
        }

        const auto mappings = readMappings();
        const Mapping* targetMapping = findMapping(mappings, request.m_target, request.m_functionSize);
        if (!targetMapping)
        {
            munmap(mapping, pageSize);
            result.m_failure = HookFailure::NON_EXECUTABLE;
            return result;
        }

        Dl_info module{};
        const bool hasModule = dladdr(reinterpret_cast<const void*>(request.m_target), &module) != 0;
        auto record = std::make_shared<HookRecord>();
        record->m_id = m_nextId++;
        record->m_name = request.m_name;
        record->m_target = request.m_target;
        record->m_replacement = request.m_replacement;
        record->m_functionSize = request.m_functionSize;
        record->m_originalInstruction = originalInstruction;
        record->m_relocatedInstruction = relocated.m_instruction;
        record->m_entryBranch = entryBranch;
        record->m_mapping = mappingAddress;
        record->m_pageSize = pageSize;
        record->m_targetProtection = targetMapping->m_protection;
        record->m_trampoline = mappingAddress + trampolineOffset;
        result.m_id = record->m_id;

        LOG_INFO("HOOK_INSTALLED id=%" PRIu64 " name=%s target=0x%" PRIxPTR " replacement=0x%" PRIxPTR
            " module=%s module_base=0x%" PRIxPTR " mapping=0x%" PRIxPTR " trampoline=0x%" PRIxPTR
            " segment=%c%c%c threads=%zu pc_relative=%d original=0x%08x relocated=0x%08x",
            record->m_id, record->m_name.c_str(), record->m_target, record->m_replacement,
            hasModule && module.dli_fname ? module.dli_fname : "(unknown)",
            hasModule ? reinterpret_cast<uintptr_t>(module.dli_fbase) : 0,
            record->m_mapping, record->m_trampoline,
            targetMapping->m_protection & PROT_READ ? 'r' : '-',
            targetMapping->m_protection & PROT_WRITE ? 'w' : '-',
            targetMapping->m_protection & PROT_EXEC ? 'x' : '-',
            getThreadCount(), relocated.m_pcRelative, originalInstruction, relocated.m_instruction);
        LOG_INFO("HOOK_MEMORY name=%s retained_bytes=%zu note=trampoline_page_not_released", request.m_name.c_str(), pageSize);

        m_records.emplace(record->m_id, record);
        return result;
    }

    auto HookEngine::patch(const HookRecord& record, const uint32_t& instruction) -> bool
    {
        const long pageSizeValue = sysconf(_SC_PAGESIZE);
        if (pageSizeValue <= 0) return false;
        const auto pageSize = static_cast<size_t>(pageSizeValue);
        const uintptr_t page = record.m_target & ~(pageSize - 1);
        const int writableProtection = record.m_targetProtection | PROT_WRITE | PROT_EXEC;
        if (mprotect(reinterpret_cast<void*>(page), pageSize, writableProtection) != 0)
        {
            LOG_ERROR("HOOK_MPROTECT_FAILED name=%s target=0x%" PRIxPTR " errno=%d",
                record.m_name.c_str(), record.m_target, errno);
            return false;
        }

        __atomic_store_n(reinterpret_cast<uint32_t*>(record.m_target), instruction, __ATOMIC_RELEASE);
        auto* patched = reinterpret_cast<char*>(record.m_target);
        __builtin___clear_cache(patched, patched + sizeof(instruction));
        if (mprotect(reinterpret_cast<void*>(page), pageSize, record.m_targetProtection) != 0)
        {
            LOG_ERROR("HOOK_MPROTECT_RESTORE_FAILED name=%s target=0x%" PRIxPTR " errno=%d",
                record.m_name.c_str(), record.m_target, errno);
            return false;
        }
        return true;
    }

    auto HookEngine::restore(const HookRecord& record) -> bool
    {
        return patch(record, record.m_originalInstruction);
    }

    auto HookEngine::enable(const HookId& id) -> bool
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_records.find(id);
        if (found == m_records.end()) return false;
        auto& record = *found->second;
        if (record.m_state == HookState::ENABLED) return true;
        if (record.m_state != HookState::INSTALLED && record.m_state != HookState::DISABLED) return false;
        if (!patch(record, record.m_entryBranch)) return false;
        record.m_state = HookState::ENABLED;
        LOG_INFO("HOOK_ENABLED id=%" PRIu64 " name=%s target=0x%" PRIxPTR " thread=%d count=0",
            record.m_id, record.m_name.c_str(), record.m_target, gettid());
        return true;
    }

    auto HookEngine::disable(const HookId& id) -> bool
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_records.find(id);
        if (found == m_records.end()) return false;
        auto& record = *found->second;
        if (record.m_state == HookState::DISABLED) return true;
        if (record.m_state != HookState::ENABLED) return false;
        if (!restore(record)) return false;
        record.m_state = HookState::DISABLED;
        LOG_INFO("HOOK_DISABLED id=%" PRIu64 " name=%s target=0x%" PRIxPTR " thread=%d calls=%" PRIu64,
            record.m_id, record.m_name.c_str(), record.m_target, gettid(),
            record.m_callCount.load(std::memory_order_relaxed));
        return true;
    }

    auto HookEngine::uninstall(const HookId& id) -> bool
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto found = m_records.find(id);
        if (found == m_records.end()) return false;
        auto record = found->second;
        if (record->m_state == HookState::ENABLED && !restore(*record)) return false;
        record->m_state = HookState::RETIRED;
        m_retiredRecords.emplace(id, record);
        m_records.erase(found);
        LOG_INFO("HOOK_UNINSTALLED id=%" PRIu64 " name=%s target=0x%" PRIxPTR
            " original_restored=1 mapping_retained=0x%" PRIxPTR " calls=%" PRIu64,
            record->m_id, record->m_name.c_str(), record->m_target, record->m_mapping,
            record->m_callCount.load(std::memory_order_relaxed));
        return true;
    }

    auto HookEngine::getState(const HookId& id) const -> HookState
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto active = m_records.find(id);
        if (active != m_records.end()) return active->second->m_state;
        const auto retired = m_retiredRecords.find(id);
        return retired != m_retiredRecords.end() ? retired->second->m_state : HookState::RETIRED;
    }

    auto HookEngine::getTrampoline(const HookId& id, uintptr_t& trampoline) const -> bool
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto active = m_records.find(id);
        if (active != m_records.end())
        {
            trampoline = active->second->m_trampoline;
            return true;
        }
        const auto retired = m_retiredRecords.find(id);
        if (retired == m_retiredRecords.end()) return false;
        trampoline = retired->second->m_trampoline;
        return true;
    }

    auto HookEngine::getCallCounter(const HookId& id, std::atomic<uint64_t>*& counter) -> bool
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const auto active = m_records.find(id);
        if (active != m_records.end())
        {
            counter = &active->second->m_callCount;
            return true;
        }
        const auto retired = m_retiredRecords.find(id);
        if (retired == m_retiredRecords.end()) return false;
        counter = &retired->second->m_callCount;
        return true;
    }

    auto getHookFailureName(const HookFailure& failure) -> const char*
    {
        switch (failure)
        {
        case HookFailure::NONE: return "none";
        case HookFailure::INVALID_ARGUMENT: return "invalid_argument";
        case HookFailure::INVALID_BOUNDARY: return "invalid_boundary";
        case HookFailure::FUNCTION_TOO_SHORT: return "function_too_short";
        case HookFailure::NON_EXECUTABLE: return "non_executable";
        case HookFailure::UNEXPECTED_INSTRUCTION: return "unexpected_instruction";
        case HookFailure::RELOCATION_FAILED: return "relocation_failed";
        case HookFailure::RELAY_ALLOCATION_FAILED: return "relay_allocation_failed";
        case HookFailure::BRANCH_OUT_OF_RANGE: return "branch_out_of_range";
        case HookFailure::MAP_PROTECTION_FAILED: return "map_protection_failed";
        case HookFailure::DUPLICATE_TARGET: return "duplicate_target";
        case HookFailure::INVALID_STATE: return "invalid_state";
        }
        return "unknown";
    }

    auto getHookStateName(const HookState& state) -> const char*
    {
        switch (state)
        {
        case HookState::INSTALLED: return "installed";
        case HookState::ENABLED: return "enabled";
        case HookState::DISABLED: return "disabled";
        case HookState::RETIRED: return "retired";
        }
        return "unknown";
    }
}

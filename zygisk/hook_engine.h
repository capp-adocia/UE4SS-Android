// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_HOOK_ENGINE_H
#define UE4SS_ANDROID_HOOK_ENGINE_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <string>

namespace RC::Android
{
    using HookId = uint64_t;

    enum class HookState
    {
        INSTALLED,
        ENABLED,
        DISABLED,
        RETIRED
    };

    enum class HookFailure
    {
        NONE,
        INVALID_ARGUMENT,
        INVALID_BOUNDARY,
        FUNCTION_TOO_SHORT,
        NON_EXECUTABLE,
        UNEXPECTED_INSTRUCTION,
        RELOCATION_FAILED,
        RELAY_ALLOCATION_FAILED,
        BRANCH_OUT_OF_RANGE,
        MAP_PROTECTION_FAILED,
        DUPLICATE_TARGET,
        INVALID_STATE
    };

    struct HookInstallRequest
    {
        uintptr_t m_target{ 0 };
        uintptr_t m_replacement{ 0 };
        size_t m_functionSize{ 0 };
        uint32_t m_expectedInstruction{ 0 };
        std::string m_name;
    };

    struct HookInstallResult
    {
        HookId m_id{ 0 };
        HookFailure m_failure{ HookFailure::NONE };
    };

    class HookEngine final
    {
    public:
        // 生命周期
        HookEngine(void) = default;
        ~HookEngine(void);

        HookEngine(const HookEngine&) = delete;
        HookEngine& operator=(const HookEngine&) = delete;
        HookEngine(HookEngine&&) = delete;
        HookEngine& operator=(HookEngine&&) = delete;

        // Hook 管理
        auto install(const HookInstallRequest& request) -> HookInstallResult;
        auto enable(const HookId& id) -> bool;
        auto disable(const HookId& id) -> bool;
        auto uninstall(const HookId& id) -> bool;

        // 查询
        auto getState(const HookId& id) const -> HookState;
        auto getTrampoline(const HookId& id, uintptr_t& trampoline) const -> bool;
        auto getCallCounter(const HookId& id, std::atomic<uint64_t>*& counter) -> bool;

        // 校验工具
        auto validate(const HookInstallRequest& request) const -> HookFailure;

    private:
        struct HookRecord;

        // 内部状态
        auto restore(const HookRecord& record) -> bool;
        auto patch(const HookRecord& record, const uint32_t& instruction) -> bool;
        auto findEncodingForValidation(const HookInstallRequest& request, uint32_t& instruction) const -> HookFailure;

    private:
        mutable std::mutex m_mutex;
        std::map<HookId, std::shared_ptr<HookRecord>> m_records;
        std::map<HookId, std::shared_ptr<HookRecord>> m_retiredRecords;
        HookId m_nextId{ 1 };
    };

    extern HookEngine g_hookEngine;
    auto getHookFailureName(const HookFailure& failure) -> const char*;
    auto getHookStateName(const HookState& state) -> const char*;
}

#endif

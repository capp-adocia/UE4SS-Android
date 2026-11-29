// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "lua_probe.h"

#include <android/log.h>
#include <cinttypes>
#include <cstring>
#include <unistd.h>

#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_LuaProbe", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_LuaProbe", __VA_ARGS__)

namespace RC::Android
{
    namespace
    {
        constexpr unsigned g_passes = 4;
        constexpr char g_addScript[] = "local t = {17, 25}; return host_add(t[1], t[2])";

        struct LuaCase
        {
            const char* m_name;
            const char* m_source;
            uint32_t m_expected;
            uint32_t m_hostStatus{ UE4SS_LUA_OK };
            bool m_checkThread{ true };
            bool m_hasCallback{ true };
            unsigned m_hostCalls{ 0 };
        };

        constexpr LuaCase g_cases[]{
            { "table_and_host_add", g_addScript, UE4SS_LUA_OK, UE4SS_LUA_OK, true, true, 1 },
            { "syntax_error", "local =", UE4SS_LUA_SCRIPT_ERROR },
            { "lua_error", "error('expected Lua error')", UE4SS_LUA_SCRIPT_ERROR },
            { "non_string_error", "error({})", UE4SS_LUA_SCRIPT_ERROR },
            { "invalid_object", g_addScript, UE4SS_LUA_INVALID_OBJECT, UE4SS_LUA_INVALID_OBJECT, true, true, 1 },
            { "reflection_error", g_addScript, UE4SS_LUA_REFLECTION_ERROR, UE4SS_LUA_REFLECTION_ERROR,
                true, true, 1 },
            { "wrong_thread", g_addScript, UE4SS_LUA_WRONG_THREAD, UE4SS_LUA_OK, false },
            { "unimplemented", g_addScript, UE4SS_LUA_UNIMPLEMENTED, UE4SS_LUA_OK, true, false },
            { "bad_argument", "return host_add(2, '3')", UE4SS_LUA_INVALID_ARGUMENT },
            { "instruction_limit", "while true do end", UE4SS_LUA_RESOURCE_LIMIT },
            { "heap_limit", "local s='x'; for i=1,22 do s=s..s end", UE4SS_LUA_RESOURCE_LIMIT },
        };

        struct HostContext
        {
            uint32_t m_status;
            unsigned m_calls{ 0 };
        };

        struct WorldProgress
        {
            int32_t m_index{ -1 };
            int32_t m_serial{ 0 };
            unsigned m_nextCase{ 0 };
            unsigned m_created{ 0 };
            unsigned m_closed{ 0 };
            bool m_failed{ false };
        };

        UE4SSLuaRunV1 g_runner{ nullptr };
        WorldProgress g_progress{};

        auto add(void* opaque, int64_t a, int64_t b, int64_t* result) -> uint32_t
        {
            auto& context = *static_cast<HostContext*>(opaque);
            ++context.m_calls;
            if (context.m_status != UE4SS_LUA_OK) return context.m_status;
            return __builtin_add_overflow(a, b, result) ? UE4SS_LUA_INVALID_ARGUMENT : UE4SS_LUA_OK;
        }
    }

    auto setLuaProbeRunner(UE4SSLuaRunV1 runner) -> void
    {
        g_runner = runner;
    }

    auto runLuaWorldTask(const int32_t& worldIndex, const int32_t& serial, const uint32_t& gameTid) -> void
    {
        if (!g_runner || !gameTid || gameTid != static_cast<uint32_t>(gettid())) return;
        if (g_progress.m_index != worldIndex || g_progress.m_serial != serial)
        {
            LOG_INFO("M6_WORLD_TASK index=%" PRId32 " serial=%" PRId32 " old_index=%" PRId32
                " old_serial=%" PRId32 " old_live_states=%u tid=%" PRIu32,
                worldIndex, serial, g_progress.m_index, g_progress.m_serial,
                g_progress.m_created - g_progress.m_closed, gameTid);
            g_progress = { worldIndex, serial };
        }

        constexpr unsigned caseCount = sizeof(g_cases) / sizeof(*g_cases);
        constexpr unsigned taskCount = caseCount * g_passes;
        if (g_progress.m_failed || g_progress.m_nextCase >= taskCount) return;
        const auto& test = g_cases[g_progress.m_nextCase % caseCount];
        HostContext context{ test.m_hostStatus };
        const UE4SSLuaRequestV1 request{ sizeof(UE4SSLuaRequestV1), UE4SS_ANDROID_LUA_ABI_V1,
            test.m_checkThread ? gameTid : 0, static_cast<uint32_t>(std::strlen(test.m_source)),
            test.m_source, &context, test.m_hasCallback ? add : nullptr };
        UE4SSLuaResultV1 result{};
        const auto status = g_runner(&request, &result);
        g_progress.m_created += result.state_created;
        g_progress.m_closed += result.state_closed;
        const uint32_t expectedState = test.m_checkThread ? 1 : 0;
        const bool scalarMatches = status == UE4SS_LUA_OK
            ? result.has_scalar == 1 && result.scalar == 42
            : result.has_scalar == 0 && result.message[0] != '\0';
        if (status != test.m_expected || status != result.status || !scalarMatches ||
            result.lua_version != 50407 || result.live_bytes || result.stack_top ||
            result.state_created != expectedState || result.state_closed != expectedState ||
            context.m_calls != test.m_hostCalls)
        {
            g_progress.m_failed = true;
            LOG_ERROR("M6_FAILED case=%s status=%u expected=%u lua_status=%d live_bytes=%" PRIu64
                " stack_top=%d message=%s", test.m_name, status, test.m_expected, result.lua_status,
                result.live_bytes, result.stack_top, result.message);
            return;
        }
        if (g_progress.m_nextCase < caseCount)
            LOG_INFO("M6_LUA_CASE case=%s status=%u lua_status=%d scalar=%" PRId64
                " host_calls=%u stack_top=%d live_bytes=%" PRIu64 " message=%s",
                test.m_name, status, result.lua_status, result.scalar, context.m_calls, result.stack_top,
                result.live_bytes, result.message);
        if (++g_progress.m_nextCase == taskCount)
            LOG_INFO("M6_LUA_PASS lua_version=5.4.7 world_index=%" PRId32 " world_serial=%" PRId32
                " tid=%" PRIu32 " GGameThreadId=%" PRIu32 " cases=%u states_created=%u states_closed=%u live_states=0",
                worldIndex, serial, static_cast<uint32_t>(gettid()), gameTid, taskCount,
                g_progress.m_created, g_progress.m_closed);
    }
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "UE4SSAndroidLua.h"
#include "lua_probe.h"

#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <unistd.h>

namespace
{
    std::string g_log;
}

extern "C" auto __android_log_print(int, const char*, const char* format, ...) -> int
{
    char line[512]{};
    va_list args;
    va_start(args, format);
    const int length = std::vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    g_log.append(line).push_back('\n');
    return length;
}

auto main(void) -> int
{
    using RC::Android::runLuaWorldTask;
    using RC::Android::setLuaProbeRunner;
    const auto tid = static_cast<uint32_t>(gettid());
    constexpr char source[]{ "error('this must not run off thread')" };
    const UE4SSLuaRequestV1 request{ sizeof(request), UE4SS_ANDROID_LUA_ABI_V1, tid,
        sizeof(source) - 1, source, nullptr, nullptr };
    std::thread worker([&]() -> void
        {
            UE4SSLuaResultV1 result{};
            assert(ue4ss_android_run_scalar_v1(&request, &result) == UE4SS_LUA_WRONG_THREAD);
            assert(result.state_created == 0 && result.state_closed == 0 && result.live_bytes == 0);
        });
    worker.join();

    setLuaProbeRunner(ue4ss_android_run_scalar_v1);
    // 同一槽位换序列号，旧 World 只跑过两个用例，新 World 从头开始。
    for (unsigned i = 0; i < 2; ++i) runLuaWorldTask(42, 1001, tid);
    for (unsigned i = 0; i < 50; ++i) runLuaWorldTask(42, 1002, tid);
    assert(g_log.find("index=42 serial=1002 old_index=42 old_serial=1001 old_live_states=0") != std::string::npos);
    assert(g_log.find("M6_FAILED") == std::string::npos);
    assert(g_log.find("states_created=40 states_closed=40 live_states=0") != std::string::npos);
    assert(g_log.find("case=heap_limit status=7 lua_status=4") != std::string::npos);
    assert(g_log.find("instruction limit exceeded") != std::string::npos);
    const auto pass = g_log.find("M6_LUA_PASS");
    assert(pass != std::string::npos && g_log.find("M6_LUA_PASS", pass + 1) == std::string::npos);
    std::fputs(g_log.c_str(), stdout);
}

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "UE4SSAndroidLua.h"

#include <cstdlib>
#include <cstring>
#include <unistd.h>

#include "lua.hpp"

namespace
{
    static_assert(LUA_VERSION_RELEASE_NUM == 50407 && sizeof(lua_Integer) == sizeof(int64_t),
        "Scalar ABI requires the bundled Lua 5.4.7 with 64-bit integers");
    constexpr size_t g_heapLimit = 1024 * 1024;
    constexpr uint32_t g_sourceLimit = 64 * 1024;
    constexpr int g_hookInterval = 1000;

    struct Execution
    {
        const UE4SSLuaRequestV1& m_request;
        size_t m_liveBytes{ 0 };
        int m_remainingIntervals{ 50 };
        uint32_t m_error{ UE4SS_LUA_OK };
        const char* m_errorMessage{ nullptr };
    };

    auto allocate(void* opaque, void* ptr, size_t oldSize, size_t newSize) -> void*
    {
        auto& execution = *static_cast<Execution*>(opaque);
        const size_t released = ptr ? oldSize : 0;
        if (!newSize)
        {
            std::free(ptr);
            execution.m_liveBytes -= released;
            return nullptr;
        }
        const auto occupied = execution.m_liveBytes - released;
        if (newSize > g_heapLimit - occupied) return nullptr;
        void* replacement = std::realloc(ptr, newSize);
        // Lua 缩小块时要求分配器成功，系统拒绝缩小时保留原块。
        if (!replacement && ptr && newSize <= released) replacement = ptr;
        if (replacement) execution.m_liveBytes = occupied + newSize;
        return replacement;
    }

    auto getExecution(lua_State* lua) -> Execution&
    {
        void* opaque = nullptr;
        lua_getallocf(lua, &opaque);
        return *static_cast<Execution*>(opaque);
    }

    auto raise(lua_State* lua, const uint32_t& status, const char* message) -> int
    {
        auto& execution = getExecution(lua);
        execution.m_error = status;
        execution.m_errorMessage = message;
        lua_pushlightuserdata(lua, &execution);
        return lua_error(lua);
    }

    auto instructionLimit(lua_State* lua, lua_Debug*) -> void
    {
        if (--getExecution(lua).m_remainingIntervals <= 0)
            raise(lua, UE4SS_LUA_RESOURCE_LIMIT, "instruction limit exceeded");
    }

    auto hostAdd(lua_State* lua) -> int
    {
        const auto& request = getExecution(lua).m_request;
        if (!request.host_add) return raise(lua, UE4SS_LUA_UNIMPLEMENTED, "host_add unavailable");
        if (lua_gettop(lua) != 2 || !lua_isinteger(lua, 1) || !lua_isinteger(lua, 2))
            return raise(lua, UE4SS_LUA_INVALID_ARGUMENT, "host_add requires two integers");
        int64_t value = 0;
        switch (request.host_add(request.context, lua_tointeger(lua, 1), lua_tointeger(lua, 2), &value))
        {
            case UE4SS_LUA_OK: lua_pushinteger(lua, value); return 1;
            case UE4SS_LUA_INVALID_OBJECT: return raise(lua, UE4SS_LUA_INVALID_OBJECT, "invalid object");
            case UE4SS_LUA_REFLECTION_ERROR: return raise(lua, UE4SS_LUA_REFLECTION_ERROR, "reflection failed");
            case UE4SS_LUA_WRONG_THREAD: return raise(lua, UE4SS_LUA_WRONG_THREAD, "host rejected current thread");
            case UE4SS_LUA_UNIMPLEMENTED: return raise(lua, UE4SS_LUA_UNIMPLEMENTED, "host API not implemented");
            case UE4SS_LUA_INVALID_ARGUMENT: return raise(lua, UE4SS_LUA_INVALID_ARGUMENT, "invalid host argument");
            default: return raise(lua, UE4SS_LUA_INVALID_ARGUMENT, "invalid host status");
        }
    }

    auto openScalarEnvironment(lua_State* lua) -> int
    {
        // 只向脚本暴露标量测试所需的基础函数，指令超限错误须返回宿主。
        luaopen_base(lua);
        lua_newtable(lua);
        constexpr const char* globals[]{ "assert", "error", "type", "pairs", "ipairs", "next" };
        for (const char* name : globals)
        {
            lua_getfield(lua, -2, name);
            lua_setfield(lua, -2, name);
        }
        lua_pushcfunction(lua, hostAdd);
        lua_setfield(lua, -2, "host_add");
        lua_rawseti(lua, LUA_REGISTRYINDEX, LUA_RIDX_GLOBALS);
        return 0;
    }

    auto setResult(UE4SSLuaResultV1& result, const uint32_t& status, const char* message) -> uint32_t
    {
        result.status = status;
        const auto count = ::strnlen(message, sizeof(result.message) - 1);
        std::memcpy(result.message, message, count);
        result.message[count] = '\0';
        return status;
    }
}

extern "C" __attribute__((visibility("default"))) auto ue4ss_android_run_scalar_v1(
    const UE4SSLuaRequestV1* request, UE4SSLuaResultV1* result) -> uint32_t
{
    if (!result) return UE4SS_LUA_INVALID_ARGUMENT;
    *result = {};
    result->lua_version = LUA_VERSION_RELEASE_NUM;
    if (!request || request->struct_size != sizeof(*request) ||
        request->abi_version != UE4SS_ANDROID_LUA_ABI_V1 || !request->source ||
        request->source_size > g_sourceLimit)
        return setResult(*result, UE4SS_LUA_INVALID_ARGUMENT, "invalid Lua request");
    if (!request->game_thread_id || request->game_thread_id != static_cast<uint32_t>(gettid()))
        return setResult(*result, UE4SS_LUA_WRONG_THREAD, "expected game thread");

    Execution execution{ *request };
    lua_State* lua = lua_newstate(allocate, &execution);
    if (!lua)
    {
        result->live_bytes = execution.m_liveBytes;
        return setResult(*result, UE4SS_LUA_RESOURCE_LIMIT, "could not allocate Lua state");
    }
    result->state_created = 1;
    const int initialTop = lua_gettop(lua);
    lua_pushcfunction(lua, openScalarEnvironment);
    int status = lua_pcall(lua, 0, 0, 0);
    if (status == LUA_OK)
        status = luaL_loadbufferx(lua, request->source, request->source_size, "@ue4ss-scalar", "t");
    if (status == LUA_OK)
    {
        lua_sethook(lua, instructionLimit, LUA_MASKCOUNT, g_hookInterval);
        status = lua_pcall(lua, 0, 1, 0);
        lua_sethook(lua, nullptr, 0, 0);
    }
    result->lua_status = status;
    if (status != LUA_OK)
    {
        const char* message = lua_type(lua, -1) == LUA_TSTRING ? lua_tostring(lua, -1) : "Lua raised a non-string error";
        if (execution.m_error != UE4SS_LUA_OK)
            setResult(*result, execution.m_error, execution.m_errorMessage);
        else
            setResult(*result, status == LUA_ERRMEM ? UE4SS_LUA_RESOURCE_LIMIT : UE4SS_LUA_SCRIPT_ERROR, message);
    }
    else if (lua_isinteger(lua, -1))
    {
        result->has_scalar = 1;
        result->scalar = lua_tointeger(lua, -1);
    }
    else if (!lua_isnil(lua, -1))
        setResult(*result, UE4SS_LUA_INVALID_ARGUMENT, "return an integer or nil");

    lua_settop(lua, initialTop);
    result->stack_top = lua_gettop(lua);
    lua_close(lua);
    result->state_closed = 1;
    result->live_bytes = execution.m_liveBytes;
    return result->status;
}

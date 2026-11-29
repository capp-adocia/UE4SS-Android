// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "UE4SSAndroidRuntime.h"
#include "UE4SSAndroidLua.h"

#include <android/log.h>
#include <cstdlib>
#include <initializer_list>
#include <new>
#include <string.h>
#include <unistd.h>

#include "lua.hpp"

namespace RC
{
    namespace Android
    {
        namespace
        {
            constexpr char g_objectType[] = "UE4SSAndroid.UObject";

#ifdef UE4SS_ANDROID_MOD_RUNTIME
            struct ModSession;
#endif
            struct BindingContext
            {
                const UE4SSAndroidHostV1* m_host;
                void (*m_log)(void*, const char*);
                uint32_t m_error{ UE4SS_LUA_OK };
#ifdef UE4SS_ANDROID_MOD_RUNTIME
                ModSession* m_mod{ nullptr };
#endif
            };

#ifdef UE4SS_ANDROID_QUIET
            auto logMessage(const int&, const char*) -> void {}
#else
            auto logMessage(const int& priority, const char* message) -> void
            {
                __android_log_print(priority, "UE4", "[UE4SSAndroid] %s", message);
            }
#endif

            auto getContext(lua_State* lua) -> BindingContext&
            {
                BindingContext* context = nullptr;
                memcpy(&context, lua_getextraspace(lua), sizeof(context));
                return *context;
            }

            auto print(lua_State* lua) -> int
            {
                const int count = lua_gettop(lua);
                luaL_Buffer buffer;
                luaL_buffinit(lua, &buffer);
                for (int index = 1; index <= count; ++index)
                {
                    if (index != 1) luaL_addchar(&buffer, '\t');
                    luaL_tolstring(lua, index, nullptr);
                    luaL_addvalue(&buffer);
                }
                luaL_pushresult(&buffer);
                const auto& context = getContext(lua);
                const char* line = lua_tostring(lua, -1);
                if (context.m_log) context.m_log(context.m_host->context, line);
                else logMessage(ANDROID_LOG_INFO, line);
                return 0;
            }

            auto getHost(lua_State* lua) -> const UE4SSAndroidHostV1&
            {
                return *getContext(lua).m_host;
            }

            auto bindingError(lua_State* lua, const uint32_t& error, const char* message) -> int
            {
                getContext(lua).m_error = error;
                return luaL_error(lua, "%s", message);
            }

            auto getObject(lua_State* lua, const int& index) -> UE4SSAndroidObject
            {
                UE4SSAndroidObject object;
                const void* storage = luaL_checkudata(lua, index, g_objectType);
                if (lua_rawlen(lua, index) != sizeof(object))
                    luaL_argerror(lua, index, "invalid UObject");
                memcpy(&object, storage, sizeof(object));
                return object;
            }

            auto isValid(lua_State* lua) -> int
            {
                const auto& host = getHost(lua);
                const auto valid = host.isValid(host.context, getObject(lua, 1));
                if (!valid) getContext(lua).m_error = UE4SS_LUA_INVALID_OBJECT;
                lua_pushboolean(lua, valid);
                return 1;
            }

            auto findFirstOf(lua_State* lua) -> int
            {
                const auto& host = getHost(lua);
                const char* name = luaL_checkstring(lua, 1);
                const auto object = host.findFirstOf(host.context, name);
                memcpy(lua_newuserdatauv(lua, sizeof(object), 0), &object, sizeof(object));
                luaL_setmetatable(lua, g_objectType);
                return 1;
            }

            auto callFunction(lua_State* lua) -> int
            {
                const auto& host = getHost(lua);
                const auto object = getObject(lua, lua_upvalueindex(1));
                const char* name = lua_tostring(lua, lua_upvalueindex(2));
                if (!name) return luaL_error(lua, "invalid UFunction name");
                int first = 1;
                if (luaL_testudata(lua, 1, g_objectType))
                {
                    if (getObject(lua, 1) != object) return luaL_error(lua, "incorrect receiver for '%s'", name);
                    ++first;
                }

                const int count = lua_gettop(lua) - first + 1;
                if (count > UE4SS_ANDROID_MAX_ARGUMENTS)
                    return luaL_error(lua, "too many arguments for '%s'", name);
                int32_t arguments[UE4SS_ANDROID_MAX_ARGUMENTS];
                for (int index = 0; index < count; ++index)
                {
                    const lua_Integer value = luaL_checkinteger(lua, first + index);
                    if (value < INT32_MIN || value > INT32_MAX)
                        return luaL_argerror(lua, first + index, "expected int32");
                    arguments[index] = static_cast<int32_t>(value);
                }

                int32_t value = 0;
                switch (host.callFunction(host.context, object, name, arguments, count, &value))
                {
                    case UE4SS_ANDROID_VOID: return 0;
                    case UE4SS_ANDROID_INT32: lua_pushinteger(lua, value); return 1;
                    case UE4SS_ANDROID_INVALID_OBJECT:
                        return bindingError(lua, UE4SS_LUA_INVALID_OBJECT, "invalid UObject");
                    case UE4SS_ANDROID_WRONG_THREAD:
                        return bindingError(lua, UE4SS_LUA_WRONG_THREAD, "wrong game thread");
                    case UE4SS_ANDROID_BAD_ARGUMENT_COUNT: return luaL_error(lua, "incorrect argument count for '%s'", name);
                    case UE4SS_ANDROID_MISSING: return luaL_error(lua, "unknown UFunction '%s'", name);
                    default: return bindingError(lua, UE4SS_LUA_REFLECTION_ERROR, "function reflection failed");
                }
            }

            auto indexObject(lua_State* lua) -> int
            {
                const char* name = luaL_checkstring(lua, 2);
                if (strcmp(name, "IsValid") == 0)
                {
                    lua_pushcfunction(lua, isValid);
                    return 1;
                }

                const auto& host = getHost(lua);
                int32_t value = 0;
                switch (host.getMember(host.context, getObject(lua, 1), name, &value))
                {
                    case UE4SS_ANDROID_INT32:
                        lua_pushinteger(lua, value);
                        break;
                    case UE4SS_ANDROID_FUNCTION:
                        lua_pushvalue(lua, 1);
                        lua_pushvalue(lua, 2);
                        lua_pushcclosure(lua, callFunction, 2);
                        break;
                    case UE4SS_ANDROID_INVALID_OBJECT:
                        return bindingError(lua, UE4SS_LUA_INVALID_OBJECT, "invalid UObject");
                    case UE4SS_ANDROID_WRONG_THREAD:
                        return bindingError(lua, UE4SS_LUA_WRONG_THREAD, "wrong game thread");
                    case UE4SS_ANDROID_UNSUPPORTED:
                        return bindingError(lua, UE4SS_LUA_REFLECTION_ERROR, "property reflection failed");
                    default:
                        lua_pushnil(lua);
                }
                return 1;
            }

#ifdef UE4SS_ANDROID_MOD_RUNTIME
            struct ModSession
            {
                UE4SSAndroidBindingHostV2 m_host{};
                BindingContext m_binding{ &m_host.host, nullptr, UE4SS_LUA_OK, this };
                uint32_t (*m_prepareHook)(void*, uint32_t){ nullptr };
                lua_State* m_lua{ nullptr };
                size_t m_bytes{ 0 };
                int m_budget{ 0 };
                int m_tick{ LUA_NOREF };
                int m_health{ LUA_NOREF };
            };

            auto modAllocate(void* context, void* memory, size_t oldSize, size_t size) -> void*
            {
                auto& mod = *static_cast<ModSession*>(context);
                const size_t released = memory ? oldSize : 0;
                const size_t used = mod.m_bytes - released;
                if (!size)
                {
                    std::free(memory);
                    mod.m_bytes = used;
                    return nullptr;
                }
                if (size > 1024 * 1024 - used) return nullptr;
                auto* next = std::realloc(memory, size);
                if (!next && memory && size <= released) next = memory;
                if (next) mod.m_bytes = used + size;
                return next;
            }

            auto modInstructionLimit(lua_State* lua, lua_Debug*) -> void
            {
                auto& context = getContext(lua);
                if (--context.m_mod->m_budget <= 0)
                    bindingError(lua, UE4SS_LUA_RESOURCE_LIMIT, "instruction limit exceeded");
            }

            auto checkHookTarget(lua_State* lua) -> uint32_t
            {
                size_t length = 0;
                const auto* name = luaL_checklstring(lua, 1, &length);
                if (length == 12 && !memcmp(name, "UWorld::Tick", length)) return UE4SS_MOD_TICK;
                if (length == 13 && !memcmp(name, "execAddHealth", length)) return UE4SS_MOD_ADD_HEALTH;
                return 0;
            }

            auto registerHook(lua_State* lua) -> int
            {
                const auto target = checkHookTarget(lua);
                if (!target) return bindingError(lua, UE4SS_LUA_UNIMPLEMENTED, "Hook target not implemented");
                luaL_checktype(lua, 2, LUA_TFUNCTION);
                auto& mod = *getContext(lua).m_mod;
                auto& reference = target == UE4SS_MOD_TICK ? mod.m_tick : mod.m_health;
                if (reference != LUA_NOREF) return luaL_error(lua, "Hook already registered for this Mod");
                if (!mod.m_prepareHook(mod.m_host.host.context, target))
                    return bindingError(lua, UE4SS_LUA_REFLECTION_ERROR, "Hook preparation failed");
                lua_pushvalue(lua, 2);
                reference = luaL_ref(lua, LUA_REGISTRYINDEX);
                lua_pushinteger(lua, target);
                return 1;
            }

            auto unregisterHook(lua_State* lua) -> int
            {
                const auto target = checkHookTarget(lua);
                if (!target) return bindingError(lua, UE4SS_LUA_UNIMPLEMENTED, "Hook target not implemented");
                if (luaL_checkinteger(lua, 2) != target) return luaL_argerror(lua, 2, "invalid Hook token");
                auto& mod = *getContext(lua).m_mod;
                auto& reference = target == UE4SS_MOD_TICK ? mod.m_tick : mod.m_health;
                luaL_unref(lua, LUA_REGISTRYINDEX, reference);
                reference = LUA_NOREF;
                return 0;
            }

            auto unsupportedApi(lua_State* lua) -> int
            {
                return bindingError(lua, UE4SS_LUA_UNIMPLEMENTED, lua_tostring(lua, lua_upvalueindex(1)));
            }
#endif

            auto openBindings(lua_State* lua) -> int
            {
                if (getContext(lua).m_log) luaopen_base(lua);
                else luaL_openlibs(lua);
                luaL_newmetatable(lua, g_objectType);
                lua_pushcfunction(lua, indexObject);
                lua_setfield(lua, -2, "__index");
                lua_pushboolean(lua, false);
                lua_setfield(lua, -2, "__metatable");
                lua_pop(lua, 1);

                lua_pushcfunction(lua, findFirstOf);
                lua_setglobal(lua, "FindFirstOf");
                lua_pushcfunction(lua, print);
                lua_setglobal(lua, "print");
#ifdef UE4SS_ANDROID_MOD_RUNTIME
                if (getContext(lua).m_mod)
                {
                    // Mod 只使用当前状态中的基础库，避免宿主文件加载绕过 Mod 入口和配额。
                    for (const auto* name : { "load", "loadfile", "dofile", "pcall", "xpcall", "collectgarbage" })
                    {
                        lua_pushnil(lua);
                        lua_setglobal(lua, name);
                    }
                    lua_pushcfunction(lua, registerHook);
                    lua_setglobal(lua, "RegisterHook");
                    lua_pushcfunction(lua, unregisterHook);
                    lua_setglobal(lua, "UnregisterHook");
                    constexpr const char* names[]{ "StaticFindObject", "FindAllOf", "ExecuteInGameThread",
                        "RegisterKeyBind", "RegisterConsoleCommandHandler", "NotifyOnNewObject", "LoadMod",
                        "UnrealVersion", "require" };
                    for (const auto* name : names)
                    {
                        lua_pushfstring(lua, "%s not implemented", name);
                        lua_pushcclosure(lua, unsupportedApi, 1);
                        lua_setglobal(lua, name);
                    }
                }
#endif
                return 0;
            }

            auto runBindings(BindingContext& context, const char* data, const size_t& size,
                const char* chunkName, UE4SSAndroidBindingResultV2& result) -> int32_t
            {
                const auto* host = context.m_host;
                if (!host || !host->findFirstOf || !host->isValid || !host->getMember || !host->callFunction ||
                    (!data && size != 0) || !chunkName)
                {
                    result.status = UE4SS_LUA_INVALID_ARGUMENT;
                    strcpy(result.message, "invalid script or host callbacks");
                    return 0;
                }

                lua_State* lua = luaL_newstate();
                if (!lua)
                {
                    result.status = UE4SS_LUA_RESOURCE_LIMIT;
                    strcpy(result.message, "could not create Lua state");
                    return 0;
                }

                auto* pointer = &context;
                static_assert(LUA_EXTRASPACE >= sizeof(pointer), "Lua extraspace needs room for the context");
                memcpy(lua_getextraspace(lua), &pointer, sizeof(pointer));
                lua_pushcfunction(lua, openBindings);
                int status = lua_pcall(lua, 0, 0, 0);
                if (status == LUA_OK) status = luaL_loadbufferx(lua, data ? data : "", size, chunkName, "t");
                if (status == LUA_OK) status = lua_pcall(lua, 0, 0, 0);
                result.lua_status = status;
                if (status != LUA_OK)
                {
                    const char* message = lua_type(lua, -1) == LUA_TSTRING ? lua_tostring(lua, -1) :
                        "Lua raised a non-string error";
                    const auto length = strnlen(message, sizeof(result.message) - 1);
                    memcpy(result.message, message, length);
                    result.message[length] = '\0';
                    result.status = context.m_error != UE4SS_LUA_OK ? context.m_error :
                        static_cast<uint32_t>(status == LUA_ERRMEM ? UE4SS_LUA_RESOURCE_LIMIT : UE4SS_LUA_SCRIPT_ERROR);
                }
                lua_settop(lua, 0);
                lua_close(lua);
                return status == LUA_OK;
            }
        }

#ifdef UE4SS_ANDROID_MOD_RUNTIME
        extern "C" __attribute__((visibility("default"))) auto ue4ss_android_mod_v1(
            const UE4SSAndroidModRequest* request, UE4SSAndroidBindingResultV2* result) -> int32_t
        {
            if (!result) return 0;
            *result = {};
            if (!request || request->struct_size != sizeof(*request) || !request->session ||
                request->operation > UE4SS_MOD_STOP)
            {
                result->status = UE4SS_LUA_INVALID_ARGUMENT;
                strcpy(result->message, "invalid Mod request");
                return 0;
            }
            auto* mod = static_cast<ModSession*>(*request->session);
            const auto* host = mod ? &mod->m_host : request->host;
            if (!host || !host->game_thread_id || host->game_thread_id != static_cast<uint32_t>(gettid()))
            {
                result->status = UE4SS_LUA_WRONG_THREAD;
                strcpy(result->message, "expected game thread");
                return 0;
            }
            if (request->operation == UE4SS_MOD_STOP && mod)
            {
                luaL_unref(mod->m_lua, LUA_REGISTRYINDEX, mod->m_tick);
                luaL_unref(mod->m_lua, LUA_REGISTRYINDEX, mod->m_health);
                lua_close(mod->m_lua);
                delete mod;
                *request->session = nullptr;
                return 1;
            }

            int status = LUA_OK;
            if (request->operation == UE4SS_MOD_START && !mod && host->struct_size == sizeof(*host) &&
                host->log && host->host.findFirstOf && host->host.isValid && host->host.getMember &&
                host->host.callFunction && request->prepare_hook && request->source && request->chunk_name &&
                request->source_size <= 64 * 1024)
            {
                mod = new (std::nothrow) ModSession;
                if (mod) mod->m_lua = lua_newstate(modAllocate, mod);
                if (!mod || !mod->m_lua)
                {
                    delete mod;
                    result->status = UE4SS_LUA_RESOURCE_LIMIT;
                    strcpy(result->message, "could not create Mod Lua state");
                    return 0;
                }
                mod->m_host = *host;
                mod->m_binding.m_log = host->log;
                mod->m_prepareHook = request->prepare_hook;
                auto* context = &mod->m_binding;
                auto* lua = mod->m_lua;
                memcpy(lua_getextraspace(lua), &context, sizeof(context));
                lua_pushcfunction(lua, openBindings);
                status = lua_pcall(lua, 0, 0, 0);
                if (status == LUA_OK)
                    status = luaL_loadbufferx(lua, request->source, request->source_size, request->chunk_name, "t");
                if (status == LUA_OK)
                {
                    mod->m_budget = 50;
                    lua_sethook(lua, modInstructionLimit, LUA_MASKCOUNT, 1000);
                    status = lua_pcall(lua, 0, 0, 0);
                    lua_sethook(lua, nullptr, 0, 0);
                }
                *request->session = mod;
            }
            else if (mod && (request->operation == UE4SS_MOD_TICK || request->operation == UE4SS_MOD_ADD_HEALTH))
            {
                const bool tick = request->operation == UE4SS_MOD_TICK;
                const auto reference = tick ? mod->m_tick : mod->m_health;
                if (reference == LUA_NOREF) return 1;
                auto* lua = mod->m_lua;
                mod->m_binding.m_error = UE4SS_LUA_OK;
                lua_rawgeti(lua, LUA_REGISTRYINDEX, reference);
                lua_pushinteger(lua, request->argument);
                if (tick) lua_pushnumber(lua, request->delta_seconds);
                mod->m_budget = 50;
                lua_sethook(lua, modInstructionLimit, LUA_MASKCOUNT, 1000);
                status = lua_pcall(lua, tick ? 2 : 1, 0, 0);
                lua_sethook(lua, nullptr, 0, 0);
            }
            else
            {
                result->status = UE4SS_LUA_INVALID_ARGUMENT;
                strcpy(result->message, "invalid Mod operation");
                return 0;
            }

            result->lua_status = status;
            if (status != LUA_OK)
            {
                const auto* message = lua_type(mod->m_lua, -1) == LUA_TSTRING ?
                    lua_tostring(mod->m_lua, -1) : "Lua raised a non-string error";
                strncpy(result->message, message, sizeof(result->message) - 1);
                result->status = mod->m_binding.m_error ? mod->m_binding.m_error :
                    static_cast<uint32_t>(status == LUA_ERRMEM ? UE4SS_LUA_RESOURCE_LIMIT : UE4SS_LUA_SCRIPT_ERROR);
            }
            lua_settop(mod->m_lua, 0);
            return status == LUA_OK;
        }
#endif

        extern "C" __attribute__((visibility("default"))) auto ue4ss_android_run_script_v1(
            const UE4SSAndroidHostV1* host, const char* data, size_t size, const char* chunkName) -> int32_t
        {
            logMessage(ANDROID_LOG_INFO, "Running main.lua (runtime " UE4SS_ANDROID_BUILD_TYPE ")");
            BindingContext context{ host, nullptr };
            UE4SSAndroidBindingResultV2 result{};
            const auto rc = runBindings(context, data, size, chunkName, result);
            if (!rc) logMessage(ANDROID_LOG_ERROR, result.message);
            return rc;
        }

        extern "C" __attribute__((visibility("default"))) auto ue4ss_android_run_bindings_v2(
            const UE4SSAndroidBindingHostV2* host, const char* data, size_t size,
            const char* chunkName, UE4SSAndroidBindingResultV2* result) -> int32_t
        {
            if (!result) return 0;
            *result = {};
            if (!host || host->struct_size != sizeof(*host) || !host->log)
            {
                result->status = UE4SS_LUA_INVALID_ARGUMENT;
                strcpy(result->message, "invalid binding ABI");
                return 0;
            }
            if (!host->game_thread_id || host->game_thread_id != static_cast<uint32_t>(gettid()))
            {
                result->status = UE4SS_LUA_WRONG_THREAD;
                strcpy(result->message, "wrong game thread");
                return 0;
            }
            BindingContext context{ &host->host, host->log };
            return runBindings(context, data, size, chunkName, *result);
        }
    }
}

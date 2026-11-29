// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_LUA_H
#define UE4SS_ANDROID_LUA_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define UE4SS_ANDROID_LUA_ABI_V1 1u
#define UE4SS_ANDROID_LUA_RUN_SYMBOL "ue4ss_android_run_scalar_v1"

enum
{
    UE4SS_LUA_OK = 0,
    UE4SS_LUA_SCRIPT_ERROR = 1,
    UE4SS_LUA_INVALID_OBJECT = 2,
    UE4SS_LUA_REFLECTION_ERROR = 3,
    UE4SS_LUA_WRONG_THREAD = 4,
    UE4SS_LUA_UNIMPLEMENTED = 5,
    UE4SS_LUA_INVALID_ARGUMENT = 6,
    UE4SS_LUA_RESOURCE_LIMIT = 7
};

typedef uint32_t (*UE4SSLuaAddV1)(void* context, int64_t a, int64_t b, int64_t* result);

/* 调用同步完成。源码、上下文和回调的生命周期至少覆盖本次调用。 */
typedef struct UE4SSLuaRequestV1
{
    uint32_t struct_size;
    uint32_t abi_version;
    uint32_t game_thread_id;
    uint32_t source_size;
    const char* source;
    void* context;
    UE4SSLuaAddV1 host_add;
} UE4SSLuaRequestV1;

/* 由调用方提供完整结构。状态码同时从入口返回，message 始终以 NUL 结尾。 */
typedef struct UE4SSLuaResultV1
{
    uint32_t status;
    uint32_t lua_version;
    int32_t lua_status;
    int32_t stack_top;
    uint64_t live_bytes;
    int64_t scalar;
    uint32_t has_scalar;
    uint32_t state_created;
    uint32_t state_closed;
    char message[192];
} UE4SSLuaResultV1;

typedef uint32_t (*UE4SSLuaRunV1)(const UE4SSLuaRequestV1*, UE4SSLuaResultV1*);
uint32_t ue4ss_android_run_scalar_v1(const UE4SSLuaRequestV1*, UE4SSLuaResultV1*);

#ifdef __cplusplus
}
#endif
#endif

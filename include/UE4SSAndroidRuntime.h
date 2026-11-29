// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_RUNTIME_H
#define UE4SS_ANDROID_RUNTIME_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint64_t UE4SSAndroidObject;

enum
{
    UE4SS_ANDROID_MISSING,
    UE4SS_ANDROID_INT32,
    UE4SS_ANDROID_FUNCTION,
    UE4SS_ANDROID_UNSUPPORTED,
    UE4SS_ANDROID_INVALID_OBJECT,
    UE4SS_ANDROID_BAD_ARGUMENT_COUNT,
    UE4SS_ANDROID_VOID,
    UE4SS_ANDROID_WRONG_THREAD
};

enum { UE4SS_ANDROID_MAX_ARGUMENTS = 255 };

/* 调用同步完成。对象句柄和上下文只在当前脚本执行期间有效，0 表示无效对象。 */
typedef struct UE4SSAndroidHostV1
{
    void* context;
    UE4SSAndroidObject (*findFirstOf)(void*, const char*);
    uint32_t (*isValid)(void*, UE4SSAndroidObject);
    uint32_t (*getMember)(void*, UE4SSAndroidObject, const char*, int32_t*);
    uint32_t (*callFunction)(void*, UE4SSAndroidObject, const char*, const int32_t*, uint32_t, int32_t*);
} UE4SSAndroidHostV1;

typedef int32_t (*UE4SSAndroidRunScriptV1)(const UE4SSAndroidHostV1*, const char*, size_t, const char*);

#define UE4SS_ANDROID_RUN_SYMBOL "ue4ss_android_run_script_v1"
#define UE4SS_ANDROID_BINDINGS_RUN_SYMBOL "ue4ss_android_run_bindings_v2"

/* V2 沿用 V1 回调，增加执行前线程校验和结构化诊断。 */
typedef struct UE4SSAndroidBindingHostV2
{
    uint32_t struct_size;
    uint32_t game_thread_id;
    UE4SSAndroidHostV1 host;
    void (*log)(void*, const char*);
} UE4SSAndroidBindingHostV2;

/* status 使用 UE4SS_LUA_* 状态，入口返回成功 1 或失败 0。 */
typedef struct UE4SSAndroidBindingResultV2
{
    uint32_t status;
    int32_t lua_status;
    char message[192];
} UE4SSAndroidBindingResultV2;

typedef int32_t (*UE4SSAndroidRunBindingsV2)(const UE4SSAndroidBindingHostV2*, const char*, size_t,
    const char*, UE4SSAndroidBindingResultV2*);

#define UE4SS_ANDROID_MOD_ENTRY "ue4ss_android_mod_v1"

enum { UE4SS_MOD_START, UE4SS_MOD_TICK, UE4SS_MOD_ADD_HEALTH, UE4SS_MOD_STOP };
typedef struct UE4SSAndroidModRequest
{
    uint32_t struct_size;
    uint32_t operation;
    void** session;
    const UE4SSAndroidBindingHostV2* host;
    const char* source;
    size_t source_size;
    const char* chunk_name;
    uint32_t (*prepare_hook)(void*, uint32_t);
    int32_t argument;
    float delta_seconds;
} UE4SSAndroidModRequest;

typedef int32_t (*UE4SSAndroidModEntry)(const UE4SSAndroidModRequest*, UE4SSAndroidBindingResultV2*);

#ifdef __cplusplus
}
#endif
#endif

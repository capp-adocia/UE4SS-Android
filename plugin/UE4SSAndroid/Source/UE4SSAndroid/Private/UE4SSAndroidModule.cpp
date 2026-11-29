// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "UE4SSAndroidModule.h"

#include <android/log.h>
#include <cstring>
#include <dlfcn.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/system_properties.h>

#include "CoreMinimal.h"
#include "Engine/World.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "UE4SSAndroidRuntime.h"
#include "UObject/StructOnScope.h"
#include "UObject/UObjectIterator.h"
#include "UObject/UnrealType.h"

extern FString GInternalFilePath;

namespace RC
{
    namespace Android
    {
        namespace
        {
            constexpr char g_disablePluginScriptProperty[] = "debug.ue4ss.disable_plugin_script";

            struct ScriptContext
            {
                UWorld* m_world{ nullptr };
                TArray<TWeakObjectPtr<UObject>> m_objects;

                auto resolve(const UE4SSAndroidObject& handle) const -> UObject*
                {
                    if (handle == 0 || handle > static_cast<UE4SSAndroidObject>(m_objects.Num())) return nullptr;
                    return m_objects[static_cast<int32>(handle - 1)].Get();
                }
            };

            auto findFirstOf(void* context, const char* className) -> UE4SSAndroidObject
            {
                auto& script = *static_cast<ScriptContext*>(context);
                const FName name(UTF8_TO_TCHAR(className), FNAME_Find);
                if (name.IsNone()) return 0;

                for (TObjectIterator<UObject> it; it; ++it)
                {
                    UObject* object = *it;
                    if (object->IsTemplate() || !IsValid(object)) continue;
                    // 蓝图角色可以通过原生基类的短名找到。
                    for (const UClass* type = object->GetClass(); type; type = type->GetSuperClass())
                    {
                        if (type->GetFName() != name) continue;
                        UWorld* world = object->GetWorld();
                        if (!world || world == script.m_world)
                            return static_cast<UE4SSAndroidObject>(script.m_objects.AddUnique(object)) + 1;
                        break;
                    }
                }
                return 0;
            }

            auto isValid(void* context, UE4SSAndroidObject handle) -> uint32_t
            {
                return static_cast<ScriptContext*>(context)->resolve(handle) != nullptr;
            }

            auto getMember(void* context, UE4SSAndroidObject handle, const char* name, int32_t* value) -> uint32_t
            {
                UObject* object = static_cast<ScriptContext*>(context)->resolve(handle);
                if (!object) return UE4SS_ANDROID_INVALID_OBJECT;
                const FName memberName(UTF8_TO_TCHAR(name), FNAME_Find);
                if (FProperty* property = object->GetClass()->FindPropertyByName(memberName))
                {
                    FIntProperty* integer = CastField<FIntProperty>(property);
                    if (!integer || integer->ArrayDim != 1) return UE4SS_ANDROID_UNSUPPORTED;
                    *value = integer->GetPropertyValue_InContainer(object);
                    return UE4SS_ANDROID_INT32;
                }
                return object->FindFunction(memberName) ? UE4SS_ANDROID_FUNCTION : UE4SS_ANDROID_MISSING;
            }

            auto isSystemPropertyEnabled(const char* name) -> bool
            {
                char value[PROP_VALUE_MAX]{};
                return __system_property_get(name, value) > 0 &&
                    (std::strcmp(value, "1") == 0 || std::strcmp(value, "true") == 0);
            }

            auto callFunction(void* context, UE4SSAndroidObject handle, const char* name, const int32_t* arguments,
                uint32_t count, int32_t* value) -> uint32_t
            {
                UObject* object = static_cast<ScriptContext*>(context)->resolve(handle);
                if (!object) return UE4SS_ANDROID_INVALID_OBJECT;
                UFunction* function = object->FindFunction(FName(UTF8_TO_TCHAR(name), FNAME_Find));
                if (!function) return UE4SS_ANDROID_MISSING;

                FIntProperty* returnProperty = nullptr;
                uint32_t expected = 0;
                for (TFieldIterator<FProperty> it(function); it && it->HasAnyPropertyFlags(CPF_Parm); ++it)
                {
                    FIntProperty* property = CastField<FIntProperty>(*it);
                    if (!property || property->ArrayDim != 1 || property->HasAnyPropertyFlags(CPF_ReferenceParm))
                        return UE4SS_ANDROID_UNSUPPORTED;
                    if (property->HasAnyPropertyFlags(CPF_ReturnParm))
                    {
                        returnProperty = property;
                        continue;
                    }
                    if (property->HasAnyPropertyFlags(CPF_OutParm)) return UE4SS_ANDROID_UNSUPPORTED;
                    ++expected;
                }
                if (count != expected) return UE4SS_ANDROID_BAD_ARGUMENT_COUNT;

                FStructOnScope params(function);
                uint8* memory = params.GetStructMemory();
                uint32_t index = 0;
                for (TFieldIterator<FProperty> it(function); it && it->HasAnyPropertyFlags(CPF_Parm); ++it)
                {
                    if (*it == returnProperty) continue;
                    static_cast<FIntProperty*>(*it)->SetPropertyValue_InContainer(memory, arguments[index++]);
                }
                object->ProcessEvent(function, memory);
                if (!returnProperty) return UE4SS_ANDROID_VOID;
                *value = returnProperty->GetPropertyValue_InContainer(memory);
                return UE4SS_ANDROID_INT32;
            }

            auto logError(const char* message) -> void
            {
#if !UE_BUILD_SHIPPING
                __android_log_print(ANDROID_LOG_ERROR, "UE4", "[UE4SSAndroid] %s", message);
#endif
            }
        }

        auto ScriptModule::StartupModule(void) -> void
        {
#if !UE_BUILD_SHIPPING
            // 开发包从应用私有目录加载替换版本，便于迭代。
            if (!GInternalFilePath.IsEmpty())
            {
                const FString path = FPaths::Combine(GInternalFilePath, TEXT("libue4ss_android.so"));
                const FTCHARToUTF8 nativePath(*path);
                struct stat info{};
                if (lstat(nativePath.Get(), &info) == 0)
                {
                    if (S_ISREG(info.st_mode))
                    {
                        m_runtime = dlopen(nativePath.Get(), RTLD_NOW | RTLD_LOCAL);
                        if (m_runtime && dlsym(m_runtime, UE4SS_ANDROID_RUN_SYMBOL))
                        {
                            __android_log_print(ANDROID_LOG_INFO, "UE4",
                                "[UE4SSAndroid] PostConfigInit loaded private runtime: %s", nativePath.Get());
                            return;
                        }

                        if (const char* error = dlerror()) logError(error);
                        ShutdownModule();
                    }
                    else
                    {
                        logError("Private runtime must be a regular file");
                    }
                }
                else if (errno != ENOENT)
                {
                    logError("Could not inspect private runtime");
                }
            }

#endif
            m_runtime = dlopen("libue4ss_android.so", RTLD_NOW | RTLD_LOCAL);
            if (!m_runtime)
            {
                const char* error = dlerror();
                logError(error ? error : "Could not load packaged libue4ss_android.so");
                return;
            }
            if (!dlsym(m_runtime, UE4SS_ANDROID_RUN_SYMBOL))
            {
                logError("Packaged runtime is missing " UE4SS_ANDROID_RUN_SYMBOL);
                ShutdownModule();
                return;
            }
#if !UE_BUILD_SHIPPING
            __android_log_print(ANDROID_LOG_INFO, "UE4", "[UE4SSAndroid] PostConfigInit loaded packaged runtime");
#endif
        }

        auto ScriptModule::ShutdownModule(void) -> void
        {
            if (m_runtime) dlclose(m_runtime);
            m_runtime = nullptr;
        }

        auto ScriptModule::runMain(UWorld* world) -> bool
        {
            if (!IsInGameThread() || !IsValid(world))
            {
                logError("main.lua requires a valid world on the game thread");
                return false;
            }

            // 对照轮保留原 Lua 路径，独立轮只关闭脚本入口，不改变反射回调。
            if (isSystemPropertyEnabled(g_disablePluginScriptProperty))
            {
                __android_log_print(ANDROID_LOG_INFO, "UE4",
                    "[UE4SSAndroid] plugin_script_skipped property=%s", g_disablePluginScriptProperty);
                return true;
            }

            __android_log_print(ANDROID_LOG_INFO, "UE4", "[UE4SSAndroid] plugin_script_entry");

            // UE 的文件系统可以从 Pak 读取脚本，再把文本传给运行时。
            const FString scriptPath = FPaths::Combine(FPaths::ProjectPluginsDir(),
                TEXT("UE4SSAndroid/Mods/HealthCheck/Scripts/main.lua"));
            TArray<uint8> script;
            if (!FFileHelper::LoadFileToArray(script, *scriptPath))
            {
                logError(TCHAR_TO_UTF8(*FString::Printf(TEXT("Cannot read %s"), *scriptPath)));
                return false;
            }

            if (!m_runtime)
            {
                logError("UE4SS Android runtime is unavailable");
                return false;
            }
            const auto runScript = reinterpret_cast<UE4SSAndroidRunScriptV1>(dlsym(m_runtime, UE4SS_ANDROID_RUN_SYMBOL));
            if (!runScript)
            {
                logError("Runtime is missing " UE4SS_ANDROID_RUN_SYMBOL);
                return false;
            }

            ScriptContext context;
            context.m_world = world;
            const UE4SSAndroidHostV1 host{ &context, findFirstOf, isValid, getMember, callFunction };
            return runScript(&host, reinterpret_cast<const char*>(script.GetData()), script.Num(),
                "@HealthCheck/Scripts/main.lua") != 0;
        }
    }
}

IMPLEMENT_MODULE(RC::Android::ScriptModule, UE4SSAndroid)

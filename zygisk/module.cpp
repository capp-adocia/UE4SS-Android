// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include <sys/types.h>
#include "zygisk.hpp"
#include "UE4SSAndroidRelease.h"
#include "UE4SSAndroidWriteControl.h"
#ifdef UE4SS_ANDROID_WORLD_PROBE
#include "world_probe.h"
#endif
#ifdef UE4SS_ANDROID_ADDRESS_PROBE
#include "address_probe.h"
#endif
#ifdef UE4SS_ANDROID_LUA_PROBE
#include "lua_probe.h"
#endif
#ifdef UE4SS_ANDROID_BINDING_PROBE
#include "object_probe.h"
#ifdef UE4SS_ANDROID_MOD_RUNTIME
#include "mod_config.h"
#endif
#endif

#include <android/dlext.h>
#include <android/log.h>
#include <cerrno>
#include <cstring>
#include <dlfcn.h>
#include <fcntl.h>
#include <linux/memfd.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <UE4SSAndroidRuntime.h>
#ifdef UE4SS_ANDROID_CTOR_PROBE
#include <UE4SSAndroidCtorProbe.h>
#include <cstdio>
#endif

#define LOG_INFO(...) __android_log_print(ANDROID_LOG_INFO, "UE4SS_Zygisk", __VA_ARGS__)
#define LOG_ERROR(...) __android_log_print(ANDROID_LOG_ERROR, "UE4SS_Zygisk", __VA_ARGS__)

namespace RC
{
    namespace Android
    {
        namespace
        {
            constexpr char g_targetProcess[] = "com.YourCompany.UEtest";
            constexpr char g_ue426TestProcess[] = "com.YourCompany.UETest4_26_1";
            constexpr char g_payloadPath[] = "payload/libue4ss_android.so";

            auto isTargetProcess(const char* process) -> bool
            {
                if (!process) return false;
#ifdef UE4SS_ANDROID_SYMBOL_PROBE
                return std::strcmp(process, g_ue426TestProcess) == 0 ||
                    std::strcmp(process, "com.pwrd.hotta.laohu") == 0 ||
                    std::strcmp(process, "com.dragonli.projectsnow.lhm") == 0;
#else
#ifdef UE4SS_ANDROID_OBJECT_PROBE
                return std::strcmp(process, g_ue426TestProcess) == 0;
#else
                if (std::strcmp(process, g_targetProcess) == 0) return true;
#ifdef UE4SS_ANDROID_ADDRESS_PROBE
                // 地址探针同一模块覆盖两个测试工程，规则族仍由运行时扫描结果决定。
                return std::strcmp(process, g_ue426TestProcess) == 0;
#else
                return false;
#endif
#endif
#endif
            }

            auto copyPayload(const int& source, const int& destination) -> bool
            {
                char buffer[16384];
                for (;;)
                {
                    const ssize_t count = TEMP_FAILURE_RETRY(read(source, buffer, sizeof(buffer)));
                    if (count < 0) return false;
                    if (count == 0) return true;

                    for (ssize_t offset = 0; offset < count;)
                    {
                        const ssize_t written = TEMP_FAILURE_RETRY(write(destination, buffer + offset, count - offset));
                        if (written <= 0)
                        {
                            if (written == 0) errno = EIO;
                            return false;
                        }
                        offset += written;
                    }
                }
            }

            class Ue4ssModule final : public zygisk::ModuleBase
            {
            public:
                // Zygisk 生命周期
                auto onLoad(zygisk::Api* api, JNIEnv* env) -> void override
                {
                    m_api = api;
                    m_env = env;
                    LOG_INFO("RELEASE_PROFILE engine=%s abi=%s rules=%s abi_profile=%s write_path=%d",
                        UE4SS_ANDROID_ENGINE_FAMILY, UE4SS_ANDROID_RELEASE_ABI,
                        UE4SS_ANDROID_RELEASE_RULE_SET, UE4SS_ANDROID_RELEASE_ABI_PROFILE,
                        g_writePathEnabled ? 1 : 0);
                }

                auto preAppSpecialize(zygisk::AppSpecializeArgs* args) -> void override
                {
                    const char* process = args->nice_name ? m_env->GetStringUTFChars(args->nice_name, nullptr) : nullptr;
                    const bool isTarget = isTargetProcess(process);
                    if (process) m_env->ReleaseStringUTFChars(args->nice_name, process);
                    if (!isTarget)
                    {
                        m_api->setOption(zygisk::Option::DLCLOSE_MODULE_LIBRARY);
                        return;
                    }

#ifdef UE4SS_ANDROID_ADDRESS_PROBE
                    m_runAddressProbe = true;
#if !defined(UE4SS_ANDROID_LUA_PROBE) && !defined(UE4SS_ANDROID_BINDING_PROBE)
                    return;
#endif
#endif
#if defined(UE4SS_ANDROID_WORLD_PROBE) && !defined(UE4SS_ANDROID_LUA_PROBE) && !defined(UE4SS_ANDROID_BINDING_PROBE)
                    m_runWorldProbe = true;
                    return;
#endif
                    const int directory = m_api->getModuleDir();
                    if (directory < 0)
                    {
                        LOG_ERROR("getModuleDir failed");
                        return;
                    }
#ifdef UE4SS_ANDROID_MOD_RUNTIME
                    if (!readModConfig(directory, m_modConfig))
                    {
                        close(directory);
                        return;
                    }
#endif
                    const int source = openat(directory, g_payloadPath, O_RDONLY | O_CLOEXEC);
                    if (source < 0) LOG_ERROR("open payload failed: %s", std::strerror(errno));
                    close(directory);
                    if (source < 0) return;

                    struct stat sourceInfo{};
                    if (fstat(source, &sourceInfo) != 0 || !S_ISREG(sourceInfo.st_mode) || sourceInfo.st_size <= 0)
                    {
                        LOG_ERROR("payload must be a nonempty regular file");
                        close(source);
                        return;
                    }

                    const int payloadFd = static_cast<int>(syscall(SYS_memfd_create, "ue4ss_payload", MFD_CLOEXEC));
                    if (payloadFd < 0)
                    {
                        LOG_ERROR("memfd_create failed: %s", std::strerror(errno));
                        close(source);
                        return;
                    }

                    const bool copied = copyPayload(source, payloadFd);
                    if (!copied) LOG_ERROR("copy payload failed: %s", std::strerror(errno));
                    close(source);
                    if (!copied)
                    {
                        close(payloadFd);
                        return;
                    }
                    if (!m_api->exemptFd(payloadFd))
                    {
                        LOG_INFO("exemptFd unavailable, loading runtime in preAppSpecialize");
                        s_handle = loadPayload(payloadFd);
#ifdef UE4SS_ANDROID_CTOR_PROBE
                        if (s_handle) logCtorSnapshot("pre-after-load");
#endif
                        return;
                    }
                    m_payloadFd = payloadFd;
                    LOG_INFO("payload prepared fd=%d", m_payloadFd);
                }

                auto postAppSpecialize(const zygisk::AppSpecializeArgs*) -> void override
                {
#if defined(UE4SS_ANDROID_ADDRESS_PROBE) && !defined(UE4SS_ANDROID_LUA_PROBE) && !defined(UE4SS_ANDROID_BINDING_PROBE)
                    if (m_runAddressProbe) startStaticFindObjectProbe();
                    return;
#endif
#if defined(UE4SS_ANDROID_WORLD_PROBE) && !defined(UE4SS_ANDROID_LUA_PROBE) && !defined(UE4SS_ANDROID_BINDING_PROBE)
                    if (m_runWorldProbe) startWorldProbe();
                    return;
#endif
                    if (m_payloadFd >= 0)
                    {
                        s_handle = loadPayload(m_payloadFd);
                        m_payloadFd = -1;
                    }
                    if (!s_handle) return;

#ifdef UE4SS_ANDROID_LUA_PROBE
                    const auto runLua = reinterpret_cast<UE4SSLuaRunV1>(dlsym(s_handle, UE4SS_ANDROID_LUA_RUN_SYMBOL));
                    if (!runLua)
                    {
                        LOG_ERROR("M6_FAILED reason=payload_entry error=%s", dlerror());
                        return;
                    }
                    setLuaProbeRunner(runLua);
                    LOG_INFO("M6_PAYLOAD_READY entry=%p", reinterpret_cast<void*>(runLua));
                    if (m_runAddressProbe) startStaticFindObjectProbe();
#elif defined(UE4SS_ANDROID_MOD_RUNTIME)
                    const auto run = reinterpret_cast<UE4SSAndroidModEntry>(dlsym(s_handle, UE4SS_ANDROID_MOD_ENTRY));
                    if (!run)
                    {
                        LOG_ERROR("M9_FAILED reason=payload_entry error=%s", dlerror());
                        return;
                    }
                    setModRuntime(run, std::move(m_modConfig));
                    if (m_runAddressProbe) startStaticFindObjectProbe();
#elif defined(UE4SS_ANDROID_BINDING_PROBE)
                    const auto run = reinterpret_cast<UE4SSAndroidRunBindingsV2>(
                        dlsym(s_handle, UE4SS_ANDROID_BINDINGS_RUN_SYMBOL));
                    if (!run)
                    {
                        LOG_ERROR("M7_FAILED reason=payload_entry error=%s", dlerror());
                        return;
                    }
                    setBindingProbeRunner(run);
                    LOG_INFO("M7_PAYLOAD_READY entry=%p", reinterpret_cast<void*>(run));
                    if (m_runAddressProbe) startStaticFindObjectProbe();
#else
                    void* symbol = dlsym(s_handle, UE4SS_ANDROID_RUN_SYMBOL);
                    const auto entry = reinterpret_cast<UE4SSAndroidRunScriptV1>(symbol);
                    if (!entry)
                    {
                        LOG_ERROR("dlsym(%s) failed: %s", UE4SS_ANDROID_RUN_SYMBOL, dlerror());
                        dlclose(s_handle);
                        s_handle = nullptr;
                        return;
                    }

                    // 空回调应触发运行时的参数校验，同时保留加载结果供后续转发。
                    s_entry = entry;
                    Dl_info mapping{};
                    const char* path = dladdr(symbol, &mapping) && mapping.dli_fname ? mapping.dli_fname : "(unknown)";
                    LOG_INFO("runtime mapped path=%s base=%p entry=%p", path, mapping.dli_fbase, symbol);
#ifdef UE4SS_ANDROID_CTOR_PROBE
                    logCtorSnapshot("post-before-entry");
#endif
                    const int32_t result = entry(nullptr, nullptr, 0, "@zygisk-probe");
                    LOG_INFO("runtime probe rc=%d", result);
#ifdef UE4SS_ANDROID_CTOR_PROBE
                    logCtorSnapshot("post-after-entry");
#endif
#endif
                }

                // 供后续转发使用，入口指针与运行时句柄同寿命。
                static inline void* s_handle{ nullptr };
                static inline UE4SSAndroidRunScriptV1 s_entry{ nullptr };

            private:
#ifdef UE4SS_ANDROID_CTOR_PROBE
                // 在回调内读取当前身份，便于与构造时和 ADB 读到的值对照。
                static auto logCtorSnapshot(const char* stage) -> void
                {
                    const auto query = reinterpret_cast<UE4SSAndroidQueryCtorV1>(
                        dlsym(s_handle, UE4SS_ANDROID_QUERY_CTOR_SYMBOL));
                    if (!query)
                    {
                        LOG_ERROR("%s ctor query failed: %s", stage, dlerror());
                        return;
                    }

                    UE4SSAndroidCtorSnapshotV1 snapshot{};
                    query(&snapshot);
                    LOG_INFO("%s ctor_count=%u ctor_pid=%d ctor_uid=%u current_pid=%d current_uid=%u current_euid=%u",
                        stage, snapshot.ctor_count, snapshot.ctor_pid, snapshot.ctor_uid, getpid(), getuid(), geteuid());

                    char line[256];
                    if (FILE* status = std::fopen("/proc/self/status", "r"))
                    {
                        while (std::fgets(line, sizeof(line), status))
                        {
                            if (std::strncmp(line, "Uid:", 4) != 0) continue;
                            line[std::strcspn(line, "\n")] = '\0';
                            LOG_INFO("%s %s", stage, line);
                            break;
                        }
                        std::fclose(status);
                    }
                    else LOG_ERROR("%s /proc/self/status: %s", stage, std::strerror(errno));

                    char context[256]{};
                    const int attr = open("/proc/self/attr/current", O_RDONLY | O_CLOEXEC);
                    if (attr >= 0)
                    {
                        const ssize_t size = TEMP_FAILURE_RETRY(read(attr, context, sizeof(context) - 1));
                        if (size > 0)
                        {
                            context[std::strcspn(context, "\n")] = '\0';
                            LOG_INFO("%s attr/current=%s", stage, context);
                        }
                        else if (size < 0) LOG_ERROR("%s /proc/self/attr/current: %s", stage, std::strerror(errno));
                        close(attr);
                    }
                    else LOG_ERROR("%s /proc/self/attr/current: %s", stage, std::strerror(errno));
                }
#endif

                // 加载完成后保留映射，传输用的 FD 可以立即关闭。
                static auto loadPayload(const int& fd) -> void*
                {
                    android_dlextinfo info{};
                    info.flags = ANDROID_DLEXT_USE_LIBRARY_FD;
                    info.library_fd = fd;
                    void* handle = android_dlopen_ext("libue4ss_android.so", RTLD_NOW | RTLD_LOCAL, &info);
                    if (!handle) LOG_ERROR("android_dlopen_ext failed: %s", dlerror());
                    close(fd);
                    return handle;
                }

            private:
                // 只有获得豁免的载荷 FD 需要跨越 specialize。
                zygisk::Api* m_api{ nullptr };
                JNIEnv* m_env{ nullptr };
                int m_payloadFd{ -1 };
#ifdef UE4SS_ANDROID_MOD_RUNTIME
                ModConfig m_modConfig;
#endif
#ifdef UE4SS_ANDROID_ADDRESS_PROBE
                bool m_runAddressProbe{ false };
#endif
#ifdef UE4SS_ANDROID_WORLD_PROBE
                bool m_runWorldProbe{ false };
#endif
            };
        }
    }
}

REGISTER_ZYGISK_MODULE(RC::Android::Ue4ssModule)

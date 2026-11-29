// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_MODULE_H
#define UE4SS_ANDROID_MODULE_H

class UWorld;

#include "Modules/ModuleInterface.h"

namespace RC
{
    namespace Android
    {
        class UE4SSANDROID_API ScriptModule final : public IModuleInterface
        {
        public:
            // UE 在预初始化阶段加载运行时，游戏在关卡就绪后执行脚本。
            auto StartupModule(void) -> void override;
            auto ShutdownModule(void) -> void override;

            auto runMain(UWorld* world) -> bool;

        private:
            // 持有库句柄以覆盖整个模块生命周期。
            void* m_runtime{ nullptr };
        };
    }
}
#endif

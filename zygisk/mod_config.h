// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_MOD_CONFIG_H
#define UE4SS_ANDROID_MOD_CONFIG_H

#include <string>
#include <vector>

namespace RC::Android
{
    struct ModSource
    {
        std::string m_name;
        std::string m_path;
        std::string m_script;
    };

    struct ModConfig
    {
        std::vector<ModSource> m_mods;
        unsigned m_unloadAfterTicks{ 0 };
    };

    auto readModConfig(const int& directory, ModConfig& config) -> bool;
}
#endif

// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_LUA_PROBE_H
#define UE4SS_ANDROID_LUA_PROBE_H

#include "UE4SSAndroidLua.h"

namespace RC::Android
{
    auto setLuaProbeRunner(UE4SSLuaRunV1 runner) -> void;
    auto runLuaWorldTask(const int32_t& worldIndex, const int32_t& serial, const uint32_t& gameTid) -> void;
}

#endif

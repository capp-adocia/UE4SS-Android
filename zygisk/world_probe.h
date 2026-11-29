// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_WORLD_PROBE_H
#define UE4SS_ANDROID_WORLD_PROBE_H

#include <atomic>
#include <cstdint>

namespace RC::Android
{
    auto startWorldProbe(void) -> void;
    using WorldTickFunction = auto (*)(void*, int32_t, float) -> void;
    auto installWorldTickHook(const uintptr_t& target, const uintptr_t& replacement,
        const uint32_t& prologue, std::atomic<WorldTickFunction>& originalTick) -> bool;
}

#endif

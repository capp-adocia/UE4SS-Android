// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_OBJECT_PROBE_H
#define UE4SS_ANDROID_OBJECT_PROBE_H

#include "address_locator.h"
#ifdef UE4SS_ANDROID_BINDING_PROBE
#include <UE4SSAndroidRuntime.h>
#endif

namespace RC::Android
{
#ifdef UE4SS_ANDROID_MOD_RUNTIME
    struct ModConfig;
    auto setModRuntime(UE4SSAndroidModEntry entry, ModConfig&& config) -> void;
#endif
    using StaticFindObjectFunction = auto (*)(void*, void*, const char16_t*, bool) -> void*;

    auto runUe426ObjectProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject,
        const void* defaultObject) -> bool;
#ifdef UE4SS_ANDROID_TICK_PROBE
    auto startUe426TickProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject) -> bool;
#endif
#ifdef UE4SS_ANDROID_HOOK_PROBE
    auto startM8HookProbe(const ObjectSymbolLocation& symbols, StaticFindObjectFunction findObject) -> bool;
#endif
#ifdef UE4SS_ANDROID_BINDING_PROBE
    auto setBindingProbeRunner(UE4SSAndroidRunBindingsV2 runner) -> void;
#endif
}

#endif

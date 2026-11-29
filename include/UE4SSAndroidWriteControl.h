// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_WRITE_CONTROL_H
#define UE4SS_ANDROID_WRITE_CONTROL_H

namespace RC::Android
{
#ifdef UE4SS_ANDROID_WRITE_TEST
    inline constexpr bool g_writePathEnabled = true;
#else
    inline constexpr bool g_writePathEnabled = false;
#endif
}

#endif

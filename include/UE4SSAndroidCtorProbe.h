// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#ifndef UE4SS_ANDROID_CTOR_PROBE_H
#define UE4SS_ANDROID_CTOR_PROBE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct UE4SSAndroidCtorSnapshotV1
{
    uint32_t ctor_count;
    int32_t ctor_pid;
    uint32_t ctor_uid;
} UE4SSAndroidCtorSnapshotV1;

typedef void (*UE4SSAndroidQueryCtorV1)(UE4SSAndroidCtorSnapshotV1*);

#define UE4SS_ANDROID_QUERY_CTOR_SYMBOL "ue4ss_android_query_ctor_v1"

#ifdef __cplusplus
}
#endif
#endif

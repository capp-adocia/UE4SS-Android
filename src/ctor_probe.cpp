// SPDX-License-Identifier: MIT
// Copyright (c) 2026 UE4SS-Android contributors

#include "UE4SSAndroidCtorProbe.h"

#include <unistd.h>

namespace RC
{
    namespace Android
    {
        namespace
        {
            UE4SSAndroidCtorSnapshotV1 g_ctorSnapshot{};

            // 在加载器调用构造函数时记录身份，查询入口只复制这份快照。
            __attribute__((constructor)) auto recordCtorSnapshot(void) -> void
            {
                ++g_ctorSnapshot.ctor_count;
                g_ctorSnapshot.ctor_pid = getpid();
                g_ctorSnapshot.ctor_uid = getuid();
            }
        }

        extern "C" __attribute__((visibility("default"))) auto ue4ss_android_query_ctor_v1(
            UE4SSAndroidCtorSnapshotV1* snapshot) -> void
        {
            *snapshot = g_ctorSnapshot;
        }
    }
}

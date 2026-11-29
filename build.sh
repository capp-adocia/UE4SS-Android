#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
BUILD_TYPE="RelWithDebInfo"
NDK_DIR="${ANDROID_NDK_ROOT:-$HOME/Android/Sdk/ndk/21.4.7075529}"

print_help() {
    cat <<'EOF'
用法
    ./build.sh [Debug|Release|RelWithDebInfo|MinSizeRel]
    ./build.sh help

默认构建 RelWithDebInfo，产物位于 build/<配置>/libue4ss_android.so 和 build/<配置>/zygisk/arm64-v8a.so。
可通过 ANDROID_NDK_ROOT 指定 NDK 路径。
EOF
}

if (( $# > 1 )); then
    print_help >&2
    exit 2
fi

case "${1:-$BUILD_TYPE}" in
    Debug|Release|RelWithDebInfo|MinSizeRel) BUILD_TYPE="${1:-$BUILD_TYPE}" ;;
    help|-h|--help) print_help; exit 0 ;;
    *) print_help >&2; exit 2 ;;
esac

BUILD_DIR="$ROOT_DIR/build/$BUILD_TYPE"
TOOLCHAIN_FILE="$NDK_DIR/build/cmake/android.toolchain.cmake"
if [[ ! -f "$TOOLCHAIN_FILE" ]]; then
    printf '找不到 Android NDK 工具链 %s\n' "$TOOLCHAIN_FILE" >&2
    exit 1
fi

printf 'UE4SS-Android arm64-v8a | %s\n%s\n' "$BUILD_TYPE" "$BUILD_DIR"
cmake -S "$ROOT_DIR" -B "$BUILD_DIR" \
    -DCMAKE_TOOLCHAIN_FILE="$TOOLCHAIN_FILE" \
    -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-21 \
    -DANDROID_STL=c++_static -DCMAKE_BUILD_TYPE="$BUILD_TYPE" \
    -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build "$BUILD_DIR" --parallel
printf '已生成 %s\n' "$BUILD_DIR/libue4ss_android.so" "$BUILD_DIR/zygisk/arm64-v8a.so"

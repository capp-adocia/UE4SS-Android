#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
project_dir="$(realpath -- "${1:-$HOME/Documents/Unreal Projects/UEtest}")"
ndk_dir="$(realpath -- "${2:-$HOME/Android/Sdk/ndk/21.4.7075529}")"
patch_file="$root/integration/UEtest.patch"
build_type="${3:-RelWithDebInfo}"

case "$build_type" in
    Debug|Release|RelWithDebInfo|MinSizeRel) ;;
    *) printf 'Unknown build type %s\n' "$build_type" >&2; exit 2 ;;
esac

if [[ ! -f "$project_dir/UEtest.uproject" ]]; then
    printf 'UEtest.uproject not found in %s\n' "$project_dir" >&2
    exit 1
fi

apply_patch=false
if patch --batch --forward --dry-run -d "$project_dir" -p1 < "$patch_file" >/dev/null; then
    apply_patch=true
elif grep -Fq '"Name": "UE4SSAndroid"' "$project_dir/UEtest.uproject" &&
    grep -Fq 'PrivateDependencyModuleNames.Add("UE4SSAndroid")' "$project_dir/Source/UEtest/UEtest.Build.cs" &&
    grep -Fq 'FModuleManager::GetModulePtr<RC::Android::ScriptModule>' "$project_dir/Source/UEtest/UEtestCharacter.cpp"; then
    # 训练场版本已在控制器接管角色后调用 Lua 验收。
    apply_patch=false
elif ! patch --batch --reverse --force --dry-run -d "$project_dir" -p1 < "$patch_file" >/dev/null; then
    printf 'UEtest sources differ from the integration patch. Review %s.\n' "$patch_file" >&2
    exit 1
fi

ANDROID_NDK_ROOT="$ndk_dir" "$root/build.sh" "$build_type"

plugin="$project_dir/Plugins/UE4SSAndroid"
mkdir -p "$plugin"
cp -R -- "$root/plugin/UE4SSAndroid/." "$plugin/"
install -D -m 644 -- "$root/build/$build_type/libue4ss_android.so" \
    "$plugin/ThirdParty/Runtime/lib/arm64-v8a/libue4ss_android.so"
install -D -m 644 -- "$root/include/UE4SSAndroidRuntime.h" \
    "$plugin/ThirdParty/Runtime/include/UE4SSAndroidRuntime.h"

if [[ "$apply_patch" == true ]]; then
    patch --batch --forward -d "$project_dir" -p1 < "$patch_file"
fi
printf 'Installed UE4SSAndroid into %s\n' "$project_dir"

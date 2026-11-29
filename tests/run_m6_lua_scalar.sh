#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

root="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$root"
lua_src=third_party/LuaRaw
host_out=build/M6LuaProbe/host
ndk="${ANDROID_NDK_ROOT:?请先设置ANDROID_NDK_ROOT}"
mkdir -p "$host_out"

objects=()
for unit in "$lua_src"/src/*.c src/lua_thread.c; do
    name="${unit##*/}"
    case "$name" in lua.c|luac.c|luauser.c) continue ;; esac
    output="$host_out/${name%.c}.o"
    cc -std=gnu99 -O1 -DLUA_USE_POSIX -I"$lua_src/include" -c "$unit" -o "$output"
    objects+=("$output")
done
c++ -std=c++17 -O1 -Wall -Wextra -Werror -Iinclude -Izygisk -I"$lua_src/include" \
    -idirafter "$ndk/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include" \
    tests/lua_scalar_test.cpp src/lua_scalar.cpp zygisk/lua_probe.cpp "${objects[@]}" \
    -o "$host_out/lua_scalar_test" -pthread -lm
timeout 15s "$host_out/lua_scalar_test" | tee "$host_out/lua_scalar_test.log"

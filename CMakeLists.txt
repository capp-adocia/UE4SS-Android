# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

cmake_minimum_required(VERSION 3.16)
project(UE4SS-Android LANGUAGES C CXX)

if(NOT ANDROID OR NOT CMAKE_ANDROID_ARCH_ABI STREQUAL "arm64-v8a")
    message(FATAL_ERROR "Use the Android NDK toolchain with ANDROID_ABI=arm64-v8a")
endif()

set(LUA_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party/LuaRaw")
file(GLOB LUA_SOURCES CONFIGURE_DEPENDS "${LUA_DIR}/src/*.c")
# 运行时内嵌 Lua，并在同一线程上执行每个 Lua 状态。
list(REMOVE_ITEM LUA_SOURCES
    "${LUA_DIR}/src/lua.c"
    "${LUA_DIR}/src/luac.c"
    "${LUA_DIR}/src/luauser.c"
)

add_library(ue4ss_android SHARED ${LUA_SOURCES} src/lua_thread.c src/runtime.cpp src/lua_scalar.cpp)
target_include_directories(ue4ss_android PRIVATE include "${LUA_DIR}/include")
target_compile_definitions(ue4ss_android PRIVATE LUA_USE_POSIX UE4SS_ANDROID_BUILD_TYPE="$<CONFIG>")
target_compile_features(ue4ss_android PRIVATE cxx_std_14)
target_compile_definitions(ue4ss_android PRIVATE $<$<CONFIG:Release>:UE4SS_ANDROID_QUIET>)
target_link_libraries(ue4ss_android PRIVATE log m)
set_target_properties(ue4ss_android PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED YES
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
)

add_library(ue4ss_zygisk SHARED zygisk/module.cpp)
option(UE4SS_ANDROID_WORLD_PROBE "Hook UWorld::Tick and check world readiness" OFF)
if(UE4SS_ANDROID_WORLD_PROBE)
    target_sources(ue4ss_zygisk PRIVATE zygisk/world_probe.cpp)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_WORLD_PROBE)
endif()
option(UE4SS_ANDROID_ADDRESS_PROBE "Resolve StaticFindObject without invoking it" OFF)
option(UE4SS_ANDROID_SYMBOL_PROBE "Resolve UE4.26 function and data rules and probe GUObjectArray" OFF)
option(UE4SS_ANDROID_OBJECT_PROBE "Validate UE4.26 objects and names in UETest4_26_1" OFF)
option(UE4SS_ANDROID_PROPERTY_PROBE "Validate a read-only UE4.26 FIntProperty in UETest4_26_1" OFF)
option(UE4SS_ANDROID_FUNCTION_PROBE "Preflight UE4.26 AddHealth without calling ProcessEvent" OFF)
option(UE4SS_ANDROID_TICK_PROBE "Run the UE4.26 test contract once per World" OFF)
option(UE4SS_ANDROID_LUA_PROBE "Run scalar Lua tasks on the UE4.26 game thread" OFF)
option(UE4SS_ANDROID_BINDING_PROBE "Run HealthCheck through Zygisk on UE4.26" OFF)
option(UE4SS_ANDROID_HOOK_PROBE "Validate the UE4.26 AArch64 Hook subsystem" OFF)
option(UE4SS_ANDROID_MOD_RUNTIME "Load UE4.26 Mods from the Magisk module" OFF)
option(UE4SS_ANDROID_WRITE_TEST "Build an isolated gameplay write test target" OFF)
if(UE4SS_ANDROID_WRITE_TEST)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_WRITE_TEST)
endif()
if(UE4SS_ANDROID_MOD_RUNTIME)
    if(UE4SS_ANDROID_HOOK_PROBE)
        message(FATAL_ERROR "Select either the Mod runtime or the standalone Hook probe")
    endif()
    set(UE4SS_ANDROID_BINDING_PROBE ON)
    target_compile_definitions(ue4ss_android PRIVATE UE4SS_ANDROID_MOD_RUNTIME)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_MOD_RUNTIME)
    target_sources(ue4ss_zygisk PRIVATE
        zygisk/mod_config.cpp
        zygisk/aarch64_relocator.cpp
        zygisk/hook_engine.cpp
    )
endif()
if(UE4SS_ANDROID_BINDING_PROBE)
    if(UE4SS_ANDROID_LUA_PROBE)
        message(FATAL_ERROR "Select one Lua probe")
    endif()
    set(UE4SS_ANDROID_TICK_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_BINDING_PROBE)
    add_dependencies(ue4ss_zygisk ue4ss_android)
    # 直接嵌入脚本原始字节，确保构建和验收使用同一份 HealthCheck。
    set(HEALTHCHECK_SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/plugin/UE4SSAndroid/Mods/HealthCheck/Scripts/main.lua")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${HEALTHCHECK_SOURCE}")
    file(READ "${HEALTHCHECK_SOURCE}" HEALTHCHECK_HEX HEX)
    file(SHA256 "${HEALTHCHECK_SOURCE}" HEALTHCHECK_SHA256)
    string(REGEX REPLACE "([0-9a-f][0-9a-f])" "0x\\1," HEALTHCHECK_BYTES "${HEALTHCHECK_HEX}")
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/healthcheck_script.h" CONTENT
        "constexpr unsigned char g_healthcheckScript[]{${HEALTHCHECK_BYTES}};\nconstexpr char g_healthcheckSha256[] = \"${HEALTHCHECK_SHA256}\";\n")
    target_include_directories(ue4ss_zygisk PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
endif()
if(UE4SS_ANDROID_HOOK_PROBE)
    if(UE4SS_ANDROID_LUA_PROBE OR UE4SS_ANDROID_BINDING_PROBE)
        message(FATAL_ERROR "Hook probe must be built separately from Lua probes")
    endif()
    if(NOT UE4SS_ANDROID_WRITE_TEST)
        message(FATAL_ERROR "Hook probe requires UE4SS_ANDROID_WRITE_TEST=ON")
    endif()
    set(UE4SS_ANDROID_ADDRESS_PROBE ON)
    set(UE4SS_ANDROID_FUNCTION_PROBE ON)
    set(UE4SS_ANDROID_TICK_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_HOOK_PROBE)
    target_sources(ue4ss_zygisk PRIVATE
        zygisk/aarch64_relocator.cpp
        zygisk/hook_engine.cpp
    )
endif()
if(UE4SS_ANDROID_LUA_PROBE)
    set(UE4SS_ANDROID_TICK_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_LUA_PROBE)
    target_sources(ue4ss_zygisk PRIVATE zygisk/lua_probe.cpp)
    add_dependencies(ue4ss_zygisk ue4ss_android)
endif()
if(UE4SS_ANDROID_TICK_PROBE)
    if(UE4SS_ANDROID_LUA_PROBE)
        set(UE4SS_ANDROID_OBJECT_PROBE ON)
    else()
        set(UE4SS_ANDROID_FUNCTION_PROBE ON)
    endif()
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_TICK_PROBE)
    if(NOT UE4SS_ANDROID_WORLD_PROBE)
        target_sources(ue4ss_zygisk PRIVATE zygisk/world_probe.cpp)
    endif()
endif()
if(UE4SS_ANDROID_FUNCTION_PROBE)
    set(UE4SS_ANDROID_PROPERTY_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_FUNCTION_PROBE)
endif()
if(UE4SS_ANDROID_PROPERTY_PROBE)
    set(UE4SS_ANDROID_OBJECT_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_PROPERTY_PROBE)
endif()
if(UE4SS_ANDROID_OBJECT_PROBE)
    set(UE4SS_ANDROID_ADDRESS_PROBE ON)
    target_sources(ue4ss_zygisk PRIVATE zygisk/object_probe.cpp)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_OBJECT_PROBE)
endif()
if(UE4SS_ANDROID_SYMBOL_PROBE)
    set(UE4SS_ANDROID_ADDRESS_PROBE ON)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_SYMBOL_PROBE)
endif()
if(UE4SS_ANDROID_ADDRESS_PROBE)
    target_sources(ue4ss_zygisk PRIVATE zygisk/address_probe.cpp)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_ADDRESS_PROBE)
endif()
if(UE4SS_ANDROID_WORLD_PROBE OR UE4SS_ANDROID_ADDRESS_PROBE)
    target_sources(ue4ss_zygisk PRIVATE
        zygisk/aarch64_scanner.cpp
        zygisk/static_find_object_rule.cpp
        zygisk/ue426_symbol_rules.cpp
        zygisk/address_locator.cpp
        zygisk/runtime_profile.cpp
    )
endif()
option(UE4SS_ANDROID_CTOR_PROBE "Build constructor state probes for the Zygisk device test" OFF)
if(UE4SS_ANDROID_CTOR_PROBE)
    target_sources(ue4ss_android PRIVATE src/ctor_probe.cpp)
    target_compile_definitions(ue4ss_zygisk PRIVATE UE4SS_ANDROID_CTOR_PROBE)
endif()
target_include_directories(ue4ss_zygisk PRIVATE include)
target_compile_features(ue4ss_zygisk PRIVATE cxx_std_17)
target_link_libraries(ue4ss_zygisk PRIVATE log dl)
target_link_options(ue4ss_zygisk PRIVATE -Wl,--no-undefined)
# Magisk 按 ABI 名查找模块，入口由官方头文件声明为默认可见。
set_target_properties(ue4ss_zygisk PROPERTIES
    OUTPUT_NAME "${CMAKE_ANDROID_ARCH_ABI}"
    PREFIX ""
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/zygisk"
    CXX_VISIBILITY_PRESET hidden
)

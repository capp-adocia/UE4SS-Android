# UE4SS-Android

[English](README.md)｜[简体中文](README.zh-CN.md)

UE4SS-Android is an Android-native runtime for Unreal Engine 4 applications. It borrows the workflow and parts of the Lua interface from UE4SS while implementing the Android side independently. The current target is UE4.26 Shipping on ARM64.

## Contents

- [What it does](#what-it-does)
- [Current project boundary](#current-project-boundary)
- [Project layout](#project-layout)
- [Build requirements](#build-requirements)
- [Real-device test environment](#real-device-test-environment)
- [Build](#build)
- [Module layout](#module-layout)
- [Tests](#tests)
- [License](#license)
- [Thanks](#thanks)
- [Contact](#contact)

## What it does

- Loads libue4ss_android.so through the Zygisk API. The tested environment uses Zygisk Next.
- Locates StaticFindObject, FName::ToString, GUObjectArray, ProcessEvent and UWorld::Tick in UE4.26 Shipping binaries.
- Reads UObject, UClass, property, function and World data.
- Runs Lua scripts and Mod callbacks on the game thread.
- Installs, disables and removes AArch64 function hooks.
- Reads Mods/mods.txt and each Mod's main.lua file from the Magisk module directory.

The core flow is working, and the five stable rules have been tested against multiple UE4.26 Shipping builds.

```text
SFA-UE4.26-A64-v1.0-stable
FNAME-UE4.26-A64-v1.0-stable
GOBJECTS-UE4.26-A64-v1.0-stable
PROCEVENT-UE4.26-A64-v1.0-stable
UTICK-UE4.26-A64-v1.0-stable
```

Each rule must produce one unique match. Runtime initialization stops on zero candidates, multiple candidates, an invalid function range or a failed structure check.

## Current project boundary

This section describes what the project can do today and where its current limits are.

### What you can use it for

- Loading Lua Mods in supported UE4.26 Shipping Android builds.
- Reading reflected objects, classes, properties and UFunction data.
- Scheduling work on the game thread from UWorld Tick.
- Running controlled AArch64 hooks on supported functions.
- Studying Android UE address locating, object reflection and hook implementation.

### Supported environment

- Architecture: arm64-v8a
- Engine: UE4.26 Shipping
- ABI profile: ABI-UE4.26.1-ARM64-SHIPPING-v1
- Runtime: Magisk with Zygisk Next
- Device access: root is required

### Current limits

- Only UE4.26 Shipping is supported.
- The target package name is currently compiled into zygisk/module.cpp.
- Dynamic shellcode, encrypted code and heavily modified builds may be rejected.
- Different compilers, linkers and stack-protector settings may require another rule variant.
- The Lua API is a focused compatibility subset. It does not cover the full PC UE4SS API.
- The gameplay write path is disabled by default and is available only in a separate test build.
- Unloaded hooks keep their trampoline pages. Repeated hook installation increases memory use.
- A build must pass unique address matching before object reflection or Mod loading starts.

## Project layout

|Path|Purpose|
| --- | --- |
|include/|Public Android runtime interfaces|
|src/|Lua runtime and host-side implementation|
|zygisk/|Zygisk entry, address locating, reflection and hooks|
|plugin/|UE4 test plugin|
|mods/|Example Mods|
|integration/|Test-project integration scripts|
|tests/|Rule, scanner and host tests|
|third_party/|LuaRaw source|

## Build requirements

- Debian 13
- CMake 3.16 or newer
- Android NDK 21.4.7075529
- Android SDK

Building the project requires the repository and the Android NDK. Running the rule tests also requires suitable UE4.26 Shipping libraries.

## Real-device test environment

The test device must meet these requirements:

- arm64-v8a Android device
- Unlocked bootloader and root access
- Magisk installed
- Zygisk Next installed and enabled as a Magisk module
- A full reboot after installing or updating Zygisk Next
- USB debugging or wireless debugging enabled
- ADB available on the computer
- A working root shell. `su -c id` should return `uid=0(root)`
- A UE4.26 Shipping target app installed, with its package name added to zygisk/module.cpp

Software used on the phone:

- Magisk, for root access and module installation
- Zygisk Next, for Zygisk support. The tested version is 1.2.7
- The target game or test APK
- Android's package manager and logging services

Software used on the computer:

- ADB
- Git
- CMake
- Android SDK and Android NDK

The tested device environment is:

|Item|Tested configuration|
| --- | --- |
|Device|Redmi phone|
|System|Android 13, API 33|
|Architecture|arm64-v8a|
|Root|Magisk Alpha, version 28101|
|Zygisk implementation|Zygisk Next, version 1.2.7, version code 497|
|Connection|ADB|

Zygisk Next is a standalone Zygisk implementation installed as a Magisk module. The device, Android, Magisk and Zygisk Next versions above are test records. Other arm64 devices can be tried after checking module loading, root access and logs on that device.

The paths and package names below are examples. Replace them with values from your own computer and test app:

```bash
export ADB="/path/to/android-sdk/platform-tools/adb"

"$ADB" devices -l
"$ADB" shell 'su -c "id"'
"$ADB" shell 'su -c "magisk -V"'
```

Check Zygisk Next and its running processes:

```bash
"$ADB" shell 'su -c "cat /data/adb/modules/zygisksu/module.prop"'
"$ADB" shell 'su -c "ps -A -o NAME | grep zygiskd"'
```

The version output should contain Zygisk Next. The process list should include zygiskd, plus zygiskd32 when the device runs 32-bit applications.

Install the module and reboot:

```bash
"$ADB" push ue4ss-android.zip /data/local/tmp/
"$ADB" shell 'su -c "magisk --install-module /data/local/tmp/ue4ss-android.zip"'
"$ADB" reboot
"$ADB" wait-for-device
```

ue4ss-android.zip is an example filename. Replace it with the Magisk module you built.

After reboot, verify the active module library:

```bash
"$ADB" shell 'su -c "sha256sum /data/adb/modules/ue4ss_zygisk/zygisk/arm64-v8a.so"'
```

For plugin-script comparison tests in Zygisk mode, disable the plugin script before every cold start:

```bash
"$ADB" shell 'su -c "resetprop debug.ue4ss.disable_plugin_script 1"'
```

Replace the example package name and launch the target app:

```bash
export PACKAGE="com.example.game"

"$ADB" shell am force-stop "$PACKAGE"
"$ADB" shell am start -W -n "$PACKAGE/com.epicgames.ue4.SplashActivity"
"$ADB" logcat -d -s UE4SS_Zygisk UE4SS_Mods UE4SS_ObjectProbe
```

## Build

### Base build

```bash
export ANDROID_NDK_ROOT="/path/to/android-ndk"
./build.sh Release
```

The path above is an example. Replace it with the Android NDK directory on your computer. This project was tested with NDK 21.4.7075529.

Outputs:

```text
build/Release/libue4ss_android.so
build/Release/zygisk/arm64-v8a.so
```

The base build produces the Lua payload and the Zygisk loader. UE4 address scanning, object reflection and the Mod runtime are not enabled in this build.

### Build with the Mod runtime

```bash
export ANDROID_NDK_ROOT="/path/to/android-ndk"

cmake -S . -B build/ReleaseMod \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_ROOT/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-21 \
  -DANDROID_STL=c++_static \
  -DCMAKE_BUILD_TYPE=Release \
  -DUE4SS_ANDROID_MOD_RUNTIME=ON \
  -DUE4SS_ANDROID_WRITE_TEST=OFF

cmake --build build/ReleaseMod --parallel
```

Outputs:

```text
build/ReleaseMod/libue4ss_android.so
build/ReleaseMod/zygisk/arm64-v8a.so
```

This build enables address locating, object reflection, hooking, World scheduling and Mod loading. Use it when testing actual Mods.

A write-path test needs a separate build directory:

```text
-DUE4SS_ANDROID_BINDING_PROBE=ON
-DUE4SS_ANDROID_WRITE_TEST=ON
```

## Module layout

Use this layout when packaging the result as a Magisk module:

```text
module.prop
zygisk/arm64-v8a.so
payload/libue4ss_android.so
Mods/mods.txt
Mods/HealthCheck/Scripts/main.lua
```

Example Mods/mods.txt:

```text
Mod=HealthCheck
UnloadAfterTicks=3
```

Each Mod is loaded from Mods/<name>/Scripts/main.lua by default.

## Tests

The local rule tests need a game_samples directory. Game libraries and test logs are not uploaded to this repository.

```bash
bash tests/run_m10_sfa_matrix.sh
bash tests/run_m10_fname_matrix.sh
bash tests/run_m10_gobjects_matrix.sh
bash tests/run_m10_remaining_matrix.sh
bash tests/run_m8_relocator_test.sh
```

The 4.27 regression test requires a local sample. Point UE427_SAMPLE to that file:

```bash
export UE427_SAMPLE="/path/to/libUE4.so"
```

The path above is an example. Replace it with your own sample path.

To run the prepared runtime scan:

```bash
bash tests/run_mingchao_runtime_scan.sh
```

## License

This project is released under the [MIT License](LICENSE).

## Thanks

Thanks to the following third-party projects and software:

- [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS) for the workflow, interface ideas and Lua compatibility reference.
- [LuaRaw](third_party/LuaRaw/LICENSE) for the Lua 5.4.7 runtime source.
- [Zygisk API](zygisk/zygisk.hpp) by John "topjohnwu" Wu for the public module interface.
- [Magisk](https://github.com/topjohnwu/Magisk) for root and module hosting.
- [Zygisk Next](https://github.com/Dr-TSNG/ZygiskNext) for the Zygisk implementation used in testing.

## Contact

Email: [2636427505@qq.com](mailto:2636427505@qq.com)

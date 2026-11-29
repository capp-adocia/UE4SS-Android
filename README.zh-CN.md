# UE4SS-Android

[English](README.md)｜简体中文

UE4SS-Android是一个面向Android ARM64的UE4运行时。它参考UE4SS的工作方式和Lua接口，内部针对Android重新实现，目前主要支持UE4.26 Shipping。

## 目录

- [已实现](#已实现)
- [当前项目边界](#当前项目边界)
- [目录结构](#目录结构)
- [构建环境](#构建环境)
- [真机测试环境](#真机测试环境)
- [构建](#构建)
- [模块结构](#模块结构)
- [测试](#测试)
- [许可证](#许可证)
- [感谢](#感谢)
- [联系作者](#联系作者)

## 已实现

- 通过Zygisk接口加载libue4ss_android.so，实测环境使用Zygisk Next。
- 在UE4.26 Shipping库中定位StaticFindObject、FName::ToString、GUObjectArray、ProcessEvent和UWorld::Tick。
- 读取UObject、UClass、属性、函数和World状态。
- 在游戏线程执行Lua脚本和Mod回调。
- 安装、停用和卸载AArch64函数Hook。
- 从Magisk模块目录读取Mods/mods.txt和各个Mod的main.lua。

当前核心流程已经跑通，五条稳定规则已经过多个UE4.26 Shipping样本验证。

```text
SFA-UE4.26-A64-v1.0-stable
FNAME-UE4.26-A64-v1.0-stable
GOBJECTS-UE4.26-A64-v1.0-stable
PROCEVENT-UE4.26-A64-v1.0-stable
UTICK-UE4.26-A64-v1.0-stable
```

这些规则必须唯一命中。出现零候选、多候选、长度不符或结构校验失败时，运行时会停止初始化。

## 当前项目边界

这个项目沿用UE4SS的名字、工作流和部分Lua接口思路，内部代码是一套独立的Android实现。

这一节说明当前项目可以用来做什么，以及现在能做到什么程度。

### 可以用它做什么

- 在受支持的UE4.26 Shipping Android构建中加载Lua Mod。
- 读取反射对象、类、属性和UFunction数据。
- 通过UWorld Tick把任务调度到游戏线程。
- 在受支持的函数上执行受控AArch64 Hook。
- 学习Android UE地址定位、对象反射和Hook实现。

### 当前支持

- 架构：arm64-v8a
- 引擎：UE4.26 Shipping
- ABI配置：ABI-UE4.26.1-ARM64-SHIPPING-v1
- 运行方式：Magisk加Zygisk Next
- 真机权限：必须获得root

### 当前能力极限

- 当前只针对UE4.26 Shipping。
- 目标游戏的包名已经写进zygisk/module.cpp。
- 游戏使用的libUE4.so能被当前规则唯一命中。
- 动态壳、代码加密或经过大幅修改的构建可能被明确拒绝。
- 不同的编译器、链接器和栈保护配置可能需要新的规则变体。
- Lua API只覆盖当前项目实现过的兼容子集，没有覆盖PC版UE4SS的全部接口。
- 写操作默认关闭，只能使用单独的测试构建打开。
- Hook卸载后跳板页暂不回收，频繁安装Hook会增加内存占用。
- 地址规则必须唯一命中后，对象反射和Mod加载才会开始。

## 目录结构

|目录|用途|
| --- | --- |
|include/|Android运行时公共接口|
|src/|Lua运行时和宿主侧实现|
|zygisk/|Zygisk入口、地址定位、反射和Hook|
|plugin/|UE4测试插件|
|mods/|示例Mod|
|integration/|测试工程接入脚本|
|tests/|规则、扫描器和主机测试|
|third_party/|LuaRaw源码|

## 构建环境

- Debian 13
- CMake版本3.16以上
- Android NDK版本21.4.7075529
- Android SDK

编译本身只需要当前仓库和Android NDK。运行测试时还需要准备对应版本的UE4.26 Shipping库。

## 真机测试环境

真机测试设备必须满足以下条件：

- Android设备使用arm64-v8a架构。
- Bootloader已解锁，系统已经获得root权限。
- 已安装Magisk。
- 已安装Zygisk Next，并确认模块处于启用状态。
- 安装或更新Zygisk Next后已经完整重启一次。
- 已开启USB调试或无线调试。
- 电脑上可以使用ADB执行`adb devices`。
- Root终端可用，执行`su -c id`应返回`uid=0(root)`。
- 目标UE4.26 Shipping应用已经安装，并且包名已经写入zygisk/module.cpp。

手机侧需要使用的软件：

- Magisk应用，用于提供root权限和安装模块。
- Zygisk Next，用于提供Zygisk功能。实测版本为1.2.7。
- 目标游戏或测试APK。
- Android系统自带的包管理器和日志服务。

电脑侧需要使用的软件：

- ADB。
- Git。
- CMake。
- Android SDK和Android NDK。

本项目的实测环境：

|项目|实测配置|
| --- | --- |
|设备|Redmi手机|
|系统|Android版本13，API级别33|
|架构|arm64-v8a|
|Root|Magisk Alpha，版本28101|
|Zygisk实现|Zygisk Next，版本1.2.7，版本代码497|
|连接方式|ADB调试|

Zygisk Next是独立的Zygisk实现，通过Magisk模块安装。设备型号、系统版本、Magisk版本和Zygisk Next版本是测试记录，其他满足上述条件的arm64设备也可以尝试。更换设备后需要重新检查模块加载、root权限和日志输出。

下面的路径只是示例，执行前必须替换成自己电脑上的路径：

```bash
export ADB="/path/to/android-sdk/platform-tools/adb"

"$ADB" devices -l
"$ADB" shell 'su -c "id"'
"$ADB" shell 'su -c "magisk -V"'
```

检查Zygisk Next版本和运行状态：

```bash
"$ADB" shell 'su -c "cat /data/adb/modules/zygisksu/module.prop"'
"$ADB" shell 'su -c "ps -A -o NAME | grep zygiskd"'
```

版本信息应包含`Zygisk Next`。进程列表应能看到`zygiskd`，设备运行32位应用时还应看到对应的`zygiskd32`进程。

安装模块并重启：

```bash
"$ADB" push ue4ss-android.zip /data/local/tmp/
"$ADB" shell 'su -c "magisk --install-module /data/local/tmp/ue4ss-android.zip"'
"$ADB" reboot
"$ADB" wait-for-device
```

ue4ss-android.zip是示例文件名，需要替换成实际打包的Magisk模块。

重启后检查模块文件：

```bash
"$ADB" shell 'su -c "sha256sum /data/adb/modules/ue4ss_zygisk/zygisk/arm64-v8a.so"'
```

Zygisk模式下进行插件脚本对照测试时，每次冷启动前都需要禁用插件脚本：

```bash
"$ADB" shell 'su -c "resetprop debug.ue4ss.disable_plugin_script 1"'
```

下面的包名只是示例，需要替换成目标应用包名：

```bash
export PACKAGE="com.example.game"

"$ADB" shell am force-stop "$PACKAGE"
"$ADB" shell am start -W -n "$PACKAGE/com.epicgames.ue4.SplashActivity"
"$ADB" logcat -d -s UE4SS_Zygisk UE4SS_Mods UE4SS_ObjectProbe
```

## 构建

普通构建：

```bash
export ANDROID_NDK_ROOT="/path/to/android-ndk"
./build.sh Release
```

上面的NDK路径只是示例，需要替换成自己电脑上的NDK目录。本项目验证使用的是NDK21.4.7075529。

产物：

```text
build/Release/libue4ss_android.so
build/Release/zygisk/arm64-v8a.so
```

包含Mod运行时的构建：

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

产物：

```text
build/ReleaseMod/libue4ss_android.so
build/ReleaseMod/zygisk/arm64-v8a.so
```

写操作测试需要另开构建目录：

```text
-DUE4SS_ANDROID_BINDING_PROBE=ON
-DUE4SS_ANDROID_WRITE_TEST=ON
```

## 模块结构

打包成Magisk模块时，推荐使用下面的目录结构：

```text
module.prop
zygisk/arm64-v8a.so
payload/libue4ss_android.so
Mods/mods.txt
Mods/HealthCheck/Scripts/main.lua
```

Mods/mods.txt示例：

```text
Mod=HealthCheck
UnloadAfterTicks=3
```

每个Mod默认从Mods/<名称>/Scripts/main.lua加载。

## 测试

本地规则测试需要game_samples目录。仓库不会上传游戏库和测试日志。

```bash
bash tests/run_m10_sfa_matrix.sh
bash tests/run_m10_fname_matrix.sh
bash tests/run_m10_gobjects_matrix.sh
bash tests/run_m10_remaining_matrix.sh
bash tests/run_m8_relocator_test.sh
```

4.27回归测试需要自行准备样本，并通过UE427_SAMPLE指定文件位置：

```bash
export UE427_SAMPLE="/path/to/libUE4.so"
```

上面的路径只是示例，需要替换成自己的样本路径。

检查自行准备的样本：

```bash
bash tests/run_mingchao_runtime_scan.sh
```

## 许可证

本项目使用[MIT许可证](LICENSE)。

## 感谢

感谢以下第三方项目和软件：

- [RE-UE4SS](https://github.com/UE4SS-RE/RE-UE4SS)：提供工作流、接口设计和Lua兼容性参考。
- [LuaRaw](third_party/LuaRaw/LICENSE)：提供Lua5.4.7运行时源码。
- [Zygisk API](zygisk/zygisk.hpp)：由John "topjohnwu" Wu提供公共模块接口。
- [Magisk](https://github.com/topjohnwu/Magisk)：提供root权限和模块运行环境。
- [Zygisk Next](https://github.com/Dr-TSNG/ZygiskNext)：提供本项目真机测试使用的Zygisk实现。

游戏APK、游戏libUE4.so、测试样本、构建归档和本地实验记录只保存在开发者本地，不进入仓库。

## 联系作者

邮箱：[2636427505@qq.com](mailto:2636427505@qq.com)

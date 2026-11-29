#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ue_dir="${UE_DIR:-${HOME}/App/UnrealEngine-4.26.1}"
project_dir="${UETEST_DIR:-${HOME}/Documents/Unreal Projects/UETest4_26_1}"
archive_dir="${ARCHIVE_DIR:-${project_dir}}"

project_file="${project_dir}/UETest4_26_1.uproject"
run_uat="${ue_dir}/Engine/Build/BatchFiles/RunUAT.sh"
debug_keystore="${HOME}/.android/debug.keystore"
log_dir="${root_dir}/build"
log_file="${log_dir}/UETest4_26_1-Android-Shipping-$(date +%Y%m%d-%H%M%S).log"

for required in "${project_file}" "${run_uat}" "${debug_keystore}"; do
    if [[ ! -f "${required}" ]]; then
        printf 'missing required file: %s\n' "${required}" >&2
        exit 1
    fi
done

export ANDROID_HOME="${ANDROID_HOME:-${HOME}/Android/Sdk}"
export ANDROID_NDK_ROOT="${ANDROID_NDK_ROOT:-${ANDROID_HOME}/ndk/21.4.7075529}"

if [[ ! -d "${ANDROID_NDK_ROOT}" ]]; then
    printf 'Android NDK not found: %s\n' "${ANDROID_NDK_ROOT}" >&2
    exit 1
fi

android_settings='[/Script/AndroidRuntimeSettings.AndroidRuntimeSettings]'
signing_arguments=(
    "-ini:Engine:${android_settings}:KeyStore=${debug_keystore},${android_settings}:KeyAlias=androiddebugkey,${android_settings}:KeyStorePassword=android"
)

mkdir -p "${archive_dir}" "${log_dir}"

printf 'Building UETest4_26_1 Android ARM64 Shipping\n'
printf 'project=%s\n' "${project_file}"
printf 'engine=%s\n' "${ue_dir}"
printf 'output=%s\n' "${archive_dir}"
printf 'log=%s\n' "${log_file}"

build_command=(
    "${run_uat}"
    BuildCookRun
    "-project=${project_file}"
    -noP4
    -unattended
    -platform=Android
    -cookflavor=ETC2
    -clientconfig=Shipping
    -distribution
    -nodebuginfo
    -build
    -cook
    -stage
    -pak
    -prereqs
    -package
    -archive
    "-archivedirectory=${archive_dir}"
    "${signing_arguments[@]}"
    -utf8output
)

if [[ "${PACKAGE_DRY_RUN:-0}" == "1" ]]; then
    printf 'dry-run command:'
    printf ' %q' "${build_command[@]}"
    printf '\n'
    exit 0
fi

set +e
"${build_command[@]}" 2>&1 | tee "${log_file}"
build_status=${PIPESTATUS[0]}
set -e

if [[ "${build_status}" -ne 0 ]]; then
    printf 'BuildCookRun failed with status %d\n' "${build_status}" >&2
    printf 'see %s\n' "${log_file}" >&2
    exit "${build_status}"
fi

apk=""
apk_mtime=-1
for candidate in \
    "${project_dir}/Android_ETC2/Android_ETC2/UETest4_26_1-Android-Shipping-arm64.apk" \
    "${project_dir}/Android_ETC2/UETest4_26_1-Android-Shipping-arm64.apk" \
    "${project_dir}/Binaries/Android/UETest4_26_1-Android-Shipping-arm64.apk"; do
    if [[ -f "${candidate}" ]]; then
        candidate_mtime="$(stat -c %Y "${candidate}")"
        if [[ "${candidate_mtime}" -gt "${apk_mtime}" ]]; then
            apk="${candidate}"
            apk_mtime="${candidate_mtime}"
        fi
    fi
done
unstripped="${project_dir}/Binaries/Android/UETest4_26_1_Symbols_v1/UETest4_26_1-arm64/libUE4.so"

if [[ ! -s "${apk}" ]]; then
    printf 'packaged APK not found: %s\n' "${apk}" >&2
    exit 1
fi
if [[ ! -s "${unstripped}" ]]; then
    printf 'unstripped native library not found: %s\n' "${unstripped}" >&2
    exit 1
fi

printf 'Build succeeded\n'
printf 'apk=%s\n' "${apk}"
printf 'unstripped=%s\n' "${unstripped}"

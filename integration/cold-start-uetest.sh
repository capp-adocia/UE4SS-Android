#!/usr/bin/env bash
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 UE4SS-Android contributors

set -euo pipefail

ROOT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
ADB="${ADB:-$HOME/Android/Sdk/platform-tools/adb}"
PACKAGE="com.YourCompany.UEtest"
RUNTIME="${1:-$ROOT_DIR/build/RelWithDebInfo/libue4ss_android.so}"

if [[ ! -s "$RUNTIME" ]]; then
    printf '找不到运行时 %s，请先运行 ./build.sh\n' "$RUNTIME" >&2
    exit 1
fi

"$ADB" shell -T pm path --user 0 "$PACKAGE" >/dev/null
"$ADB" shell -T am force-stop --user 0 "$PACKAGE"

SIZE="$(stat -c %s -- "$RUNTIME")"
STAGE_COMMAND="$(cat <<'EOF'
set -eu
dir=/data/user/0/com.YourCompany.UEtest/files
test -d "$dir"
owner=$(stat -c %u:%g "$dir")
tmp=$(mktemp "$dir/.ue4ss-runtime.XXXXXX")
trap "rm -f -- \"$tmp\"" EXIT
cat > "$tmp"
test "$(stat -c %s "$tmp")" = "$expected"
chown "$owner" "$tmp"
chmod 0400 "$tmp"
restorecon "$tmp"
mv -fT "$tmp" "$dir/libue4ss_android.so"
EOF
)"
"$ADB" shell -T "su -c 'expected=$SIZE; $STAGE_COMMAND'" < "$RUNTIME"

"$ADB" shell -T am start -W --user 0 -a android.intent.action.MAIN \
    -c android.intent.category.LAUNCHER -n "$PACKAGE/com.epicgames.ue4.SplashActivity"

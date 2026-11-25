#!/bin/bash
# Compiles native/android/ (and the code it uses) for Android without a build: the NDK's clang and
# sysroot (libc, libc++) with the tree's newer platform headers in front (surface_control.h of API 36,
# vndk/hardware_buffer.h, minigbm's handle, liblog, libsync). -fsyntax-only: no objects, no linking.
#   tools/typecheck_native.sh            NDK from $ANDROID_NDK or the newest one in ~/Android/Sdk/ndk
set -e
HERE=$(cd "$(dirname "$0")/.." && pwd)
TOP=${ANDROID_BUILD_TOP:-$(cd "$HERE/../../.." && pwd)}
NDK=${ANDROID_NDK:-$(ls -d "$HOME"/Android/Sdk/ndk/* 2>/dev/null | sort -V | tail -1)}
CLANG=$NDK/toolchains/llvm/prebuilt/linux-x86_64/bin/clang++
[ -x "$CLANG" ] || { echo "typecheck_native: no NDK (set ANDROID_NDK)" >&2; exit 1; }
GEN=$HERE/native/build/typecheck-gen
mkdir -p "$GEN"
# Protocol headers from the same XML files Soong uses; the core protocol from external/wayland.
for xml in "$HERE"/protocol/*.xml "$TOP/external/wayland/protocol/wayland.xml"; do
  base=$(basename "$xml" .xml)
  wayland-scanner server-header "$xml" "$GEN/$base-server-protocol.h"
done
INCLUDES=(
  -I"$HERE/native" -I"$GEN"
  -isystem "$TOP/frameworks/native/include"
  -isystem "$TOP/frameworks/native/libs/nativewindow/include"
  -isystem "$TOP/frameworks/native/libs/nativebase/include"
  -isystem "$TOP/frameworks/native/libs/arect/include"
  -isystem "$TOP/frameworks/native/opengl/include"
  -isystem "$TOP/system/core/libcutils/include"
  -isystem "$TOP/system/logging/liblog/include"
  -isystem "$TOP/system/core/libsync/include"
  -isystem "$TOP/external/minigbm/cros_gralloc"
  -isystem "$TOP/external/wayland/src"
  -isystem "$TOP/external/libxkbcommon/include"
)
FAILED=0
for source in "$HERE"/native/android/*.cc "$HERE"/native/core/*.cc "$HERE"/native/wl/*.cc; do
  nice "$CLANG" --target=x86_64-linux-android36 -std=c++20 -fsyntax-only -Wall -Wextra -Werror \
    -Wno-missing-field-initializers -Wno-unused-parameter\
    "${INCLUDES[@]}" "$source" || FAILED=1
done
[ $FAILED = 0 ] && echo "typecheck_native: ok"
exit $FAILED

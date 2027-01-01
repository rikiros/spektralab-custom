#!/usr/bin/env bash
set -euo pipefail
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="${SPK_ROOT:-$(cd "$SCRIPT_DIR/../.." && pwd)}"
cd "$ROOT"
NDK="${ANDROID_NDK:-${NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}}"
HOST_TAG="${SPK_NDK_HOST:-linux-x86_64}"
BIN="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin"
SYS="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/sysroot"
OUT=app/build/native
TMP="${TMPDIR:-/tmp}/spk-hdiff-obj"
mkdir -p "$OUT" "$TMP"

CLANG="$BIN/aarch64-linux-android24-clang"
CLANGXX="$BIN/aarch64-linux-android24-clang++"
STRIP="$BIN/llvm-strip"
if [ ! -x "$CLANG" ]; then CLANG="clang --target=aarch64-linux-android24"; fi
if [ ! -x "$CLANGXX" ]; then CLANGXX="clang++ --target=aarch64-linux-android24"; fi
if [ ! -x "$STRIP" ]; then STRIP="strip"; fi

CFLAGS="-std=c11 -O2 -fPIC -ffunction-sections -fdata-sections \
  -D_IS_NEED_ALL_CompressPlugin=0 -D_IS_NEED_DEFAULT_CompressPlugin=0 \
  -D_IS_NEED_ALL_ChecksumPlugin=0 -D_IS_NEED_DEFAULT_ChecksumPlugin=0 \
  -D_CompressPlugin_zlib -D_IS_NEED_DIR_DIFF_PATCH=0 -D_IS_USED_MULTITHREAD=0 \
  -Iapp/src/main/cpp/hdiff -I$SYS/usr/include"

$CLANG $CFLAGS -c app/src/main/cpp/hdiff/libHDiffPatch/HPatch/patch.c -o "$TMP/patch.o"
$CLANG $CFLAGS -c app/src/main/cpp/hdiff/file_for_patch.c -o "$TMP/file_for_patch.o"

$CLANGXX -std=c++17 -O2 -fPIC \
  -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections \
  -nostdinc++ -I"$SYS/usr/include" -Iapp/src/main/cpp/hdiff \
  -D_IS_NEED_ALL_CompressPlugin=0 -D_IS_NEED_DEFAULT_CompressPlugin=0 \
  -D_IS_NEED_ALL_ChecksumPlugin=0 -D_IS_NEED_DEFAULT_ChecksumPlugin=0 \
  -D_CompressPlugin_zlib -D_IS_NEED_DIR_DIFF_PATCH=0 -D_IS_USED_MULTITHREAD=0 \
  -c app/src/main/cpp/hdiff/hpatch_jni.cpp -o "$TMP/hpatch_jni.o"

$CLANGXX -shared -nostdlib++ \
  -Wl,--gc-sections -Wl,-soname,libspkpatch.so -Wl,-z,max-page-size=16384 \
  -Wl,--hash-style=both -Wl,-z,noexecstack -Wl,--build-id=sha1 \
  "$TMP/hpatch_jni.o" "$TMP/patch.o" "$TMP/file_for_patch.o" \
  -L"$SYS/usr/lib/aarch64-linux-android/24" -lz -llog -lc -lm -ldl \
  -o "$OUT/libspkpatch.so"
"$STRIP" --strip-all "$OUT/libspkpatch.so"
echo "built $OUT/libspkpatch.so $(stat -c%s "$OUT/libspkpatch.so") bytes"

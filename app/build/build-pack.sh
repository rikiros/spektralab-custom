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
TMP="${TMPDIR:-/tmp}/spk-pack-obj"
mkdir -p "$OUT" "$TMP"

CLANG="$BIN/aarch64-linux-android24-clang"
CLANGXX="$BIN/aarch64-linux-android24-clang++"
STRIP="$BIN/llvm-strip"
if [ ! -x "$CLANG" ]; then CLANG="clang --target=aarch64-linux-android24"; fi
if [ ! -x "$CLANGXX" ]; then CLANGXX="clang++ --target=aarch64-linux-android24"; fi
if [ ! -x "$STRIP" ]; then STRIP="strip"; fi

$CLANG -x c -std=c11 -O2 -fPIC \
  -ffunction-sections -fdata-sections \
  -I"$SYS/usr/include" \
  -c app/src/main/cpp/lzma/LzmaDec.c -o "$TMP/lzma_dec.o"

$CLANGXX -std=c++17 -O2 -fPIC \
  -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections \
  -nostdinc++ -I"$SYS/usr/include" -Iapp/src/main/cpp \
  -c app/src/main/cpp/pack_unpack.cpp -o "$TMP/pack_unpack.o"

$CLANGXX -shared -nostdlib++ \
  -Wl,--gc-sections -Wl,-soname,libspkpack.so -Wl,-z,max-page-size=16384 \
  -Wl,--hash-style=both -Wl,-z,noexecstack -Wl,--build-id=sha1 \
  "$TMP/pack_unpack.o" "$TMP/lzma_dec.o" \
  -L"$SYS/usr/lib/aarch64-linux-android/24" -lc -lm -ldl \
  -o "$OUT/libspkpack.so"
"$STRIP" --strip-all "$OUT/libspkpack.so"
echo "built $OUT/libspkpack.so $(stat -c%s "$OUT/libspkpack.so") bytes"

#!/usr/bin/env bash
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="${SPK_ROOT:-$(cd "$SCRIPT_DIR/../.." && pwd)}"
cd "$ROOT"
NDK="${ANDROID_NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}"
HOST_TAG="${SPK_NDK_HOST:-linux-x86_64}"
SYS="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/sysroot"
PREFIX="${SPK_DEPS_PREFIX:-/data/data/com.termux/files/usr}"
ENG="${SPK_ENGINE:-$HOME/SpektraLab-android-adreno/engine}"
mkdir -p app/build/native
CXX_BIN="${SPK_CXX:-$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin/aarch64-linux-android24-clang++}"
if [ ! -x "$CXX_BIN" ]; then CXX_BIN="clang++ --target=aarch64-linux-android24"; fi
CXX="$CXX_BIN -std=c++20 -O2 -fPIC"
INCS="-I$SYS/usr/include/c++/v1 -I$SYS/usr/include -I$ENG/include -I$ENG/src -I$ENG/src/core -I$ENG/src/gpu -I$ENG/src/io -I$ENG/src/pipeline -I$ENG/src/desktop -I$ENG/third_party/volk -I$ENG/third_party -Iapp/src/main/cpp -Iapp/src/main/cpp/print_frame -I$PREFIX/include"
DEFS="-D__ANDROID__ -DANDROID -DSPK_VULKAN_BACKEND=1 -DSPK_ANDROID_SYSTEM_VULKAN=1"
if [ -n "${ORT_INCLUDE_DIR:-}" ]; then
  INCS="$INCS -I$ORT_INCLUDE_DIR"
  DEFS="$DEFS -DSPK_WITH_ORT=1"
fi

HEADER_STAMP=app/build/native/.headers.sha
HEADERS_NOW=$(find "$ENG/include" "$ENG/src" \( -name '*.hpp' -o -name '*.h' \) -print 2>/dev/null | sort | xargs cat 2>/dev/null | sha256sum | cut -d' ' -f1)
if [ -f "$HEADER_STAMP" ] && [ "$(cat "$HEADER_STAMP")" != "$HEADERS_NOW" ]; then
  echo "build-native: engine headers changed since the last build-engine.sh run." >&2
  echo "              Run: bash app/build/build-engine.sh   (then retry)" >&2
  exit 1
fi
$CXX $INCS $DEFS -c app/src/main/cpp/spektralab_jni.cpp -o app/build/native/spektralab_jni.o
$CXX $INCS $DEFS -c app/src/main/cpp/spektralab_raw_jni.cpp -o app/build/native/spektralab_raw_jni.o
$CXX $INCS $DEFS -c app/src/main/cpp/dng_opcodes.cpp -o app/build/native/dng_opcodes.o
$CXX $INCS $DEFS -c app/src/main/cpp/vst_denoise.cpp -o app/build/native/vst_denoise.o
$CXX $INCS $DEFS -c app/src/main/cpp/ai_denoise.cpp -o app/build/native/ai_denoise.o
$CXX $INCS $DEFS -c app/src/main/cpp/lrglow.cpp -o app/build/native/lrglow.o
$CXX $INCS $DEFS -c app/src/main/cpp/ultrahdr.cpp -o app/build/native/ultrahdr.o
$CXX $INCS $DEFS -c app/src/main/cpp/print_frame/print_frame.cpp -o app/build/native/print_frame.o
$CXX $INCS $DEFS -c app/src/main/cpp/print_frame/imprint_raster.cpp -o app/build/native/imprint_raster.o
EXTRA_LIBS=""
if [ -n "${ORT_LIB_DIR:-}" ]; then
  EXTRA_LIBS="-L$ORT_LIB_DIR -lonnxruntime"
fi
$CXX -shared -o app/build/native/libspektrafilm_engine.so app/build/native/*.o \
  -L"$SYS/usr/lib/aarch64-linux-android/24" -L"$PREFIX/lib" $EXTRA_LIBS \
  -llog -landroid -ljnigraphics -lvulkan -lraw -lraw_r -ljpeg -lz -lc++_shared -lc -lm -ldl \
  -Wl,-z,max-page-size=16384
ls -la app/build/native/libspektrafilm_engine.so

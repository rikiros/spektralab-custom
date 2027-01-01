#!/usr/bin/env bash
set -e
SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
ROOT="${SPK_ROOT:-$(cd "$SCRIPT_DIR/../.." && pwd)}"
cd "$ROOT"
PREFIX="${PREFIX:-/data/data/com.termux/files/usr}"
NDK="${ANDROID_NDK:-$HOME/Android/Sdk/ndk/28.2.13676358}"
HOST_TAG="${SPK_NDK_HOST:-linux-x86_64}"
CXXLIB="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/sysroot/usr/lib/aarch64-linux-android/libc++_shared.so"
DST=app/build/apk/lib/arm64-v8a

rm -rf "$DST"
mkdir -p "$DST"
# libc++ must be the NDK's copy, not Termux's: the engine's objects were
# compiled against the NDK's headers, and Termux ships a different (1.3 MB vs
# 9.2 MB) build of the same soname. Swapping it is a silent ABI bet.
cp "$CXXLIB" "$DST"/
cp "$PREFIX/lib/liblcms2.so"      "$DST"/
# LibRaw is ours now: the HE/HE* sniff in `src/metadata/tiff.cpp` is what
# turns a Nikon high-efficiency NEF into a clean "unsupported" instead of
# 34 million out-of-range pixels that the engine reports as "corrupt data".
# It is built from source by app/build/build-libs-raw.sh and lands in
# app/build/native/; the Termux package is only the fallback for a tree that
# has not run that step.
if [ -f app/build/native/libraw.so ]; then
  echo "  libraw: patched build from app/build/native"
  cp app/build/native/libraw.so    "$DST"/
  cp app/build/native/libraw_r.so  "$DST"/
else
  echo "  libraw: WARNING falling back to the Termux package (no HE sniff)"
  cp "$PREFIX/lib/libraw.so"        "$DST"/
  cp "$PREFIX/lib/libraw_r.so"      "$DST"/
fi
cp "$PREFIX/lib/libjpeg.so.8"     "$DST"/libjpeg_8.so 2>/dev/null || cp "$PREFIX/lib/libjpeg.so" "$DST"/libjpeg_8.so
ARCHLIB="$(dirname "$CXXLIB")"
LD_LLD="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin/ld.lld"
if [ ! -x "$LD_LLD" ]; then LD_LLD="ld.lld"; fi
"$LD_LLD" -shared -soname libz_1.so -z max-page-size=16384 --no-undefined \
  --hash-style=both --build-id=sha1 "$ARCHLIB/24/crtbegin_so.o" \
  --whole-archive "$ARCHLIB/libz.a" --no-whole-archive -L"$ARCHLIB/24" -lc -ldl \
  "$ARCHLIB/24/crtend_so.o" -o "$DST/libz_1.so"
mkdir -p app/src/main/assets/licenses
cp "$NDK/NOTICE" app/src/main/assets/licenses/Android-NDK-NOTICE.txt
cp app/build/native/libspektrafilm_engine.so "$DST"/
# Optional ONNX Runtime Android shared library for Tier 2 RawNIND AI RAW Denoise
if [ -f app/build/native/libonnxruntime.so ]; then
  cp app/build/native/libonnxruntime.so "$DST"/
fi

# The first-launch unpacker for assets/pack-*.lz.  Built by build-pack.sh and
# linked against libc only: it must not need another library to load.
if [ -f app/build/native/libspkpack.so ]; then
  cp app/build/native/libspkpack.so "$DST"/
else
  echo "  libspkpack.so: MISSING (run app/build/build-pack.sh)" >&2
  exit 1
fi

# The in-app delta synthesizer (HDiffPatch patch side). Built by
# build-hdiff.sh; links zlib from the platform, like every other stub.
if [ -f app/build/native/libspkpatch.so ]; then
  cp app/build/native/libspkpatch.so "$DST"/
else
  echo "  libspkpatch.so: MISSING (run app/build/build-hdiff.sh)" >&2
  exit 1
fi

# Rewrite the historical vendor dependency strings without shifting offsets.
python3 - "$DST" <<'PY'
import sys, pathlib

dst = pathlib.Path(sys.argv[1])
subs = {b'libjpeg.so.8': b'libjpeg_8.so',
        b'libz.so.1':    b'libz_1.so'}
for old, new in subs.items():
    assert len(old) == len(new), (old, len(old), len(new))

# Every object that names them: the two libraries' own SONAME, and the
# DT_NEEDED of everything that links against them.
for name in ('libjpeg_8.so',
             'libraw.so', 'libraw_r.so', 'libspektrafilm_engine.so'):
    p = dst / name
    d = p.read_bytes()
    size = len(d)
    hits = 0
    for old, new in subs.items():
        hits += d.count(old)
        d = d.replace(old, new)
    assert len(d) == size, 'a rewrite changed the file size'
    p.write_bytes(d)
    print('  %-26s %d rewrite(s)' % (name, hits))
PY

# Every staged object ships stripped. The NDK sysroot's libc++_shared.so
# arrives with full DWARF -- 9.2 MB of file for 1.2 MB of code -- and our own
# objects still carry .symtab. Neither is loadable state: the crash handler
# resolves frames through .dynsym, which strip keeps. This is 1.9 MiB of the
# package for nothing.
LLVM_STRIP="$NDK/toolchains/llvm/prebuilt/$HOST_TAG/bin/llvm-strip"
if [ ! -x "$LLVM_STRIP" ]; then LLVM_STRIP="strip"; fi
for f in "$DST"/*.so; do "$LLVM_STRIP" --strip-all "$f"; done

python3 app/build/clear-runpath.py "$DST"/*.so
python3 app/build/check-libs.py --ndk "$NDK" "$DST"

echo '--- staged ---'
ls -l "$DST"

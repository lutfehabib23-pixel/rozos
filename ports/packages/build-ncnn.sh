#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — ncnn (https://github.com/Tencent/ncnn, BSD-3) থেকে rozpkg প্যাকেজ "ncnn" (ধাপ ৩৬জ),
# আর rozsprite-এর ব্যাকগ্রাউন্ড মোছার মডেল (RobustVideoMatting, GPL-3.0) ncnn-এ রূপান্তর।
#
#   CROSS= ./ports/packages/build-ncnn.sh      (রিপোর মূল থেকে; আগে make CROSS=)
#
# হোস্টে লাগে: git cmake g++ python3 python3-venv libprotobuf-dev protobuf-compiler, ইন্টারনেট
#   sudo apt install cmake g++ python3-venv libprotobuf-dev protobuf-compiler
#
# ১. ncnn rozOS-এর জন্য (হোস্টের g++ + rozlibc, -nostdinc):
#    - NCNN_SIMPLESTL (libstdc++ লাগে না), NCNN_SIMPLEOMP (pthread দিয়ে নিজের OpenMP), Vulkan বন্ধ
#    - patch-ncnn.py: কোরের সংখ্যা sysconf থেকে (নইলে simpleomp-এ অসীম পুনরাবৃত্তি)
#    - ncnn-rozos-glue.cpp: __dso_handle আর ncnn_option_set_lightmode (C API-তে নেই)
#    ফল: /usr/lib/libncnn.a, /usr/include/ncnn/*.h (c_api.h দিয়ে C থেকে), help ncnn
# ২. হোস্টের ncnn (onnx2ncnn, ncnnoptimize) — মডেল রূপান্তরের জন্য, প্যাকেজে যায় না
# ৩. RVM MobileNetV3 ONNX (GitHub release v1.0.0, sha256 যাচাই) → convert-rvm.py (একটা venv-এ
#    onnx + onnxsim) → onnx2ncnn → ncnnoptimize fp16 → build/packages/ncnn/rvm/rvm-opt.{param,bin}
#    (build-rozsprite.sh এটা rozsprite প্যাকেজে ভরে)
set -euo pipefail

VERSION=20250503
PKGREL=2                       # ধাপ ৩৯ঘ: simpleomp-এর থ্রেড-নম্বর মেরামত (patch-ncnn.py)
COMMIT=305837fd4a722ebc47c5d72e72d8ec9ae970e932      # tag 20250503
URL=https://github.com/Tencent/ncnn.git
SRC=ports/packages/src/ncnn-$VERSION
WORK=build/packages/ncnn
RVM_URL=https://github.com/PeterL1n/RobustVideoMatting/releases/download/v1.0.0/rvm_mobilenetv3_fp32.onnx
RVM_SHA=88d4531297118f595bf2fd60f6f566aec2e559393802d1f436c380f0cbbd2828
CC=${CC:-${CROSS-x86_64-elf-}gcc}
CXX=${CXX:-${CROSS-x86_64-elf-}g++}
AR=${AR:-ar}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
for t in "$CC" "$CXX" cmake git python3 protoc; do
    command -v "$t" >/dev/null || { echo "$t নেই — sudo apt install cmake g++ python3-venv libprotobuf-dev protobuf-compiler" >&2; exit 1; }
done

if [ ! -f "$SRC/.rozos-commit" ] || [ "$(cat "$SRC/.rozos-commit")" != "$COMMIT" ]; then
    echo "  FETCH   $URL ($VERSION)"
    rm -rf "$SRC"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$VERSION" "$URL" "$SRC"
    GOT=$(git -C "$SRC" rev-parse HEAD)
    [ "$GOT" = "$COMMIT" ] || { echo "ncnn commit মেলেনি: পাওয়া $GOT, আশা $COMMIT" >&2; rm -rf "$SRC"; exit 1; }
    echo "$COMMIT" > "$SRC/.rozos-commit"
fi
python3 ports/ncnn/patch-ncnn.py "$SRC"

TOP=$(pwd)
GCCINC=$($CC -print-file-name=include)
mkdir -p "$WORK"

# ---------- ১. rozOS-এর ncnn ----------
cat > "$WORK/rozos.cmake" <<CM
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $CC)
set(CMAKE_CXX_COMPILER $CXX)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(ROZ_COMMON "-m64 -nostdinc -isystem $GCCINC -I$TOP/libc/include -U__linux__ -U__linux -Ulinux -U__gnu_linux__ $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -D__rozos__=1 -Dalloca=__builtin_alloca")
set(CMAKE_C_FLAGS "\${ROZ_COMMON}" CACHE STRING "")
set(CMAKE_CXX_FLAGS "\${ROZ_COMMON} -nostdinc++ -fno-exceptions -fno-rtti -fno-threadsafe-statics" CACHE STRING "")
CM
echo "  CMAKE   ncnn (rozOS)"
cmake -S "$SRC" -B "$WORK/roz" -DCMAKE_TOOLCHAIN_FILE="$TOP/$WORK/rozos.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$TOP/$WORK/roz/install" \
    -DNCNN_SIMPLESTL=ON -DNCNN_SIMPLEOMP=ON -DNCNN_VULKAN=OFF -DNCNN_BUILD_TOOLS=OFF -DNCNN_BUILD_EXAMPLES=OFF \
    -DNCNN_BUILD_BENCHMARK=OFF -DNCNN_BUILD_TESTS=OFF -DNCNN_SHARED_LIB=OFF -DNCNN_PYTHON=OFF \
    -DNCNN_OPENMP=ON -DNCNN_THREADS=ON >"$WORK/roz-cmake.log" 2>&1 || { tail -20 "$WORK/roz-cmake.log"; exit 1; }
echo "  MAKE    ncnn (rozOS, $JOBS jobs)"
cmake --build "$WORK/roz" -j "$JOBS" >"$WORK/roz-build.log" 2>&1 || { grep -m5 -B2 -A5 "error" "$WORK/roz-build.log"; exit 1; }
cmake --install "$WORK/roz" >/dev/null
INST="$WORK/roz/install"
cp ports/ncnn/ncnn-rozos.h "$INST/include/ncnn/"
echo "  CXX     ncnn-rozos-glue.cpp"
$CXX -O2 -m64 -nostdinc -isystem "$GCCINC" -Ilibc/include -I"$INST/include/ncnn" -U__linux__ -D__rozos__=1 \
    -nostdinc++ -fno-exceptions -fno-rtti -fno-threadsafe-statics $ROZ_SSP -fno-pie -fno-pic \
    -fno-asynchronous-unwind-tables -c ports/ncnn/ncnn-rozos-glue.cpp -o "$WORK/ncnn-rozos-glue.o"
$AR rcs "$INST/lib/libncnn.a" "$WORK/ncnn-rozos-glue.o"

# পরীক্ষা: C থেকে লিংক হয় কিনা (কিছু চালানো নয়)
cat > "$WORK/linktest.c" <<'C'
#include <stdio.h>
#include <ncnn/c_api.h>
#include <ncnn/ncnn-rozos.h>
int main(void)
{
    ncnn_net_t net = ncnn_net_create();
    ncnn_option_t opt = ncnn_option_create();
    ncnn_option_set_lightmode(opt, 0);
    ncnn_net_set_option(net, opt);
    printf("ncnn %s\n", ncnn_version());
    ncnn_option_destroy(opt);
    ncnn_net_destroy(net);
    return 0;
}
C
$CC -m64 -ffreestanding -nostdinc -isystem "$GCCINC" -Ilibc/include -I"$INST/include" $ROZ_SSP -fno-pie \
    -c "$WORK/linktest.c" -o "$WORK/linktest.o"
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$WORK/linktest.o" "$INST/lib/libncnn.a" build/libc/libm.a build/libc/libc.a -lgcc \
    -o "$WORK/linktest"
echo "  LINK    ncnn C API from C: ok"

# ---------- প্যাকেজ "ncnn" ----------
ROOT="$WORK/root"
rm -rf "$ROOT"
mkdir -p "$ROOT/usr/lib" "$ROOT/usr/include" "$ROOT/usr/share/doc/ncnn" "$ROOT/usr/share/help"
cp "$INST/lib/libncnn.a" "$ROOT/usr/lib/"
cp -r "$INST/include/ncnn" "$ROOT/usr/include/"
cp "$SRC/LICENSE.txt" "$ROOT/usr/share/doc/ncnn/LICENSE.txt"
cp ports/ncnn/ncnn-help.txt "$ROOT/usr/share/help/ncnn.txt"
cp ports/ncnn/ncnn-example.c "$ROOT/usr/share/doc/ncnn/example.c"
cat > "$ROOT/usr/share/doc/ncnn/README.txt" <<TXT
ncnn $VERSION for rozOS (Tencent, BSD 3-Clause - LICENSE.txt)
Source: $URL (tag $VERSION), built by ports/packages/build-ncnn.sh in the rozOS tree:
simplestl + simpleomp (no libstdc++), CPU only, core count from sysconf,
plus ncnn-rozos.h (light mode switch for the C API).
Use it from C:   #include <ncnn/c_api.h>
  gcc x.c -lncnn -lm -o x          (C++ is not needed)
Example: /usr/share/doc/ncnn/example.c - help ncnn
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh ncnn "$VERSION-$PKGREL" "$ROOT" \
    "ncnn $VERSION - neural network inference (Tencent, BSD-3): libncnn.a + C API headers, CPU threads"

# ---------- ২. হোস্টের ncnn সরঞ্জাম (onnx2ncnn, ncnnoptimize) ----------
if [ ! -x "$WORK/host/tools/onnx/onnx2ncnn" ] || [ ! -x "$WORK/host/tools/ncnnoptimize" ]; then
    echo "  CMAKE   ncnn tools (host)"
    cmake -S "$SRC" -B "$WORK/host" -DCMAKE_BUILD_TYPE=Release -DNCNN_VULKAN=OFF -DNCNN_BUILD_TOOLS=ON \
        -DNCNN_BUILD_EXAMPLES=OFF -DNCNN_BUILD_BENCHMARK=OFF -DNCNN_BUILD_TESTS=OFF -DNCNN_PYTHON=OFF \
        >"$WORK/host-cmake.log" 2>&1 || { tail -20 "$WORK/host-cmake.log"; exit 1; }
    echo "  MAKE    onnx2ncnn, ncnnoptimize (host)"
    cmake --build "$WORK/host" -j "$JOBS" --target onnx2ncnn ncnnoptimize >"$WORK/host-build.log" 2>&1 || {
        grep -m5 -B2 -A5 "error" "$WORK/host-build.log"; exit 1; }
fi
[ -x "$WORK/host/tools/onnx/onnx2ncnn" ] || { echo "onnx2ncnn বানানো যায়নি — libprotobuf-dev protobuf-compiler আছে?" >&2; exit 1; }

# ---------- ৩. RVM মডেল ----------
RVM="$WORK/rvm"
mkdir -p "$RVM"
ONNX="$RVM/rvm_mobilenetv3_fp32.onnx"
if [ ! -f "$ONNX" ] || [ "$(sha256sum "$ONNX" | cut -d' ' -f1)" != "$RVM_SHA" ]; then
    echo "  FETCH   $RVM_URL"
    curl -fL --retry 3 -o "$ONNX.part" "$RVM_URL"
    GOT=$(sha256sum "$ONNX.part" | cut -d' ' -f1)
    [ "$GOT" = "$RVM_SHA" ] || { echo "RVM sha256 মেলেনি: $GOT" >&2; rm -f "$ONNX.part"; exit 1; }
    mv "$ONNX.part" "$ONNX"
fi
if [ ! -f "$RVM/rvm-opt.bin" ] || [ "$ONNX" -nt "$RVM/rvm-opt.bin" ] || [ ports/ncnn/convert-rvm.py -nt "$RVM/rvm-opt.bin" ]; then
    VENV="$WORK/venv"
    if [ ! -x "$VENV/bin/python3" ]; then
        echo "  VENV    onnx + onnxsim (প্রথমবার, কয়েক মিনিট)"
        python3 -m venv "$VENV"
        "$VENV/bin/pip" install -q onnx onnxsim
    fi
    echo "  CONVERT RVM → ncnn (512x512, fp16)"
    "$VENV/bin/python3" -I ports/ncnn/convert-rvm.py "$ONNX" "$RVM/rvm-512.onnx" 512
    "$WORK/host/tools/onnx/onnx2ncnn" "$RVM/rvm-512.onnx" "$RVM/rvm.param" "$RVM/rvm.bin" >/dev/null 2>&1 || true
    [ -s "$RVM/rvm.param" ] || { echo "onnx2ncnn ব্যর্থ" >&2; exit 1; }
    "$WORK/host/tools/ncnnoptimize" "$RVM/rvm.param" "$RVM/rvm.bin" "$RVM/rvm-opt.param" "$RVM/rvm-opt.bin" 65536 >/dev/null 2>&1
    rm -f "$RVM/rvm-512.onnx" "$RVM/rvm.param" "$RVM/rvm.bin"
fi
grep -qE " pha( |$)" "$RVM/rvm-opt.param" && grep -qE " r4o( |$)" "$RVM/rvm-opt.param" || { echo "rvm-opt.param-এ pha/r4o নেই" >&2; exit 1; }
echo "  MODEL   $RVM/rvm-opt.param ($(stat -c %s "$RVM/rvm-opt.param") bytes), rvm-opt.bin ($(stat -c %s "$RVM/rvm-opt.bin") bytes)"
echo "এবার: CROSS= ./ports/packages/build-rozsprite.sh"

#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — whisper.cpp (https://github.com/ggml-org/whisper.cpp, MIT) থেকে rozpkg প্যাকেজ "whisper"
# (whisper ধাপ ক): কথা থেকে লেখা, ইন্টারনেট ছাড়া, শুধু CPU।
#
#   ./ports/packages/build-whisper.sh        (রিপোর মূল থেকে; আগে `make CROSS=`)
#
# লাগে: rozOS-এর ক্রস C++ টুলচেইন (x86_64-rozos-g++ + libstdc++) —
#   ./toolchain/build-rozos-toolchain.sh cross     (একবার, ~৩০-৬০ মিনিট; ~/opt/rozos-cross)
# আর cmake, git। মডেল আলাদা: ./ports/packages/build-whisper-models.sh
#
# ফল (dist/packages/whisper-VERSION.tar.gz):
#   /usr/bin/whisper                       সহজ কমান্ড (ports/whisper/whisper.c — rozlibc-র C)
#   /usr/libexec/whisper/whisper-cli-avx2  AVX2+FMA+F16C (আসল পিসি)
#   /usr/libexec/whisper/whisper-cli-sse   SSE2 (QEMU, পুরোনো CPU) — whisper নিজে বেছে নেয়
#   /usr/share/whisper/samples/jfk.wav     পরীক্ষার ইংরেজি নমুনা
#   /usr/share/help/whisper.txt, /usr/share/doc/whisper/{README.txt,LICENSE}
#   ধাপ খ: /usr/bin/rozvoice (জানালা, ports/whisper/rozvoice.c — librozui), /usr/share/apps/rozvoice.app,
#          /usr/share/icons/rozvoice.png, /usr/share/help/rozvoice.txt
set -euo pipefail

VERSION=1.9.6
PKGREL=12                    # ধাপ ৪২al: rozVoice-এর রেকর্ডিং নিজের ~/Recordings-এ, নিজের থিম;                  # 1.9.6-2: বাংলা prompt, দেবনাগরী → বাংলা, -l bn হলে .txt; 1.9.6-3: turbo মডেল, বার্তা আর লেখা না মেশা
                             # 1.9.6-4 (ধাপ খ): rozvoice জানালা (Start > Multimedia > rozVoice)
                             # 1.9.6-5 (ধাপ গ): মুখে বলে লেখা — whisper-listen, rozVoice-এর "Speak"
                             # 1.9.6-11: Rozy-র নিরাপত্তা (নিষিদ্ধ শব্দ, টার্মিনাল প্রোগ্রাম নয়, rozy-rules) আর শেখানো (--teach)
                             # 1.9.6-10: Rozy শুধু ইংরেজি (Hey/Hi/Hello Roz), ডিফল্ট small, --fast, দেরিতেও কমান্ড
                             # 1.9.6-9: Rozy-র সীমা ঘরের আওয়াজের গুণ (--gate-rel), মিটারে আসল সীমা
                             # 1.9.6-8: ডাকের উত্তর মুখে, ডাক চেনা আরও শক্ত, নিজের উত্তর বাদ (SIGWINCH)
                             # 1.9.6-7 (ধাপ ঙ): Rozy — "Hello Roz" / "রোজি আছো" ভয়েস কমান্ড, Win+V
                             # 1.9.6-6: Speak ঠিক করা (48 kHz মাইক, পুরো এনকোডার, জোর বাড়ানো, লগ) + লেখা কার্ডের ভেতরে
COMMIT=96ec4d9823e9d0211944172da35f9f29134af990     # tag v1.9.6
URL=https://github.com/ggml-org/whisper.cpp.git
SRC=ports/packages/src/whisper.cpp-$VERSION
WORK=build/packages/whisper
CROSSDIR=${CROSSDIR:-$HOME/opt/rozos-cross}
export PATH="$CROSSDIR/bin:$PATH"
XCC=${XCC:-x86_64-rozos-gcc}
XCXX=${XCXX:-x86_64-rozos-g++}
XSTRIP=${XSTRIP:-x86_64-rozos-strip}
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
for t in "$XCC" "$XCXX" "$CC" cmake git; do
    command -v "$t" >/dev/null || { echo "$t নেই — ক্রস টুলচেইন: ./toolchain/build-rozos-toolchain.sh cross; sudo apt install cmake git" >&2; exit 1; }
done

if [ ! -f "$SRC/.rozos-commit" ] || [ "$(cat "$SRC/.rozos-commit")" != "$COMMIT" ]; then
    echo "  FETCH   $URL (v$VERSION)"
    rm -rf "$SRC"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "v$VERSION" "$URL" "$SRC"
    GOT=$(git -C "$SRC" rev-parse HEAD)
    [ "$GOT" = "$COMMIT" ] || { echo "whisper.cpp commit মেলেনি: পাওয়া $GOT, আশা $COMMIT" >&2; rm -rf "$SRC"; exit 1; }
    echo "$COMMIT" > "$SRC/.rozos-commit"
fi
python3 ports/whisper/patch-whisper.py "$SRC"

TOP=$(pwd)
mkdir -p "$WORK/lib"
# examples/ ${CMAKE_DL_LIBS} = -ldl চায়; rozlibc-তে dlopen libc-তেই — খালি libdl.a যথেষ্ট
x86_64-rozos-ar rc "$WORK/lib/libdl.a"
cat > "$WORK/rozos.cmake" <<CM
set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER $XCC)
set(CMAKE_CXX_COMPILER $XCXX)
set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)
set(CMAKE_C_FLAGS "-D__rozos__=1 -Dalloca=__builtin_alloca" CACHE STRING "")
set(CMAKE_CXX_FLAGS "-D__rozos__=1 -Dalloca=__builtin_alloca" CACHE STRING "")
set(CMAKE_EXE_LINKER_FLAGS "-static -pthread -L$TOP/$WORK/lib" CACHE STRING "")
set(THREADS_PREFER_PTHREAD_FLAG ON)
CM

# $1 = নাম (avx2|sse), বাকি = ggml-এর CPU অপশন
build_variant() {
    local v=$1; shift
    echo "  CMAKE   whisper-cli ($v)"
    cmake -S "$SRC" -B "$WORK/$v" -DCMAKE_TOOLCHAIN_FILE="$TOP/$WORK/rozos.cmake" -DCMAKE_BUILD_TYPE=Release \
        -DBUILD_SHARED_LIBS=OFF -DGGML_NATIVE=OFF -DGGML_OPENMP=OFF -DGGML_BACKEND_DL=OFF -DGGML_CPU_ALL_VARIANTS=OFF \
        -DGGML_CCACHE=OFF -DWHISPER_SDL2=OFF -DWHISPER_FFMPEG=OFF -DWHISPER_CURL=OFF -DWHISPER_BUILD_TESTS=OFF \
        -DWHISPER_BUILD_SERVER=OFF -DWHISPER_BUILD_EXAMPLES=ON "$@" >"$WORK/$v-cmake.log" 2>&1 \
        || { tail -25 "$WORK/$v-cmake.log"; exit 1; }
    echo "  MAKE    whisper-cli ($v, $JOBS jobs)"
    cmake --build "$WORK/$v" --target whisper-cli -j "$JOBS" >"$WORK/$v-build.log" 2>&1 \
        || { grep -m5 -B3 -A8 "error" "$WORK/$v-build.log"; exit 1; }
    # ধাপ গ: whisper-listen (মুখে বলে লেখা) — একই লাইব্রেরি, নিজের ports/whisper/listen.cpp
    echo "  CXX     whisper-listen ($v)"
    "$XCXX" -D__rozos__=1 -Dalloca=__builtin_alloca -O2 -std=c++17 -I"$SRC/include" -I"$SRC/ggml/include" \
        -c ports/whisper/listen.cpp -o "$WORK/$v/listen.o"
    "$XCXX" -static -pthread -L"$TOP/$WORK/lib" "$WORK/$v/listen.o" -o "$WORK/$v/bin/whisper-listen" \
        "$WORK/$v/src/libwhisper.a" "$WORK/$v/ggml/src/libggml.a" "$WORK/$v/ggml/src/libggml-cpu.a" \
        "$WORK/$v/ggml/src/libggml-base.a" -lm
}
build_variant avx2 -DGGML_SSE42=ON -DGGML_AVX=ON -DGGML_AVX2=ON -DGGML_FMA=ON -DGGML_F16C=ON -DGGML_BMI2=ON
build_variant sse  -DGGML_SSE42=OFF -DGGML_AVX=OFF -DGGML_AVX2=OFF -DGGML_FMA=OFF -DGGML_F16C=OFF -DGGML_BMI2=OFF

ROOT="$WORK/root"
rm -rf "$ROOT"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/libexec/whisper" "$ROOT/usr/share/whisper/samples" "$ROOT/usr/share/whisper/models" \
         "$ROOT/usr/share/help" "$ROOT/usr/share/doc/whisper" "$ROOT/usr/share/apps" "$ROOT/usr/share/icons"
for v in avx2 sse; do
    cp "$WORK/$v/bin/whisper-cli" "$ROOT/usr/libexec/whisper/whisper-cli-$v"
    "$XSTRIP" "$ROOT/usr/libexec/whisper/whisper-cli-$v"
    cp "$WORK/$v/bin/whisper-listen" "$ROOT/usr/libexec/whisper/whisper-listen-$v"   # ধাপ গ
    "$XSTRIP" "$ROOT/usr/libexec/whisper/whisper-listen-$v"
done

echo "  CC      whisper.c"
CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"
$CC $CFLAGS -c ports/whisper/whisper.c -o "$WORK/whisper.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION-$PKGREL")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/whisper.o" build/libc/libc.a -lgcc -o "$ROOT/usr/bin/whisper"
"$STRIP" "$ROOT/usr/bin/whisper"

echo "  CC      rozvoice.c"                       # ধাপ খ: জানালা
$CC $CFLAGS -Iuserland/lib -c ports/whisper/rozvoice.c -o "$WORK/rozvoice.o"
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozvoice.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozvoice"
"$STRIP" "$ROOT/usr/bin/rozvoice"
cp ports/whisper/rozvoice.app "$ROOT/usr/share/apps/rozvoice.app"
cp ports/whisper/rozvoice.png "$ROOT/usr/share/icons/rozvoice.png"
cp ports/whisper/rozvoice-help.txt "$ROOT/usr/share/help/rozvoice.txt"

echo "  CC      rozy.c"                           # ধাপ ঙ: Rozy — ভয়েস কমান্ড
$CC $CFLAGS -Iuserland/lib -c ports/whisper/rozy.c -o "$WORK/rozy.o"
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozy.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozy"
"$STRIP" "$ROOT/usr/bin/rozy"
cp ports/whisper/rozy.app "$ROOT/usr/share/apps/rozy.app"
for i in rozy rozy-off rozy-on rozy-heard; do cp "ports/whisper/$i.png" "$ROOT/usr/share/icons/$i.png"; done
cp ports/whisper/rozy-help.txt "$ROOT/usr/share/help/rozy.txt"
mkdir -p "$ROOT/usr/share/rozy"                   # ১.৯.৬-৮: ডাকের উত্তর (espeak-ng দিয়ে বানানো)
cp ports/whisper/rozy-listening-en.wav "$ROOT/usr/share/rozy/listening-en.wav"
cp ports/whisper/rozy-listening-bn.wav "$ROOT/usr/share/rozy/listening-bn.wav"

cp "$SRC/samples/jfk.wav" "$ROOT/usr/share/whisper/samples/"
cp ports/whisper/whisper-help.txt "$ROOT/usr/share/help/whisper.txt"
cp "$SRC/LICENSE" "$ROOT/usr/share/doc/whisper/LICENSE"
cat > "$ROOT/usr/share/doc/whisper/README.txt" <<TXT
whisper.cpp $VERSION for rozOS - speech to text, offline, on the CPU (MIT licence)
  whisper FILE                 text with times (Bangla and English found by itself)
  whisper -l bn --srt FILE     Bangla, and FILE.srt next to it
  whisper --info               CPU version (AVX2 or SSE), threads, installed models
  rozvoice                     the window: Start > Multimedia > rozVoice (help rozvoice)
  rozy                         voice commands: "Hello Roz" / "rozi acho", or hold Win+V (help rozy)
A model is a separate package:
  rozpkg install whisper-model-turbo   best for Bangla (large-v3-turbo, ~550 MB)
  rozpkg install whisper-model-small   Bangla + English (~180 MB)
  rozpkg install whisper-model-base    English, faster (~60 MB)
  rozpkg install whisper-model-tiny    English, fastest (~30 MB)
Video and other sound files need: rozpkg install ffmpeg
help whisper
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh whisper "$VERSION-$PKGREL" "$ROOT" \
    "whisper.cpp $VERSION - speech to text offline (Bangla, English, 99 languages), subtitles (.srt), rozVoice window; needs a whisper-model-* package"

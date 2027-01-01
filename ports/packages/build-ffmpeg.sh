#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — FFmpeg (https://ffmpeg.org, LGPL 2.1+) থেকে rozpkg প্যাকেজ "ffmpeg" (ধাপ ৩২ক)
#
#   CROSS= ./ports/packages/build-ffmpeg.sh    (রিপোর মূল থেকে; আগে make CROSS= আর build-sdl3.sh)
#
# FFmpeg-এর নিজের configure দিয়ে ক্রস-বিল্ড, হোস্টের gcc + rozlibc (-nostdinc, crt0.o, libc.a):
#   - শুধু LGPL অংশ (--enable-gpl/--enable-nonfree নয়) — প্যাকেজ বিতরণে বাধা নেই
#   - অ্যাসেম্বলি (nasm, হোস্টে লাগে): ধাপ ৩২খ থেকে চালু — SSE2/SSSE3/AVX/AVX2 কোড, CPU দেখে
#     নিজে বাছে। AVX/AVX2 চলে কার্নেল 0.32.4+ (XSAVE) হলে; পুরোনো কার্নেলে SSE পথ (তাও দ্রুত)
#   - সব decoder/demuxer/parser/filter; ডিভাইস (v4l2, alsa ...) আর হার্ডওয়্যার ত্বরণ বন্ধ
#   - zlib (PNG ইত্যাদি), SDL2 (ffplay — build-sdl3.sh-এর libSDL2.a), নেটওয়ার্ক (http, TLS ছাড়া)
# ফল: /usr/bin/ffmpeg, ffprobe, ffplay; /usr/lib/libav*.a, libsw*.a; হেডার; help ffmpeg।
# rozOS-এ নিজের প্রোগ্রাম:  gcc x.c -lavformat -lavcodec -lswscale -lswresample -lavutil -lz -lm
set -euo pipefail

VERSION=7.1.6
PKGREL=2                 # ধাপ ৩২খ: একই FFmpeg, x86 asm চালু → প্যাকেজ 7.1.6-2 (rozpkg upgrade ধরে)
PKGREL=3                 # ধাপ ৩৩ঘ: নতুন SDL (শব্দ) দিয়ে ffplay, rozplay-তে শব্দ
TAG=n$VERSION
COMMIT=bfc1195a2bc9b3d88cd4d1fddfb23193a6ef08ee     # n7.1.6
URL=https://github.com/FFmpeg/FFmpeg.git
SRC=ports/packages/src/ffmpeg-$VERSION
WORK=build/packages/ffmpeg
SDLROOT=build/packages/sdl3/root
CC=${CC:-${CROSS-x86_64-elf-}gcc}
AR=${AR:-ar}
NM=${NM:-nm}
STRIP=${STRIP:-strip}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/zlib/libz.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
[ -f "$SDLROOT/usr/lib/libSDL2.a" ] || { echo "আগে CROSS= ./ports/packages/build-sdl3.sh (ffplay-এর জন্য SDL2)" >&2; exit 1; }
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }
command -v nasm >/dev/null || { echo "nasm নেই — sudo apt install nasm (FFmpeg-এর দ্রুত অ্যাসেম্বলি)" >&2; exit 1; }

if [ ! -f "$SRC/.rozos-commit" ] || [ "$(cat "$SRC/.rozos-commit")" != "$COMMIT" ]; then
    echo "  FETCH   $URL ($TAG)"
    rm -rf "$SRC"
    git -c advice.detachedHead=false clone -q --depth 1 --branch "$TAG" "$URL" "$SRC"
    GOT=$(git -C "$SRC" rev-parse HEAD)
    [ "$GOT" = "$COMMIT" ] || { echo "FFmpeg commit মেলেনি: পাওয়া $GOT, আশা $COMMIT" >&2; rm -rf "$SRC"; exit 1; }
    echo "$COMMIT" > "$SRC/.rozos-commit"
fi

TOP=$(pwd)
ROOT="$TOP/$WORK/root"
GCCINC=$($CC -print-file-name=include)
CFL="-m64 -march=x86-64 -ffreestanding -nostdinc -isystem $GCCINC -I$TOP/libc/include \
 -I$TOP/build/root-stage/usr/include -I$TOP/$SDLROOT/usr/include/SDL2 $ROZ_SSP -fno-pie -fno-pic \
 -fno-asynchronous-unwind-tables -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__rozos__ -D_REENTRANT"
LDF="-nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
 $TOP/build/libc/crt0.o -L$TOP/build/zlib -L$TOP/$SDLROOT/usr/lib -L$TOP/build/userland/lib -L$TOP/build/libc"
LIBS="-lm -lc -lgcc"

# ffplay-এর জন্য pkg-config (sdl2.pc — হোস্টের পথে)
mkdir -p "$WORK/pc"
cat > "$WORK/pc/sdl2.pc" <<PC
Name: sdl2
Description: SDL2 API (sdl2-compat on SDL3, rozOS)
Version: 2.32.74
Libs: -lSDL2 -lrozgfx -lm -lc
Cflags: -I$TOP/$SDLROOT/usr/include/SDL2 -D_REENTRANT
PC
cat > "$WORK/pc/zlib.pc" <<PC
Name: zlib
Description: zlib
Version: 1.3.1
Libs: -lz
Cflags: -I$TOP/build/root-stage/usr/include
PC

# একই সোর্স আর একই ফ্ল্যাগে আগের বিল্ড থাকলে configure আবার নয় (make বাকিটুকু করে) — rozplay
# ইত্যাদি বদলালে কয়েক সেকেন্ডে; বদলালে বা FFMPEG_CLEAN=1 দিলে পুরোটা নতুন করে
SIG=$(printf '%s\n' "$COMMIT" "$CFL" "$LDF" "$LIBS" "$(cat "$0" | sed -n '/--prefix=/,/--enable-ffplay/p')" | sha256sum | cut -c1-16)
if [ "${FFMPEG_CLEAN:-0}" = 1 ] || [ "$(cat "$WORK/build/.rozos-sig" 2>/dev/null)" != "$SIG" ]; then
    find "$WORK" -mindepth 1 -maxdepth 1 ! -name pc -exec rm -rf {} +    # pc (ওপরে বানানো) থাকে
    mkdir -p "$WORK/build"
else
    echo "  REUSE   $WORK/build (একই সোর্স আর ফ্ল্যাগ)"
fi
rm -rf "$ROOT" "$WORK/rozplay-root"
mkdir -p "$WORK/build"
[ -f "$WORK/build/.rozos-sig" ] || {
echo "  CONFIG  FFmpeg $VERSION (rozOS, LGPL, x86 asm)"
( cd "$WORK/build" && PKG_CONFIG_LIBDIR="$TOP/$WORK/pc" "$TOP/$SRC/configure" \
    --prefix=/usr --enable-cross-compile --arch=x86_64 --target-os=linux \
    --cc="$CC" --ar="$AR" --nm="$NM" --strip="$STRIP" --pkg-config=pkg-config --pkg-config-flags=--static \
    --extra-cflags="$CFL" --extra-ldflags="$LDF" --extra-libs="$LIBS" --host-cc=gcc \
    --enable-static --disable-shared --disable-doc --disable-debug --x86asmexe=nasm \
    --disable-autodetect --enable-pthreads --enable-zlib --enable-sdl2 --enable-network \
    --disable-indevs --disable-outdevs --disable-hwaccels --disable-vaapi --disable-vdpau \
    --disable-v4l2-m2m --disable-libdrm --disable-iconv \
    --enable-ffmpeg --enable-ffprobe --enable-ffplay \
    > "$TOP/$WORK/configure.log" 2>&1 ) || { tail -30 "$WORK/configure.log"; exit 1; }
grep -E "^(threading support|network support|External libraries|Programs)" -A2 "$WORK/configure.log" | head -20 || true
}

rm -f "$WORK/build/ffplay" "$WORK/build/ffplay_g"     # ধাপ ৩৩ঘ: SDL বদলালে ffplay আবার জোড়া
echo "  MAKE    FFmpeg ($JOBS jobs — কয়েক মিনিট লাগে)"
make -C "$WORK/build" -j"$JOBS" > "$WORK/make.log" 2>&1 || { grep -E "error|Error" "$WORK/make.log" | head -30; exit 1; }
echo "$SIG" > "$WORK/build/.rozos-sig"
make -C "$WORK/build" install DESTDIR="$ROOT" > "$WORK/install.log" 2>&1 || { tail -20 "$WORK/install.log"; exit 1; }
rm -rf "$ROOT/usr/share/ffmpeg/examples" "$ROOT/usr/lib/pkgconfig" 2>/dev/null || true
for b in ffmpeg ffprobe ffplay; do [ -f "$ROOT/usr/bin/$b" ] && "$STRIP" "$ROOT/usr/bin/$b"; done
for a in "$ROOT"/usr/lib/*.a; do "$STRIP" --strip-debug "$a"; done
ls -la "$ROOT/usr/bin" "$ROOT/usr/lib"

# ---------- প্যাকেজ "ffmpeg" ----------
mkdir -p "$ROOT/usr/share/help" "$ROOT/usr/share/doc/ffmpeg"
cp ports/ffmpeg/ffmpeg-help.txt "$ROOT/usr/share/help/ffmpeg.txt"
cp "$SRC/COPYING.LGPLv2.1" "$SRC/LICENSE.md" "$ROOT/usr/share/doc/ffmpeg/" 2>/dev/null || true
rm -f "$ROOT/usr/lib/libavdevice.a"; rm -rf "$ROOT/usr/include/libavdevice"     # ডিভাইস বন্ধ — খালি লাইব্রেরি
cat > "$ROOT/usr/share/doc/ffmpeg/README.rozos" <<TXT
FFmpeg $VERSION for rozOS (LGPL 2.1+, https://ffmpeg.org) — source: https://github.com/FFmpeg/FFmpeg ($TAG)
Built with x86 assembly (SSE2..AVX2, chosen at run time), without GPL/non-free parts, devices or hardware acceleration.
  ffmpeg ffprobe ffplay; libavformat libavcodec libavfilter libswscale libswresample libavutil
  gcc x.c -lavformat -lavcodec -lswscale -lswresample -lavutil -lz -lm
Help: help ffmpeg
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh ffmpeg "$VERSION-$PKGREL" "$ROOT" \
    "FFmpeg $VERSION - ffmpeg, ffprobe, ffplay and the libav* C libraries: almost every video/audio format, SSE2/AVX2 assembly (LGPL); ffplay plays sound through /dev/dsp"

# ---------- প্যাকেজ "rozplay" (ভিডিও প্লেয়ার) ----------
RPVER=1.5.3                  # ধাপ ৪২al: নিজের Videos ফোল্ডার, নিজের থিম; 1.5.2 (৩৭দ): বোতামের বদলে আইকন;                # whisper ধাপ ঘ: .srt subtitle; ধাপ ৩৩চ: মেনুর লেখা (শব্দসহ); ধাপ ৩৩জ: --follow (rozTube), --title; ধাপ ৩৩ঠ: --audio; ধাপ ৩৬ঠ: নতুন librozui; ধাপ ৩৭ত: Bluetooth স্পিকারের বোতাম
RP="$TOP/$WORK/rozplay-root"
rm -rf "$RP" && mkdir -p "$RP/usr/bin" "$RP/usr/src/rozplay" "$RP/usr/share/apps" "$RP/usr/share/help" "$RP/usr/share/icons"
echo "  CC      rozplay"
$CC -std=gnu11 -O2 -I$TOP/userland/lib $CFL -I"$ROOT/usr/include" -Wall -Wno-deprecated-declarations \
    -c ports/rozplay/rozplay.c -o "$WORK/rozplay.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver-rp" "$RPVER")   # ধাপ ৩৭ক: `rozplay --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozplay.o" "$ROOT/usr/lib/libavformat.a" "$ROOT/usr/lib/libavcodec.a" \
    "$ROOT/usr/lib/libswscale.a" "$ROOT/usr/lib/libswresample.a" "$ROOT/usr/lib/libavutil.a" \
    build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/zlib/libz.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$RP/usr/bin/rozplay"
"$STRIP" "$RP/usr/bin/rozplay"
cp ports/rozplay/rozplay.c ports/rozplay/Makefile "$RP/usr/src/rozplay/"
cp ports/rozplay/rozplay.app "$RP/usr/share/apps/rozplay.app"
cp ports/rozplay/rozplay-help.txt "$RP/usr/share/help/rozplay.txt"
cp ports/rozplay/rozplay.png "$RP/usr/share/icons/rozplay.png"
MKPKG_GZ=1 ports/packages/mkpkg.sh rozplay "$RPVER" "$RP" \
    "rozplay $RPVER - video player: MP4, MKV, WebM, AVI, MOV (H.264, HEVC, VP9, AV1 ...) with FFmpeg $VERSION, with sound"

# ---------- প্যাকেজ "rozmusic" (গান বাজানো, ধাপ ৩৩চ) ----------
RMVER=1.0.7            # ধাপ ৪২ao: বোতামের বদলে আইকন; 1.0.6 ধাপ ৪২al: Add নিজের ফোল্ডারে;          # ধাপ ৪৩খ: ~২ s জমা (কম্পিউটার আটকালেও থামে না); ধাপ ৪৩ক: গান আগে থেকে RAM-এ (ডিস্ক ব্যস্ত থাকলেও থামে না); ধাপ ৩৬চ: seek-index সীমা (RAM বাড়ার বাগ); ধাপ ৩৬ঠ: নতুন librozui; ধাপ ৩৭ত: Bluetooth স্পিকারের বোতাম
RM="$TOP/$WORK/rozmusic-root"
rm -rf "$RM" && mkdir -p "$RM/usr/bin" "$RM/usr/src/rozmusic" "$RM/usr/share/apps" "$RM/usr/share/help" "$RM/usr/share/icons"
echo "  CC      rozmusic"
$CC -std=gnu11 -O2 -I$TOP/userland/lib $CFL -I"$ROOT/usr/include" -Wall -Wno-deprecated-declarations \
    -c ports/rozmusic/rozmusic.c -o "$WORK/rozmusic.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver-rm" "$RMVER")   # ধাপ ৩৭ক: `rozmusic --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/rozmusic.o" "$ROOT/usr/lib/libavformat.a" "$ROOT/usr/lib/libavcodec.a" \
    "$ROOT/usr/lib/libswresample.a" "$ROOT/usr/lib/libavutil.a" \
    build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/zlib/libz.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$RM/usr/bin/rozmusic"
"$STRIP" "$RM/usr/bin/rozmusic"
cp ports/rozmusic/rozmusic.c "$RM/usr/src/rozmusic/"
cp ports/rozmusic/rozmusic.app "$RM/usr/share/apps/rozmusic.app"
cp ports/rozmusic/rozmusic-help.txt "$RM/usr/share/help/rozmusic.txt"
cp ports/rozmusic/rozmusic.png "$RM/usr/share/icons/rozmusic.png"
MKPKG_GZ=1 ports/packages/mkpkg.sh rozmusic "$RMVER" "$RM" \
    "rozmusic $RMVER - music player: MP3, WAV, OGG, OPUS, FLAC, M4A (playlist, album art, repeat, shuffle) with FFmpeg $VERSION"

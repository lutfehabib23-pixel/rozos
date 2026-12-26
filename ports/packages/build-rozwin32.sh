#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozwin32: Win32-এর ছোট অংশ (windows.h) rozOS-এর জন্য → rozpkg প্যাকেজ "rozwin32" (ধাপ ৩৭ঞ)
#
#   CROSS= ./ports/packages/build-rozwin32.sh      (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে make CROSS=)
#   wingame-এর জন্য আগে: CROSS= ./ports/packages/build-sdl3.sh আর build-tinygl.sh
#
# ফল: /usr/include/windows.h, tchar.h, /usr/lib/librozwin32.a, /usr/bin/rozwin32-msgbox (MessageBox-এর
# জানালা), পরীক্ষা w32test, উদাহরণ wintool আর wingame (সোর্স /usr/src/rozwin32), help win32।
# rozOS-এ:  gcc prog.c -lrozwin32 -o prog      (tcc-ও চলে)
set -euo pipefail

VERSION=1.0
PKGREL=1
CC=${CC:-${CROSS-x86_64-elf-}gcc}
AR=${AR:-ar}
STRIP=${STRIP:-strip}
WORK=build/packages/rozwin32
SRC=ports/rozwin32
SDLROOT=build/packages/sdl3/root
GLROOT=build/packages/tinygl/root

[ -f libc/include/stdio.h ] || { echo "রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
for f in "$SDLROOT/usr/lib/libSDL3.a" "$GLROOT/usr/lib/libGL.a"; do
    [ -f "$f" ] || { echo "আগে build-sdl3.sh আর build-tinygl.sh চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }

BASEFLAGS="-O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables \
 -U__linux__ -U__linux -Ulinux -U__gnu_linux__ -D__rozos__ -D_REENTRANT"
CFLAGS="-std=gnu11 $BASEFLAGS -I$SRC -Iuserland/lib -Wall"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/include" "$ROOT/usr/lib" "$ROOT/usr/bin" "$ROOT/usr/src/rozwin32" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/doc/rozwin32"

echo "  CC      rozwin32.c"
$CC $CFLAGS -c "$SRC/rozwin32.c" -o "$WORK/obj/rozwin32.o"
$AR rcs "$ROOT/usr/lib/librozwin32.a" "$WORK/obj/rozwin32.o"
"$STRIP" --strip-debug "$ROOT/usr/lib/librozwin32.a"
cp "$SRC/windows.h" "$SRC/tchar.h" "$ROOT/usr/include/"

LINK() {   # LINK OUT OBJ... — rozOS-এর স্ট্যাটিক প্রোগ্রাম
    local out=$1; shift
    $CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
        build/libc/crt0.o "$@" build/libc/libm.a build/libc/libc.a -lgcc -o "$out"
    "$STRIP" "$out"
}
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION-$PKGREL")
echo "  CC      rozwin32-msgbox w32test wintool wingame"
$CC $CFLAGS -c "$SRC/rozwin32-msgbox.c" -o "$WORK/obj/msgbox.o"
LINK "$ROOT/usr/bin/rozwin32-msgbox" "$APPVER_O" "$WORK/obj/msgbox.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a
$CC $CFLAGS -c "$SRC/w32test.c" -o "$WORK/obj/w32test.o"
LINK "$ROOT/usr/bin/w32test" "$WORK/obj/w32test.o" "$ROOT/usr/lib/librozwin32.a"
$CC $CFLAGS -c "$SRC/wintool.c" -o "$WORK/obj/wintool.o"
LINK "$ROOT/usr/bin/wintool" "$WORK/obj/wintool.o" "$ROOT/usr/lib/librozwin32.a"
$CC $CFLAGS -I$SDLROOT/usr/include -w -c "$SRC/wingame.c" -o "$WORK/obj/wingame.o"
LINK "$ROOT/usr/bin/wingame" "$WORK/obj/wingame.o" "$SDLROOT/usr/lib/libSDL3.a" "$GLROOT/usr/lib/libGL.a" \
    "$ROOT/usr/lib/librozwin32.a" build/userland/lib/librozgfx.a

cp "$SRC/w32test.c" "$SRC/wintool.c" "$SRC/wingame.c" "$ROOT/usr/src/rozwin32/"
cp "$SRC/win32-help.txt" "$ROOT/usr/share/help/win32.txt"
cat > "$ROOT/usr/share/doc/rozwin32/README.txt" <<TXT
rozwin32 $VERSION for rozOS - a small part of the Win32 API (windows.h), so programs written on Windows
(games, tools, file work) build and run on rozOS too. zlib licence, rozOS's own code.
  gcc prog.c -lrozwin32 -o prog
  w32test       checks every function (the same test passes on Windows)
  wintool DIR   example: counts files, writes report.txt
  wingame       example: SDL3 + OpenGL + win32 (needs nothing else - static)
Sources of the examples: /usr/src/rozwin32.  Help: help win32
TXT
MKPKG_GZ=1 ports/packages/mkpkg.sh rozwin32 "$VERSION-$PKGREL" "$ROOT" \
    "Win32 API subset (windows.h): files, folders, time, threads, MessageBox - build Windows-style programs on rozOS"

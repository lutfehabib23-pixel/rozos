#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozsaver (screen saver: হিরো taskbar-এ হাঁটে) থেকে rozpkg প্যাকেজ "rozsaver" (ধাপ ৩৬ঝ)
#
#   CROSS= ./ports/packages/build-rozsaver.sh     (রিপোর মূল থেকে; আগে make CROSS=)
#
# librozui + librozgame + librozgfx দিয়ে স্থির লিংক; সোর্স /usr/src/rozsaver (rozOS-এর ভেতরে make = TCC),
# Start > Graphics-এ দুটো এন্ট্রি (Screen saver, Screen saver settings), আইকন, help।
# চলতে লাগে rozOS 0.36.8+ (rozwm-এর WMF_FULLSCREEN); পুরোনোতে বার্তা দিয়ে বের হয়।
set -euo pipefail

VERSION=1.0.1                 # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozsaver
SRC=ports/rozsaver

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgame.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -Wall"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozsaver" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" "$ROOT/usr/share/icons"
echo "  CC      rozsaver.c"
$CC $CFLAGS -c "$SRC/rozsaver.c" -o "$WORK/obj/rozsaver.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozsaver.o" build/userland/lib/librozui.a build/userland/lib/librozgame.a \
    build/userland/lib/librozgfx.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozsaver"
"$STRIP" "$ROOT/usr/bin/rozsaver"

cp "$SRC/rozsaver.c" "$SRC/Makefile" userland/lib/rozwm_proto.h "$ROOT/usr/src/rozsaver/"
cp "$SRC/rozsaver.app" "$SRC/rozsaver-settings.app" "$ROOT/usr/share/apps/"
cp "$SRC/rozsaver.png" "$ROOT/usr/share/icons/rozsaver.png"
cp "$SRC/rozsaver-help.txt" "$ROOT/usr/share/help/rozsaver.txt"
MKPKG_GZ=1 ports/packages/mkpkg.sh rozsaver "$VERSION" "$ROOT" \
    "rozsaver $VERSION - screen saver: your hero (a rozsprite character) walks on the taskbar and plays its actions; needs rozOS 0.36.8+"

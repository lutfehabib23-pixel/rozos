#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozDroplet (LAN-এ এনক্রিপ্টেড বার্তা আর ফাইল, Noise XX) থেকে rozpkg প্যাকেজ "rozdroplet"
# (ভাগ ১: LAN, টার্মিনাল; ভাগ ২: জানালা, ফাইল পাঠানো — resume + SHA-256, প্যানেলের আইকন)
#
#   CROSS= ./ports/packages/build-rozdroplet.sh      (রিপোর মূল থেকে; আগে make CROSS=)
#
# rozdropletd (daemon: খোঁজা, Noise সংযোগ, সারি, ইতিহাস) আর rozdroplet (টার্মিনাল) — BearSSL-এর
# X25519/ChaCha20-Poly1305/SHA-256 দিয়ে স্থির লিংক। সাথে সোর্স (/usr/src/rozdroplet, make = TCC),
# PROTOCOL.md (অন্য যন্ত্র/ফোনের জন্য), autostart (ডেস্কটপ চালু হলে daemon), help।
set -euo pipefail

VERSION=1.3.0                 # rozOS ধাপ ৩৮ঞ: চুপ যন্ত্র তালিকা থেকে সরে (নতুন ১০ মিনিট, চেনা ৩০ দিন)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozdroplet
SRC=ports/rozdroplet
BEAR=build/bearssl/libbearssl.a

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/libc/libm.a build/userland/lib/librozui.a build/userland/lib/librozgfx.a "$BEAR"; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib -Iports/bearssl/src/inc $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -Wall"
LDF="-nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozdroplet" "$ROOT/usr/share/autostart" "$ROOT/usr/share/help" "$ROOT/usr/share/doc/rozdroplet" \
    "$ROOT/usr/share/apps" "$ROOT/usr/share/icons"
for c in rozdropletd noise rozdroplet rozdroplet_gui rmgfx; do
    echo "  CC      $c.c"
    $CC $CFLAGS -c "$SRC/$c.c" -o "$WORK/obj/$c.o"
done
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC $LDF build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozdropletd.o" "$WORK/obj/noise.o" "$BEAR" build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozdropletd"
$CC $LDF build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozdroplet.o" "$WORK/obj/rozdroplet_gui.o" "$WORK/obj/rmgfx.o" build/userland/lib/librozui.a \
    build/userland/lib/librozgfx.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozdroplet"
"$STRIP" "$ROOT/usr/bin/rozdropletd" "$ROOT/usr/bin/rozdroplet"

cp "$SRC"/rozdropletd.c "$SRC"/rozdroplet.c "$SRC"/rozdroplet_gui.c "$SRC"/rmgfx.c "$SRC"/rmgfx.h "$SRC"/noise.c "$SRC"/noise.h "$SRC"/proto.h \
    "$SRC"/Makefile "$ROOT/usr/src/rozdroplet/"
cp "$SRC/rozdroplet.app" "$ROOT/usr/share/apps/rozdroplet.app"
cp "$SRC/rozdroplet.png" "$SRC/rozdroplet-tray.png" "$ROOT/usr/share/icons/"
cp "$SRC/rozdropletd.app" "$ROOT/usr/share/autostart/rozdropletd.app"
cp "$SRC/rozdroplet-help.txt" "$ROOT/usr/share/help/rozdroplet.txt"
cp "$SRC/PROTOCOL.md" "$ROOT/usr/share/doc/rozdroplet/PROTOCOL.md"
MKPKG_GZ=1 ports/packages/mkpkg.sh rozdroplet "$VERSION" "$ROOT" \
    "rozDroplet $VERSION - end-to-end encrypted messages and files between rozOS computers on the same network (Noise XX)"

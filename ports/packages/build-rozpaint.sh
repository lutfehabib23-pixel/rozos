#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozPaint (স্বচ্ছ ছবি, আইকন, GIF অ্যানিমেশন — Graphics) থেকে rozpkg প্যাকেজ "rozpaint"
#
#   ./ports/packages/build-rozpaint.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx), সাথে সোর্স
# (/usr/src/rozpaint — rozOS-এর ভেতরে `make` = TCC), Start > Graphics-এর এন্ট্রি, আইকন আর help পাতা।
# ফল: dist/packages/rozpaint-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.1.3                 # ধাপ ৪২al: Open/Save নিজের ফোল্ডারে, নিজের থিম;              # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozpaint
SRC=ports/rozpaint

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozpaint" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozpaint"
echo "  CC      rozpaint.c"
$CC $CFLAGS -c "$SRC/rozpaint.c" -o "$WORK/obj/rozpaint.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozpaint.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozpaint"
"$STRIP" "$ROOT/usr/bin/rozpaint"

cp "$SRC/rozpaint.c" "$SRC/Makefile" "$ROOT/usr/src/rozpaint/"
cp "$SRC/rozpaint.app" "$ROOT/usr/share/apps/rozpaint.app"
cp "$SRC/rozpaint.png" "$ROOT/usr/share/icons/rozpaint.png"
cp "$SRC/rozpaint-help.txt" "$ROOT/usr/share/help/rozpaint.txt"
cat > "$ROOT/usr/share/doc/rozpaint/README.txt" <<TXT
rozPaint $VERSION - rozOS edition (rozOS.org)
  rozpaint [FILE]            or Start > Graphics > rozPaint
  rozpaint -c IN OUT         convert any image/GIF to an animated GIF or PNG
  help rozpaint              tools, icons, GIF, transparency
Source: /usr/src/rozpaint (make = TCC, make CC=gcc, make install)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozpaint "$VERSION" "$ROOT" \
    "rozPaint $VERSION - transparent images, icons up to 512x512, animated GIF/PNG (rozOS.org, Graphics)"

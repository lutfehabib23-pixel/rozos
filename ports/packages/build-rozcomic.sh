#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozComic (কমিক বই — Graphics) থেকে rozpkg প্যাকেজ "rozcomic" (ধাপ ৩১খ)
#
#   ./ports/packages/build-rozcomic.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx — JPG/PDF লাইব্রেরিতে), সাথে সোর্স
# (/usr/src/rozcomic), Start > Graphics-এর এন্ট্রি, আইকন, help পাতা আর একটা নমুনা।
# ফল: dist/packages/rozcomic-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=2.0.3                 # ধাপ ৪২al: নতুন librozui (নিজের থিম আর ফন্ট);              # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozcomic
SRC=ports/rozcomic

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
grep -q gfx_pdf_open userland/lib/rozgfx.h || { echo "librozgfx-এ gfx_pdf নেই — আগে ধাপ ৩১খ-এর OS বসান" >&2; exit 1; }
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozcomic" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozcomic"
echo "  CC      rozcomic.c"
$CC $CFLAGS -c "$SRC/rozcomic.c" -o "$WORK/obj/rozcomic.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozcomic.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozcomic"
"$STRIP" "$ROOT/usr/bin/rozcomic"

cp "$SRC/rozcomic.c" "$SRC/Makefile" "$ROOT/usr/src/rozcomic/"
cp "$SRC/rozcomic.app" "$ROOT/usr/share/apps/rozcomic.app"
cp "$SRC/rozcomic.png" "$ROOT/usr/share/icons/rozcomic.png"
cp "$SRC/rozcomic-help.txt" "$ROOT/usr/share/help/rozcomic.txt"
cp "$SRC/sample.rzc" "$ROOT/usr/share/doc/rozcomic/sample.rzc"
cat > "$ROOT/usr/share/doc/rozcomic/README.txt" <<TXT
rozComic $VERSION for rozOS
  rozcomic                   or Start > Graphics > rozComic
  rozcomic /usr/share/doc/rozcomic/sample.rzc     a sample page
  rozcomic -e FILE.rzc OUT.pdf                     export without the window
  help rozcomic              tools, keys, export
Needs rozOS 0.32.1+ (librozgfx JPG/PDF). Source: /usr/src/rozcomic (make = TCC)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozcomic "$VERSION" "$ROOT" \
    "rozComic $VERSION - comic book maker: panels, speech/thought bubbles, pictures, Bangla text, undo, PNG/JPG/BMP/PDF"

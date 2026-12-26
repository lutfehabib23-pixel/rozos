#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — Gemini AI (কোডের সাহায্য — Development) থেকে rozpkg প্যাকেজ "gemini"
#
#   ./ports/packages/build-gemini.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx + librozhttp — TLS 1.3), সাথে সোর্স
# (/usr/src/gemini — rozOS-এর ভেতরে `make` = TCC), Start > Development-এর এন্ট্রি, আইকন আর help পাতা।
# ফল: dist/packages/gemini-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.2.3                 # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/gemini
SRC=ports/gemini

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/gemini" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/gemini"
echo "  CC      gemini.c"
$CC $CFLAGS -c "$SRC/gemini.c" -o "$WORK/obj/gemini.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/gemini.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/gemini"
"$STRIP" "$ROOT/usr/bin/gemini"

cp "$SRC/gemini.c" "$SRC/Makefile" "$ROOT/usr/src/gemini/"
cp "$SRC/gemini.app" "$ROOT/usr/share/apps/gemini.app"
cp "$SRC/gemini.png" "$ROOT/usr/share/icons/gemini.png"
cp "$SRC/gemini-help.txt" "$ROOT/usr/share/help/gemini.txt"
cat > "$ROOT/usr/share/doc/gemini/README.txt" <<TXT
Gemini AI $VERSION for rozOS (rozOS.org)
  gemini                     or Start > Development > Gemini AI
  File > Set API Key...      a free key from https://aistudio.google.com/apikey
  help gemini                keys, models, copying answers, errors
Source: /usr/src/gemini (make = TCC, make CC=gcc, make install)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh gemini "$VERSION" "$ROOT" \
    "Gemini AI $VERSION - ask Google Gemini about your code, chat with history, TLS 1.3 (needs an API key)"

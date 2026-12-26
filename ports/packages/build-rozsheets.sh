#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozsheets (spreadsheet, Abu Hurairah) থেকে rozpkg প্যাকেজ "rozsheets"
#
#   ./ports/packages/build-rozsheets.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozword-এর মতোই: একই কম্পাইলার আর ফ্ল্যাগ, librozui + librozgfx + zlib (.xlsx), সাথে সোর্স
# (/usr/src/rozsheets — rozOS-এর ভেতরে `make` দিলে TCC দিয়ে আবার বানানো যায়), Start মেনু, help, আইকন।
# ২.০.১: মসৃণ (anti-aliased) আইকন, তীর আর বৃত্ত (rozMail-এর মতো); আইকনের লেখা আইকনের মাপে।
# ২.০.২: নতুন librozui (OS 0.36.22) — লম্বা ডান-ক্লিক মেনু আর জানালার নিচে বেরোয় না (ওপরে খোলে / চাকায় সরে)।
# ২.১.০: phase 3 (rozsheets.c 0.3) (HLOOKUP, INDEX, MATCH, XLOOKUP, COUNTIFS, SUMIFS, AVERAGEIFS, FILTER, spill, wrap text)
#        + ২.০.৩-এর ডান-ক্লিক ঠিক (৩৭ঠ)।
set -euo pipefail

VERSION=2.1.0
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozsheets
SRC=ports/rozsheets

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
         build/devlib/libz.a build/zlib/include/zconf.h; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozsheets" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozsheets"
echo "  CC      rozsheets.c"
$CC $CFLAGS -Ibuild/zlib/include -Iports/zlib/src -c "$SRC/rozsheets.c" -o "$WORK/obj/rozsheets.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozsheets.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/devlib/libz.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozsheets"
"$STRIP" "$ROOT/usr/bin/rozsheets"

cp "$SRC/rozsheets.c" "$SRC/Makefile" "$ROOT/usr/src/rozsheets/"
cp "$SRC/rozsheets.app" "$ROOT/usr/share/apps/rozsheets.app"
cp "$SRC/rozsheets.png" "$ROOT/usr/share/icons/rozsheets.png"
cp "$SRC/rozsheets-help.txt" "$ROOT/usr/share/help/rozsheets.txt"
cat > "$ROOT/usr/share/doc/rozsheets/README.txt" <<TXT
rozSheets $VERSION - the spreadsheet for rozOS (by Abu Hurairah)
  rozsheets [FILE.rsh | FILE.csv | FILE.xlsx]     or Start > Office > rozSheets
  help rozsheets                                  keys, formulas, functions
Source: /usr/src/rozsheets (make = TCC, make CC=gcc, make install)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozsheets "$VERSION" "$ROOT" \
    "rozSheets $VERSION - spreadsheet: formulas, 64 sheets, formatting, sort, find, freeze panes; .rsh, .csv, Excel .xlsx"

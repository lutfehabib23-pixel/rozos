#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozTube (YouTube — Multimedia) থেকে rozpkg প্যাকেজ "roztube" (ধাপ ৩৩জ)
#
#   ./ports/packages/build-roztube.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx + librozhttp — TLS 1.3, pthread),
# সাথে সোর্স (/usr/src/roztube), Start > Multimedia-র এন্ট্রি, আইকন আর help পাতা।
# ভিডিও চালাতে rozplay 1.3+ লাগে (build-ffmpeg.sh)।
# ফল: dist/packages/roztube-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.1.1                 # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/roztube
SRC=ports/roztube

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -Wall -Wno-unused-result"

rm -rf "${WORK:?}" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/roztube" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/roztube"
echo "  CC      roztube.c"
$CC $CFLAGS -c "$SRC/roztube.c" -o "$WORK/obj/roztube.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/roztube.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/userland/lib/librozhttp.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/roztube"
"$STRIP" "$ROOT/usr/bin/roztube"

cp "$SRC/roztube.c" "$SRC/Makefile" "$ROOT/usr/src/roztube/"
cp "$SRC/roztube.app" "$ROOT/usr/share/apps/roztube.app"
cp "$SRC/roztube.png" "$ROOT/usr/share/icons/roztube.png"
cp "$SRC/roztube-help.txt" "$ROOT/usr/share/help/roztube.txt"
cat > "$ROOT/usr/share/doc/roztube/README.txt" <<TXT
rozTube $VERSION for rozOS
  roztube                    or Start > Multimedia > rozTube
  roztube "words"            search;   roztube URL   play a YouTube link
  help roztube               servers, saved videos, problems
Needs rozplay 1.3+ (rozpkg install rozplay). Data: Invidious API servers.
Videos are kept in ~/Videos/rozTube. Source: /usr/src/roztube (make = TCC)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh roztube "$VERSION" "$ROOT" \
    "rozTube $VERSION - search and watch YouTube videos (Invidious), plays while downloading, saved videos; needs rozplay"

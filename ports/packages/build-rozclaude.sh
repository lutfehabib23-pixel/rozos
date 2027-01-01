#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozClaude (Claude দিয়ে লগ দেখা ও রিপোর্ট — System) থেকে rozpkg প্যাকেজ "rozclaude" (ধাপ ৩৩ট)
#
#   ./ports/packages/build-rozclaude.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx + librozhttp — TLS 1.3, BearSSL-এর ChaCha20-
# Poly1305 চাবি রাখতে), সাথে সোর্স (/usr/src/rozclaude — rozOS-এর ভেতরে `make` = TCC), Start > System-এর
# এন্ট্রি, আইকন আর help পাতা।
# ফল: dist/packages/rozclaude-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.1.3                 # ধাপ ৪২al: AI-কে আসল HOME বলা, নিজের থিম;              # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozclaude
SRC=ports/rozclaude

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
BEAR=build/bearssl/libbearssl.a
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a "$BEAR"; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib -Iports/bearssl/src/inc $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozclaude" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozclaude"
echo "  CC      rozclaude.c"
$CC $CFLAGS -c "$SRC/rozclaude.c" -o "$WORK/obj/rozclaude.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozclaude.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a "$BEAR" \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozclaude"
"$STRIP" "$ROOT/usr/bin/rozclaude"

cp "$SRC/rozclaude.c" "$SRC/Makefile" "$ROOT/usr/src/rozclaude/"
cp "$SRC/rozclaude.app" "$ROOT/usr/share/apps/rozclaude.app"
cp "$SRC/rozclaude.png" "$ROOT/usr/share/icons/rozclaude.png"
cp "$SRC/rozclaude-help.txt" "$ROOT/usr/share/help/rozclaude.txt"
cat > "$ROOT/usr/share/doc/rozclaude/README.txt" <<TXT
rozClaude $VERSION for rozOS
  rozclaude                  or Start > System > rozClaude
  rozclaude --check          check the logs from a terminal, save a report
  File > Set API Key...      an Anthropic key (console.anthropic.com) or an OpenRouter key (openrouter.ai)
  help rozclaude             what Claude may do, reports, models, costs
Source: /usr/src/rozclaude (make = TCC, make CC=gcc, make install)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozclaude "$VERSION" "$ROOT" \
    "rozClaude $VERSION - Claude checks your rozOS logs, writes reports and builds/fixes programs like an agent: attach files, permission levels, undo (Anthropic or OpenRouter API key)"

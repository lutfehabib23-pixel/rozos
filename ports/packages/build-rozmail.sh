#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozmail (ইমেইল — Network) থেকে rozpkg প্যাকেজ "rozmail" (ধাপ ৩১ক)
#
#   ./ports/packages/build-rozmail.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx + librozhttp — TLS 1.3), সাথে সোর্স
# (/usr/src/rozmail), Start > Network-এর এন্ট্রি, প্যানেলের autostart, আইকন আর help পাতা।
# ফল: dist/packages/rozmail-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=2.1.1                 # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozmail
SRC=ports/rozmail
BEAR=build/bearssl/libbearssl.a

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a $BEAR; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
grep -q rozhttp_sock_open userland/lib/rozhttp.h || { echo "librozhttp-এ rozhttp_sock নেই — আগে ধাপ ৩১ক-এর OS বসান" >&2; exit 1; }
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib -Iports/bearssl/src/inc $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/rozmail" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozmail" "$ROOT/usr/share/rozmail" "$ROOT/usr/share/autostart"
for f in mailcore rmgfx calendar rozmail; do
    echo "  CC      $f.c"
    $CC $CFLAGS -c "$SRC/$f.c" -o "$WORK/obj/$f.o"
done
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozmail.o" "$WORK/obj/mailcore.o" "$WORK/obj/rmgfx.o" "$WORK/obj/calendar.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/userland/lib/librozhttp.a $BEAR build/libc/libpthread.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozmail"
"$STRIP" "$ROOT/usr/bin/rozmail"

cp "$SRC/rozmail.c" "$SRC/mailcore.c" "$SRC/mailcore.h" "$SRC/rmgfx.c" "$SRC/rmgfx.h" "$SRC/calendar.c" "$SRC/calendar.h" "$SRC/Makefile" "$ROOT/usr/src/rozmail/"
cp "$SRC/rozmail.app" "$ROOT/usr/share/apps/rozmail.app"
cp "$SRC/rozmail.png" "$ROOT/usr/share/icons/rozmail.png"
cp "$SRC/mail.png" "$SRC/mail-new.png" "$ROOT/usr/share/rozmail/"
cp "$SRC/rozmail-help.txt" "$ROOT/usr/share/help/rozmail.txt"
cp "$SRC/rozmail-autostart.app" "$ROOT/usr/share/autostart/rozmail.app"
cat > "$ROOT/usr/share/doc/rozmail/README.txt" <<TXT
rozmail $VERSION for rozOS
  rozmail                    or Start > Network > Mail (first time: account setup)
  the top panel              shows unread mail (rozmail --tray, started by the desktop)
  rozmail help               the terminal commands (setup, list, read, send ...)
  help rozmail               Gmail App Password, servers, problems
Rebuilding needs rozOS 0.32.0+ (librozhttp TLS sockets). Source: /usr/src/rozmail (make = TCC)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozmail "$VERSION" "$ROOT" \
    "rozmail $VERSION - email and calendar with an Outlook-style look in your rozOS theme: appointments, reminders, invitations, search, favorites, flags, pins, archive, undo, previews, attachments, unread count in the panel (Gmail App Password / any IMAP+SMTP)"

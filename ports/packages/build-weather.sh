#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozWeather (আবহাওয়া — Network) থেকে rozpkg প্যাকেজ "weather"
#
#   ./ports/packages/build-weather.sh        (rozOS রিপোর মূল ডিরেক্টরি থেকে; আগে `make CROSS=`)
#
# rozOS-এর ইউজার-প্রোগ্রামের মতোই বানায় (librozui + librozgfx + librozhttp — TLS 1.3), সাথে সোর্স
# (/usr/src/weather), Start > Network-এর এন্ট্রি, প্যানেলের autostart, আইকন আর help পাতা।
# ফল: dist/packages/weather-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.2.3                 # ধাপ ৩৬ঠ: নতুন librozui (শুধু বদলানো অংশ পর্দায়, Trash, আইকন cache)
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/weather
SRC=ports/weather

[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc (যেমন: CROSS= $0)" >&2; exit 1; }

CFLAGS="-std=c99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/src/weather" "$ROOT/usr/share/apps" "$ROOT/usr/share/help" \
         "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/weather" "$ROOT/usr/share/weather/icons" "$ROOT/usr/share/autostart"
echo "  CC      weather.c"
$CC $CFLAGS -c "$SRC/weather.c" -o "$WORK/obj/weather.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION")   # ধাপ ৩৭ক: `NAME --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/weather.o" build/userland/lib/librozui.a build/userland/lib/librozgfx.a build/userland/lib/librozhttp.a \
    build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/weather"
"$STRIP" "$ROOT/usr/bin/weather"

cp "$SRC/weather.c" "$SRC/Makefile" "$ROOT/usr/src/weather/"
cp "$SRC/weather.app" "$ROOT/usr/share/apps/weather.app"
cp "$SRC/weather.png" "$ROOT/usr/share/icons/weather.png"
cp "$SRC/weather-help.txt" "$ROOT/usr/share/help/weather.txt"
cp "$SRC"/icons/*.png "$ROOT/usr/share/weather/icons/"
cp "$SRC/weather-autostart.app" "$ROOT/usr/share/autostart/weather.app"
cat > "$ROOT/usr/share/doc/weather/README.txt" <<TXT
rozWeather $VERSION for rozOS
  weather                    or Start > Network > Weather
  the top panel              shows the temperature (weather --tray, started by the desktop)
  help weather               city, units, panel, problems
Data: Open-Meteo.com (free, no API key). Source: /usr/src/weather (make = TCC)
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh weather "$VERSION" "$ROOT" \
    "rozWeather $VERSION - weather now, hourly and 7 days for any city, temperature in the top panel (Open-Meteo, no key)"

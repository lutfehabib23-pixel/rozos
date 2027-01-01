#!/usr/bin/env bash
# rozOS — GNU xorriso 1.5.6.pl02 সোর্স আনা (ধাপ ৪২y)
#
# GNU xorriso (GPL-3.0-or-later — COPYING; libburn, libisofs, libisoburn একসাথে) — rozOS-এর /bin/xorriso:
# rozOS-এর ভেতরেই ISO ছবি বানানো, পড়া, বদলানো (xorriso -as mkisofs, El Torito, hybrid)। help xorriso।
# CD/DVD-তে লেখা এখনো নেই: libburn-এর "dummy" সংযোগ (কোনো ড্রাইভ দেখে না)।
# সরকারি tarball (ftp.gnu.org) নামিয়ে sha256 মেলানো হয়, যাতে সবার বিল্ড একই হয়। ফল: ports/xorriso/src/
# (git-এ রাখা হয় না — .gitignore)। configure লাগে না: rozOS-এর config.h ports/xorriso/config.h-এ, Makefile src-এ বসায়।
#
# আগে নামানো tarball থাকলে ইন্টারনেট ছাড়াই:  XORRISO_TARBALL=/path/xorriso-1.5.6.pl02.tar.gz ./toolchain/get-xorriso.sh
set -euo pipefail

XORRISO_FILE="xorriso-1.5.6.pl02.tar.gz"
XORRISO_SHA256="786f9f5df9865cc5b0c1fecee3d2c0f5e04cab8c9a859bd1c9c7ccd4964fdae1"
XORRISO_DIR="xorriso-1.5.6"                      # tarball-এর ভেতরের ফোল্ডার
URLS=("https://ftp.gnu.org/gnu/xorriso/$XORRISO_FILE" "https://ftpmirror.gnu.org/xorriso/$XORRISO_FILE")

cd "$(dirname "$0")/.."
DEST=ports/xorriso/src

if [ -f "$DEST/.rozos-sha256" ] && [ "$(cat "$DEST/.rozos-sha256")" = "$XORRISO_SHA256" ]; then
    echo "xorriso আগেই আছে ($XORRISO_FILE) — কিছু করার নেই"
    exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
if [ -n "${XORRISO_TARBALL:-}" ]; then
    cp "$XORRISO_TARBALL" "$TMP/$XORRISO_FILE"
else
    command -v curl >/dev/null || { echo "curl নেই — sudo apt install curl"; exit 1; }
    for url in "${URLS[@]}"; do
        echo "==> $url থেকে আনা হচ্ছে"
        if curl -fsSL -o "$TMP/$XORRISO_FILE" "$url"; then break; fi
        rm -f "$TMP/$XORRISO_FILE"
    done
    [ -f "$TMP/$XORRISO_FILE" ] || { echo "xorriso আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
fi
GOT=$(sha256sum "$TMP/$XORRISO_FILE" | cut -d' ' -f1)
if [ "$GOT" != "$XORRISO_SHA256" ]; then
    echo "xorriso sha256 মেলেনি: পাওয়া $GOT, আশা $XORRISO_SHA256 — থামানো হলো"
    exit 1
fi
tar xzf "$TMP/$XORRISO_FILE" -C "$TMP"
[ -f "$TMP/$XORRISO_DIR/xorriso/xorriso_main.c" ] || { echo "xorriso: tarball-এ $XORRISO_DIR/xorriso নেই — থামানো হলো"; exit 1; }
rm -rf "$DEST"
mkdir -p "$(dirname "$DEST")"
mv "$TMP/$XORRISO_DIR" "$DEST"
echo "$XORRISO_SHA256" > "$DEST/.rozos-sha256"
echo "==> xorriso তৈরি: $DEST ($XORRISO_FILE)"

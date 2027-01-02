#!/usr/bin/env bash
# rozOS — GNU mtools 4.0.50 সোর্স আনা (ধাপ ৪২aq)
#
# GNU mtools (GPL-3.0-or-later — COPYING) — rozOS-এর /bin/mtools আর mcopy, mdir, mmd, mformat, mpartition ...:
# mount না করেই FAT ছবি বা ডিস্কে ফাইল রাখা, দেখা, মোছা (osdev make img)। help fat-tools।
# সরকারি tarball (ftp.gnu.org) নামিয়ে sha256 মেলানো হয়, যাতে সবার বিল্ড একই হয়। ফল: ports/mtools/src/
# (git-এ রাখা হয় না — .gitignore)। configure লাগে না: rozOS-এর config.h আর নিরাপত্তা ports/mtools/-এ।
#
# আগে নামানো tarball থাকলে ইন্টারনেট ছাড়াই:  MTOOLS_TARBALL=/path/mtools-4.0.50.tar.gz ./toolchain/get-mtools.sh
set -euo pipefail

MTOOLS_FILE="mtools-4.0.50.tar.gz"
MTOOLS_SHA256="7f078accae7551c6b3a316ccd8296357329f7bbbc09583dcd1a2bbaeb081a7a4"
MTOOLS_DIR="mtools-4.0.50"                      # tarball-এর ভেতরের ফোল্ডার
URLS=("https://ftp.gnu.org/gnu/mtools/$MTOOLS_FILE" "https://ftpmirror.gnu.org/mtools/$MTOOLS_FILE")

cd "$(dirname "$0")/.."
DEST=ports/mtools/src

if [ -f "$DEST/.rozos-sha256" ] && [ "$(cat "$DEST/.rozos-sha256")" = "$MTOOLS_SHA256" ]; then
    echo "mtools আগেই আছে ($MTOOLS_FILE) — কিছু করার নেই"
    exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
if [ -n "${MTOOLS_TARBALL:-}" ]; then
    cp "$MTOOLS_TARBALL" "$TMP/$MTOOLS_FILE"
else
    command -v curl >/dev/null || { echo "curl নেই — sudo apt install curl"; exit 1; }
    for url in "${URLS[@]}"; do
        echo "==> $url থেকে আনা হচ্ছে"
        if curl -fsSL -o "$TMP/$MTOOLS_FILE" "$url"; then break; fi
        rm -f "$TMP/$MTOOLS_FILE"
    done
    [ -f "$TMP/$MTOOLS_FILE" ] || { echo "mtools আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
fi
GOT=$(sha256sum "$TMP/$MTOOLS_FILE" | cut -d' ' -f1)
if [ "$GOT" != "$MTOOLS_SHA256" ]; then
    echo "mtools sha256 মেলেনি: পাওয়া $GOT, আশা $MTOOLS_SHA256 — থামানো হলো"
    exit 1
fi
tar xzf "$TMP/$MTOOLS_FILE" -C "$TMP"
[ -f "$TMP/$MTOOLS_DIR/mcopy.c" ] || { echo "mtools: tarball-এ $MTOOLS_DIR/mcopy.c নেই — থামানো হলো"; exit 1; }
rm -rf "$DEST"
mkdir -p "$(dirname "$DEST")"
mv "$TMP/$MTOOLS_DIR" "$DEST"
echo "$MTOOLS_SHA256" > "$DEST/.rozos-sha256"
echo "==> mtools তৈরি: $DEST ($MTOOLS_FILE)"

#!/usr/bin/env bash
# rozOS — dosfstools 4.2 সোর্স আনা (ধাপ ৪২aq)
#
# dosfstools (GPL-3.0-or-later — COPYING) — rozOS-এর /bin/mkfs.fat, /bin/fsck.fat, /bin/fatlabel: FAT12/16/32 বানানো,
# পরীক্ষা ও সারানো, নাম বদলানো — ডিস্কে, partition-এ বা ছবি-ফাইলে (osdev make img)। help fat-tools।
# সরকারি tarball (GitHub release) নামিয়ে sha256 মেলানো হয়, যাতে সবার বিল্ড একই হয়। ফল: ports/dosfstools/src/
# (git-এ রাখা হয় না — .gitignore)। configure লাগে না: rozOS-এর config.h আর নিরাপত্তা (rozos-dev.c) ports/dosfstools/-এ।
#
# আগে নামানো tarball থাকলে ইন্টারনেট ছাড়াই:  DOSFS_TARBALL=/path/dosfstools-4.2.tar.gz ./toolchain/get-dosfstools.sh
set -euo pipefail

DOSFS_FILE="dosfstools-4.2.tar.gz"
DOSFS_SHA256="64926eebf90092dca21b14259a5301b7b98e7b1943e8a201c7d726084809b527"
DOSFS_DIR="dosfstools-4.2"                      # tarball-এর ভেতরের ফোল্ডার
URLS=("https://github.com/dosfstools/dosfstools/releases/download/v4.2/$DOSFS_FILE")

cd "$(dirname "$0")/.."
DEST=ports/dosfstools/src

if [ -f "$DEST/.rozos-sha256" ] && [ "$(cat "$DEST/.rozos-sha256")" = "$DOSFS_SHA256" ]; then
    echo "dosfstools আগেই আছে ($DOSFS_FILE) — কিছু করার নেই"
    exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
if [ -n "${DOSFS_TARBALL:-}" ]; then
    cp "$DOSFS_TARBALL" "$TMP/$DOSFS_FILE"
else
    command -v curl >/dev/null || { echo "curl নেই — sudo apt install curl"; exit 1; }
    for url in "${URLS[@]}"; do
        echo "==> $url থেকে আনা হচ্ছে"
        if curl -fsSL -o "$TMP/$DOSFS_FILE" "$url"; then break; fi
        rm -f "$TMP/$DOSFS_FILE"
    done
    [ -f "$TMP/$DOSFS_FILE" ] || { echo "dosfstools আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
fi
GOT=$(sha256sum "$TMP/$DOSFS_FILE" | cut -d' ' -f1)
if [ "$GOT" != "$DOSFS_SHA256" ]; then
    echo "dosfstools sha256 মেলেনি: পাওয়া $GOT, আশা $DOSFS_SHA256 — থামানো হলো"
    exit 1
fi
tar xzf "$TMP/$DOSFS_FILE" -C "$TMP"
[ -f "$TMP/$DOSFS_DIR/src/mkfs.fat.c" ] || { echo "dosfstools: tarball-এ $DOSFS_DIR/src/mkfs.fat.c নেই — থামানো হলো"; exit 1; }
rm -rf "$DEST"
mkdir -p "$(dirname "$DEST")"
mv "$TMP/$DOSFS_DIR" "$DEST"
echo "$DOSFS_SHA256" > "$DEST/.rozos-sha256"
echo "==> dosfstools তৈরি: $DEST ($DOSFS_FILE)"

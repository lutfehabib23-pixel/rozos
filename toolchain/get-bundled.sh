#!/usr/bin/env bash
# rozOS — সিস্টেমের সাথে আসা প্যাকেজ আনা: GCC আর binutils (ধাপ ৪২ac; help rozpkg)
#
# ports/packages/bundled.txt-এর প্রতিটা লাইনের ফাইল → ports/packages/bundled/ (git-এ রাখা হয় না — .gitignore), sha256 মিলিয়ে।
# এগুলো ISO-র boot/bundle-এ যায় (Limine module নয়: লাইভ বুটের RAM বাড়ে না) আর disk-update-এ /var/cache/rozpkg-এ;
# ইন্সটল করা rozOS প্রথম চালুতে বসায় (rozpkg bundled --offline)। নতুন করে বানানো হয় না: আগে বানানো, rozos-packages-এ
# তোলা প্যাকেজই (toolchain/build-rozos-toolchain.sh native, native-gcc)।
#
# কোথা থেকে, এই ক্রমে:
#   1. আগেই ports/packages/bundled/-এ আছে (sha256 মিললে কিছু করার নেই)
#   2. ROZOS_PKG_DIR (ডিফল্ট ~/pkg-upload — প্যাকেজ বানিয়ে যেখানে রাখা হয়) বা dist/packages
#   3. rozos-packages-এর GitHub release (ROZOS_PKG_URL)
set -euo pipefail

cd "$(dirname "$0")/.."
LIST=ports/packages/bundled.txt
DEST=ports/packages/bundled
URL="${ROZOS_PKG_URL:-https://github.com/lutfehabib23-pixel/rozos-packages/releases/download/packages}"
LOCAL=("${ROZOS_PKG_DIR:-$HOME/pkg-upload}" dist/packages)

[ -f "$LIST" ] || { echo "$LIST নেই"; exit 1; }
mkdir -p "$DEST"
sha() { sha256sum "$1" 2>/dev/null | cut -d' ' -f1; }

bad=0
while read -r name ver want size file rest; do
    case "$name" in ''|'#'*) continue ;; esac
    if [ "$(sha "$DEST/$file")" = "$want" ]; then
        echo "$name $ver আগেই আছে"
        continue
    fi
    rm -f "$DEST/$file"
    for d in "${LOCAL[@]}"; do
        if [ "$(sha "$d/$file")" = "$want" ]; then
            echo "==> $name $ver: $d/$file থেকে কপি"
            cp "$d/$file" "$DEST/$file.part" && mv "$DEST/$file.part" "$DEST/$file"
            break
        fi
    done
    if [ ! -f "$DEST/$file" ]; then
        command -v curl >/dev/null || { echo "curl নেই — sudo apt install curl"; exit 1; }
        echo "==> $name $ver: $URL/$file থেকে আনা হচ্ছে ($((size / 1048576)) MiB)"
        curl -fsSL -o "$DEST/$file.part" "$URL/$file" || { rm -f "$DEST/$file.part"; echo "$file আনা গেল না"; bad=1; continue; }
        mv "$DEST/$file.part" "$DEST/$file"
    fi
    if [ "$(sha "$DEST/$file")" != "$want" ]; then
        echo "$file-এর sha256 মেলেনি — মুছে ফেলা হলো"
        rm -f "$DEST/$file"
        bad=1
    fi
done < "$LIST"
[ "$bad" = 0 ] && echo "==> সিস্টেমের সাথের প্যাকেজ তৈরি: $DEST"
exit "$bad"

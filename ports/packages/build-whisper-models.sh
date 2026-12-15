#!/usr/bin/env bash
# rozOS — whisper-এর মডেল প্যাকেজ: whisper-model-tiny, -base, -small (whisper ধাপ ক)
#
#   ./ports/packages/build-whisper-models.sh [tiny base small turbo]   (রিপোর মূল থেকে; ইন্টারনেট লাগে)
#   কিছু না দিলে tiny base small (turbo বড় — ~550 MB, নাম দিয়ে চাইতে হয়)
#
# মডেল: OpenAI Whisper (MIT), ggml রূপে whisper.cpp-এর Hugging Face থেকে, 5-bit (q5_1) —
#   https://huggingface.co/ggerganov/whisper.cpp/resolve/main/ggml-NAME-q5_1.bin
# প্রতিটা প্যাকেজ: /usr/share/whisper/models/ggml-NAME-q5_1.bin (+ /usr/share/doc/whisper-model-NAME)
# 1.9.6-3: turbo = large-v3-turbo, 5-bit q5_0 (ggml-large-v3-turbo-q5_0.bin) — বাংলা বাংলা অক্ষরে, কম ভুল
# .bin আর সংকোচন হয় না, তাই প্যাকেজ সাধারণ .tar। ফল: dist/packages/whisper-model-NAME-1.0.tar
# প্রথমবার নামানো ফাইলের sha256 ports/whisper/models.sha256-এ লেখা থাকে; পরেরবার মিলিয়ে দেখে।
set -euo pipefail

PKGVER=1.0
BASE=https://huggingface.co/ggerganov/whisper.cpp/resolve/main
DL=build/packages/whisper-models/dl
SUMS=ports/whisper/models.sha256
[ -f libc/include/stdio.h ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
command -v curl >/dev/null || { echo "curl নেই — sudo apt install curl" >&2; exit 1; }
mkdir -p "$DL"
touch "$SUMS"

desc_of() {
    case $1 in
        tiny)  echo "Whisper tiny model for whisper (q5_1, 5-bit): fastest, English (Bangla weak)";;
        base)  echo "Whisper base model for whisper (q5_1, 5-bit): fast, good English (Bangla weak)";;
        small) echo "Whisper small model for whisper (q5_1, 5-bit): Bangla + English, best of the three, ~1 GB RAM";;
        turbo) echo "Whisper large-v3-turbo model for whisper (q5_0, 5-bit): best for Bangla (Bangla letters, fewer mistakes) and English, ~1.5 GB RAM";;
    esac
}

[ $# -gt 0 ] || set -- tiny base small
for m in "$@"; do
    case $m in tiny|base|small|turbo) ;; *) echo "অজানা মডেল: $m (tiny base small turbo)" >&2; exit 2;; esac
    f=ggml-$m-q5_1.bin
    [ "$m" = turbo ] && f=ggml-large-v3-turbo-q5_0.bin
    if [ ! -s "$DL/$f" ]; then
        echo "  FETCH   $BASE/$f"
        curl -fL --retry 3 -o "$DL/$f.part" "$BASE/$f"
        mv "$DL/$f.part" "$DL/$f"
    fi
    sum=$(sha256sum "$DL/$f" | cut -d' ' -f1)
    want=$(awk -v f="$f" '$2==f {print $1}' "$SUMS")
    if [ -z "$want" ]; then
        echo "$sum $f" >> "$SUMS"
        echo "  SHA256  $f $sum (নতুন — $SUMS-এ লেখা হলো)"
    elif [ "$want" != "$sum" ]; then
        echo "$f-এর sha256 মেলেনি: পাওয়া $sum, আশা $want — $DL/$f মুছে আবার চালান" >&2
        exit 1
    fi
    head -c 4 "$DL/$f" | od -An -tx1 | grep -q "6c 6d 67 67" || { echo "$f ggml মডেল নয় (প্রথম ৪ বাইট 'lmgg' নয়)" >&2; exit 1; }
    ROOT=build/packages/whisper-models/root-$m
    rm -rf "$ROOT"
    mkdir -p "$ROOT/usr/share/whisper/models" "$ROOT/usr/share/doc/whisper-model-$m"
    cp "$DL/$f" "$ROOT/usr/share/whisper/models/$f"
    cat > "$ROOT/usr/share/doc/whisper-model-$m/README.txt" <<TXT
Whisper $m model (OpenAI, MIT licence) in ggml form, 5-bit (q5_1), for whisper.cpp.
Source: $BASE/$f
sha256 $sum
Used by: whisper (rozpkg install whisper) - whisper -m $m FILE, help whisper
TXT
    MKPKG_GZ=0 ports/packages/mkpkg.sh "whisper-model-$m" "$PKGVER" "$ROOT" "$(desc_of "$m")"
done

#!/bin/sh
# rozOS — আপডেট/প্যাকেজ তালিকার স্বাক্ষরের চাবি বানানো (ধাপ ৩৯খ)          make CROSS= keygen
#
# বানায় দুটো Ed25519 চাবি-জোড়া (openssl):
#   ~/.rozos-keys/rozos-sign.key       এখনকার গোপন চাবি — এটা দিয়েই স্বাক্ষর হয়
#   ~/.rozos-keys/rozos-sign-next.key  অতিরিক্ত গোপন চাবি — এখনকারটা হারালে বা বদলাতে হলে
#   keys/rozos-sign.pub, keys/rozos-sign-next.pub   প্রকাশ্য চাবি (রিপোতে থাকে, বিল্ডে rozpkg/rozupdate-এ বসে)
#
# গোপন চাবি কখনো রিপোতে, চ্যাটে বা কোথাও আপলোড নয়। দুটোরই একটা ব্যাকআপ রাখুন (যেমন পেন ড্রাইভে)।
# চাবি আগে থেকে থাকলে নতুন বানায় না — শুধু তা থেকে .pub আবার লেখে (নতুন clone-এ কাজে লাগে)।
# অন্য ফোল্ডার: ROZOS_KEY_DIR=/path make CROSS= keygen
#
#   sh tools/rozos-keygen.sh promote   অতিরিক্ত চাবিকে এখনকার বানানো (পুরোনোটা *.old হয়ে থাকে) — help rozpkg
set -eu

KEYDIR=${ROZOS_KEY_DIR:-$HOME/.rozos-keys}
cd "$(dirname "$0")/.."
command -v openssl >/dev/null || { echo "keygen: openssl নেই — sudo apt install openssl" >&2; exit 1; }

case "$(cd "$KEYDIR" 2>/dev/null && pwd || echo "$KEYDIR")" in
    "$(pwd)"|"$(pwd)"/*) echo "keygen: গোপন চাবি রিপোর ভেতরে রাখা যাবে না ($KEYDIR)" >&2; exit 1 ;;
esac

pubhex() {   # গোপন চাবি → ৩২ বাইট প্রকাশ্য চাবির hex (DER SubjectPublicKeyInfo-র শেষ ৩২ বাইট)
    openssl pkey -in "$1" -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d ' \n'
}

writepub() {   # $1 = গোপন চাবি, $2 = .pub ফাইল
    h=$(pubhex "$1")
    [ ${#h} = 64 ] || { echo "keygen: $1 থেকে প্রকাশ্য চাবি পড়া গেল না" >&2; exit 1; }
    mkdir -p keys
    echo "ed25519 $h" > "$2"
    echo "  PUB     $2  ($h)"
}

if [ "${1:-}" = promote ]; then
    [ -f "$KEYDIR/rozos-sign-next.key" ] || { echo "keygen: $KEYDIR/rozos-sign-next.key নেই" >&2; exit 1; }
    [ -f "$KEYDIR/rozos-sign.key" ] && mv "$KEYDIR/rozos-sign.key" "$KEYDIR/rozos-sign.key.old"
    mv "$KEYDIR/rozos-sign-next.key" "$KEYDIR/rozos-sign.key"
    writepub "$KEYDIR/rozos-sign.key" keys/rozos-sign.pub
    rm -f keys/rozos-sign-next.pub
    echo "অতিরিক্ত চাবি এখন এখনকার চাবি। নতুন অতিরিক্ত চাবি বানাতে আবার: make CROSS= keygen"
    echo "তারপর rozOS বানিয়ে প্রকাশ করুন (make CROSS= publish-update), আর প্যাকেজ তালিকা আবার স্বাক্ষর করুন (help rozpkg)।"
    exit 0
fi

mkdir -p "$KEYDIR"
chmod 700 "$KEYDIR"
for n in rozos-sign rozos-sign-next; do
    k="$KEYDIR/$n.key"
    if [ -f "$k" ]; then
        echo "  KEY     $k আগে থেকেই আছে (নতুন বানানো হয়নি)"
    else
        (umask 077; openssl genpkey -algorithm ed25519 -out "$k")
        chmod 600 "$k"
        echo "  KEY     $k (নতুন)"
    fi
    writepub "$k" "keys/$n.pub"
done
cat <<MSG

গোপন চাবি: $KEYDIR  — এগুলোর একটা ব্যাকআপ রাখুন (পেন ড্রাইভে কপি), আর কখনো কাউকে দেবেন না।
প্রকাশ্য চাবি: keys/*.pub — রিপোতে commit করুন। এখন rozOS আবার বানান (make CROSS=)।
MSG

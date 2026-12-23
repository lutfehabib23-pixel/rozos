#!/bin/sh
# rozOS — একটা তালিকা-ফাইলে Ed25519 স্বাক্ষর (ধাপ ৩৯খ): FILE → FILE.sig ("ed25519 <১২৮ hex>")
#
#   sh tools/rozos-sign.sh FILE            latest.txt-এর জন্য (publish-update.sh ডাকে)
#   sh tools/rozos-sign.sh --index FILE    index.txt-এর জন্য: আগে "#serial N" লাইন নতুন করে (সময়, UTC),
#                                          যাতে কেউ পুরোনো স্বাক্ষরিত তালিকা আবার পাঠাতে না পারে; mkpkg.sh ডাকে
#
# গোপন চাবি: ROZOS_SIGN_KEY, না থাকলে ~/.rozos-keys/rozos-sign.key (make CROSS= keygen)।
# চাবিটা keys/rozos-sign.pub বা keys/rozos-sign-next.pub-এর জোড়া না হলে স্বাক্ষর করে না —
# নইলে rozOS সেই তালিকা বাতিল করত।
set -eu

INDEX=0
[ "${1:-}" = --index ] && { INDEX=1; shift; }
[ $# = 1 ] && [ -f "$1" ] || { echo "usage: $0 [--index] FILE" >&2; exit 2; }
F=$1
ROOT=$(cd "$(dirname "$0")/.." && pwd)
KEY=${ROZOS_SIGN_KEY:-${ROZOS_KEY_DIR:-$HOME/.rozos-keys}/rozos-sign.key}

command -v openssl >/dev/null || { echo "rozos-sign: openssl নেই — sudo apt install openssl" >&2; exit 1; }
[ -f "$KEY" ] || { echo "rozos-sign: গোপন চাবি $KEY নেই — আগে: make CROSS= keygen" >&2; exit 1; }

PUB=$(openssl pkey -in "$KEY" -pubout -outform DER | tail -c 32 | od -An -v -tx1 | tr -d ' \n')
if ! cat "$ROOT/keys/rozos-sign.pub" "$ROOT/keys/rozos-sign-next.pub" 2>/dev/null | grep -qx "ed25519 $PUB"; then
    echo "rozos-sign: $KEY-এর প্রকাশ্য চাবি keys/*.pub-এর কোনোটার সাথে মেলে না — rozOS এই স্বাক্ষর মানবে না" >&2
    exit 1
fi

if [ $INDEX = 1 ]; then
    S=$(date -u +%Y%m%d%H%M%S)
    { head -n 1 "$F" | grep '^# rozpkg index' || true
      echo "#serial $S"
      grep -v '^#serial ' "$F" | grep -v '^# rozpkg index' || true; } > "$F.tmp"
    mv "$F.tmp" "$F"
fi

TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT
openssl pkeyutl -sign -inkey "$KEY" -rawin -in "$F" -out "$TMP"
H=$(od -An -v -tx1 "$TMP" | tr -d ' \n')
[ ${#H} = 128 ] || { echo "rozos-sign: স্বাক্ষর বানানো গেল না" >&2; exit 1; }
echo "ed25519 $H" > "$F.sig"
if [ $INDEX = 1 ]; then echo "  SIGN    $F.sig (serial $S)"; else echo "  SIGN    $F.sig"; fi

#!/usr/bin/env bash
# rozOS — Mbed TLS 3.6 LTS সোর্স আনা (ধাপ ২৯গ: TLS 1.3 + 1.2, rozhttp-এর https)
#
# GitHub-এর অফিসিয়াল release tarball, SHA-256 মিলিয়ে। ফল: ports/mbedtls/src/
# (git-এ রাখা হয় না — .gitignore)। rozOS-এর নিজস্ব বদল ports/mbedtls/rozos-mbedtls-user.h-এ।
# লাইসেন্স: Apache-2.0 OR GPL-2.0-or-later (আমরা Apache-2.0 ধরে নিই)।
set -euo pipefail

VER="3.6.8"
FILE="mbedtls-$VER.tar.bz2"
SHA256="bc54b818e87f49c0b3281dd85d24adaede0e63b4e822e3fbd49c005a38b9595b"
URLS=("https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-$VER/$FILE")

cd "$(dirname "$0")/.."
DEST=ports/mbedtls/src

if [ -f "$DEST/.rozos-sha256" ] && [ "$(cat "$DEST/.rozos-sha256")" = "$SHA256" ]; then
    echo "Mbed TLS $VER আগেই আছে — কিছু করার নেই"
    exit 0
fi

TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
for url in "${URLS[@]}"; do
    echo "==> $url"
    if curl -fsSL -o "$TMP/$FILE" "$url"; then
        break
    fi
done
[ -f "$TMP/$FILE" ] || { echo "Mbed TLS আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
echo "$SHA256  $TMP/$FILE" | sha256sum -c - >/dev/null || { echo "SHA-256 মেলেনি — ফাইল নষ্ট বা বদলানো"; exit 1; }

rm -rf "$DEST"
mkdir -p "$DEST"
tar -xjf "$TMP/$FILE" -C "$DEST" --strip-components=1
echo "$SHA256" > "$DEST/.rozos-sha256"
echo "==> Mbed TLS $VER তৈরি: $DEST  (এখন make — rozhttp TLS 1.3 পায়)"

#!/usr/bin/env bash
# rozOS — libwebp 1.5.0 সোর্স আনা (ধাপ ৪২থ)
#
# libwebp (BSD-3, Google) — শুধু পড়ার অংশ (dec, demux, dsp, utils) librozgfx.a-র ভেতরে যায়:
# gfx_load_image() .webp পড়ে (lossy, lossless, alpha), gfx_load_webp_anim() চলমান WebP।
# নির্দিষ্ট ট্যাগ + commit যাচাই করা হয়, যাতে সবার বিল্ড একই হয়। ফল: ports/libwebp/src/
# (git-এ রাখা হয় না — .gitignore)। না থাকলে build আগের মতো চলে, শুধু WebP ছাড়া।
set -euo pipefail

WEBP_TAG="${WEBP_TAG:-v1.5.0}"
WEBP_COMMIT="${WEBP_COMMIT:-a4d7a715337ded4451fec90ff8ce79728e04126c}"
URL="https://github.com/webmproject/libwebp.git"

cd "$(dirname "$0")/.."
DEST=ports/libwebp/src

if [ -f "$DEST/.rozos-commit" ] && [ "$(cat "$DEST/.rozos-commit")" = "$WEBP_COMMIT" ]; then
    echo "libwebp আগেই আছে ($WEBP_TAG) — কিছু করার নেই"
    exit 0
fi

rm -rf "$DEST"
echo "==> $URL থেকে libwebp $WEBP_TAG আনা হচ্ছে"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$WEBP_TAG" "$URL" "$DEST" \
    || { echo "libwebp আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
GOT=$(git -C "$DEST" rev-parse HEAD)
if [ "$GOT" != "$WEBP_COMMIT" ]; then
    echo "libwebp commit মেলেনি: পাওয়া $GOT, আশা $WEBP_COMMIT — থামানো হলো"
    rm -rf "$DEST"
    exit 1
fi
rm -rf "$DEST/.git"
echo "$WEBP_COMMIT" > "$DEST/.rozos-commit"
echo "==> libwebp তৈরি: $DEST ($WEBP_TAG)"

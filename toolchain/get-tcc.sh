#!/usr/bin/env bash
# rozOS — TinyCC (TCC) সোর্স আনা (ধাপ ৮)
#
# TCC-র মূল রিপো repo.or.cz/tinycc.git ("mob" ব্রাঞ্চ); GitHub-এর TinyCC/tinycc তার আয়না।
# নির্দিষ্ট একটা commit নেওয়া হয়, যাতে সবার বিল্ড একই হয়; তারপর ports/tcc/rozos.patch।
# ফল: ports/tcc/src/ (git-এ রাখা হয় না — .gitignore)
set -euo pipefail

TCC_COMMIT="${TCC_COMMIT:-0f004a0883c640528d69a006706f867d56c809e5}"   # 2026-11-18, mob
URLS=("https://github.com/TinyCC/tinycc.git" "https://repo.or.cz/tinycc.git")

cd "$(dirname "$0")/.."
DEST=ports/tcc/src

# ধাপ ৩৮ধ: চিহ্ন = commit + প্যাচের চেকসাম। প্যাচ বদলালে (একই commit) ইন্টারনেট ছাড়াই আগের clone-এ
# ফিরে গিয়ে নতুন প্যাচ বসে (make নিজেই এটা চালায় যখন rozos.patch নতুন)
PATCH_SUM="$(cksum < ports/tcc/rozos.patch | cut -d' ' -f1)"
MARK="$TCC_COMMIT $PATCH_SUM"
if [ -f "$DEST/.rozos-commit" ] && [ "$(cat "$DEST/.rozos-commit")" = "$MARK" ]; then
    echo "TCC আগেই আছে ($TCC_COMMIT) — কিছু করার নেই"
    exit 0
fi
if [ -d "$DEST/.git" ] && [ "$(cut -d' ' -f1 "$DEST/.rozos-commit" 2>/dev/null)" = "$TCC_COMMIT" ]; then
    git -C "$DEST" checkout -q -f "$TCC_COMMIT"
    patch -d "$DEST" -p1 < ports/tcc/rozos.patch
    echo "$MARK" > "$DEST/.rozos-commit"
    echo "==> TCC: নতুন rozOS প্যাচ বসানো হলো (commit ${TCC_COMMIT:0:12})"
    exit 0
fi

rm -rf "$DEST"
for url in "${URLS[@]}"; do
    echo "==> $url থেকে আনা হচ্ছে"
    if git clone -q "$url" "$DEST"; then
        break
    fi
    rm -rf "$DEST"
done
[ -d "$DEST" ] || { echo "TCC আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }

git -C "$DEST" checkout -q "$TCC_COMMIT"
patch -d "$DEST" -p1 < ports/tcc/rozos.patch
echo "$MARK" > "$DEST/.rozos-commit"
echo "==> TCC তৈরি: $DEST (commit ${TCC_COMMIT:0:12}, rozOS প্যাচ বসানো)"

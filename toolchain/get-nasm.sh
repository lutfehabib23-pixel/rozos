#!/usr/bin/env bash
# rozOS — NASM 3.02 সোর্স আনা (ধাপ ৪২w)
#
# NASM (Netwide Assembler, BSD-2-Clause লাইসেন্স — LICENSE) — rozOS-এর /bin/nasm আর /bin/ndisasm,
# যাতে rozOS-এর ভেতরেই boot sector আর kernel-এর assembly লেখা যায় (help nasm)।
# নির্দিষ্ট ট্যাগ + commit যাচাই করা হয়, যাতে সবার বিল্ড একই হয়। ফল: ports/nasm/src/ (git-এ রাখা হয় না — .gitignore)।
#
# GitHub-এর সোর্সে কিছু .c/.h ফাইল perl দিয়ে বানাতে হয় (নির্দেশের টেবিল, macro, version.h) — তাই হোস্টে
# একবার autogen.sh + configure + `make perlreq` চলে। লাগে: perl, autoconf, automake
#   sudo apt install perl autoconf automake
# হোস্টের config/config.h মুছে ফেলা হয়: rozOS-এর জন্য ports/nasm/config/config.h ব্যবহার হয় (Makefile)।
set -euo pipefail

NASM_TAG="${NASM_TAG:-nasm-3.02}"
NASM_COMMIT="${NASM_COMMIT:-4a56d66ed9626d5a3ded5414c9d8b7f1a48ce065}"
URL="https://github.com/netwide-assembler/nasm.git"

cd "$(dirname "$0")/.."
DEST=ports/nasm/src

if [ -f "$DEST/.rozos-commit" ] && [ "$(cat "$DEST/.rozos-commit")" = "$NASM_COMMIT" ]; then
    echo "nasm আগেই আছে ($NASM_TAG) — কিছু করার নেই"
    exit 0
fi

for t in perl autoconf automake aclocal autoheader; do
    command -v "$t" >/dev/null || { echo "$t নেই — sudo apt install perl autoconf automake"; exit 1; }
done

rm -rf "$DEST"
echo "==> $URL থেকে nasm $NASM_TAG আনা হচ্ছে"
git -c advice.detachedHead=false clone -q --depth 1 --branch "$NASM_TAG" "$URL" "$DEST" \
    || { echo "nasm আনা গেল না — ইন্টারনেট সংযোগ দেখুন"; exit 1; }
GOT=$(git -C "$DEST" rev-parse HEAD)
if [ "$GOT" != "$NASM_COMMIT" ]; then
    echo "nasm commit মেলেনি: পাওয়া $GOT, আশা $NASM_COMMIT — থামানো হলো"
    rm -rf "$DEST"
    exit 1
fi

echo "==> nasm: perl দিয়ে বানানো ফাইল তৈরি হচ্ছে (autogen, configure, make perlreq)"
if ! ( cd "$DEST" && ./autogen.sh >/dev/null 2>&1 && ./configure >/dev/null 2>&1 && make perlreq >/dev/null 2>&1 ); then
    echo "nasm-এর বানানো ফাইল তৈরি হলো না — perl, autoconf, automake আছে কি না দেখুন"
    rm -rf "$DEST"
    exit 1
fi
for f in x86/insnsa.c x86/regs.h asm/tokhash.c asm/pptok.c macros/macros.c asm/warnings_c.h include/warnings.h version.h; do
    [ -f "$DEST/$f" ] || { echo "nasm: $f তৈরি হয়নি — থামানো হলো"; rm -rf "$DEST"; exit 1; }
done
rm -f "$DEST/config/config.h"
echo "$NASM_COMMIT" > "$DEST/.rozos-commit"
echo "==> nasm তৈরি: $DEST ($NASM_TAG)"

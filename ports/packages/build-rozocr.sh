#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — rozocr (ছবি থেকে লেখা, OCR) থেকে rozpkg প্যাকেজ "rozocr" (ধাপ ৩৭ঙ)
#
#   CROSS= ./ports/packages/build-rozocr.sh      (রিপোর মূল থেকে; আগে make CROSS= আর build-ncnn.sh)
#
# rozocr.c (C) + ncnn (BSD-3, build-ncnn.sh-এর libncnn.a, C API) + librozgfx (ছবি পড়া) + librozui (clipboard)।
# মডেল: PP-OCRv5 mobile det + rec (PaddleOCR, Apache-2.0), ncnn-এ রূপান্তর nihui-র
#   https://github.com/nihui/ncnn-android-ppocrv5 (নিচের commit-এ আটকানো) — অক্ষরের তালিকা ppocrv5_dict.h থেকে
#   ppocrv5_dict.txt (এক লাইনে একটা)।
# ফল: dist/packages/rozocr-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.0
PKGREL=2                       # ধাপ ৩৯ঘ: ncnn 20250503-2 (বহু-থ্রেড ঠিক) — ডিফল্ট সব কোর
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
NC=build/packages/ncnn/roz/install
WORK=build/packages/rozocr
SRC=ports/rozocr
M_URL=https://github.com/nihui/ncnn-android-ppocrv5.git
M_COMMIT=458269b48a434a4301070f83f7ce90e8fd11180f
M_SRC=ports/packages/src/ncnn-android-ppocrv5

[ -f libc/include/stdio.h ] || { echo "রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
         build/zlib/libz.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
[ -f "$NC/lib/libncnn.a" ] || { echo "আগে CROSS= ./ports/packages/build-ncnn.sh" >&2; exit 1; }
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }
command -v python3 >/dev/null || { echo "python3 লাগে" >&2; exit 1; }

if [ ! -f "$M_SRC/.rozos-commit" ] || [ "$(cat "$M_SRC/.rozos-commit")" != "$M_COMMIT" ]; then
    echo "  FETCH   $M_URL (মডেল)"
    rm -rf "$M_SRC"
    git clone -q "$M_URL" "$M_SRC"
    git -C "$M_SRC" -c advice.detachedHead=false checkout -q "$M_COMMIT" ||
        { echo "ncnn-android-ppocrv5 commit $M_COMMIT পাওয়া গেল না" >&2; rm -rf "$M_SRC"; exit 1; }
    echo "$M_COMMIT" > "$M_SRC/.rozos-commit"
fi
A="$M_SRC/app/src/main/assets"

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib -I$NC/include $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -Wall"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/share/rozocr" "$ROOT/usr/share/doc/rozocr"
echo "  CC      rozocr.c"
$CC $CFLAGS -c "$SRC/rozocr.c" -o "$WORK/obj/rozocr.o"
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION-$PKGREL")   # ধাপ ৩৭ক: `rozocr --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK/obj/rozocr.o" "$NC/lib/libncnn.a" build/userland/lib/librozui.a \
    build/userland/lib/librozgfx.a build/zlib/libz.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozocr"
"$STRIP" "$ROOT/usr/bin/rozocr"

echo "  MODEL   PP-OCRv5 mobile (det + rec) আর অক্ষরের তালিকা"
for f in PP_OCRv5_mobile_det.ncnn.param PP_OCRv5_mobile_det.ncnn.bin PP_OCRv5_mobile_rec.ncnn.param PP_OCRv5_mobile_rec.ncnn.bin; do
    cp "$A/$f" "$ROOT/usr/share/rozocr/$f"
done
python3 - "$M_SRC/app/src/main/jni/ppocrv5_dict.h" "$ROOT/usr/share/rozocr/ppocrv5_dict.txt" <<'PY'
import re, sys
src = open(sys.argv[1], encoding='utf-8').read()
body = src[src.index('character_dict[] = {') + len('character_dict[] = {'):src.index('};')]
items = re.findall(r'"((?:[^"\\]|\\.)*)"', body)
def unesc(s):
    return s.encode('utf-8').decode('unicode_escape').encode('latin-1').decode('utf-8') if '\\' in s else s
out = [unesc(x) for x in items]
assert len(out) == 18383 and all('\n' not in x for x in out), len(out)
open(sys.argv[2], 'w', encoding='utf-8').write('\n'.join(out) + '\n')
PY
if [ -f /usr/share/common-licenses/Apache-2.0 ]; then cp /usr/share/common-licenses/Apache-2.0 "$ROOT/usr/share/doc/rozocr/LICENSE-Apache-2.0"; fi
cat > "$ROOT/usr/share/doc/rozocr/README.txt" <<TXT
rozocr $VERSION for rozOS - read the text in pictures and scanned PDF files.

  rozocr picture.png        the text, line by line
  rozocr scan.pdf           a PDF (needs rozpdf for PDF files)
  rozocr --copy picture.jpg the text on the clipboard
Also: Images (the "Copy text" icon), Files (right-click > Copy text from picture),
and search by meaning (rozsearch) reads the text in pictures and PDF files.
Help: help rozocr

Models: PP-OCRv5 mobile text detection and recognition by the PaddleOCR team
(https://github.com/PaddlePaddle/PaddleOCR, Apache License 2.0, LICENSE-Apache-2.0),
converted for ncnn by nihui (https://github.com/nihui/ncnn-android-ppocrv5,
commit $M_COMMIT). Library linked in: ncnn (Tencent, BSD 3-Clause).
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozocr "$VERSION-$PKGREL" "$ROOT" \
    "rozocr $VERSION - read the text in pictures and scanned PDFs (OCR, PP-OCRv5 + ncnn): Images, Files, search"

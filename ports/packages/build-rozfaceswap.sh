#!/usr/bin/env bash
. "$(dirname "$0")/ssp-flags.sh"   # ধাপ ৪০ন: ROZ_SSP (stack protector)
# rozOS — Face Swap থেকে rozpkg প্যাকেজ "rozfaceswap" (ধাপ ৩৭চ)
#
#   CROSS= ./ports/packages/build-rozfaceswap.sh      (রিপোর মূল থেকে; আগে make CROSS=)
#
# সব C, বাইরের লাইব্রেরি ছাড়া: নিজের ছোট ONNX চালক (onnx.c) + SGEMM (gemm.c, gemm_kern.c দুবার — AVX2+FMA
# আর সাধারণ SSE, চালুর সময় CPU দেখে) + মুখ বদলের ধারা (faceswap.c) + কমান্ড আর জানালা।
# মডেল প্যাকেজে নেই (InsightFace-এর মডেল শুধু অবাণিজ্যিক) — rozOS-এ `rozfaceswap pull` FaceFusion-এর
# GitHub রিলিজ থেকে নামায় আর sha256 মেলায়।
# ফল: dist/packages/rozfaceswap-VERSION.tar.gz আর index.txt (mkpkg.sh)।
set -euo pipefail

VERSION=1.1                  # ৩৭ছ: কয়েকটা মুখ (ক্লিক করে মেলানো, --map)
PKGREL=2                     # ধাপ ৪২al: মডেল নিজের ফোল্ডারেও (root না হলে), নিজের থিম
CC=${CC:-${CROSS-x86_64-elf-}gcc}
STRIP=${STRIP:-strip}
WORK=build/packages/rozfaceswap
SRC=ports/rozfaceswap

[ -f libc/include/stdio.h ] || { echo "রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
for f in build/libc/libc.a build/libc/libm.a build/libc/crt0.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
         build/userland/lib/librozhttp.a; do
    [ -f "$f" ] || { echo "আগে make CROSS= চালান ($f লাগে)" >&2; exit 1; }
done
command -v "$CC" >/dev/null || { echo "$CC নেই — CROSS= দিলে হোস্টের gcc" >&2; exit 1; }

CFLAGS="-std=gnu99 -O2 -m64 -march=x86-64 -ffreestanding -nostdinc -isystem $($CC -print-file-name=include) \
 -Ilibc/include -Iuserland/lib $ROZ_SSP -fno-pie -fno-pic -fno-asynchronous-unwind-tables -Wall"

rm -rf "$WORK" && mkdir -p "$WORK/obj"
ROOT="$WORK/root"
mkdir -p "$ROOT/usr/bin" "$ROOT/usr/share/apps" "$ROOT/usr/share/icons" "$ROOT/usr/share/doc/rozfaceswap"
echo "  CC      gemm_kern.c (avx2 + sse)"
$CC $CFLAGS -O3 -mavx2 -mfma -DKSUF=avx2 -c "$SRC/gemm_kern.c" -o "$WORK/obj/gemm_avx2.o"
$CC $CFLAGS -O3 -DKSUF=sse -c "$SRC/gemm_kern.c" -o "$WORK/obj/gemm_sse.o"
for f in gemm onnx faceswap rozfaceswap fsgui; do
    echo "  CC      $f.c"
    $CC $CFLAGS -c "$SRC/$f.c" -o "$WORK/obj/$f.o"
done
APPVER_O=$(CC="$CC" ports/packages/appver.sh "$WORK/appver" "$VERSION-$PKGREL")   # ধাপ ৩৭ক: `rozfaceswap --version`
$CC -nostdlib -static -no-pie -Wl,-z,max-page-size=0x1000 -Wl,--build-id=none -Wl,-Ttext-segment=0x400000 \
    build/libc/crt0.o "$APPVER_O" "$WORK"/obj/*.o build/userland/lib/librozui.a build/userland/lib/librozgfx.a \
    build/userland/lib/librozhttp.a build/zlib/libz.a build/libc/libm.a build/libc/libc.a -lgcc -o "$ROOT/usr/bin/rozfaceswap"
"$STRIP" "$ROOT/usr/bin/rozfaceswap"

cp "$SRC/faceswap.app" "$ROOT/usr/share/apps/faceswap.app"
cp "$SRC/faceswap.png" "$ROOT/usr/share/icons/faceswap.png"
cat > "$ROOT/usr/share/doc/rozfaceswap/README.txt" <<TXT
rozfaceswap $VERSION for rozOS - put a face onto another picture (local AI, CPU).

  rozfaceswap pull                      download the models once (~1 GB) - license below
  rozfaceswap                           the window (Start > Graphics > Face Swap)
  rozfaceswap face.jpg photo.jpg        photo-swapped.png
  rozfaceswap face.jpg frames/          every picture of a folder (frames-swapped/)
Help: help faceswap

The program is rozOS's own C code (a small ONNX runner and matrix math). The models are
NOT in this package; "rozfaceswap pull" downloads them from the FaceFusion project's
GitHub releases (facefusion/facefusion-assets, models-3.0.0) and checks their sha256:
  scrfd_2.5g, arcface_w600k_r50, inswapper_128 - InsightFace (https://github.com/deepinsight/insightface):
      NON-COMMERCIAL research use only.
  gfpgan_1.4 - TencentARC GFPGAN (https://github.com/TencentARC/GFPGAN), Apache-2.0.
Use only your own face or faces of people who agreed; never to deceive, harass or harm.
TXT

MKPKG_GZ=1 ports/packages/mkpkg.sh rozfaceswap "$VERSION-$PKGREL" "$ROOT" \
    "rozfaceswap $VERSION - Face Swap: a face onto pictures or sprite frames (local AI; models: rozfaceswap pull)"

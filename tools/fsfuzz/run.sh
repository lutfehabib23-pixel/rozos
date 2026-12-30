#!/usr/bin/env bash
# rozOS — ফাইলসিস্টেম ড্রাইভার (ext2, FAT, exFAT, NTFS) নষ্ট ডিস্ক-ইমেজ দিয়ে পরীক্ষা (ধাপ ৩৬য, hardening ১)
#
#   ./tools/fsfuzz/run.sh [প্রতি ইমেজে কতবার, ডিফল্ট 2000]     (rozOS রিপোর মূল ডিরেক্টরি থেকে, হোস্টে)
#
# kernel/fs-এর ড্রাইভারগুলো হোস্টে AddressSanitizer দিয়ে কম্পাইল হয়; shim.c মেমোরির ডিস্ক-ইমেজের ওপর ছোট "কার্নেল"
# (block, heap, vfs)। ঠিক ইমেজ বানায় (mkfs.ext2 -d, mkfs.fat + mcopy, mkfs.exfat, mkfs.ntfs + ntfscp — e2fsprogs,
# dosfstools, mtools, exfatprogs, ntfs-3g, xorriso লাগে), তারপর fuzz.py এলোমেলো বাইট নষ্ট করে mount, ডিরেক্টরি ঘোরা, পড়া,
# লেখা চালায়। বাফারের বাইরে পড়া/লেখা বা undefined আচরণ = crash, ৫ সেকেন্ডে শেষ না হলে = hang; সেগুলো
# build/fsfuzz/crash/-এ (ইমেজ + লেখা)। একটা আবার চালাতে: build/fsfuzz/harness fat build/fsfuzz/crash/X.img w
set -euo pipefail
N=${1:-2000}
W=build/fsfuzz
[ -f kernel/fs/ext2.c ] || { echo "rozOS রিপোর মূল ডিরেক্টরি থেকে চালান" >&2; exit 1; }
mkdir -p "$W"
KF="-O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-omit-frame-pointer -ffreestanding -fno-builtin \
 -nostdinc -isystem $(gcc -print-file-name=include) -Ikernel/include -Ikernel"
for f in ext2 journal fat exfat ntfs iso9660; do gcc $KF -c kernel/fs/$f.c -o "$W/$f.o"; done
gcc -O1 -g -w -fsanitize=address,undefined -c tools/fsfuzz/shim.c -o "$W/shim.o"
gcc -fsanitize=address,undefined "$W"/shim.o "$W"/ext2.o "$W"/journal.o "$W"/fat.o "$W"/exfat.o "$W"/ntfs.o "$W"/iso9660.o -o "$W/harness"
cp tools/fsfuzz/fuzz.py "$W/"
cd "$W"
export ASAN_OPTIONS=detect_leaks=0
T=tree; rm -rf $T; mkdir -p "$T/sub/deep" "$T/Long Folder Name"
for i in 1 2 3; do head -c $((i*5000)) /dev/urandom > $T/f$i.bin; done
echo hi > $T/sub/a.txt; head -c 300000 /dev/urandom > $T/sub/deep/big.dat
echo x > "$T/Long Folder Name/a long file name.txt"; for i in $(seq 1 40); do echo $i > $T/sub/n$i.txt; done
for bs in 1024 4096; do rm -f s_ext2_$bs.img; dd if=/dev/zero of=s_ext2_$bs.img bs=1M count=8 status=none; mkfs.ext2 -q -b $bs -d $T s_ext2_$bs.img; done
rm -f s_fat16.img s_fat32.img; dd if=/dev/zero of=s_fat16.img bs=1M count=16 status=none; mkfs.fat -F16 s_fat16.img >/dev/null
dd if=/dev/zero of=s_fat32.img bs=1M count=40 status=none; mkfs.fat -F32 -s1 s_fat32.img >/dev/null
for f in s_fat16.img s_fat32.img; do mcopy -s -i $f $T/* ::/; done
rm -f s_exfat.img; dd if=/dev/zero of=s_exfat.img bs=1M count=8 status=none; mkfs.exfat s_exfat.img >/dev/null
FZ_POP=1 ./harness exfat s_exfat.img n s_exfat.img >/dev/null              # ফাইল বসানো আমাদের ড্রাইভার দিয়েই
rm -f s_ntfs.img; dd if=/dev/zero of=s_ntfs.img bs=1M count=8 status=none; mkfs.ntfs -q -F -f s_ntfs.img >/dev/null 2>&1
ntfscp -f s_ntfs.img $T/f2.bin f2.bin >/dev/null 2>&1; ntfscp -f s_ntfs.img $T/sub/deep/big.dat big.dat >/dev/null 2>&1
rm -f s_iso_*.img                                                           # ধাপ ৪১ল: CD/DVD (xorriso)
ln -sf sub/a.txt $T/link; mkdir -p $T/1/2/3/4/5/6/7/8/9
xorriso -as mkisofs -quiet -R -o s_iso_rr.img $T; xorriso -as mkisofs -quiet -J -o s_iso_joliet.img $T 2>/dev/null
rm -rf crash
for i in 0 1 2 3 4 5 6 7; do python3 fuzz.py $i "$N" ./harness; done
echo "crash/hang: $(ls crash 2>/dev/null | grep -c '\.img$' || true)  (build/fsfuzz/crash)"

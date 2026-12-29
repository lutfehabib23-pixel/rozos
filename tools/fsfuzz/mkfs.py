#!/usr/bin/env python3
"""rozOS — ext2_mkfs (ধাপ ৪১ন): নানা মাপের ডিস্ক বানিয়ে e2fsck

    python3 tools/fsfuzz/mkfs.py [মাপ ...]        যেমন 60M 100G (না দিলে নিচের তালিকা)

প্রতিটা মাপে journal ছাড়া আর journal-সহ (sparse ফাইল, আসলে অল্প জায়গা নেয়):
  ১. e2fsck -fn পরিষ্কার, ২. partition-এর জায়গা নষ্ট হয়নি (শেষের এক group-এর কম বাদ যেতে পারে),
  ৩. rozOS mount করে লেখে-মোছে, তার পরেও e2fsck পরিষ্কার।
দরকার: gcc, e2fsprogs, sparse ফাইল-ওয়ালা ফাইলসিস্টেম (1T-তে ~২.৪ GiB, 4T-তে ~৯ GiB লেখা হয়)।"""
import os, re, subprocess, sys

SIZES = sys.argv[1:] or ["20M", "130M", "190M", "2G", "2100M", "61G", "62G", "63G", "64200M", "63500M", "100G", "300G", "1T"]
os.chdir(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
W = "build/mkfs%d" % os.getpid()
os.makedirs(W, exist_ok=True)


def sh(c):
    p = subprocess.run(c, shell=True, capture_output=True, text=True, errors="replace")
    return p.returncode, p.stdout + p.stderr


open(W + "/m.c", "w").write(r'''
#define _GNU_SOURCE
#include <sys/mman.h>
#include <fcntl.h>
#define main shim_main
#include "../../tools/fsfuzz/shim.c"
#undef main
int ext2_mkfs(struct block_device *, const char *, void (*)(unsigned, unsigned));
int ext2_mkfs_journal(struct block_device *, const char *);
static unsigned last; static int back;
static void pg(unsigned d, unsigned t) { if (d < last || d > t) back = 1; last = d; }
int main(int c, char **v)
{
    struct vnode *root = NULL; int r, fd = open(v[1], O_RDWR);
    quiet = 0; img_size = lseek(fd, 0, SEEK_END);
    img = mmap(0, img_size, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_NORESERVE, fd, 0);
    if (img == MAP_FAILED) return 2;
    strcpy(dev.name, "fz"); dev.ops = &dev_ops; dev.sector_size = 512; dev.sector_count = img_size / 512;
    if (v[2][0] == 'm') { r = v[2][1] == 'j' ? ext2_mkfs_journal(&dev, "test") : ext2_mkfs(&dev, "test", pg); printf("mkfs %d back %d\n", r, back); return r != 0; }
    r = ext2_filesystem.mount("fz", &root); if (r) { printf("mount %d\n", r); return 1; }
    walk(root, 0, 1); r = ext2_filesystem.umount(root); printf("used umount %d\n", r); return r != 0;
}
''')
open(W + "/stub.c", "w").write("const struct{int x;}fat_filesystem,exfat_filesystem,ntfs_filesystem;")
inc = sh("gcc -print-file-name=include")[1].strip()
for f in ("ext2", "journal"):
    r = sh("gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -ffreestanding -fno-builtin -nostdinc "
           "-isystem %s -Ikernel/include -Ikernel -c kernel/fs/%s.c -o %s/%s.o" % (inc, f, W, f))
    assert r[0] == 0, r[1]
r = sh("gcc -O1 -g -w -fsanitize=address,undefined %s/m.c %s/stub.c %s/ext2.o %s/journal.o -o %s/m" % (W, W, W, W, W))
assert r[0] == 0, r[1]

bad = 0
for size in SIZES:
    for mode in ("m", "mj"):
        img = W + "/i"
        if os.path.exists(img):
            os.unlink(img)
        assert sh("truncate -s %s %s" % (size, img))[0] == 0, "sparse ফাইল হলো না: " + size
        a = sh("ASAN_OPTIONS=detect_leaks=0 %s/m %s %s" % (W, img, mode))
        b = sh("e2fsck -fn " + img)
        h = sh("dumpe2fs -h " + img)[1]
        n = re.search(r"Block count: +(\d+)", h)
        n = int(n[1]) if n else 0
        waste = os.path.getsize(img) // 4096 - n
        c = sh("ASAN_OPTIONS=detect_leaks=0 %s/m %s use" % (W, img))
        d = sh("e2fsck -fn " + img)
        ok = not (a[0] or b[0] or c[0] or d[0]) and "back 0" in a[1] and waste < 32768 and ("has_journal" in h) == (mode == "mj")
        bad += not ok
        print("%-7s %-8s %10d block, বাদ %d, ফাইলে আসলে %d MiB  %s" % (size, "journal" if mode == "mj" else "ext2", n, waste,
              os.stat(img).st_blocks >> 11, "ok" if ok else "BAD\n" + (a[1] + b[1] + c[1] + d[1])[-1500:]), flush=True)
sh("rm -rf " + W)
print("mkfs: BAD %d" % bad)
sys.exit(1 if bad else 0)

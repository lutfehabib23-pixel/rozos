#!/usr/bin/env python3
"""rozOS — চলতি ext2 বড় করা (ধাপ ৪১ফ, growfs): মাঝে যে কোনো জায়গায় বিদ্যুৎ কাটা

    python3 tools/fsfuzz/grow.py [কতগুলো ডিস্ক] [seed]

partition-এর চেয়ে ছোট ফাইলসিস্টেমে (rozOS-এর mkfs) jcrash.py-র মেশানো কাজ, তার মাঝে ext2_grow (ভেতরেও কাজ চলে), তারপর আরও কাজ।
প্রতিটা কাটার পরে: e2fsck-এর replay-র পরে কোনো ভুল নেই, মাপ হয় পুরোনো নয় নতুন, rozOS পুরো যাচাই ছাড়াই mount করে, sync করা ফাইল
হুবহু, আর শেষে e2fsck -fn পরিষ্কার। প্রতি ডিস্কে একবার করে লেখার ভুল আর কম মেমোরিও। দরকার: gcc, e2fsprogs, sparse ফাইলের জায়গা।"""
import os, random, re, struct, subprocess, sys

N = int(sys.argv[1]) if len(sys.argv) > 1 else 5
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
CUTS = int(os.getenv("CUTS", "16"))
os.chdir(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
W = "build/jcrash/%dadd" % SEED
rnd = random.Random(SEED)
END = 2 ** 64 - 1
BPG = 32768
# পুরোনো group, নতুন group (শেষেরটা আধা হতে পারে): group table একই, ১ block বাড়ে, ২ block বাড়ে
SIZES = [(120, 140.5), (5.3, 23), (127.6, 165), (250, 258), (2.5, 2.9), (126, 290.7)]


def sh(c):
    p = subprocess.run(c, shell=True, capture_output=True, text=True, errors="replace")
    return p.returncode, p.stdout + p.stderr


r = sh("python3 tools/fsfuzz/jcrash.py 0 %d add" % SEED)        # s.c, ext2.o, journal.o
assert r[0] == 0, r[1]
open(W + "/g.c", "w").write(r'''#define _GNU_SOURCE
#include <sys/mman.h>
#include <fcntl.h>
#include <unistd.h>
#define main jmain
#include "s.c"
#undef main
int ext2_mkfs_journal(struct block_device *, const char *); int ext2_grow(struct block_device *);
/* g mkfs|work|again|check ছবি [ছোট মাপের sector] */
int main(int c, char **v)
{
    int fd = open(v[2], O_RDWR), r, i; struct vnode *root; char m = 0;
    quiet = 0; img_size = lseek(fd, 0, SEEK_END);
    img = mmap(0, img_size, 3, (v[1][0] == 'w' ? MAP_PRIVATE : MAP_SHARED) | MAP_NORESERVE, fd, 0);
    strcpy(dev.name, "fz"); dev.ops = &dev_ops; dev.sector_size = 512; dev.sector_count = img_size / 512;
    if (v[1][0] == 'm') { dev.sector_count = atoll(v[3]); r = ext2_mkfs_journal(&dev, "x"); printf("mkfs %d\n", r); return r != 0; }
    if (getenv("LOG")) wl = fopen(getenv("LOG"), "wb");
    r = ext2_filesystem.mount("fz", &root); printf("mount %d\n", r); if (r) return 1;
    if (v[1][0] == 'w') {
        int n = atoi(getenv("OPS")), done = 0; static typeof(fi[0]) sv[NF * 8];
        srand(atoi(getenv("WORK"))); dd[0] = root; root->refcount++; work_live = 1;
        while (opn < n) {
            some_work(1 + rand() % 25);
            if (!done && opn > n / 2) {
                done = 1;
                r = ext2_journal_remove(&dev); if (!r) r = ext2_journal_add(&dev);   /* নতুন মাপের journal */
                printf("journal %d\n", r); fs_sync(&dev);
                syncs = 0; fail_at = getenv("FAIL") ? atoi(getenv("FAIL")) : 0; if (getenv("OOM")) oom = atoi(getenv("OOM"));
                m = 1; lg(~0ull - 4, 1, &m);
                r = ext2_grow(&dev);
                m = 2; lg(~0ull - 4, 1, &m); oom = 0; fail_at = 0;
                printf("grow %d again %d\n", r, ext2_grow(&dev));
            }
            if (rand() % 3 == 0) {
                memcpy(sv, fi, sizeof sv);
                if (fs_sync(&dev) == 0 && !failed) { for (i = 0; i < NF * 8; i++) if (memcmp(&sv[i], &fi[i], sizeof fi[0])) sv[i].on = 0;
                    lg(~0ull - 1, sizeof sv, sv); }
            }
        }
        work_live = 0; for (i = 0; i < 4; i++) if (held[i]) vnode_unref(held[i]);
        for (i = 0; i < nd; i++) vnode_unref(dd[i]);
        printf("umount %d\n", ext2_filesystem.umount(root)); fclose(wl); return 0;
    }
    {
        int bad = 0, seen = 0; static uint8_t rb[300000]; FILE *f = c > 3 ? fopen(v[3], "rb") : NULL;
        if (f && fread(fi, 1, sizeof fi, f) != sizeof fi) return 9;
        for (i = 0; i < NF * 8; i++) if (fi[i].on) { struct vnode *st[64], *w = NULL; int sp = 0, ok = 0; char a[64]; nm(a, fi[i].name); body(i); st[sp++] = root; root->refcount++;
            while (sp) { struct vnode *D = st[--sp]; struct vfs_dirent e; int k; if (!ok && D->ops->lookup(D, a, &w) == 0) { if (w->size == fi[i].len && (fi[i].len == 0 || (w->ops->read(w, 0, rb, fi[i].len) == fi[i].len && !memcmp(rb, big, fi[i].len)))) ok = 1; vnode_unref(w); }
                for (k = 0; !ok && k < 400 && D->ops->readdir(D, k, &e) > 0; k++) if (e.type == 2 && sp < 63 && D->ops->lookup(D, e.name, &w) == 0) st[sp++] = w;
                vnode_unref(D); }
            seen++; bad += !ok; }
        printf("files %d lost %d\n", seen, bad);
        /* সব জায়গায় লেখা যায় কিনা: নতুন ফাইল */
        { struct vnode *w; if (root->ops->create(root, "after", 1, &w) == 0) { memset(rb, 7, sizeof rb); printf("wrote %d\n", (int)w->ops->write(w, 0, rb, sizeof rb)); vnode_unref(w); } }
        printf("umount %d\n", ext2_filesystem.umount(root));
    }
    return 0;
}
''')
r = sh("gcc -O1 -g -w -fsanitize=address,undefined %s/g.c %s/stub.c %s/ext2.o %s/journal.o -o %s/g" % (W, W, W, W, W))
assert r[0] == 0, r[1]
G = "ASAN_OPTIONS=detect_leaks=0 FZ_LOUD=1 %s/g " % W


def readlog(p):
    b = open(p, "rb").read()
    out, i = [], 0
    while i < len(b):
        o, n = struct.unpack_from("<QQ", b, i)
        out.append((o, b[i + 16:i + 16 + n]))
        i += 16 + n
    return out


def blocks(p):
    with open(p, "rb") as f:
        f.seek(1024 + 4)
        return struct.unpack("<I", f.read(4))[0]


OK = re.compile(r"^(e2fsck |Pass \d|\S+: recovering journal|\S*: ?Clearing orphaned inode|Clearing orphaned inode|Truncating orphaned|"
                r"Setting free (blocks|inodes) count|\S+: \d+/\d+ files|\S+: \*+ FILE SYSTEM WAS MODIFIED|\s*$)")
stat = dict(cuts=0, old=0, new=0, files=0, fails=0, oom=0)
bad = 0


def fail(what, k, img, text):
    global bad
    bad += 1
    if img:
        sh("cp --sparse=always %s %s/bad%d" % (img, W, bad))
    print("BAD", what, "disk", k, text[-1800:], flush=True)


def build(log, cut, mode):
    """cut-এর মুহূর্তে বিদ্যুৎ গেলে ডিস্ক: শেষ FLUSH-এর আগের সব আছে, পরেরগুলো যে কোনো অবস্থায়"""
    sh("cp --sparse=always %s/base %s/l" % (W, W))
    last = max([i for i in range(cut) if log[i][0] == END], default=-1)
    lastf = max([i for i in range(cut) if log[i][0] == END - 3], default=-1)
    marks, lim = None, {}
    fd = os.open(W + "/l", os.O_RDWR)
    for i, (o, d) in enumerate(log[:cut]):
        if o == END - 1:
            marks = bytearray(d)
        if o == END - 2 and marks:
            for x in struct.unpack("<ii", d):
                struct.pack_into("<i", marks, x * 20, 0)
        if o > END - 8:
            continue
        direct, o = o >> 62, o & (1 << 62) - 1
        if i < last or direct and i < lastf or mode:
            os.pwrite(fd, d, o)
            continue
        for a in range(o // 4096, (o + len(d) - 1) // 4096 + 1):
            if a not in lim:
                lim[a] = rnd.choice([0, 0, 10 ** 9, 10 ** 9, rnd.randrange(last, cut + 1)])
            if i < lim[a]:
                s, e = max(o, a * 4096), min(o + len(d), a * 4096 + 4096)
                os.pwrite(fd, d[s - o:e - o], s)
    os.close(fd)
    return marks


def check(k, marks, sizes, strict=True):
    sh("cp --sparse=always %s/l %s/o" % (W, W))
    r = sh("e2fsck -fy %s/l" % W)
    odd = [x for x in r[1].splitlines() if not OK.match(x)]
    if odd and strict:
        fail("e2fsck", k, W + "/o", "\n".join(odd[:12]))
    if marks:
        open(W + "/marks", "wb").write(marks)
    r = sh("%s check %s/o %s" % (G, W, W + "/marks" if marks else ""))
    lost = re.search(r"files (\d+) lost (\d+)", r[1])
    if r[0] or "umount 0" not in r[1] or "wrote 300000" not in r[1] or strict and "checking the filesystem" in r[1]:
        return fail("mount", k, W + "/o", r[1])
    stat["files"] += int(lost[1])
    if int(lost[2]):
        fail("synced file lost", k, W + "/o", r[1])
    e = sh("e2fsck -fn %s/o" % W)
    if e[0]:
        fail("after mount", k, W + "/o", r[1] + e[1])
    b = blocks(W + "/o")
    if b not in sizes:
        fail("size", k, W + "/o", "%d not in %s" % (b, sizes))
    return b


for k in range(N):
    a, b = SIZES[k % len(SIZES)]
    full = int(b * BPG) * 4096
    sh("rm -f %s/i %s/base; truncate -s %d %s/i" % (W, W, full, W))
    with open(W + "/i", "r+b") as f:                    # নতুন জায়গায় আগের আবর্জনা
        g = int(a) + 1
        while g < int(b):
            f.seek(g * BPG * 4096)
            f.write(rnd.randbytes(3 << 20))
            g += 1 if g < int(a) + 3 else 16
    r = sh("%s mkfs %s/i %d" % (G, W, int(a * BPG) * 8))
    assert r[0] == 0, r[1]
    sh("cp --sparse=always %s/i %s/base; rm %s/i" % (W, W, W))
    old = blocks(W + "/base")
    env = "WORK=%d OPS=%d LOG=%s/log " % (SEED * 1000 + k, rnd.choice([150, 500]), W)
    r = sh(env + G + "work %s/base" % W)
    if r[0] or "grow 0 again -114" not in r[1] or "umount 0" not in r[1]:
        fail("work", k, None, r[1])
        continue
    log = readlog(W + "/log")
    build(log, len(log), 1)
    new = blocks(W + "/l")
    m = [i for i, (o, d) in enumerate(log) if o == END - 4]
    for n in range(CUTS + 1):
        cut = len(log) if n == 0 else rnd.randrange(m[0], m[1] + 1) if n % 4 else rnd.randrange(m[1], len(log))
        if n % 4 > 1:                                   # FLUSH-এর ঠিক আগে-পরে (commit block-এর জায়গা)
            f = [i for i in range(m[0], m[1] + 1) if log[i][0] in (END, END - 3)]
            cut = min(len(log), rnd.choice(f) + rnd.randrange(-3, 4))
        marks = build(log, cut, 0)
        stat["cuts"] += 1
        got = check((k, cut, m), marks, [new] if cut > m[1] else [old, new])
        stat["new"] += got == new
        stat["old"] += got == old
        if bad > 5:
            break
    # লেখার ভুল আর কম মেমোরি: ডিস্ক পুরোনো বা নতুন মাপে ঠিক থাকে
    for extra in ["FAIL=%d " % x for x in (1, 2, 3, 4, 5, 7, 9)] + ["OOM=%d " % x for x in (3, 6, 12, 40)]:
        r = sh(extra + env + G + "work %s/base" % W)
        if r[0] or "umount 0" not in r[1] or "grow" not in r[1]:
            fail("work " + extra, k, None, r[1])
            continue
        stat["fails" if extra[0] == "F" else "oom"] += "grow 0" not in r[1]
        log = readlog(W + "/log")
        build(log, len(log), 1)
        check((k, extra), None, [old, new], strict=False)
    if bad > 5:
        break
print("grow: %(cuts)d বার বিদ্যুৎ কাটা (পুরোনো মাপ %(old)d, নতুন %(new)d), %(files)d sync করা ফাইল মেলানো, "
      "%(fails)d বার লেখার ভুলে, %(oom)d বার কম মেমোরিতে থেমেছে" % stat, "; BAD %d" % bad)
sys.exit(1 if bad else 0)

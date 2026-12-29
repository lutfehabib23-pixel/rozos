#!/usr/bin/env python3
"""rozOS — ext3-এর journal replay (kernel/fs/journal.c) Linux-এর e2fsck দিয়ে মেলানো (ধাপ ৪১ণ)

    python3 tools/fsfuzz/journal.py [কতগুলো] [seed]

ড্রাইভার দিয়ে একটা ext3 ডিস্কে মেশানো কাজ করিয়ে প্রতিটা কাজের বদল journal-এর transaction বানানো হয় (নানা বিন্যাস: 64bit,
checksum v2/v3, revoke, escape, ঘুরে আসা log, শেষেরটা অসমাপ্ত)। তারপর দেখা হয়:
  ১. replay-র পরে ডিস্ক e2fsck -E journal_only-র ফলের সাথে বাইটে বাইটে এক (superblock আর journal ছাড়া)
  ২. replay-র মাঝে বিদ্যুৎ গেলে পরের বার একই ফল
  ৩. journal নষ্ট হলে: হয় কিছুই লেখা হয়নি, নয় ফলটা e2fsck-এর মতো, নয় checksum-এ ধরা পড়ে পুরো যাচাই (ফাইলসিস্টেম ঠিক)
দরকার: gcc, e2fsprogs।"""
import os, random, struct, subprocess, sys

N = int(sys.argv[1]) if len(sys.argv) > 1 else 40
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
os.chdir(ROOT)
W = "build/journal/%d" % SEED
os.makedirs(W, exist_ok=True)
MAGIC = 0xC03B3998
rnd = random.Random(SEED)


def sh(c):
    p = subprocess.run(c, shell=True, capture_output=True, text=True, errors="replace")
    return p.returncode, p.stdout + p.stderr


def once(s, a, b):
    assert s.count(a) == 1, a
    return s.replace(a, b)


# ---------- harness: shim.c + লেখার log + মেশানো কাজ ----------
src = open("tools/fsfuzz/shim.c").read()
src = once(src, "static uint8_t *img;", "static FILE *wl; static void lg(uint64_t o, uint64_t n, const void *b) { uint64_t h[2] = {o, n}; "
           "if (wl) { fwrite(h, 16, 1, wl); fwrite(b, n, 1, wl); } }\nstatic uint8_t *img;")
src = once(src, "memcpy(img + off, buf, len); return 0; }", "memcpy(img + off, buf, len); lg(off, len, buf); return 0; }")
src = once(src, "int block_sync(struct block_device *d) { (void)d; return 0; }",
           "int block_sync(struct block_device *d) { (void)d; lg(~0ull, 0, \"\"); return 0; }")
src = once(src, "    r = fs->mount(\"fz\", &root);\n", "    if (getenv(\"FZ_LOG\") && !getenv(\"FZ_WORK\")) wl = fopen(getenv(\"FZ_LOG\"), \"wb\");\n"
           "    r = fs->mount(\"fz\", &root); if (wl) { fclose(wl); wl = NULL; }\n"
           "    if (r < 0 || getenv(\"FZ_LOG\") == NULL || !getenv(\"FZ_WORK\")) { static struct vnode *volatile keep; keep = root; if (r == 0) printf(\"ok ops umount %d\\n\", fs->umount(root)); else printf(\"mount %d\\n\", r);\n"
           "        if (argc > 4) { f = fopen(argv[4], \"wb\"); fwrite(img, 1, img_size, f); fclose(f); } return 0; }\n")   # ৪১থ: ফল = mount আর umount-এর পরের ডিস্ক
src = once(src, "    walk(root, 0, write);\n", r'''
    if (getenv("FZ_WORK")) {
        static uint8_t big[60000]; int n, nd = 1; struct vnode *dd[6] = { root };
        srand(atoi(getenv("FZ_WORK"))); wl = fopen(getenv("FZ_LOG"), "wb");
        for (n = 0; n < 80; n++) {
            char a[64], b[64]; int q = rand() % 10; struct vnode *v = NULL, *D = dd[rand() % nd], *E = dd[rand() % nd];
            memset(big, 'a' + n % 26, sizeof big);
            snprintf(a, 64, "file-%d", rand() % 20); snprintf(b, 64, "file-%d", rand() % 20);
            if (q < 5) { if (D->ops->create(D, a, 1, &v) == 0 || D->ops->lookup(D, a, &v) == 0) { v->ops->write(v, rand() % 90000, big, rand() % 60000); vnode_unref(v); } }
            else if (q < 7) D->ops->unlink(D, a);
            else if (q == 7) D->ops->rename(D, a, E, b);
            else if (q == 8) { if (D->ops->lookup(D, a, &v) == 0) { v->ops->truncate(v, rand() % 40000); vnode_unref(v); } }
            else { snprintf(b, 64, "dir%d", rand() % 8); if (nd < 6 && D->ops->create(D, b, 2, &v) == 0) dd[nd++] = v; }
            lg(~0ull, 0, "");
        }
        fclose(wl); printf("work ok\n"); return 0;
    }
    walk(root, 0, write);
''')
src = once(src, '    if (argc > 4) { f = fopen(argv[4], "wb"); fwrite(img, 1, img_size, f); fclose(f); }\n    return 0;', "    return 0;")   # ফল = ঠিক mount-এর পরের ডিস্ক
open(W + "/s.c", "w").write(src)
open(W + "/stub.c", "w").write("const struct{int x;}fat_filesystem,exfat_filesystem,ntfs_filesystem;")
inc = sh("gcc -print-file-name=include")[1].strip()
for f in ("ext2", "journal"):
    r = sh("gcc -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize=alignment -ffreestanding -fno-builtin -nostdinc "
           "-isystem %s -Ikernel/include -Ikernel -c kernel/fs/%s.c -o %s/%s.o" % (inc, f, W, f))
    assert r[0] == 0, r[1]
r = sh("gcc -O1 -g -w -fsanitize=address,undefined %s/s.c %s/stub.c %s/ext2.o %s/journal.o -o %s/h" % (W, W, W, W, W))
assert r[0] == 0, r[1]


def mount(img, log=""):
    """rozOS-এর mount: (লেখা, পরের ডিস্ক)"""
    open(W + "/m", "wb").write(img)
    r = sh("ASAN_OPTIONS=detect_leaks=1 FZ_LOUD=1 %s %s/h ext2 %s/m r %s/o" % (log and "FZ_LOG=" + log, W, W, W))
    assert r[0] == 0, r[1][-2500:]
    return r[1], open(W + "/o", "rb").read()


def readlog(p):
    b = open(p, "rb").read()
    out, i = [], 0
    while i < len(b):
        o, n = struct.unpack_from("<QQ", b, i)
        out.append((o, b[i + 16:i + 16 + n]))
        i += 16 + n
    return out


# ---------- crc32c ----------
T = []
for i in range(256):
    v = i
    for _ in range(8):
        v = v >> 1 ^ (0x82F63B78 if v & 1 else 0)
    T.append(v)


def crc(c, b):
    for x in b:
        c = c >> 8 ^ T[(c ^ x) & 255]
    return c


class Journal:
    def __init__(self, img, bs, incompat, seq, start):
        self.im, self.bs, self.inc, self.seq = img, bs, incompat, seq
        m = sh("debugfs -R 'blocks <8>' %s/i 2>/dev/null" % W)[1].split()
        self.map = [int(x) for x in m]
        # debugfs indirect block-ও দেখায় — সেগুলো বাদ: log-এ কেবল ডেটার ক্রম
        ind = sh("debugfs -R 'stat <8>' %s/i 2>/dev/null" % W)[1]
        drop = {int(x.split(":")[1]) for x in ind.replace(",", " ").split() if x.startswith(("(IND", "(DIND", "(TIND"))}
        self.map = [b for b in self.map if b not in drop]
        jsb = self.get(0)
        assert struct.unpack_from(">I", jsb)[0] == MAGIC
        self.maxlen, self.first = struct.unpack_from(">II", jsb, 16)
        self.csum = incompat & 0x18
        self.start = self.pos = min(start, self.maxlen - 1)
        self.seed = crc(0xFFFFFFFF, jsb[48:64])
        self.used = []
        struct.pack_into(">II", jsb, 24, seq, self.start)
        struct.pack_into(">I", jsb, 40, incompat)
        if self.csum:
            jsb[80] = 4
            struct.pack_into(">I", jsb, 252, 0)
            struct.pack_into(">I", jsb, 252, crc(0xFFFFFFFF, jsb[:1024]))
        self.put(0, jsb)

    def get(self, n):
        o = self.map[n] * self.bs
        return bytearray(self.im[o:o + self.bs])

    def put(self, n, b):
        assert len(b) == self.bs
        o = self.map[n] * self.bs
        self.im[o:o + self.bs] = b

    def add(self, b):
        self.put(self.pos, b)
        self.used.append(self.pos)
        self.pos = self.pos + 1 if self.pos + 1 < self.maxlen else self.first

    def tail(self, b):
        if self.csum:
            struct.pack_into(">I", b, self.bs - 4, crc(self.seed, b))
        return b

    def head(self, t):
        b = bytearray(self.bs)
        struct.pack_into(">III", b, 0, MAGIC, t, self.seq)
        return b

    def revoke(self, blocks):
        b, rec = self.head(5), 8 if self.inc & 2 else 4
        for i, x in enumerate(blocks):
            struct.pack_into(">Q" if rec == 8 else ">I", b, 16 + i * rec, x)
        struct.pack_into(">I", b, 12, 16 + len(blocks) * rec)
        self.add(self.tail(b))

    def txn(self, blocks, commit=True):
        items = list(blocks.items())
        v3, v2 = self.inc & 0x10, self.inc & 8 and not self.inc & 0x10
        tag = 16 if v3 else (12 if self.inc & 2 else 8) + (2 if v2 else 0)
        while items:
            d, at, data = self.head(1), 12, []
            while items and at + tag + 16 <= self.bs - (4 if self.csum else 0):
                n, b = items.pop(0)
                fl = 0 if at == 12 else 2
                b = bytearray(b)
                if struct.unpack_from(">I", b)[0] == MAGIC:
                    b[:4] = bytes(4)
                    fl |= 1
                if not items or at + tag + (16 if at == 12 else 0) + tag + 16 > self.bs - (4 if self.csum else 0):
                    fl |= 8
                c = crc(crc(self.seed, struct.pack(">I", self.seq)), b) if self.csum else 0
                if v3:
                    struct.pack_into(">IIII", d, at, n, fl, 0, c)
                else:
                    struct.pack_into(">IHH", d, at, n, c & 0xFFFF if v2 else 0, fl)
                at += tag + (0 if fl & 2 else 16)
                data.append(b)
                if fl & 8:
                    break
            self.add(self.tail(d))
            for b in data:
                self.add(b)
        if commit:
            c = self.head(2)
            if self.csum:
                struct.pack_into(">I", c, 16, crc(self.seed, c))
            self.add(c)
        self.seq = self.seq + 1 & 0xFFFFFFFF


def build(k):
    """(ডিস্ক, bs, journal, আশা করা চেহারা)"""
    bs = rnd.choice([1024, 2048, 4096])
    sh("rm -f %s/i %s/log" % (W, W))
    r = sh("mke2fs -q -t ext3 -b %d -J size=%d %s/i %dM" % (bs, bs // 1024, W, 12))
    assert r[0] == 0, r[1]
    base = bytearray(open(W + "/i", "rb").read())
    # ৪১থ: কাজটা journal ছাড়া চালানো (has_journal বন্ধ), যাতে বদলগুলো থেকে নিজেরা transaction বানানো যায়
    nj = bytearray(base)
    nj[1024 + 92] &= ~4
    open(W + "/nj", "wb").write(nj)
    r = sh("ASAN_OPTIONS=detect_leaks=0 FZ_LOG=%s/log FZ_WORK=%d %s/h ext2 %s/nj w" % (W, SEED * 1000 + k, W, W))
    assert "work ok" in r[1], r[1][-2000:]
    txns, cur, im = [], {}, bytearray(base)
    for o, d in readlog(W + "/log"):
        if o == 2 ** 64 - 1:
            if cur:
                txns.append({n: bytes(im[n * bs:n * bs + bs]) for n in cur})
            cur = {}
            continue
        im[o:o + len(d)] = d
        for n in range(o // bs, (o + len(d) - 1) // bs + 1):
            cur[n] = 1
    sbn = 1024 // bs
    for t in txns:                                      # "clean" আর needs_recovery চিহ্ন, Linux যেমন রাখে
        if sbn in t:
            b = bytearray(t[sbn])
            b[1024 % bs + 58] = 1
            b[1024 % bs + 96] |= 4
            b[1024 % bs + 92] |= 4
            t[sbn] = bytes(b)
    keep = rnd.randrange(1, min(len(txns), 40))
    txns, extra = txns[:keep], txns[keep]
    inc = rnd.choice([0, 1, 1, 1 | 2, 1 | 8, 1 | 0x10, 1 | 2 | 0x10, 1 | 2 | 8])
    disk = bytearray(base)
    disk[1024 + 58] = 1
    disk[1024 + 96] |= 4
    seq = rnd.choice([1, 7, 2 ** 32 - 3, rnd.randrange(1, 2 ** 31)])
    j = Journal(disk, bs, inc, seq, rnd.choice([1, 500, 1000, 1020]))
    free = [n for n in range(len(base) // bs - 40, len(base) // bs - 4) if not any(base[n * bs:n * bs + bs])
            and not any(n in t for t in txns + [extra])]
    want = bytearray(disk)
    for i, t in enumerate(txns):
        t = dict(t)
        if rnd.random() < .3 and free:                  # escape: JMAGIC দিয়ে শুরু
            t[rnd.choice(free)] = struct.pack(">I", MAGIC) + bytes([i + 1]) * (bs - 4)
        if inc & 1 and rnd.random() < .4 and i:         # আগে journal-এ ছিল, এখন মুক্ত হয়ে ফাইলের ডেটা (সরাসরি ডিস্কে)
            rv = [n for n in set(rnd.choices(free, k=3)) if n not in t] if free else []   # একই transaction-এ দুটোই থাকে না
            if rv:
                j.revoke(rv)
                for n in rv:
                    d = b"DATA" + bytes([i]) * (bs - 4)
                    want[n * bs:n * bs + bs] = d
                    disk[n * bs:n * bs + bs] = d
        for n, b in t.items():
            want[n * bs:n * bs + bs] = b
        if len(j.used) + len(t) + 20 > j.maxlen - j.first:
            return build(k)
        j.txn(t)
    if rnd.random() < .7 and len(j.used) + len(extra) + 20 < j.maxlen - j.first:
        j.txn(extra, commit=False)
        if rnd.random() < .5:                           # লেখা শেষ হয়নি
            j.put(j.used[-1], bytes(bs))
    for t in txns[:rnd.randrange(0, len(txns) + 1)]:    # কিছু আসল জায়গায় পৌঁছে গিয়েছিল
        for n, b in t.items():
            if rnd.random() < .5 and n != sbn:
                disk[n * bs:n * bs + bs] = b
    return disk, bs, j, want


def body(im, bs, j):
    """তুলনার জন্য: superblock আর journal ছাড়া"""
    b = bytearray(im)
    b[1024:2048] = bytes(1024)
    for n in j.map:
        b[n * bs:n * bs + bs] = bytes(bs)
    return bytes(b)


def linux(im):
    open(W + "/l", "wb").write(im)
    r = sh("e2fsck -y -E journal_only %s/l" % W)
    return r, open(W + "/l", "rb").read()


stat = dict(replay=0, cut=0, refused=0, same=0, checked=0)
bad = 0


def fail(what, k, im, text=""):
    global bad
    bad += 1
    open("%s/bad%d" % (W, k), "wb").write(im)
    print("BAD", what, "ডিস্ক %s/bad%d" % (W, k), text[-900:], flush=True)


for k in range(N):
    disk, bs, j, want = build(k)
    if os.getenv("KEEP"):                               # QEMU-তে চালানোর ডিস্ক
        open("%s/keep%d_%d.img" % (W, k, bs), "wb").write(disk)
    r, ref = linux(disk)
    if body(ref, bs, j) != body(want, bs, j):
        fail("generator/e2fsck", k, disk, r[1])
        continue
    text, out = mount(disk, W + "/rlog")
    if "journal replayed" not in text or "repair" in text or body(out, bs, j) != body(ref, bs, j) or out[1024 + 96] & 4:
        fail("replay", k, disk, text)
        continue
    stat["replay"] += 1

    # বিদ্যুৎ কাটা: sync-এর আগের সব লেখা আছে, পরেরগুলোর যে কোনো অংশ
    log = readlog(W + "/rlog")
    for _ in range(4):
        cut = rnd.randrange(1, len(log) + 1)
        last = max([i for i in range(cut) if log[i][0] == 2 ** 64 - 1], default=-1)
        im = bytearray(disk)
        for i, (o, d) in enumerate(log[:cut]):
            if d and (i < last or rnd.random() < .5):
                im[o:o + len(d)] = d
        im[1024 + 58] = 1                               # পরের যাচাই ছাড়াই মিলতে হবে
        t2, o2 = mount(im)
        if "ok ops" not in t2 or body(o2, bs, j) != body(ref, bs, j):
            fail("cut %d" % cut, k, im, t2)
        stat["cut"] += 1

    # নষ্ট journal
    for _ in range(6):
        im = bytearray(disk)
        for _ in range(rnd.choice([1, 1, 3, 20])):
            q = rnd.choice(j.used + [0] * (len(j.used) // 8 + 1))
            o = j.map[q] * bs + (rnd.randrange(64) if rnd.random() < .7 else rnd.randrange(bs))
            im[o] = rnd.choice([0, 255, rnd.randrange(256)])
        text, out = mount(im)
        if "mount -" in text:
            if out != bytes(im) and "journal replayed" not in text:   # replay-র পরে superblock অচল হতে পারে (checksum ছাড়া)
                fail("refused but changed", k, im, text)
            stat["refused"] += 1
        elif "whole disk is checked" in text:
            open(W + "/c", "wb").write(out)
            e = sh("e2fsck -fn %s/c" % W)
            if e[0]:
                fail("checked", k, im, text + e[1])
            stat["checked"] += 1
        else:
            r, ref2 = linux(im)
            if body(out, bs, j) != body(ref2, bs, j) and "backup blocks" not in r[1]:   # e2fsck তখন group table-ও সারায়
                fail("differs from e2fsck", k, im, text + r[1])
            stat["same"] += 1
    if bad > 5:
        break
print("journal: replay e2fsck-এর মতো %(replay)d; মাঝে বিদ্যুৎ কাটা %(cut)d; নষ্ট journal: ফেরানো %(refused)d, "
      "e2fsck-এর মতো %(same)d, পুরো যাচাই %(checked)d" % stat, "; BAD %d" % bad)
sys.exit(1 if bad else 0)

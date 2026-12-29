#!/usr/bin/env python3
"""rozOS — ext2-এর বুটের যাচাই (ext2_check, পর্ব ১ + ৫) Linux-এর e2fsck দিয়ে মেলানো (ধাপ ৪১ড)

  python3 tools/fsfuzz/fsck.py [কতবার, ডিফল্ট 300] [seed]      (রিপোর মূল ডিরেক্টরি থেকে, হোস্টে; e2fsprogs লাগে)

ঠিক ext2 ইমেজে (১K আর ৪K block) সাধারণ ফাইলের inode, indirect block আর বিটম্যাপ নষ্ট করে আমাদের ড্রাইভার দিয়ে mount
করানো হয় (ASan-এ), তারপর তিনটা জিনিস দেখা হয়:
  ১. `e2fsck -fn` আর কিছু পায় না;
  ২. যে ফাইল নষ্ট করা হয়নি তার লেখা হুবহু আছে (একই block দুই ফাইলে গেলেও);
  ৩. আবার যাচাই চালালে আর কিছু বদলায় না।
না মিললে ইমেজ build/fsck/SEED/bad-*.img-এ থাকে। একটা দেখতে: FZ_LOUD=1 build/fsck/1/h ext2 build/fsck/1/bad-N.img r out.img"""
import hashlib, os, random, struct, subprocess, sys

N = int(sys.argv[1]) if len(sys.argv) > 1 else 300
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
W = "build/fsck/%d" % SEED                              # আলাদা seed একসাথে চালানো যায়
ENV = dict(os.environ, ASAN_OPTIONS="detect_leaks=1", UBSAN_OPTIONS="halt_on_error=1", FZ_TIMEOUT="20", FZ_LOUD="1")


def sh(cmd, ok=(0,)):
    p = subprocess.run(cmd, shell=isinstance(cmd, str), capture_output=True)
    if p.returncode not in ok:
        sys.exit("%s\n%s" % (cmd, (p.stdout + p.stderr).decode(errors="replace")))
    return p


class Img:
    def __init__(self, data):
        self.b = bytearray(data)
        s = self.b[1024:2048]
        self.inodes, self.blocks = struct.unpack_from("<II", s, 0)
        self.fdb, lbs = struct.unpack_from("<II", s, 20)
        self.bs = 1024 << lbs
        self.bpg, _, self.ipg = struct.unpack_from("<III", s, 32)
        self.isz = struct.unpack_from("<H", s, 88)[0]
        self.groups = (self.blocks - self.fdb + self.bpg - 1) // self.bpg

    def gd(self, g):
        return (self.fdb + 1) * self.bs + g * 32

    def ino(self, n):
        g, i = divmod(n - 1, self.ipg)
        return self.r32(self.gd(g) + 8) * self.bs + i * self.isz

    def r32(self, o):
        return struct.unpack_from("<I", self.b, o)[0]

    def w32(self, o, v):
        struct.pack_into("<I", self.b, o, v & 0xFFFFFFFF)

    def w16(self, o, v):
        struct.pack_into("<H", self.b, o, v & 0xFFFF)

    def slots(self, n):
        """ফাইলের সব block-পয়েন্টারের জায়গা: (কোথায়, স্তর)"""
        out, P = [], self.bs // 4

        def down(o, lv):
            v = self.r32(o)
            if v == 0 or v >= self.blocks:
                return
            out.append((o, lv))
            if lv:
                for i in range(P):
                    down(v * self.bs + i * 4, lv - 1)
        for k in range(15):
            down(self.ino(n) + 40 + k * 4, max(0, k - 11))
        return out


def files(im):
    """চলতি সাধারণ ফাইলের inode নম্বর"""
    out = []
    for n in range(12, im.inodes + 1):
        o = im.ino(n)
        mode, links = struct.unpack_from("<H", im.b, o)[0], struct.unpack_from("<H", im.b, o + 26)[0]
        if links and mode & 0xF000 == 0x8000 and im.r32(o + 4):
            out.append(n)
    return out


def content(im, n):
    """ফাইলের লেখার hash (ছিদ্র = শূন্য)"""
    size, P, h = im.r32(im.ino(n) + 4), im.bs // 4, hashlib.sha1()
    nb = (size + im.bs - 1) // im.bs

    def get(lb):
        if lb < 12:
            return im.r32(im.ino(n) + 40 + lb * 4)
        lb -= 12
        for lv in range(1, 4):
            if lb < P ** lv:
                v = im.r32(im.ino(n) + 40 + (11 + lv) * 4)
                for k in range(lv - 1, -1, -1):
                    if not v or v >= im.blocks:
                        return 0
                    v = im.r32(v * im.bs + (lb // P ** k) % P * 4)
                return v
            lb -= P ** lv
    for lb in range(nb):
        b = get(lb)
        d = im.b[b * im.bs:(b + 1) * im.bs] if b and b < im.blocks else bytes(im.bs)
        h.update(d[:size - lb * im.bs] if lb == nb - 1 else d)
    return h.hexdigest()


def damage(im, rnd, fl):
    """এলোমেলো কয়েকটা ক্ষতি; ফেরত (যে inode-এর নিজের লেখা বদলেছে, কী কী করা হলো)"""
    hurt, what = set(), []
    clean = {n: im.slots(n) for n in fl}                # মূল পয়েন্টার (ক্ষতির আগে)
    big = [n for n in fl if len(clean[n]) > 12]
    for _ in range(rnd.randint(1, 6)):
        k = rnd.choice(["leak", "unmark", "dup", "dupmeta", "range", "ind", "size", "blocks", "dtime", "ibm", "count",
                        "ibmzero", "dupind", "bigsize"])
        n = rnd.choice(big if rnd.random() < .6 else fl)
        o, sl = im.ino(n), clean[n]
        g = rnd.randrange(im.groups)
        if k in ("leak", "unmark"):
            bm = im.r32(im.gd(g)) * im.bs
            nb = min(im.bpg, im.blocks - im.fdb - g * im.bpg)
            a = rnd.randrange(nb)
            for i in range(a, min(nb, a + rnd.randint(1, 300))):
                if k == "leak":
                    im.b[bm + i // 8] |= 1 << i % 8
                else:
                    im.b[bm + i // 8] &= ~(1 << i % 8)
        elif k in ("dup", "dupind"):
            m = rnd.choice(fl)
            mine = [s for s in sl if s[1] == (0 if k == "dup" else 1)]
            other = [s for s in clean[m] if s[1] == 0]
            if not mine or not other or n == m:
                continue
            at = rnd.choice(mine)[0]
            v = im.r32(rnd.choice(other)[0])
            if v == 0 or v >= im.blocks:
                continue
            im.w32(at, v)
            hurt.add(n)
        elif k == "dupmeta":
            im.w32(rnd.choice(sl)[0], im.r32(im.gd(g) + rnd.choice([0, 4, 8])))
            hurt.add(n)
        elif k == "range":
            im.w32(rnd.choice(sl)[0], rnd.choice([im.blocks, 0xFFFFFFFF, im.blocks + rnd.randrange(1 << 20), 0x7FFFFFFF]))
            hurt.add(n)
        elif k == "ind":
            ind = [s for s in sl if s[1] and 0 < im.r32(s[0]) < im.blocks]
            if not ind or n in hurt:                    # আগেই বদলানো পয়েন্টার ধরে লিখলে অন্য ফাইল/metadata নষ্ট হতো
                continue
            v = im.r32(rnd.choice(ind)[0]) * im.bs
            if rnd.random() < .5:
                im.b[v:v + im.bs] = rnd.randbytes(im.bs)
            else:
                for _ in range(rnd.randint(1, 20)):
                    im.w32(v + 4 * rnd.randrange(im.bs // 4), rnd.getrandbits(32))
            hurt.add(n)
        elif k == "size":
            im.w32(o + 4, rnd.randrange(max(1, im.r32(o + 4))))
            hurt.add(n)
        elif k == "bigsize":
            im.w32(o + 108, rnd.choice([1, 0x7FFFFFFF, 0xFFFFFFFF]))
            hurt.add(n)
        elif k == "blocks":
            im.w32(o + 28, rnd.getrandbits(rnd.choice([4, 32])))
        elif k == "dtime":
            im.w32(o + 20, rnd.getrandbits(31))
        elif k == "ibm":
            gg, i = divmod(n - 1, im.ipg)
            im.b[im.r32(im.gd(gg) + 4) * im.bs + i // 8] &= ~(1 << i % 8)
        elif k == "ibmzero":
            at = im.r32(im.gd(g) + 4) * im.bs
            im.b[at:at + im.bs] = bytes(im.bs)
        elif k == "count":
            im.w16(im.gd(g) + 12 + 2 * rnd.randrange(3), rnd.getrandbits(16))
        what.append("%s(%d)" % (k, n))
    im.w16(1024 + 58, 0)                                # "clean" নয়
    return hurt, what


def build():
    os.makedirs(W, exist_ok=True)
    inc = subprocess.check_output(["gcc", "-print-file-name=include"], text=True).strip()
    sh("gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -fno-omit-frame-pointer -ffreestanding "
       "-fno-builtin -nostdinc -isystem %s -Ikernel/include -Ikernel -c kernel/fs/ext2.c -o %s/ext2.o" % (inc, W))
    open(W + "/stub.c", "w").write("const struct { int x; } fat_filesystem, exfat_filesystem, ntfs_filesystem;\n")
    sh("gcc -O1 -g -w -fsanitize=address,undefined tools/fsfuzz/shim.c %s/stub.c %s/ext2.o -o %s/h" % (W, W, W))


def seeds():
    t, rnd = W + "/tree", random.Random(5)
    sh("rm -rf %s; mkdir -p %s/d/sub %s/many" % (t, t, t))
    for i, n in enumerate([100, 5000, 60000, 300000, 300000, 700000, 5000000]):
        open("%s/f%d" % (t, i), "wb").write(rnd.randbytes(n))
        open("%s/d/sub/g%d" % (t, i), "wb").write(rnd.randbytes(n // 2 + 1))
    for i in range(60):
        open("%s/many/n%d" % (t, i), "wb").write(b"x" * i * 97)
    sh("ln -s f1 %s/short; ln -s %s %s/long" % (t, "l" * 90, t))
    out = []
    for bs, size, opt in ((1024, "24M", ""), (4096, "48M", "-g 4096"), (4096, "40M", "-O ^resize_inode,^sparse_super")):
        p = "%s/seed%d.img" % (W, len(out))
        sh("rm -f %s; mke2fs -q -t ext2 -b %d %s -d %s %s %s" % (p, bs, opt, t, p, size))
        out.append(open(p, "rb").read())
    return out


def run(path, out):
    p = subprocess.run([W + "/h", "ext2", path, "r", out], capture_output=True, env=ENV)
    return p.returncode, (p.stdout + p.stderr).decode(errors="replace")


def main():
    build()
    base = seeds()
    rnd, bad, tally = random.Random(SEED), 0, {}
    for it in range(N):
        im = Img(base[it % len(base)])
        fl = files(im)
        before = {n: content(im, n) for n in fl}
        hurt, what = damage(im, rnd, fl)
        src, o1, o2 = W + "/in.img", W + "/o1.img", W + "/o2.img"
        open(src, "wb").write(im.b)
        rc, log = run(src, o1)
        why = ""
        if rc:
            why = "crash/hang (%d)\n%s" % (rc, log[-1500:])
        else:
            e = subprocess.run(["e2fsck", "-fn", o1], capture_output=True)
            if e.returncode:
                why = "e2fsck %d\n%s" % (e.returncode, e.stdout.decode(errors="replace")[:1200])
            r = Img(open(o1, "rb").read())
            lost = [n for n in fl if n not in hurt and content(r, n) != before[n]]
            if lost:
                why += "\nঅক্ষত ফাইলের লেখা বদলেছে: %s" % lost
            r.w16(1024 + 58, 0)
            open(src, "wb").write(r.b)
            rc, log2 = run(src, o2)
            if "repaired" in log2 or "in 0 place(s), 0 block(s) marked in use, 0 block(s) freed" not in log2:
                why += "\nদ্বিতীয়বারেও বদল: " + log2[-600:]
        for w in what:
            tally[w.split("(")[0]] = tally.get(w.split("(")[0], 0) + 1
        if why:
            bad += 1
            open("%s/bad-%d.img" % (W, it), "wb").write(im.b)
            print("#%d %s\n%s\n%s" % (it, what, why, log[-700:]), flush=True)
            if bad >= 5:
                break
    print("fsck: %d ইমেজ, %d সমস্যা  %s" % (it + 1, bad, tally))
    sys.exit(bad != 0)


if __name__ == "__main__":
    main()

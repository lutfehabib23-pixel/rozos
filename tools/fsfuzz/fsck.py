#!/usr/bin/env python3
"""rozOS — ext2-এর বুটের যাচাই (ext2_check) Linux-এর e2fsck দিয়ে মেলানো (ধাপ ৪১ড; ফোল্ডার, link: ৪১ঢ)

  python3 tools/fsfuzz/fsck.py [কতবার, ডিফল্ট 300] [seed]      (রিপোর মূল ডিরেক্টরি থেকে, হোস্টে; e2fsprogs লাগে)

ঠিক ext2 ইমেজে (১K আর ৪K block) ফাইলের inode, indirect block, বিটম্যাপ, ফোল্ডারের এন্ট্রি আর link সংখ্যা নষ্ট করে আমাদের ড্রাইভার দিয়ে mount
করানো হয় (ASan-এ), তারপর তিনটা জিনিস দেখা হয়:
  ১. `e2fsck -fn` আর কিছু পায় না;
  ২. যে ফাইল নষ্ট করা হয়নি তার লেখা হুবহু আছে (একই block দুই ফাইলে গেলেও), আর যে ফোল্ডার নষ্ট করা হয়নি তার
     নামগুলোও আছে;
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


def dirs(im):
    """ফোল্ডারের inode → প্রতিটা block-এর এন্ট্রি [(কোথায়, inode, নাম)]"""
    out = {}
    for n in [2] + list(range(11, im.inodes + 1)):
        o = im.ino(n)
        if struct.unpack_from("<H", im.b, o)[0] & 0xF000 != 0x4000 or not struct.unpack_from("<H", im.b, o + 26)[0]:
            continue
        ents = []
        for so, lv in im.slots(n):
            if lv:
                continue
            at, pos = im.r32(so) * im.bs, 0
            while pos + 12 <= im.bs:
                ino, rl, nl = struct.unpack_from("<IHB", im.b, at + pos)
                if rl < 12:
                    break
                if ino:
                    ents.append((at + pos, ino, bytes(im.b[at + pos + 8:at + pos + 8 + nl])))
                pos += rl
        out[n] = ents
    return out


def damage_names(im, rnd, fl, ds):
    """পর্ব ২–৪-এর ক্ষতি; ফেরত (নষ্ট ফোল্ডার, নাম হারানো স্বাভাবিক এমন inode, মোছা inode, কী কী)"""
    hurt, moved, gone, what = set(), set(), set(), []
    dl = [d for d in ds if d != 11]
    for _ in range(rnd.randint(1, 5)):
        k = rnd.choice(["reclen", "badino", "type", "dot", "dotdot", "links", "zerolinks", "unname", "dirtwice", "junk",
                        "zeroblk", "nolf", "cycle", "namelen", "slash", "loselink", "samename"])
        d = rnd.choice(dl)
        names = [e for e in ds[d] if e[2] not in (b".", b"..")]
        sub = [e for e in names if e[1] in ds and e[1] != 11]
        e = rnd.choice(names) if names else None
        n = rnd.choice(fl)
        if k in ("links", "loselink"):
            im.w16(im.ino(n) + 26, rnd.randint(2, 9) if k == "links" else 1)
        elif k == "zerolinks":
            im.w16(im.ino(n) + 26, 0)
            gone.add(n)
        elif k == "nolf":
            for x in ds[2]:
                if x[2] == b"lost+found":
                    im.w32(x[0], 0)
            im.w16(im.ino(11) + 26, 0)
            moved.add(11)
        elif k in ("dot", "dotdot"):
            at = ds[d][0 if k == "dot" else 1][0]
            if rnd.random() < .5:
                im.w32(at, rnd.choice([0, 2, n, 0xFFFFFFFF]))
            else:
                im.b[at + rnd.randrange(4, 10)] = rnd.randrange(256)
            hurt.add(d)
        elif k in ("junk", "zeroblk"):
            at = ds[d][0][0]
            im.b[at:at + im.bs] = rnd.randbytes(im.bs) if k == "junk" else bytes(im.bs)
            hurt.add(d)
        elif k == "dirtwice":
            if not sub or not e or e[1] in ds:
                continue
            im.w32(e[0], sub[0][1])                     # একটা ফাইলের নামে এখন ফোল্ডার
            moved.update((e[1], sub[0][1]))
            hurt.add(d)
        elif k == "cycle":
            if not sub or not d != 2:
                continue
            x = [y for y in ds[sub[0][1]] if y[2] not in (b".", b"..")]
            if not x or x[0][1] in ds:
                continue
            im.w32(x[0][0], d)                          # ভেতরের ফোল্ডারে বাইরেরটার নাম, আর বাইরেরটার আসল নাম গেল
            for p in ds:
                for y in ds[p]:
                    if y[1] == d and y[2] not in (b".", b".."):
                        im.w32(y[0], 0)
                        hurt.add(p)
            moved.update((d, x[0][1], sub[0][1]))
            hurt.add(sub[0][1])
        elif e:
            hurt.add(d)
            moved.add(e[1])
            if k == "reclen":
                im.w16(e[0] + 4, rnd.choice([0, 7, 8, 0xFFFF, rnd.getrandbits(16)]))
            elif k == "badino":
                im.w32(e[0], rnd.choice([0xFFFFFFFF, im.inodes + 1, 1, 7, rnd.randrange(12, im.inodes)]))
            elif k == "type":
                im.b[e[0] + 7] = rnd.randrange(256)
            elif k == "unname":
                im.w32(e[0], 0)
            elif k == "namelen":
                im.b[e[0] + 6] = rnd.randrange(256)
            elif k == "samename":
                o = [x for x in names if len(x[2]) == len(e[2]) and x[1] != e[1]]
                if o:
                    x = rnd.choice(o)
                    moved.add(x[1])
                    im.b[e[0] + 8:e[0] + 8 + len(e[2])] = x[2]
            elif k == "slash":
                im.b[e[0] + 8] = rnd.choice(b"/\0")
        what.append("%s(%d)" % (k, d))
    return hurt, moved, gone, what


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
    sh("gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -ffreestanding -fno-builtin -nostdinc "
       "-isystem %s -Ikernel/include -Ikernel -c kernel/fs/journal.c -o %s/journal.o" % (inc, W))   # ধাপ ৪১ণ
    open(W + "/stub.c", "w").write("const struct { int x; } fat_filesystem, exfat_filesystem, ntfs_filesystem;\n")
    sh("gcc -O1 -g -w -fsanitize=address,undefined tools/fsfuzz/shim.c %s/stub.c %s/ext2.o %s/journal.o -o %s/h" % (W, W, W, W))


def seeds():
    t, rnd = W + "/tree", random.Random(5)
    sh("rm -rf %s; mkdir -p %s/d/sub %s/many" % (t, t, t))
    for i, n in enumerate([100, 5000, 60000, 300000, 300000, 700000, 5000000]):
        open("%s/f%d" % (t, i), "wb").write(rnd.randbytes(n))
        open("%s/d/sub/g%d" % (t, i), "wb").write(rnd.randbytes(n // 2 + 1))
    for i in range(60):
        open("%s/many/n%d" % (t, i), "wb").write(b"x" * i * 97)
    for i in range(150):                                # একাধিক block-এর ফোল্ডার
        open("%s/many/a file with a rather long name number %d" % (t, i), "wb").write(b"y" * (i % 7))
    sh("ln %s/f2 %s/d/hard; mkdir -p %s/d/sub/deep/er; cp %s/f1 %s/d/sub/deep/er/z" % (t, t, t, t, t))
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
        ds, hurt, what, dhurt, moved, gone = dirs(im), set(), [], set(), set(), set()
        if it % 4:                                      # ৪-এ ৩ বার ফোল্ডারের ক্ষতি, অর্ধেক সময়ে block-এর সাথে একসাথে
            dhurt, moved, gone, what = damage_names(im, rnd, fl, ds)
        if it % 2 == 0:
            hurt, w2 = damage(im, rnd, fl)
            what += w2
        im.w16(1024 + 58, 0)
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
            lost = [n for n in fl if n not in hurt | gone and content(r, n) != before[n]]
            if lost:
                why += "\nঅক্ষত ফাইলের লেখা বদলেছে: %s" % lost
            left = dirs(r)
            for d in ds:
                if d in dhurt | moved or d == 11:
                    continue
                now = {(x[1], x[2]) for x in left.get(d, [])}
                miss = [x[1:] for x in ds[d] if x[1:] not in now and x[1] not in moved | gone and x[2] != b".."]
                if miss:
                    why += "\nঅক্ষত ফোল্ডার %d-র নাম গেছে: %s" % (d, miss[:5])
            r.w16(1024 + 58, 0)
            open(src, "wb").write(r.b)
            rc, log2 = run(src, o2)
            if "repaired" in log2 or "folders:" in log2 or "in 0 place(s), 0 block(s) marked in use, 0 block(s) freed" not in log2:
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

#!/usr/bin/env python3
"""rozOS — journal-এ লেখা (ধাপ ৪১থ): কাজের মাঝে যে কোনো জায়গায় বিদ্যুৎ কাটা

    python3 tools/fsfuzz/jcrash.py [কতগুলো ডিস্ক] [seed] [add]

ext3 ডিস্কে মেশানো কাজ (তৈরি, লেখা, মোছা, rename, link, ফোল্ডার, খোলা অবস্থায় মোছা), মাঝে মাঝে fs_sync; commit-এর I/O চলার সময়ও
কাজ চলে (block_sync-এর ভেতর থেকে, যখন vfs_lock ছাড়া)। ডিস্কের প্রতিটা লেখা আর FLUSH-এর তালিকা থেকে "এই মুহূর্তে বিদ্যুৎ
গেল" চেহারা বানানো হয়: শেষ FLUSH-এর আগের সব লেখা আছে, পরেরগুলোর প্রতিটা 4K যে কোনো পুরোনো অবস্থায়। তারপর:
  ১. e2fsck-এর replay-র পরে (আর orphan মুক্ত করার পরে) কোনো ভুল নেই
  ২. rozOS mount করে, পুরো fsck ছাড়াই, আর তার পরে e2fsck -fn পরিষ্কার
  ৩. fs_sync-এর আগে লেখা ফাইল, পরে না ছুঁলে, হুবহু আছে
add (ধাপ ৪১ধ): ext2 ডিস্ক থেকে শুরু, কাজ চলতে চলতে journal যোগ, সরানো, আবার যোগ। journal চালু থাকা সময়ের কাটায় ওপরের
সব নিয়ম; বাকি সময়ে (ext2) rozOS-এর নিজের যাচাইয়ের পরে e2fsck -fn পরিষ্কার।
দরকার: gcc, e2fsprogs।"""
import os, random, re, struct, subprocess, sys

N = int(sys.argv[1]) if len(sys.argv) > 1 else 8
SEED = int(sys.argv[2]) if len(sys.argv) > 2 else 1
ADD = "add" in sys.argv[3:]
CUTS = int(os.getenv("CUTS", "12"))
os.chdir(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))))
W = "build/jcrash/%d%s" % (SEED, "add" if ADD else "")
os.makedirs(W, exist_ok=True)
rnd = random.Random(SEED)
END = 2 ** 64 - 1


def sh(c):
    p = subprocess.run(c, shell=True, capture_output=True, text=True, errors="replace")
    return p.returncode, p.stdout + p.stderr


def once(s, a, b):
    assert s.count(a) == 1, a
    return s.replace(a, b)


src = open("tools/fsfuzz/shim.c").read()
src = once(src, "static uint8_t *img;", r'''static FILE *wl; static void lg(uint64_t o, uint64_t n, const void *b) { uint64_t h[2] = {o, n};
if (wl) { fwrite(h, 16, 1, wl); fwrite(b, n, 1, wl); } }
static int work_live, in_io, syncs, fail_at, failed; static void some_work(int n); static int lock_depth;
static int (*sl)(struct vnode *, const char *, const char *), (*hl)(struct vnode *, const char *, struct vnode *);
int fs_sync(struct block_device *); int ext2_journal_add(struct block_device *); int ext2_journal_remove(struct block_device *);
static uint8_t *img;''')
src = once(src, "static FILE *wl;", "struct vnode; struct block_device; static FILE *wl;")
src = once(src, "memcpy(img + off, buf, len); return 0; }", "if (failed) return -5; memcpy(img + off, buf, len); lg(off, len, buf); return 0; }")
src = once(src, "int block_sync(struct block_device *d) { (void)d; return 0; }", r'''int block_sync(struct block_device *d) { (void)d;
    if (work_live) { syncs++; if (fail_at && syncs == fail_at) failed = 1; if (failed) return -5; }
    if (work_live && !lock_depth && !in_io) { in_io = 1; some_work(rand() % 6); in_io = 0; }   /* commit চলছে, অন্যরা কাজ করছে */
    lg(~0ull, 0, ""); return 0; }''')
src = once(src, "\nstatic int lock_depth;\n", "\n")
src = once(src, "{ return block_write_bytes(d, off, buf, len); }", "{ (void)d; if (off > img_size || len > img_size - off) return -22; if (failed) return -5; memcpy(img + off, buf, len); lg(off | 1ull << 62, len, buf); return 0; }")
src = once(src, "static int dev_flush(struct block_device *d) { (void)d; return 0; }", r'''static int dev_flush(struct block_device *d) { (void)d;
    if (work_live) { syncs++; if (fail_at && syncs == fail_at) failed = 1; if (failed) return -5; }
    if (work_live && !lock_depth && !in_io) { in_io = 1; some_work(rand() % 6); in_io = 0; }
    lg(~0ull - 3, 0, ""); return 0; }''')
src = once(src, "void vfs_link_ops(const void *o, void *a, void *b) { (void)o; (void)a; (void)b; }",
           "void vfs_link_ops(const void *o, void *a, void *b) { (void)o; sl = a; hl = b; }")
src = once(src, "static void on_alarm", r'''
/* প্রতিটা ফাইলের বিষয়বস্তু = মনে রাখা ছাপ; fs_sync-এর পরে তালিকাটা log-এ (off = END-1) */
#define NF 24
static struct vnode *dd[8]; static int nd = 1, opn; static struct vnode *held[4]; static uint8_t big[300000];
static struct { int on, d, name, seed; uint32_t len; } fi[NF * 8];
static uint8_t pat(int seed, uint32_t i) { return (uint8_t)(seed * 31 + i * 7 + (i >> 8) * 13); }
static void body(int i) { uint32_t k; for (k = 0; k < fi[i].len; k++) big[k] = pat(fi[i].seed, k); }
static void nm(char *b, int k) { sprintf(b, "file-with-a-name-%d", k); }
static void some_work(int n)
{
    static int seed = 1;
    lock_depth++;
    while (n-- > 0) {
        char a[64], b[64], t[200]; int q = rand() % 16, x = rand() % nd, y = rand() % nd, k = rand() % NF, m = rand() % NF, r;
        int i = x * NF + k, j = y * NF + m; struct vnode *v = NULL, *D = dd[x], *E = dd[y], *z = NULL;
        nm(a, k); nm(b, m); opn++; { int tt[2] = { i, j }; lg(~0ull - 2, 8, tt); }
        if (q < 7) {                            /* নতুন করে পুরো লেখা (টুকরো করে) */
            if (D->ops->create(D, a, 1, &v) < 0 && D->ops->lookup(D, a, &v) < 0) continue;
            if (v->type != 1 || v->nlink != 1) { vnode_unref(v); continue; }
            fi[i].on = 0; v->ops->truncate(v, 0);
            fi[i].seed = seed++; fi[i].len = rand() % 5 ? rand() % 30000 : rand() % 300000; body(i);
            { uint32_t o = 0; r = 0; while (o < fi[i].len) { uint32_t c = 1 + rand() % 70000; int64_t w; if (c > fi[i].len - o) c = fi[i].len - o; w = v->ops->write(v, o, big + o, c); if (w <= 0) { r = 1; break; } o += w; } }
            fi[i].on = !r; fi[i].d = x; fi[i].name = k; vnode_unref(v);
        } else if (q < 9) { if (D->ops->unlink(D, a) == 0) fi[i].on = 0; }
        else if (q < 11) { r = D->ops->lookup(E, b, &z); if (z) vnode_unref(z); z = NULL;
            if (i != j && D->ops->rename(D, a, E, b) == 0) { int s = fi[i].on; fi[j] = fi[i]; fi[j].d = y; fi[j].name = m; fi[j].on = s; fi[i].on = 0; } }
        else if (q == 11) { if (D->ops->lookup(D, a, &v) == 0) { if (v->type == 1 && v->nlink == 1) { uint32_t l = rand() % 20000; if (v->ops->truncate(v, l) == 0) { if (l <= fi[i].len) fi[i].len = l; else fi[i].on = 0; } } vnode_unref(v); } }
        else if (q == 12) { int s = rand() % 4;  /* খোলা রেখে মোছা, পরে বন্ধ */
            if (held[s]) { vnode_unref(held[s]); held[s] = NULL; }
            else if (D->ops->lookup(D, a, &v) == 0) { held[s] = v; if (D->ops->unlink(D, a) == 0) fi[i].on = 0; if (v->type == 1) v->ops->write(v, rand() % 50000, big, 9000); } }
        else if (q == 13) { sprintf(t, "l%d", rand() % 30); if (rand() % 2) sl(D, t, "short"); else { char u[200]; memset(u, 't', 150); u[150] = 0; sl(D, t, u); } }
        else if (q == 14) { sprintf(t, "h%d", rand() % 10); if (D->ops->lookup(D, a, &v) == 0) { if (D->ops->lookup(D, t, &z) == 0) vnode_unref(z); else if (v->type == 1 && hl(D, t, v) == 0) fi[i].on = 0; vnode_unref(v); } else D->ops->unlink(D, t); }
        else { sprintf(t, "dir%d", rand() % 12); if (nd < 8 && D->ops->create(D, t, 2, &v) == 0) dd[nd++] = v; else if (D->ops->create(D, "tmpdir", 2, &v) == 0) vnode_unref(v); else if (rand() % 2) D->ops->rename(D, "tmpdir", E, "tmpdir2"); else { D->ops->unlink(D, "tmpdir"); E->ops->unlink(E, "tmpdir2"); } }
    }
    lock_depth--;
}
static void on_alarm''')
src = once(src, '    r = fs->mount("fz", &root);\n', '    if (getenv("LOG")) wl = fopen(getenv("LOG"), "wb");\n    r = fs->mount("fz", &root);\n')
src = once(src, "    walk(root, 0, write);\n", r'''
    if (getenv("WORK")) {
        int n = atoi(getenv("OPS")); static struct { int on, d, name, seed; uint32_t len; } sv[NF * 8];
        srand(atoi(getenv("WORK"))); dd[0] = root; root->refcount++; work_live = 1;
        fail_at = getenv("FAIL") ? atoi(getenv("FAIL")) : 0;
        while (opn < n) {
            some_work(1 + rand() % 25);
            if (getenv("ADD") && rand() % 6 == 0) {
                static int on; int r; char c = !on;
                if (on) lg(~0ull - 4, 1, &c);
                r = on ? ext2_journal_remove(&dev) : ext2_journal_add(&dev);
                printf("%s %d\n", on ? "remove" : "add", r);
                if (r == 0) { on = !on; if (on) lg(~0ull - 4, 1, &c); } else if (on && !getenv("OOM")) return 9;
            }
            if (rand() % 3 == 0) {
                memcpy(sv, fi, sizeof sv);
                if (fs_sync(rand() % 2 ? &dev : NULL) == 0 && !failed) { int i; for (i = 0; i < NF * 8; i++) if (memcmp(&sv[i], &fi[i], sizeof fi[0])) sv[i].on = 0;
                    lg(~0ull - 1, sizeof sv, sv); }
            }
        }
        if (failed) { struct vnode *v; int r = root->ops->create(root, "after-error", 1, &v); printf("after error: create %d\n", r); }
        if (getenv("STOP")) { int i; work_live = 0; for (i = 0; i < 4; i++) if (held[i]) vnode_unref(held[i]);
            for (i = 0; i < nd; i++) vnode_unref(dd[i]); r = fs->umount(root); printf("umount %d\n", r); }
        fclose(wl); printf("work ok %d\n", opn); return 0;
    }
    if (getenv("CHECK")) {                      /* fs_sync-এর তালিকা: ফোল্ডার নম্বর → inode বদলাতে পারে না, তাই পুরো গাছে খোঁজা */
        int i, bad = 0, seen = 0; static uint8_t rb[300000]; f = fopen(getenv("CHECK"), "rb");
        if (fread(fi, 1, sizeof fi, f) != sizeof fi) return 9;
        fclose(f);
        for (i = 0; i < NF * 8; i++) if (fi[i].on) { struct vnode *st[64], *v = NULL; int sp = 0, ok = 0; char a[64]; nm(a, fi[i].name); body(i); st[sp++] = root; root->refcount++;
            while (sp) { struct vnode *D = st[--sp]; struct vfs_dirent e; int k; if (!ok && D->ops->lookup(D, a, &v) == 0) { if (v->size == fi[i].len && (fi[i].len == 0 || (v->ops->read(v, 0, rb, fi[i].len) == fi[i].len && !memcmp(rb, big, fi[i].len)))) ok = 1; vnode_unref(v); }
                for (k = 0; !ok && k < 400 && D->ops->readdir(D, k, &e) > 0; k++) if (e.type == 2 && sp < 63 && D->ops->lookup(D, e.name, &v) == 0) st[sp++] = v;
                vnode_unref(D); }
            seen++; if (!ok) { bad++; printf("LOST name %d dir %d len %u\n", fi[i].name, fi[i].d, fi[i].len); } }
        printf("files %d lost %d\n", seen, bad);
    } else walk(root, 0, write);
    if (fs->umount && argc > 4) printf("umount %d\n", fs->umount(root));
''')
open(W + "/s.c", "w").write(src)
open(W + "/stub.c", "w").write("const struct{int x;}fat_filesystem,exfat_filesystem,ntfs_filesystem;")
inc = sh("gcc -print-file-name=include")[1].strip()
for f in ("ext2", "journal"):
    r = sh("gcc -O1 -g -w -fsanitize=address,undefined -fno-sanitize=alignment -ffreestanding -fno-builtin -nostdinc "
           "-isystem %s -Ikernel/include -Ikernel -c kernel/fs/%s.c -o %s/%s.o" % (inc, f, W, f))
    assert r[0] == 0, r[1]
src = src.replace("return n > (256u << 20) ? NULL :", "return n > (256u << 20) || (oom && rand() % oom == 0) ? NULL :")
src = once(src, "static int work_live,", "static int oom, work_live,")
src = once(src, "        while (opn < n) {", "        while (opn < n) { if (getenv(\"OOM\") && opn > n / 3) oom = 200;")
src = once(src, 'if (getenv("STOP")) { int i;', 'oom = 0; if (getenv("STOP")) { int i;')
open(W + "/s.c", "w").write(src)
r = sh("gcc -O1 -g -w -fsanitize=address,undefined %s/s.c %s/stub.c %s/ext2.o %s/journal.o -o %s/h" % (W, W, W, W, W))
assert r[0] == 0, r[1]
ENV = "ASAN_OPTIONS=detect_leaks=0 FZ_LOUD=1 FZ_TIMEOUT=40 "


def readlog(p):
    b = open(p, "rb").read()
    out, i = [], 0
    while i < len(b):
        o, n = struct.unpack_from("<QQ", b, i)
        out.append((o, b[i + 16:i + 16 + n]))
        i += 16 + n
    return out


stat = dict(adds=0, removes=0, cuts=0, replays=0, files=0, orphans=0, fails=0)
bad = 0


def fail(what, k, im, text):
    global bad
    bad += 1
    if im:
        open("%s/bad%d" % (W, bad), "wb").write(im)
    print("BAD", what, "disk", k, "->", "%s/bad%d" % (W, bad), text[-1800:], flush=True)


OK = re.compile(r"^(e2fsck |Pass \d|\S+: recovering journal|\S*: ?Clearing orphaned inode|Clearing orphaned inode|Truncating orphaned|"
                r"Setting free (blocks|inodes) count|\S+: \d+/\d+ files|\S+: \*+ FILE SYSTEM WAS MODIFIED|\s*$)")

for k in range(N):
    bs = [1024, 4096, 2048][k % 3]
    size = {1024: 10, 2048: 12, 4096: 14}[bs] if k % 2 else 26
    sh("rm -f %s/i" % W)
    if ADD:
        size += 14
        r = sh("mke2fs -q -t ext2 -b %d %s/i %dM" % (bs, W, size))
    else:
        r = sh("mke2fs -q -t ext3 -b %d -J size=%d %s/i %dM" % (bs, bs // 1024, W, size))
    assert r[0] == 0, r[1]
    base = open(W + "/i", "rb").read()
    fl = "FAIL=%d " % rnd.randrange(3, 90) if k % 5 == 4 and not ADD else ""
    fl2 = "ADD=1 " if ADD else ""
    r = sh("%s%sSTOP=1 WORK=%d OPS=%d %sLOG=%s/log %s/h ext2 %s/i w" % (ENV, fl2, SEED * 1000 + k, rnd.choice([150, 600]), fl, W, W, W))
    if ADD:
        stat["adds"] += r[1].count("\nadd 0")
        stat["removes"] += r[1].count("\nremove 0")
    if "work ok" not in r[1] or "journal on" not in r[1] and not ADD or "umount 0" not in r[1]:
        fail("work", k, None, r[1])
        continue
    if fl:
        stat["fails"] += 1
        if "after error: create -30" not in r[1] and "after error" in r[1]:
            fail("not read-only after an error", k, None, r[1])
    # মেমোরি কম: শুধু crash/আটকে যাওয়া নেই কিনা (মাঝপথে থামা কাজ ext2-র পুরোনো পথেও হিসাব মেলায় না)
    r = sh("%s%sOOM=1 STOP=1 WORK=%d OPS=300 LOG=/dev/null %s/h ext2 %s/i w" % (ENV, fl2, SEED * 1000 + k, W, W))
    if "work ok" not in r[1] or "umount 0" not in r[1]:
        fail("no memory", k, None, r[1])
    log = readlog(W + "/log")
    cuts = [len(log)] + [rnd.randrange(1, len(log)) for _ in range(CUTS)]
    for cut in cuts:
        if cut == len(log) or rnd.random() < .5:        # শেষ FLUSH-এর ঠিক আগে-পরেও (commit block-এর জায়গা)
            pass
        else:
            f = [i for i, (o, d) in enumerate(log) if o in (END, END - 3)]
            cut = min(len(log), max(1, rnd.choice(f) + rnd.randrange(-3, 3)))
        last = max([i for i in range(cut) if log[i][0] == END], default=-1)
        # শুধু ডিস্কের FLUSH (END - 3): তার আগের সরাসরি লেখাগুলো (বিট ৬২) পাকা, cache-এর লেখা নয়
        lastf = max([i for i in range(cut) if log[i][0] == END - 3], default=-1)
        im, marks, lim, strict = bytearray(base), None, {}, not ADD
        for i, (o, d) in enumerate(log[:cut]):
            if o == END:
                continue
            if o == END - 1:
                marks = bytearray(d)
                continue
            if o == END - 2:                            # sync-এর পরে ছোঁয়া ফাইল মেলানো হয় না
                for x in struct.unpack("<ii", d):
                    if marks:
                        struct.pack_into("<i", marks, x * 20, 0)
                continue
            if o == END - 4:                            # journal চালু/বন্ধ; ext2-র সময়ের fs_sync কিছু কথা দেয় না
                strict, marks = bool(d[0]), None
                continue
            if o == END - 3:
                continue
            direct, o = o >> 62, o & (1 << 62) - 1
            if i < last or direct and i < lastf:
                im[o:o + len(d)] = d
                continue
            for a in range(o // 4096, (o + len(d) - 1) // 4096 + 1):
                if a not in lim:
                    lim[a] = rnd.choice([0, 0, 10 ** 9, 10 ** 9, rnd.randrange(last, cut + 1)])
                if i < lim[a]:
                    s, e = max(o, a * 4096), min(o + len(d), a * 4096 + 4096)
                    im[s:e] = d[s - o:e - o]
        stat["cuts"] += 1
        open(W + "/l", "wb").write(im)
        r = sh("e2fsck -fy %s/l" % W)
        odd = [x for x in r[1].splitlines() if not OK.match(x)]
        if odd and strict:
            fail("e2fsck", (k, cut, last), im, "\n".join(odd[:12]))
        stat["orphans"] += r[1].count("rphaned inode")
        open(W + "/c", "wb").write(im)
        if not strict:
            marks = None
        if marks:
            open(W + "/marks", "wb").write(marks)
        r = sh("%s %s %s/h ext2 %s/c r %s/o" % (ENV, "CHECK=%s/marks" % W if marks else "", W, W, W))
        lost = re.search(r"files (\d+) lost (\d+)", r[1])
        if r[0] or "umount 0" not in r[1] or "checking the filesystem" in r[1] and not fl and strict:
            fail("mount", (k, cut, last), im, r[1])
            continue
        stat["replays"] += "journal replayed" in r[1]
        if lost:
            stat["files"] += int(lost[1])
            if int(lost[2]):
                fail("synced file lost", (k, cut, last), im, r[1])
        e = sh("e2fsck -fn %s/o" % W)
        if e[0]:
            fail("after mount", (k, cut, last), im, r[1] + e[1])
        if bad > 5:
            break
    if bad > 5:
        break
print("jcrash: %(cuts)d বার বিদ্যুৎ কাটা, %(replays)d replay, %(orphans)d orphan, %(files)d sync করা ফাইল মেলানো, "
      "%(fails)d ডিস্কে মাঝপথে লেখা ব্যর্থ, journal যোগ %(adds)d সরানো %(removes)d" % stat, "; BAD %d" % bad)
sys.exit(1 if bad else 0)

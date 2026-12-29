/* rozOS — ext3-এর journal পড়া: বিদ্যুৎ যাওয়ার পরে replay (ধাপ ৪১ণ)
 *
 * journal একটা সাধারণ ফাইলের (inode 8) block-এ, বিন্যাস Linux-এর JBD2 (সব সংখ্যা big-endian):
 *   [superblock][transaction][transaction]...   শেষে পৌঁছালে আবার প্রথম log block থেকে
 *   transaction = descriptor (কোন block কোথায় যাবে) + সেই block-গুলোর কপি + ... + commit
 *                 revoke block: "এই ঠিকানাগুলোর এর আগের কপি আর বসিও না" (block মুক্ত হয়ে অন্য কাজে গেছে)
 * commit block না থাকলে transaction-টা অসমাপ্ত — বাদ; সেটার কিছুই আসল জায়গায় যায়নি।
 *
 * তিনবার পড়া: (১) scan — কোথায় শেষ, সব ঠিকানা ঠিক কিনা; (২) revoke-এর তালিকা; (৩) আসল জায়গায় লেখা।
 * ১-এ ভুল পেলে ডিস্কে কিছু লেখা হয় না। ৩-এর মাঝে বিদ্যুৎ গেলে চিহ্ন থেকে যায়, পরের বার আবার — একই ফল।
 * checksum (csum_v2/v3) থাকলে দেখা হয়; মাঝের transaction-এ না মিললে সেখানেই থামা আর পুরো fsck (ফেরত 1)।
 * checksum ছাড়া journal-এ (ext3-এর সাধারণ রূপ) ভেতরের ডেটা বদলে গেলে ধরার উপায় নেই; পুরোনো csum v1 (compat) দেখা হয় না।
 * নেই: আলাদা ডিস্কের journal, fast commit, async commit — এগুলোয় -EINVAL। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/journal.h>
#include <rozos/block.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/timer.h>

#define JMAGIC          0xC03B3998u
#define JB_DESC         1
#define JB_COMMIT       2
#define JB_SUPER1       3
#define JB_SUPER2       4
#define JB_REVOKE       5

#define JI_REVOKE       0x01
#define JI_64BIT        0x02
#define JI_CSUM_V2      0x08
#define JI_CSUM_V3      0x10

#define JT_ESCAPE       1                               /* block-টা JMAGIC দিয়ে শুরু ছিল, journal-এ সেখানে শূন্য */
#define JT_SAME_UUID    2
#define JT_LAST         8

#define JMIN_BLOCKS     1024u                           /* Linux-এর সবচেয়ে ছোট journal */
#define JMAX_BLOCKS     (1u << 22)

struct journal {
    struct block_device *dev;
    uint32_t bs, fs_blocks, first_block;                /* first_block = ফাইলসিস্টেমের প্রথম block (১K-এ 1) */
    uint32_t *map;                                      /* journal-এর block → ডিস্কের block */
    uint32_t nmap;
    uint8_t *own;                                       /* journal-এর নিজের block (map_lo থেকে বিট) — এর ওপর replay নয় */
    uint32_t map_lo, map_hi;
    uint8_t *jsb, *buf, *data;                          /* journal superblock; descriptor; ডেটা */
    uint32_t maxlen, first, incompat, seed;
    int      v2, v3;
    /* revoke: (block, শেষ seq) hash */
    uint32_t *rblk, *rseq;
    uint32_t rslots;
    uint64_t nrevoke;
    uint64_t written, skipped;
};

enum { J_SCAN, J_REVOKE, J_REPLAY };

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint32_t crc32c(uint32_t crc, const uint8_t *p, size_t n)
{
    static uint32_t table[256];                         /* vfs_lock-এর ভেতরে (mount), একবার ভরা */
    if (!table[1]) {
        uint32_t i, k;
        for (i = 0; i < 256; i++) {
            uint32_t v = i;
            for (k = 0; k < 8; k++) v = (v >> 1) ^ ((v & 1) ? 0x82F63B78u : 0);
            table[i] = v;
        }
    }
    while (n--) crc = (crc >> 8) ^ table[(uint8_t)(crc ^ *p++)];
    return crc;
}

/* at-এর ৪ বাইট শূন্য ধরে পুরো block-এর checksum */
static uint32_t csum_block(const struct journal *j, const uint8_t *b, uint32_t at)
{
    static const uint8_t zero[4];
    uint32_t c = crc32c(j->seed, b, at);
    c = crc32c(c, zero, 4);
    return crc32c(c, b + at + 4, j->bs - at - 4);
}

static int jread(struct journal *j, uint32_t jb, uint8_t *buf)
{
    if (jb >= j->nmap) return -EIO;
    return block_read_bytes(j->dev, (uint64_t)j->map[jb] * j->bs, buf, j->bs) < 0 ? -EIO : 0;
}

/* journal ফাইলের block-এর তালিকা (inode-এর ১৫টা পয়েন্টার থেকে); ছিদ্র বা বাইরের নম্বর = ভুল */
static int map_tree(struct journal *j, uint32_t blk, int level, uint32_t want)
{
    uint8_t *b;
    uint32_t i;
    int err = 0;
    if (j->nmap >= want) return 0;
    if (blk <= j->first_block || blk >= j->fs_blocks) return -EINVAL;
    if (level == 0) {
        j->map[j->nmap++] = blk;
        if (blk < j->map_lo) j->map_lo = blk;
        if (blk > j->map_hi) j->map_hi = blk;
        return 0;
    }
    if (!(b = (uint8_t *)kmalloc(j->bs))) return -ENOMEM;
    if (block_read_bytes(j->dev, (uint64_t)blk * j->bs, b, j->bs) < 0) err = -EIO;
    for (i = 0; !err && i < j->bs / 4 && j->nmap < want; i++) err = map_tree(j, le32(b + i * 4), level - 1, want);
    kfree(b);
    return err;
}

static int in_journal(const struct journal *j, uint32_t blk)
{
    uint32_t r = blk - j->map_lo;
    return blk >= j->map_lo && blk <= j->map_hi && (j->own[r >> 3] & (1u << (r & 7)));
}

/* ---------- revoke-এর তালিকা ---------- */

static uint32_t revoke_slot(const struct journal *j, uint32_t blk)
{
    uint32_t i = (blk * 2654435761u) & (j->rslots - 1);
    while (j->rblk[i] && j->rblk[i] != blk + 1) i = (i + 1) & (j->rslots - 1);   /* +1: 0 = খালি ঘর */
    return i;
}

static int revoked(const struct journal *j, uint32_t blk, uint32_t seq)
{
    uint32_t i;
    if (!j->rslots) return 0;
    i = revoke_slot(j, blk);
    return j->rblk[i] && (int32_t)(seq - j->rseq[i]) <= 0;
}

/* একটা revoke block (j->buf-এ)। scan: শুধু গোনা আর মাপ যাচাই */
static int do_revoke(struct journal *j, int pass, uint32_t seq)
{
    uint32_t used = be32(j->buf + 12), rec = (j->incompat & JI_64BIT) ? 8 : 4, at;
    uint32_t room = j->bs - (j->v2 || j->v3 ? 4 : 0);
    if (used < 16 || used > room) return -EINVAL;
    for (at = 16; at + rec <= used; at += rec) {
        uint32_t hi = rec == 8 ? be32(j->buf + at) : 0, blk = be32(j->buf + at + rec - 4), i;
        if (pass == J_SCAN) {
            j->nrevoke++;
            continue;
        }
        if (hi || blk >= j->fs_blocks) continue;        /* ফাইলসিস্টেমের বাইরে: কোনো কপির সাথে মিলবে না */
        i = revoke_slot(j, blk);
        if (!j->rblk[i] || (int32_t)(seq - j->rseq[i]) > 0) j->rseq[i] = seq;
        j->rblk[i] = blk + 1;
    }
    return 0;
}

/* ---------- একটা descriptor ও তার block-গুলো ---------- */

/* *pos = descriptor-এর পরের log block, শেষে তার পরেরটা। ফেরত: 0, -EINVAL (ঠিকানা ভুল), -EIO, 1 = checksum মেলেনি */
static int do_desc(struct journal *j, int pass, uint32_t seq, uint32_t *pos, uint32_t *left)
{
    uint32_t tag = j->v3 ? 16 : ((j->incompat & JI_64BIT) ? 12 : 8) + (j->v2 ? 2 : 0);
    uint32_t room = j->bs - (j->v2 || j->v3 ? 4 : 0), at = 12;
    int bad = 0;
    while (at + tag <= room) {
        const uint8_t *t = j->buf + at;
        uint32_t blk = be32(t), flags, hi = 0;
        if (j->v3) {
            flags = be32(t + 4);
            hi = be32(t + 8);
        } else {
            flags = ((uint32_t)t[6] << 8) | t[7];
            if (j->incompat & JI_64BIT) hi = be32(t + 8);
        }
        if (*left == 0) return -EINVAL;                 /* journal-এর চেয়ে লম্বা — আবর্জনা */
        (*left)--;
        if (pass == J_SCAN) {
            if (hi || blk >= j->fs_blocks || blk < j->first_block || in_journal(j, blk)) bad = 1;
            if (j->v2 || j->v3) {
                uint8_t s[4];
                uint32_t c;
                if (jread(j, *pos, j->data) < 0) return -EIO;
                put_be32(s, seq);
                c = crc32c(crc32c(j->seed, s, 4), j->data, j->bs);
                if (j->v3 ? c != be32(t + 12) : (c & 0xFFFF) != (((uint32_t)t[4] << 8) | t[5])) return 1;
            }
        } else if (pass == J_REPLAY) {
            if (revoked(j, blk, seq)) {
                j->skipped++;
            } else {
                if (jread(j, *pos, j->data) < 0) return -EIO;
                if (flags & JT_ESCAPE) put_be32(j->data, JMAGIC);
                if (block_write_bytes(j->dev, (uint64_t)blk * j->bs, j->data, j->bs) < 0) return -EIO;
                j->written++;
            }
        }
        if (++*pos >= j->maxlen) *pos = j->first;
        at += tag;
        if (!(flags & JT_SAME_UUID)) at += 16;
        if (flags & JT_LAST) break;
    }
    return bad ? -EINVAL : 0;
}

/* পুরো log একবার। scan: *end = প্রথম অসমাপ্ত transaction-এর নম্বর; বাকি দুটোয় সেখানেই থামা।
 * ফেরত <0 = ভুল; 1 = checksum-এর ভুলে মাঝপথে থামা */
static int walk(struct journal *j, int pass, uint32_t seq, uint32_t start, uint32_t *end)
{
    uint32_t pos = start, left = j->maxlen - j->first;
    int txn_bad = 0, csum = j->v2 || j->v3, torn = 0, r;
    for (;;) {
        uint32_t type;
        if (pass != J_SCAN && seq == *end) return 0;
        if (left == 0) break;
        left--;
        if (jread(j, pos, j->buf) < 0) return -EIO;
        if (be32(j->buf) != JMAGIC || be32(j->buf + 8) != seq) break;   /* log-এর শেষ */
        type = be32(j->buf + 4);
        if (++pos >= j->maxlen) pos = j->first;
        if (type == JB_DESC || type == JB_REVOKE) {
            if (csum && pass == J_SCAN && be32(j->buf + j->bs - 4) != csum_block(j, j->buf, j->bs - 4)) { torn = 1; break; }
            if (type == JB_DESC) {
                r = do_desc(j, pass, seq, &pos, &left);
                if (r == 1) { torn = 1; break; }
            } else {
                r = (j->incompat & JI_REVOKE) ? do_revoke(j, pass, seq) : -EINVAL;
            }
            if (r == -EINVAL && pass == J_SCAN) txn_bad = 1;   /* commit না থাকলে এটা শুধু পুরোনো আবর্জনা */
            else if (r < 0) return r;
        } else if (type == JB_COMMIT) {
            if (csum && pass == J_SCAN && be32(j->buf + 16) != csum_block(j, j->buf, 16)) { torn = 1; break; }
            if (txn_bad) return -EINVAL;
            seq++;
        } else break;
    }
    if (pass != J_SCAN) return seq == *end ? 0 : -EIO;   /* দ্বিতীয়বার পড়ায় অন্য কিছু */
    *end = seq;
    if (!torn) return 0;
    /* checksum মেলেনি: শেষ transaction লেখার মাঝে বিদ্যুৎ গেছে (স্বাভাবিক), নাকি মাঝখানে নষ্ট? পরেরটা কোথাও থাকলে মাঝখানে */
    for (r = 0, left = j->first; left < j->maxlen; left++) {
        uint32_t s;
        if (jread(j, left, j->buf) < 0) return -EIO;
        if (be32(j->buf) != JMAGIC || be32(j->buf + 4) != JB_COMMIT) continue;
        s = be32(j->buf + 8);
        if ((int32_t)(s - seq) >= 0 && s - seq < j->maxlen && be32(j->buf + 16) == csum_block(j, j->buf, 16)) r = 1;
    }
    return r;
}

static int load(struct journal *j, const uint8_t *sb)
{
    uint8_t in[128];
    uint32_t inum = le32(sb + 224), ipg = le32(sb + 40), isz, table, i, want;
    uint64_t size;
    int err = 0;

    if (le32(sb + 228) || inum == 0 || inum > ipg) return -EINVAL;   /* অন্য ডিস্কের journal */
    isz = le32(sb + 76) >= 1 ? (uint32_t)sb[88] | ((uint32_t)sb[89] << 8) : 128;
    if (isz < 128 || isz > j->bs || (isz & (isz - 1))) return -EINVAL;
    if (block_read_bytes(j->dev, ((uint64_t)j->first_block + 1) * j->bs, in, 12) < 0) return -EIO;   /* group 0 */
    table = le32(in + 8);
    if (table <= j->first_block || table >= j->fs_blocks) return -EINVAL;
    if (block_read_bytes(j->dev, (uint64_t)table * j->bs + (uint64_t)(inum - 1) * isz, in, 128) < 0) return -EIO;
    size = le32(in + 4) | ((uint64_t)le32(in + 108) << 32);
    if ((in[1] & 0xF0) != 0x80 || !(in[26] | in[27]) || size / j->bs < JMIN_BLOCKS) return -EINVAL;
    want = size / j->bs > JMAX_BLOCKS ? JMAX_BLOCKS : (uint32_t)(size / j->bs);
    if (want >= j->fs_blocks) return -EINVAL;
    if (!(j->map = (uint32_t *)kmalloc((size_t)want * 4))) return -ENOMEM;
    j->map_lo = 0xFFFFFFFFu;
    for (i = 0; !err && i < 12; i++) err = map_tree(j, le32(in + 40 + i * 4), 0, want);
    for (i = 1; !err && i <= 3; i++) err = map_tree(j, le32(in + 40 + (11 + i) * 4), (int)i, want);
    if (err) return err;
    if (j->nmap != want) return -EINVAL;
    if (!(j->own = (uint8_t *)kzalloc((j->map_hi - j->map_lo) / 8 + 1))) return -ENOMEM;
    for (i = 0; i < want; i++) {
        uint32_t r = j->map[i] - j->map_lo;
        if (j->own[r >> 3] & (1u << (r & 7))) return -EINVAL;   /* একই block দুবার */
        j->own[r >> 3] |= (uint8_t)(1u << (r & 7));
    }

    if (jread(j, 0, j->jsb) < 0) return -EIO;
    i = be32(j->jsb + 4);
    if (be32(j->jsb) != JMAGIC || (i != JB_SUPER1 && i != JB_SUPER2) || be32(j->jsb + 12) != j->bs) return -EINVAL;
    j->maxlen = be32(j->jsb + 16);
    j->first = be32(j->jsb + 20);
    if (j->maxlen < JMIN_BLOCKS || j->maxlen > j->nmap || j->first == 0 || j->first >= j->maxlen) return -EINVAL;
    if (i == JB_SUPER2) {
        j->incompat = be32(j->jsb + 40);
        if ((j->incompat & ~(uint32_t)(JI_REVOKE | JI_64BIT | JI_CSUM_V2 | JI_CSUM_V3)) || be32(j->jsb + 44)) return -EINVAL;
        j->v3 = (j->incompat & JI_CSUM_V3) != 0;
        j->v2 = !j->v3 && (j->incompat & JI_CSUM_V2);
    }
    if (j->v2 || j->v3) {
        uint8_t s[4];
        memcpy(s, j->jsb + 252, 4);
        memset(j->jsb + 252, 0, 4);
        i = crc32c(0xFFFFFFFFu, j->jsb, 1024);
        memcpy(j->jsb + 252, s, 4);
        if (j->jsb[80] != 4 || i != be32(s)) return -EINVAL;   /* 4 = crc32c */
        j->seed = crc32c(0xFFFFFFFFu, j->jsb + 48, 16);
    }
    return 0;
}

int journal_recover(struct block_device *dev, uint8_t *sb)
{
    struct journal j;
    uint32_t start, seq, end = 0, log_bs = le32(sb + 24);
    uint64_t t0 = timer_uptime_ms();
    int err, check = 0;

    memset(&j, 0, sizeof(j));
    if (log_bs > 6 || !(le32(sb + 92) & 0x0004)) return -EINVAL;   /* has_journal নেই */
    j.dev = dev;
    j.bs = 1024u << log_bs;
    j.fs_blocks = le32(sb + 4);
    j.first_block = le32(sb + 20);
    if (j.first_block > 1 || (j.bs == 1024) != (j.first_block == 1)) return -EINVAL;
    j.jsb = (uint8_t *)kmalloc(j.bs);
    j.buf = (uint8_t *)kmalloc(j.bs);
    j.data = (uint8_t *)kmalloc(j.bs);
    err = j.jsb && j.buf && j.data ? load(&j, sb) : -ENOMEM;
    if (err) goto out;

    start = be32(j.jsb + 28);
    seq = be32(j.jsb + 24);
    if (start) {                                        /* 0 = খালি journal */
        if (start < j.first || start >= j.maxlen) { err = -EINVAL; goto out; }
        err = walk(&j, J_SCAN, seq, start, &end);
        if (err < 0) goto out;
        check = err;
        if (j.nrevoke) {
            for (j.rslots = 64; j.rslots < j.nrevoke * 2; j.rslots *= 2) {}
            j.rblk = (uint32_t *)kzalloc((size_t)j.rslots * 4);
            j.rseq = (uint32_t *)kzalloc((size_t)j.rslots * 4);
            if (!j.rblk || !j.rseq) { err = -ENOMEM; goto out; }
            if ((err = walk(&j, J_REVOKE, seq, start, &end)) < 0) goto out;
        }
        /* এর আগে পর্যন্ত ডিস্কে কিছু লেখা হয়নি */
        if ((err = walk(&j, J_REPLAY, seq, start, &end)) < 0) goto out;
        if (block_sync(dev) < 0) { err = -EIO; goto out; }   /* সব বদল আসল জায়গায় — তারপরই journal খালি */
        put_be32(j.jsb + 24, end + 1);
        put_be32(j.jsb + 28, 0);
    }
    if (be32(j.jsb + 32)) {                             /* আগের বার journal-এ লেখা ব্যর্থ হয়েছিল */
        put_be32(j.jsb + 32, 0);
        check = 1;
        start = 1;
    }
    if (start) {
        if (j.v2 || j.v3) {
            memset(j.jsb + 252, 0, 4);
            put_be32(j.jsb + 252, crc32c(0xFFFFFFFFu, j.jsb, 1024));
        }
        if (block_write_bytes(dev, (uint64_t)j.map[0] * j.bs, j.jsb, j.bs) < 0 || block_sync(dev) < 0) { err = -EIO; goto out; }
    }
    /* superblock-ও journal থেকে বদলে থাকতে পারে */
    if (block_read_bytes(dev, 1024, j.data, 1024) < 0) { err = -EIO; goto out; }
    if (j.data[56] != 0x53 || j.data[57] != 0xEF) { err = -EINVAL; goto out; }
    memcpy(sb, j.data, 1024);
    if (sb[58] & 2) check = 1;                          /* Linux ফাইলসিস্টেমে ভুল পেয়ে চিহ্ন দিয়েছে */
    if (check) sb[58] &= (uint8_t)~1u;                  /* "clean" নয় — mount-এ পুরো যাচাই */
    sb[96] &= (uint8_t)~4u;                             /* needs_recovery */
    if (block_write_bytes(dev, 1024, sb, 1024) < 0 || block_sync(dev) < 0) { err = -EIO; goto out; }
    kprintf("[ext2] %s: journal replayed in %llu ms - %u transaction(s), %llu block(s) written, %llu skipped%s\n",
            dev->name, (unsigned long long)(timer_uptime_ms() - t0), end ? (unsigned)(end - seq) : 0u,
            (unsigned long long)j.written, (unsigned long long)j.skipped,
            check ? "; the journal was damaged, so the whole disk is checked" : "");
    err = check;
out:
    if (err < 0)
        kprintf("[ext2] %s: cannot use the journal (error %d)%s - not mounted; run e2fsck on a PC\n", dev->name, err,
                j.written ? "" : ", nothing was changed");
    kfree(j.map);
    kfree(j.own);
    kfree(j.jsb);
    kfree(j.buf);
    kfree(j.data);
    kfree(j.rblk);
    kfree(j.rseq);
    return err;
}

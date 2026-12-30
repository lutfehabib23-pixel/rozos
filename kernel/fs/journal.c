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
 * নেই: আলাদা ডিস্কের journal, fast commit, async commit — এগুলোয় -EINVAL।
 *
 * ---------- ধাপ ৪১থ: লেখা ----------
 * metadata-র (bitmap, inode, ফোল্ডার, indirect, group, superblock) বদল block cache-এ না গিয়ে এখানে "চলতি" transaction-এ
 * জমে; ext2 metadata পড়ার সময় আগে এখানে দেখে। তাই commit না হওয়া কিছু bflush আসল জায়গায় লিখে ফেলতে পারে না।
 *   commit: (ক) mount-এর lock-এ: চলতি → "যাচ্ছে", নতুন চলতি খালি (কোনো কপি নয়); (খ) lock ছাড়া: ডিস্কের জমা সব লেখা + FLUSH
 *     (ফাইলের ডেটা, আর আগের transaction-গুলোর metadata আসল জায়গায়), log-এ descriptor, block, revoke + FLUSH, commit
 *     block + FLUSH (log-এর লেখা সরাসরি, cache-এ নয়); (গ) mount-এর lock-এ: block-গুলো block cache-এ — bflush আসল জায়গায় নেবে।
 *   (খ)-এর প্রথম FLUSH-এর পরে আগের transaction-গুলো আর লাগে না, তাই log-এর শুরু প্রতিবার নতুনটায় সরে; একটা transaction
 *   log-এর অর্ধেকের কম, তাই আগেরটার ওপর লেখা হয় না।
 *   (খ) চলার সময় mount-এর lock ধরা কেউ অপেক্ষা করতে পারে (umount, বড় transaction): (খ) mount-এর lock নেয় না, আর (গ) যে
 *   mount-এর lock-এ আছে সে-ই করে। (খ)-এর শেষে io_done বসানোর পরে j আর ছোঁয়া হয় না (umount মুক্ত করে থাকতে পারে)।
 * একটা VFS কাজ পুরোটা mount-এর lock-এর ভেতরে, তাই পুরোটা একই transaction-এ পড়ে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/journal.h>
#include <rozos/block.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/timer.h>
#include <rozos/sched.h>
#include <rozos/spinlock.h>
#include <rozos/vfs.h>
#include <rozos/clock.h>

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

#define JC_AGE_MS       5000                            /* ধাপ ৪১থ: এর চেয়ে পুরোনো বদল commit হয় */
#define JH_SIZE         1024

/* একটা block-এর নতুন চেহারা (data), নয়তো revoke = 1: এই transaction-এ মুক্ত হয়েছে */
struct jent {
    struct jent *next;                                  /* hash */
    struct jent *all;
    uint32_t blk;
    uint8_t *data;
    int revoke;
};

struct txn {
    struct jent *hash[JH_SIZE], *all;
    uint32_t n, nrevoke;                                /* data-সহ কয়টা; শুধু revoke কয়টা */
    uint32_t seq;
    int      freed;                                     /* block মুক্ত হয়েছে — commit-এর আগে আবার দেওয়া যায় না */
    uint64_t t0;                                        /* প্রথম বদলের সময় */
};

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
    /* ধাপ ৪১থ: লেখা */
    struct journal *next;
    struct txn *run, *com;                              /* চলতি; যাচ্ছে (NULL = কেউ নয়) */
    volatile int io_done, io_err;                       /* com-এর (খ) শেষ; ভুল */
    uint32_t seq, done_seq;                             /* run-এর নম্বর; শেষ ডিস্কে পৌঁছানো */
    uint32_t head, prev_len, limit;                     /* log-এর পরের ঘর; আগেরটা কত ঘর; এর বেশি জমলে commit */
    uint8_t *sb, *out;                                  /* out: log-এর লেখা জোড়া লাগানো */
    int      direct;
    int     *ro;
    int      aborted, lost;
    uint32_t err_seq, gen;
    uint64_t commits, blocks;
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
    static volatile uint32_t table[256];                /* একবার ভরা; ধাপ ৪১স: [1] সবশেষে — দুই ডিস্কের mount একসাথে ভরলেও ঠিক */
    if (!table[1]) {
        uint32_t i, k;
        for (i = 256; i-- > 0; ) {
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

/* ধাপ ৪১থ: cache এড়িয়ে সরাসরি ডিস্কে/থেকে (block_lock ছাড়া, bflush-এর মতোই; ড্রাইভারের নিজের lock আছে) */
static int raw_io(struct block_device *d, int write, uint64_t off, void *buf, size_t len)
{
    for (; d->parent; d = d->parent) off += d->start_lba * d->sector_size;
    if (d->offline) return -ENODEV;
    if (off % d->sector_size || len % d->sector_size) return -EINVAL;
    if (write) d->writes++;
    else d->reads++;
    return write ? d->ops->write(d, off / d->sector_size, (uint32_t)(len / d->sector_size), buf) :
                   d->ops->read(d, off / d->sector_size, (uint32_t)(len / d->sector_size), buf);
}

/* এই বুটে journal-এ লেখা হয়েছে: লেখা cache এড়িয়ে যায়, তাই cache-এ log-এর পুরোনো কপি থাকতে পারে — পড়াও সরাসরি */
static int raw_reads;

static int jread(struct journal *j, uint32_t jb, uint8_t *buf)
{
    if (jb >= j->nmap) return -EIO;
    if (raw_reads && j->bs % j->dev->sector_size == 0)
        return raw_io(j->dev, 0, (uint64_t)j->map[jb] * j->bs, buf, j->bs) < 0 ? -EIO : 0;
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

    if (raw_reads && block_sync(j->dev) < 0) return -EIO;   /* ৪১থ: cache-এ জমা journal superblock আগে ডিস্কে */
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

static void put_be16(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void journal_free(struct journal *j)
{
    kfree(j->map);
    kfree(j->own);
    kfree(j->jsb);
    kfree(j->buf);
    kfree(j->data);
    kfree(j->rblk);
    kfree(j->rseq);
    kfree(j->out);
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
    journal_free(&j);
    return err;
}

/* ================= ধাপ ৪১থ: journal-এ লেখা ================= */

static struct journal *journals;                        /* mount থাকা সব */
static struct kmutex jlist_lock = KMUTEX_INIT("jlist"); /* ধাপ ৪১স: তালিকাটুকু; একটা journal-এর ভেতরটা তার ডিস্কের mount-এর lock-এ,
                                                         * আর মুছে শুধু সেই lock ধরে — তাই vfs_dev_hold(dev)-এর পরে খুঁজে পেলে সে থাকবে */
static volatile uint64_t jdone_wq, jkick_wq;            /* একটা (খ) শেষ; কমিট-থ্রেডকে জাগানো */
static volatile uint32_t jthread_made;
static struct thread *jthread;

static struct jent *txn_find(const struct txn *t, uint32_t blk)
{
    struct jent *e = t ? t->hash[blk % JH_SIZE] : NULL;
    while (e && e->blk != blk) e = e->next;
    return e;
}

static struct jent *txn_add(struct txn *t, uint32_t blk)
{
    struct jent *e = (struct jent *)kzalloc(sizeof(*e));
    if (!e) return NULL;
    e->blk = blk;
    e->next = t->hash[blk % JH_SIZE];
    t->hash[blk % JH_SIZE] = e;
    e->all = t->all;
    t->all = e;
    if (!t->t0) t->t0 = timer_uptime_ms();
    return e;
}

static void txn_free(struct txn *t)
{
    struct jent *e, *n;
    if (!t) return;
    for (e = t->all; e; e = n) {
        n = e->all;
        kfree(e->data);
        kfree(e);
    }
    kfree(t);
}

static int txn_empty(const struct txn *t) { return !t->n && !t->nrevoke; }

/* journal আর ভরসার নয়: ফাইলসিস্টেম শুধু-পড়া, পরের mount-এ (replay-র পরে) পুরো যাচাই। এ পর্যন্ত ডিস্কে যা আছে তা ঠিক */
static void journal_abort(struct journal *j, const char *why)
{
    uint8_t *b = j->data;
    if (j->aborted) return;
    j->aborted = 1;
    *j->ro = 1;
    kprintf("[ext2] %s: %s - the disk is now read-only; it is checked at the next start\n", j->dev->name, why);
    if (j->dev->offline) return;
    put_be32(j->jsb + 32, 5);                           /* s_errno: EIO */
    block_write_bytes(j->dev, (uint64_t)j->map[0] * j->bs, j->jsb, j->bs);
    if (block_read_bytes(j->dev, 1024, b, 1024) == 0) {
        b[58] = (uint8_t)((b[58] | 2) & ~1u);
        block_write_bytes(j->dev, 1024, b, 1024);
    }
}

int journal_read(struct journal *j, struct block_device *dev, uint64_t off, void *buf, size_t len)
{
    if (j) {
        uint32_t blk = (uint32_t)(off / j->bs);
        struct jent *e = txn_find(j->run, blk);
        if (!e) e = txn_find(j->com, blk);
        if (e && e->data) {
            memcpy(buf, e->data + off % j->bs, len);
            return 0;
        }
    }
    return block_read_bytes(dev, off, buf, len);
}

int journal_write(struct journal *j, struct block_device *dev, uint64_t off, const void *buf, size_t len)
{
    uint32_t blk;
    struct jent *e, *c;
    if (!j) return block_write_bytes(dev, off, buf, len);
    blk = (uint32_t)(off / j->bs);
    if (off % j->bs + len > j->bs) return -EINVAL;      /* metadata-র লেখা এক block-এর ভেতরেই */
    if (j->aborted && !txn_find(j->run, blk)) return -EROFS;
    e = txn_find(j->run, blk);
    if (!e && !(e = txn_add(j->run, blk))) goto nomem;
    if (!e->data) {
        uint8_t *d = (uint8_t *)kmalloc(j->bs);
        if (!d) goto nomem;
        if (len < j->bs) {
            c = txn_find(j->com, blk);
            if (c && c->data) memcpy(d, c->data, j->bs);
            else if (block_read_bytes(dev, (uint64_t)blk * j->bs, d, j->bs) < 0) {
                kfree(d);
                journal_abort(j, "cannot read a block to change it");
                return -EIO;
            }
        }
        e->data = d;
        j->run->n++;
        if (e->revoke) {                                /* একই transaction-এ মুক্ত হয়ে আবার metadata: revoke বাতিল */
            e->revoke = 0;
            j->run->nrevoke--;
        }
    }
    memcpy(e->data + off % j->bs, buf, len);
    return 0;
nomem:
    journal_abort(j, "not enough memory for the journal");
    return -ENOMEM;
}

/* block মুক্ত: এর নতুন চেহারা আর লাগে না; log-এ আগের কপি থাকলে replay যেন না বসায় (block-টা পরে ফাইলের ডেটা হতে পারে) */
void journal_forget(struct journal *j, uint32_t blk)
{
    struct jent *e;
    if (!j || j->aborted) return;
    e = txn_find(j->run, blk);
    if (!e && !(e = txn_add(j->run, blk))) {
        journal_abort(j, "not enough memory for the journal");
        return;
    }
    if (e->data) {
        kfree(e->data);
        e->data = NULL;
        j->run->n--;
    }
    if (!e->revoke) {
        e->revoke = 1;
        j->run->nrevoke++;
    }
}

void journal_older(struct journal *j, uint32_t blk, uint8_t *bits)
{
    struct jent *e = txn_find(j->com, blk);
    uint32_t i;
    if (e && e->data) for (i = 0; i < j->bs; i++) bits[i] |= e->data[i];
    if (block_read_bytes(j->dev, (uint64_t)blk * j->bs, j->data, j->bs) < 0) memset(bits, 0xFF, j->bs);   /* না জানলে "ব্যবহৃত" */
    else for (i = 0; i < j->bs; i++) bits[i] |= j->data[i];
}

/* ---------- commit ---------- */

/* (ক) mount-এর lock-এ। 0 = শুরু হলো না (কিছু জমেনি, বা মেমোরি নেই) */
static int commit_start(struct journal *j)
{
    struct txn *t;
    if (j->aborted || j->com || txn_empty(j->run)) return 0;
    if (!(t = (struct txn *)kzalloc(sizeof(*t)))) return 0;
    j->io_done = j->io_err = 0;
    j->com = j->run;
    j->com->seq = j->seq++;
    j->run = t;
    return 1;
}

/* log-এর লেখা cache এড়িয়ে সরাসরি, আর তার পরে শুধু ডিস্কের FLUSH: block_sync হলে বড় কপি চলার সময় কপির নতুন জমা ডেটাও
 * প্রতিবার লিখতে হতো (ধীর ডিস্কে fsync আড়াই গুণ দেরি), আর block_write_direct bflush-এর ফাঁক খুঁজে কয়েক সেকেন্ড দাঁড়াত। পাশাপাশি block এক কমান্ডে, 64 KiB পর্যন্ত (block_lock বেশিক্ষণ নয়) */
#define LOG_RUN (64u * 1024)

struct logw {
    struct journal *j;
    uint32_t pos, first, n;                             /* log-এর পরের ঘর; জমা block: ডিস্কে কোথা থেকে, কয়টা */
    int err;
};

static void log_out(struct logw *w)
{
    struct journal *j = w->j;
    size_t len = (size_t)w->n * j->bs;
    uint64_t off = (uint64_t)w->first * j->bs;
    w->n = 0;
    if (!len || w->err) return;
    w->err = j->direct ? raw_io(j->dev, 1, off, j->out, len) : block_write_bytes(j->dev, off, j->out, len);
}

static void log_put(struct logw *w, const uint8_t *b)
{
    struct journal *j = w->j;
    uint32_t blk = j->map[w->pos];
    if (w->n && (blk != w->first + w->n || (w->n + 1) * j->bs > LOG_RUN)) log_out(w);
    if (!w->n) w->first = blk;
    memcpy(j->out + (size_t)w->n++ * j->bs, b, j->bs);
    if (++w->pos >= j->maxlen) w->pos = j->first;
}

static int log_flush(struct logw *w)
{
    struct block_device *d = w->j->dev;
    log_out(w);
    if (w->err) return -EIO;
    if (!w->j->direct) return block_sync(d) < 0 ? -EIO : 0;
    while (d->parent) d = d->parent;
    return d->offline || (d->ops->flush && d->ops->flush(d) < 0) ? -EIO : 0;
}

static void log_head(struct journal *j, uint8_t *b, uint32_t type, uint32_t seq)
{
    memset(b, 0, j->bs);
    put_be32(b, JMAGIC);
    put_be32(b + 4, type);
    put_be32(b + 8, seq);
}

static uint32_t log_need(const struct journal *j, const struct txn *t)
{
    uint32_t per = (j->bs - 28) / 8, rper = (j->bs - 16) / 4;
    return t->n + (t->n + per - 1) / per + (t->nrevoke + rper - 1) / rper + 1;
}

static int log_write(struct journal *j, const struct txn *t)
{
    struct logw w = { j, j->head, 0, 0, 0 };
    uint32_t start = j->head, need = log_need(j, t), cap = j->maxlen - j->first, at;
    const struct jent *e, *f;
    uint8_t *b = j->buf;
    int64_t now;
    if (need > cap) return -ENOSPC;
    put_be32(j->jsb + 24, t->seq);
    put_be32(j->jsb + 28, start);
    w.pos = 0;
    log_put(&w, j->jsb);
    log_out(&w);                                        /* (log_put pos এগিয়েছে — নিচে ঠিক জায়গায়) */
    w.pos = start;
    /* আগের transaction-এর ঘরে লেখা পড়লে আগে ডিস্ককে জানানো যে সেটা আর লাগে না */
    if (need + j->prev_len > cap && log_flush(&w) < 0) return -EIO;

    for (e = t->all, at = 0; e; e = e->all) {           /* revoke */
        if (!e->revoke) continue;
        if (!at) {
            log_head(j, b, JB_REVOKE, t->seq);
            at = 16;
        }
        put_be32(b + at, e->blk);
        at += 4;
        if (at + 4 > j->bs) {
            put_be32(b + 12, at);
            log_put(&w, b);
            at = 0;
        }
    }
    if (at) {
        put_be32(b + 12, at);
        log_put(&w, b);
    }
    for (e = t->all; e; ) {                             /* descriptor + block */
        uint32_t last = 0;
        while (e && !e->data) e = e->all;
        if (!e) break;
        log_head(j, b, JB_DESC, t->seq);
        for (f = e, at = 12; f && at + 8 + (at == 12 ? 16u : 0u) <= j->bs; f = f->all) {
            if (!f->data) continue;
            last = at;
            put_be32(b + at, f->blk);
            put_be16(b + at + 6, (at == 12 ? 0 : JT_SAME_UUID) | (be32(f->data) == JMAGIC ? JT_ESCAPE : 0));
            at += 8;
            if (at == 20) {
                memcpy(b + at, j->jsb + 48, 16);
                at += 16;
            }
        }
        b[last + 7] |= JT_LAST;
        log_put(&w, b);
        for (; e != f; e = e->all) {
            const uint8_t *d = e->data;
            if (!d) continue;
            if (be32(d) == JMAGIC) {
                memcpy(b, d, j->bs);
                put_be32(b, 0);
                d = b;
            }
            log_put(&w, d);
        }
    }
    if (log_flush(&w) < 0) return -EIO;                 /* সব ডিস্কে — তবেই commit */
    log_head(j, b, JB_COMMIT, t->seq);
    now = clock_unix_time();
    put_be32(b + 48, (uint32_t)((uint64_t)now >> 32));
    put_be32(b + 52, (uint32_t)now);
    log_put(&w, b);
    if (log_flush(&w) < 0) return -EIO;
    j->head = w.pos;
    j->prev_len = need;
    return 0;
}

/* (খ) lock ছাড়া চলে; যে commit_start করেছে সে-ই একবার ডাকে। শেষ লাইনের পরে j ছোঁয়া নিষেধ */
static void commit_io(struct journal *j)
{
    int err = 0;
    if (block_sync(j->dev) < 0 || block_dev_err_seq(j->dev) != j->err_seq) {
        /* জমা কোনো লেখা হারিয়েছে — ফাইলের ডেটা না metadata জানা যায় না: চলা থামে না, পরের mount-এ পুরো যাচাই */
        j->err_seq = block_dev_err_seq(j->dev);
        j->lost = 1;
        if (j->dev->offline) err = -ENODEV;
    }
    if (!err) err = log_write(j, j->com);
    j->io_err = err;
    cpu_mfence();
    j->io_done = 1;
    sched_wq_wake(&jdone_wq);
}

/* (গ) mount-এর lock-এ, io_done-এর পরে */
static void commit_finish(struct journal *j)
{
    struct txn *t = j->com;
    struct jent *e;
    if (!t || !j->io_done || j->aborted) return;
    if (j->io_err) {                                    /* com থাকে: চলা অবস্থায় পড়ায় নতুন চেহারাই দেখা যাক */
        journal_abort(j, "writing the journal failed");
        return;
    }
    for (e = t->all; e; e = e->all) {
        if (e->data && block_write_bytes(j->dev, (uint64_t)e->blk * j->bs, e->data, j->bs) < 0) j->io_err = 1;
    }
    j->commits++;
    j->blocks += t->n;
    j->done_seq = t->seq;
    j->gen++;
    j->com = NULL;
    txn_free(t);
    if (j->io_err) journal_abort(j, "writing to the disk failed");
    if (j->lost && !(j->sb[58] & 2)) {
        kprintf("[ext2] %s: some data could not be written to the disk - it is checked at the next start\n", j->dev->name);
        j->sb[58] |= 2;
        journal_write(j, j->dev, 1024, j->sb, 1024);
    }
}

/* mount-এর lock ধরা অবস্থায় চলতি পর্যন্ত সব commit */
int journal_commit_now(struct journal *j)
{
    uint32_t gen;
    if (!j || j->aborted) return 0;
    gen = j->gen;
    while (j->com && !j->aborted) {
        uint64_t seen = jdone_wq;
        cpu_mfence();
        if (j->io_done) commit_finish(j);
        else sched_wq_wait(&jdone_wq, seen, 100);       /* (খ) এই lock চায় না, তাই শেষ হবেই */
    }
    if (commit_start(j)) {
        commit_io(j);
        commit_finish(j);
    }
    return j->gen != gen && !j->aborted;
}

static int jcommit_main(void *arg);

void journal_room(struct journal *j)
{
    uint32_t n;
    if (!j || j->aborted) return;
    if (!jthread && sched_can_sleep() && !atomic_cmpxchg32(&jthread_made, 0, 1)) jthread = sched_create_kthread("jcommit", jcommit_main, NULL);
    n = log_need(j, j->run);
    if (n > j->limit) journal_commit_now(j);
    else if (n > j->limit / 2) sched_wq_wake(&jkick_wq);
}

uint32_t journal_gen(const struct journal *j) { return j ? j->gen : 0; }

static struct journal *journal_find(const struct block_device *dev)
{
    struct journal *j;
    kmutex_lock(&jlist_lock);
    for (j = journals; j && j->dev != dev; j = j->next) {}
    kmutex_unlock(&jlist_lock);
    return j;
}

/* journal আছে এমন ডিস্কগুলো (only = NULL: সব) — পরে একটা একটা করে lock ধরে দেখা */
static size_t journal_devs(struct block_device *only, struct block_device **list)
{
    struct journal *j;
    size_t n = 0;
    kmutex_lock(&jlist_lock);
    for (j = journals; j && n < BLOCK_MAX_DEVICES; j = j->next) if (!only || j->dev == only) list[n++] = j->dev;
    kmutex_unlock(&jlist_lock);
    return n;
}

/* dev-এর journal-এর এখন পর্যন্ত সব বদল ডিস্কে; ফেরত 0 বা <0। mount-এর lock নিজে নেয়, অপেক্ষার সময় ছাড়া থাকে */
static int sync_one(struct block_device *dev)
{
    uint32_t target = 0;
    int set = 0;
    for (;;) {
        struct journal *j;
        struct kmutex *l;
        uint64_t seen = jdone_wq;
        cpu_mfence();
        l = vfs_dev_hold(dev);
        j = journal_find(dev);
        if (j && j->com && j->io_done) commit_finish(j);
        if (!j || j->aborted) {
            int gone = !j;
            vfs_hold_drop(l);
            return gone ? 0 : -EIO;
        }
        if (!set) {
            target = txn_empty(j->run) ? j->seq - 1 : j->seq;
            set = 1;
        }
        if ((int32_t)(j->done_seq - target) >= 0) {
            vfs_hold_drop(l);
            return 0;
        }
        if (j->com) {
            vfs_hold_drop(l);
            sched_wq_wait(&jdone_wq, seen, 100);
            continue;
        }
        if (!commit_start(j)) {
            vfs_hold_drop(l);
            return -ENOMEM;
        }
        vfs_hold_drop(l);
        commit_io(j);                                   /* এর পরে আবার খুঁজে নেওয়া — মাঝে umount হতে পারে */
    }
}

int fs_sync(struct block_device *dev)
{
    struct block_device *list[BLOCK_MAX_DEVICES];
    size_t n, i;
    int err = 0, r;
    if (journals) {
        n = journal_devs(dev, list);
        for (i = 0; i < n; i++) if ((r = sync_one(list[i])) < 0) err = r;
    }
    r = block_sync(dev);
    return r < 0 ? r : err;
}

/* jcommit: JC_AGE_MS-এর পুরোনো বা বড় হয়ে যাওয়া transaction commit */
static int jcommit_main(void *arg)
{
    (void)arg;
    for (;;) {
        struct block_device *list[BLOCK_MAX_DEVICES];
        uint64_t seen = jkick_wq;
        size_t n, i;
        int did = 0;
        cpu_mfence();
        n = journal_devs(NULL, list);
        for (i = 0; i < n; i++) {                       /* ধাপ ৪১স: একবারে একটা ডিস্কের lock */
            struct kmutex *l = vfs_dev_hold(list[i]);
            struct journal *j = journal_find(list[i]);
            int go = 0;
            if (j) {
                if (j->com && j->io_done) commit_finish(j);
                go = !j->com && !txn_empty(j->run) &&
                     (timer_uptime_ms() - j->run->t0 >= JC_AGE_MS || log_need(j, j->run) > j->limit / 2) && commit_start(j);
            }
            vfs_hold_drop(l);
            if (go) { commit_io(j); did = 1; }
        }
        if (!did) sched_wq_wait(&jkick_wq, seen, 1000);
    }
    return 0;
}

/* ---------- চালু ও বন্ধ ---------- */

int journal_fits(const struct journal *j, uint32_t max_op)
{
    return max_op + 64 <= (j->maxlen - j->first) / 2 / 2;
}

void journal_resized(struct journal *j, uint32_t max_op)
{
    j->fs_blocks = le32(j->sb + 4);
    j->limit = (j->maxlen - j->first) / 2 - max_op - 32;
    if (j->limit > 8192) j->limit = 8192;               /* জমা metadata-র মেমোরি: 32 MiB */
}

void journal_give_up(struct journal *j) { journal_abort(j, "a change could not be finished"); }

struct journal *journal_start(struct block_device *dev, uint8_t *sb, uint32_t max_op, int *ro)
{
    struct journal *j = (struct journal *)kzalloc(sizeof(*j));
    const char *why = NULL;
    int err;
    if (!j) return NULL;
    j->dev = dev;
    j->bs = 1024u << le32(sb + 24);
    j->fs_blocks = le32(sb + 4);
    j->first_block = le32(sb + 20);
    j->sb = sb;
    j->ro = ro;
    j->jsb = (uint8_t *)kmalloc(j->bs);
    j->buf = (uint8_t *)kmalloc(j->bs);
    j->data = (uint8_t *)kmalloc(j->bs);
    j->out = (uint8_t *)kmalloc(LOG_RUN);
    j->direct = j->bs % dev->sector_size == 0;
    j->run = (struct txn *)kzalloc(sizeof(*j->run));
    err = j->out && j->jsb && j->buf && j->data && j->run ? load(j, sb) : -ENOMEM;
    if (err) why = err == -ENOMEM ? "not enough memory" : "the journal is damaged";
    else if (be32(j->jsb + 28)) why = "the journal is not empty";
    /* সবচেয়ে বড় কাজ (বিশাল ফাইল মোছা) + তার আগে জমা যতটা থাকতে পারে, দুটো মিলে log-এর অর্ধেকের ভেতরে */
    if (!why && !journal_fits(j, max_op)) why = "the journal is too small for this disk";
    if (why) goto fail;
    journal_resized(j, max_op);
    j->seq = be32(j->jsb + 24);
    j->done_seq = j->seq - 1;
    j->head = j->first;
    j->err_seq = block_dev_err_seq(dev);
    /* log খালি, তাই বিন্যাস বেছে নেওয়া যায়: শুধু revoke (checksum, 64bit নয়; Linux লাগলে নিজে আবার বসায়) */
    put_be32(j->jsb + 4, JB_SUPER2);
    put_be32(j->jsb + 36, 0);
    put_be32(j->jsb + 40, JI_REVOKE);
    put_be32(j->jsb + 44, 0);
    if (!be32(j->jsb + 64)) put_be32(j->jsb + 64, 1);   /* s_nr_users */
    j->jsb[80] = 0;
    put_be32(j->jsb + 252, 0);
    put_be32(j->jsb + 32, 0);
    sb[96] |= 4;                                        /* needs_recovery: বিদ্যুৎ গেলে replay */
    if (block_write_bytes(dev, (uint64_t)j->map[0] * j->bs, j->jsb, j->bs) < 0 || block_sync(dev) < 0 ||
        block_write_bytes(dev, 1024, sb, 1024) < 0 || block_sync(dev) < 0) {
        why = "the disk cannot be written";
        sb[96] &= (uint8_t)~4u;
        goto fail;
    }
    kfree(j->own);                                      /* লেখায় লাগে না */
    j->own = NULL;
    raw_reads = 1;
    kmutex_lock(&jlist_lock);
    j->next = journals;
    journals = j;
    kmutex_unlock(&jlist_lock);
    kprintf("[ext2] %s: journal on (%llu MiB)\n", dev->name, (unsigned long long)j->maxlen * j->bs >> 20);
    return j;
fail:
    kprintf("[ext2] %s: journal not used: %s\n", dev->name, why);
    journal_free(j);
    kfree(j->run);
    kfree(j);
    return NULL;
}

/* ---------- ধাপ ৪১ধ: নতুন journal ---------- */

int journal_blank(struct block_device *dev, uint64_t off, uint32_t bs, uint32_t blocks, const uint8_t *uuid)
{
    uint8_t *b = (uint8_t *)kzalloc(bs);
    int r;
    if (!b) return -ENOMEM;
    put_be32(b, JMAGIC);
    put_be32(b + 4, JB_SUPER2);
    put_be32(b + 12, bs);
    put_be32(b + 16, blocks);
    put_be32(b + 20, 1);                                /* log-এর প্রথম block */
    put_be32(b + 24, 1);                                /* প্রথম transaction-এর নম্বর; b + 28 = 0: খালি */
    memcpy(b + 48, uuid, 16);
    put_be32(b + 64, 1);                                /* s_nr_users */
    r = block_write_bytes(dev, off, b, bs);
    kfree(b);
    return r < 0 ? -EIO : 0;
}

int journal_size(struct block_device *dev, const uint8_t *sb)
{
    struct journal j;
    int err;
    memset(&j, 0, sizeof(j));
    j.dev = dev;
    j.bs = 1024u << le32(sb + 24);
    j.fs_blocks = le32(sb + 4);
    j.first_block = le32(sb + 20);
    j.jsb = (uint8_t *)kmalloc(j.bs);
    err = j.jsb ? load(&j, sb) : -ENOMEM;
    if (!err) err = (int)j.nmap;
    journal_free(&j);
    return err;
}

int journal_stop(struct journal *j)
{
    struct journal **pp;
    int err, tries = 0;
    while (!j->aborted && (j->com || !txn_empty(j->run))) {
        if (journal_commit_now(j) || j->aborted) continue;
        if (++tries > 50) journal_abort(j, "not enough memory for the journal");
        else if (sched_can_sleep()) sched_sleep_ms(20);
    }
    while (j->com && !j->io_done) {                     /* বাতিল হয়েছে, কিন্তু (খ) এখনো চলতে পারে */
        uint64_t seen = jdone_wq;
        cpu_mfence();
        if (!j->io_done) sched_wq_wait(&jdone_wq, seen, 100);
    }
    err = block_sync(j->dev) < 0 || block_dev_err_seq(j->dev) != j->err_seq ? -EIO : 0;   /* সব আসল জায়গায় */
    if (!err && !j->aborted) {
        put_be32(j->jsb + 24, j->seq);
        put_be32(j->jsb + 28, 0);
        if (block_write_bytes(j->dev, (uint64_t)j->map[0] * j->bs, j->jsb, j->bs) < 0 || block_sync(j->dev) < 0) err = -EIO;
        else j->sb[96] &= (uint8_t)~4u;
    }
    if (j->aborted || j->lost) err = -EIO;
    kmutex_lock(&jlist_lock);
    for (pp = &journals; *pp; pp = &(*pp)->next) {
        if (*pp == j) { *pp = j->next; break; }
    }
    kmutex_unlock(&jlist_lock);
    txn_free(j->com);
    txn_free(j->run);
    journal_free(j);
    kfree(j);
    return err;
}

void journal_info(const struct journal *j)
{
    if (!j) return;
    kprintf("      journal         %llu MiB, %llu commits, %llu blocks%s\n", (unsigned long long)j->maxlen * j->bs >> 20,
            (unsigned long long)j->commits, (unsigned long long)j->blocks, j->aborted ? ", STOPPED after an error" : "");
}

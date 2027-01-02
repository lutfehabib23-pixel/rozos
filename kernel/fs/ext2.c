/* rozOS — ext2 ফাইলসিস্টেম (পড়া + লেখা)
 *
 * ডিস্কের বিন্যাস (block size = 1024 << s_log_block_size):
 *   [boot 1 KiB][superblock 1 KiB][group descriptor table][...block groups...]
 *   প্রতিটি group: block bitmap, inode bitmap, inode table, ডেটা ব্লক
 * inode-এর ১৫টা ব্লক পয়েন্টার: ১২টা সরাসরি, তারপর single/double/triple indirect।
 *
 * সাপোর্ট:
 *   incompat: FILETYPE (ডিরেক্টরি এন্ট্রিতে ফাইলের ধরন) — অন্য কিছু থাকলে mount হবে না
 *             RECOVER (ধাপ ৪১ণ): ext3-এর অসমাপ্ত journal — আগে replay (fs/journal.c), তারপর mount
 *   journal (ধাপ ৪১থ): ডিস্কে ext3-এর journal থাকলে metadata-র সব বদল journal_write হয়ে যায় (journal_*, fs->j); একটা VFS
 *             কাজ = পুরোটা এক transaction-এ। journal না থাকলে fs->j = NULL, সব আগের মতো সরাসরি block layer-এ।
 *   ro_compat: SPARSE_SUPER, LARGE_FILE — অজানা কিছু থাকলে শুধু-পড়া mount
 *   compat ফিচার (dir_index, resize_inode, ext_attr) উপেক্ষা করা নিরাপদ; dir_index-ওয়ালা
 *   ডিরেক্টরিতে লিখলে তার INDEX ফ্ল্যাগ মুছে দেওয়া হয় (e2fsck এটা মেনে নেয়)।
 * সীমা: ফাইল সর্বোচ্চ 4 GiB-1, symlink/hardlink/rename নেই (পরে)।
 *
 * প্রতিটি পরিবর্তন সাথে সাথে block layer-এ লেখা হয় (bitmap → group descriptor → superblock)।
 * ধাপ ২৫খ: block layer এখন write-back — ছোট লেখা ~২ সেকেন্ড cache-এ জমে একসাথে যায়;
 * sync/umount/reboot সাথে সাথে লেখে। ফাইলের পুরো ব্লকগুলো পাশাপাশি হলে এক লেখায়।
 *
 * vnode cache: প্রতিটি inode-এর একটাই vnode (mount point ঠিক রাখতে জরুরি)।
 * মুছে না ফেলা পর্যন্ত vnode মেমোরিতে থাকে। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/block.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/clock.h>
#include <rozos/compiler.h>
#include <rozos/printf.h>
#include <rozos/random.h>
#include <rozos/journal.h>                              /* ধাপ ৪১ণ */
#include <rozos/sched.h>     /* ধাপ ৪১স: kmutex */
#include <rozos/timer.h>                                /* ধাপ ৩৭প: fsck-এর সময় */
int kernel_cmdline_has(const char *word);

#define EXT2_MAGIC              0xEF53
#define EXT2_ROOT_INO           2
#define EXT2_NDIR_BLOCKS        12
#define EXT2_RUN_BYTES          (256 * 1024)   /* ধাপ ২৫খ: এক লেখায় সর্বোচ্চ পাশাপাশি ব্লক */

#define EXT2_INCOMPAT_FILETYPE  0x0002
#define EXT2_INCOMPAT_RECOVER   0x0004   /* ধাপ ৪১ণ: journal-এ অসমাপ্ত কাজ আছে (ext3) */
#define EXT2_COMPAT_HAS_JOURNAL 0x0004
#define EXT2_INCOMPAT_FLEX_BG   0x0200   /* ধাপ ২৪ঘ: bitmap/inode table যেকোনো group-এ (আমরা শুধু ঠিকানা পড়ি) */
#define EXT2_RO_SPARSE_SUPER    0x0001
#define EXT2_RO_LARGE_FILE      0x0002
#define EXT2_RO_BTREE_DIR       0x0004
#define EXT2_INDEX_FL           0x00001000
#define EXT2_IMMUTABLE_FL       0x00000010   /* ধাপ ১৯ছ: chattr +i (Linux-এর মতো) */

#define S_IFMT   0xF000
#define S_IFDIR  0x4000
#define S_IFREG  0x8000
#define S_IFCHR  0x2000
#define S_IFLNK  0xA000                                 /* ধাপ ৩৭প (fsck) */

#define FT_REG   1
#define FT_DIR   2
#define FT_SYMLINK 7                                       /* ধাপ ৪১ঞ */

#define EXT2_MAX_FILE 0xFFFFFFFFULL           /* ধাপ ৩৭ড: শুধু large_file ছাড়া ডিস্কে (rev 0) — নইলে ext2_max_file() */

struct ext2_super {
    uint32_t inodes_count, blocks_count, r_blocks_count, free_blocks_count, free_inodes_count;
    uint32_t first_data_block, log_block_size, log_frag_size;
    uint32_t blocks_per_group, frags_per_group, inodes_per_group;
    uint32_t mtime, wtime;
    uint16_t mnt_count, max_mnt_count, magic, state, errors, minor_rev_level;
    uint32_t lastcheck, checkinterval, creator_os, rev_level;
    uint16_t def_resuid, def_resgid;
    uint32_t first_ino;
    uint16_t inode_size, block_group_nr;
    uint32_t feature_compat, feature_incompat, feature_ro_compat;
    uint8_t  uuid[16];
    char     volume_name[16];
} ROZ_PACKED;

struct ext2_gd {
    uint32_t block_bitmap, inode_bitmap, inode_table;
    uint16_t free_blocks, free_inodes, used_dirs, pad;
    uint32_t reserved[3];
} ROZ_PACKED;

struct ext2_inode {
    uint16_t mode, uid;
    uint32_t size, atime, ctime, mtime, dtime;
    uint16_t gid, links;
    uint32_t blocks, flags, osd1;
    uint32_t block[15];
    uint32_t generation, file_acl, size_high, faddr;
    uint8_t  osd2[12];
};   /* সব ফিল্ড স্বাভাবিকভাবেই aligned — packed লাগে না (আকার 128, নিচে যাচাই) */

/* কম্পাইলের সময় আকার যাচাই (C99-তে static_assert নেই) */
typedef char ext2_inode_size_check[(sizeof(struct ext2_inode) == 128) ? 1 : -1];
typedef char ext2_gd_size_check[(sizeof(struct ext2_gd) == 32) ? 1 : -1];

struct ext2_dirent {
    uint32_t inode;
    uint16_t rec_len;
    uint8_t  name_len, file_type;
    char     name[];
} ROZ_PACKED;

struct ext2_vnode;

struct ext2_fs {
    struct block_device *dev;
    uint8_t  sb_raw[1024];
    struct ext2_super *sb;
    struct ext2_gd *gdt;
    uint32_t block_size, ptrs_per_block, groups, inode_size;
    uint32_t gdt_block;
    int      read_only;
    struct ext2_vnode *vnodes;
    struct ext2_fs *next_mounted;          /* ধাপ ৩৭প: বন্ধের সময় "clean" লেখার তালিকা */
    /* ধাপ ৪১ঠ: একটা block bitmap হাতে রেখে একসাথে অনেক ব্লক নেওয়া/ছাড়া (bm_begin … bm_end) */
    uint8_t *bm;
    uint32_t bm_group;
    int      bm_valid, bm_dirty, bm_depth;
    uint32_t hint_group, hint_bit;         /* এই group-এ এর আগের সব bit ভরা */
    int      maperr;                       /* ধাপ ৪২ঞ: get_run ০ দিলে কেন: ০ = সত্যিই ফাঁকা, নইলে -EIO/-ENOMEM (জানা যায়নি) */
    int      werr;                         /* ধাপ ৪১জ: শেষ ব্যর্থ বরাদ্দের কারণ (-ENOSPC/-EIO/-ENOMEM; ০ = বরাদ্দ ব্যর্থ হয়নি) */
    struct ext2_vnode **vhash;             /* ধাপ ৪১ঝ: inode নম্বর → vnode (NULL = তালিকা ধরে খোঁজা) */
    uint32_t vcount;                       /* ধাপ ৪১ঝ: তালিকায় কয়টা */
    struct journal *j;                     /* ধাপ ৪১থ: NULL = journal ছাড়া */
    int      jdepth;                       /* একটা কাজের ভেতরে আরেকটা (release) হলে মাঝে commit নয় */
    uint32_t jgen;                         /* hint_bit কোন commit-এর পরের */
    uint8_t *busy;                         /* bm-এর সাথে: ডিস্কে commit হওয়া চেহারায় ব্যবহৃত block */
    /* ধাপ ৪১ধ: journal যোগ করা */
    int      jbusy;                        /* যোগ চলছে: umount নয়, "clean" চিহ্ন নয় */
    int      unsure;                       /* যাচাই হয়নি (nofsck) বা কিছু সারানো যায়নি */
    uint32_t err_seq;                      /* mount-এর সময়ের block_dev_err_seq */
};

struct ext2_vnode {
    struct vnode vn;                       /* প্রথম সদস্য */
    struct ext2_fs *fs;
    uint32_t ino;
    struct ext2_inode inode;
    struct ext2_vnode *next;
    struct ext2_vnode *hnext;              /* ধাপ ৪১ঝ: vhash-এর একই ঘরের পরেরটা */
    int orphan;                            /* ধাপ ৪১থ: superblock-এর orphan তালিকায় আছে */
};

static const struct vnode_ops ext2_ops;

static inline struct ext2_vnode *EV(struct vnode *vn) { return (struct ext2_vnode *)vn; }
static inline uint32_t now32(void) { return (uint32_t)clock_unix_time(); }

/* ---------- নিম্নস্তরের I/O ---------- */

/* ধাপ ৩৬য (hardening ১): নষ্ট ডিস্কের ব্লক নম্বর — 0 (মানে "নেই") বা ফাইলসিস্টেমের বাইরে। একবার লেখে, পরে চুপ। */
static int blk_bad(struct ext2_fs *fs, uint32_t blk, const char *what)
{
    static int told;
    if (blk != 0 && blk < fs->sb->blocks_count) return 0;
    if (told++ < 8) kprintf("[ext2] %s: bad block number %u (filesystem has %u) - ignored\n", what, blk,
                            fs->sb->blocks_count);
    return 1;
}

static int read_block(struct ext2_fs *fs, uint32_t blk, void *buf)
{
    if (blk_bad(fs, blk, "read")) return -EIO;          /* ধাপ ৩৬য */
    return journal_read(fs->j, fs->dev, (uint64_t)blk * fs->block_size, buf, fs->block_size);   /* ৪১থ */
}

static int write_block(struct ext2_fs *fs, uint32_t blk, const void *buf)
{
    if (blk_bad(fs, blk, "write")) return -EIO;         /* ধাপ ৩৬য */
    return journal_write(fs->j, fs->dev, (uint64_t)blk * fs->block_size, buf, fs->block_size);
}

static int write_super(struct ext2_fs *fs)
{
    fs->sb->wtime = now32();
    return journal_write(fs->j, fs->dev, 1024, fs->sb_raw, 1024);
}

/* ধাপ ৩৭ড: একটা ফাইলের সর্বোচ্চ মাপ — আগে সবসময় ৪ GiB (মাপের ওপরের ৩২ বিট লেখা হতো না)। এখন ব্লক-পয়েন্টার
 * যতদূর পৌঁছায় (১২ সরাসরি + single/double/triple indirect; ৪ KiB ব্লকে ~৪ TiB), লজিক্যাল ব্লক নম্বর ৩২ বিটে।
 * rev 0 ডিস্কে (large_file চালু করা যায় না) আগের মতো ৪ GiB − ১। */
static uint64_t ext2_max_file(struct ext2_fs *fs)
{
    uint64_t P = fs->ptrs_per_block, nblk = 12 + P + P * P + P * P * P;
    if (fs->sb->rev_level == 0) return EXT2_MAX_FILE;
    if (nblk > 0xFFFFFFFFULL) nblk = 0xFFFFFFFFULL;
    return nblk * fs->block_size;
}

/* ধাপ ৩৭ড: মাপ inode-এ — সাধারণ ফাইলে ওপরের ৩২ বিট size_high-এ; ২ GiB ছাড়ালে large_file চালু (Linux-এর মতো,
 * superblock লিখে)। ফোল্ডার আর অন্য ধরন আগের মতো (rev 0-তে ওই ঘর dir_acl)। */
static void ext2_set_size(struct ext2_vnode *ev, uint64_t size)
{
    struct ext2_fs *fs = ev->fs;
    ev->inode.size = (uint32_t)size;
    if ((ev->inode.mode & S_IFMT) != S_IFREG) return;
    ev->inode.size_high = (uint32_t)(size >> 32);
    if (size > 0x7FFFFFFFULL && fs->sb->rev_level >= 1 && !(fs->sb->feature_ro_compat & EXT2_RO_LARGE_FILE)) {
        fs->sb->feature_ro_compat |= EXT2_RO_LARGE_FILE;
        write_super(fs);
    }
}

static int write_gd(struct ext2_fs *fs, uint32_t g)
{
    return journal_write(fs->j, fs->dev, (uint64_t)fs->gdt_block * fs->block_size + g * sizeof(struct ext2_gd),
                         &fs->gdt[g], sizeof(struct ext2_gd));
}

static uint64_t inode_offset(struct ext2_fs *fs, uint32_t ino)
{
    uint32_t g = (ino - 1) / fs->sb->inodes_per_group;
    uint32_t i = (ino - 1) % fs->sb->inodes_per_group;
    return (uint64_t)fs->gdt[g].inode_table * fs->block_size + (uint64_t)i * fs->inode_size;
}

static int read_inode(struct ext2_fs *fs, uint32_t ino, struct ext2_inode *out)
{
    if (ino == 0 || ino > fs->sb->inodes_count) {
        return -EINVAL;
    }
    return journal_read(fs->j, fs->dev, inode_offset(fs, ino), out, sizeof(*out));
}

/* শুধু প্রথম 128 বাইট লেখা হয় — বড় inode-এর বাকি অংশ (ext. fields) অক্ষত থাকে */
static int write_inode(struct ext2_vnode *ev)
{
    return journal_write(ev->fs->j, ev->fs->dev, inode_offset(ev->fs, ev->ino), &ev->inode, sizeof(ev->inode));
}

/* ধাপ ৩৮ছ: তৈরির সময় — ext4-এর মতো বড় inode-এর বাড়তি অংশে: 128-এ i_extra_isize (২ বাইট),
 * 144-এ i_crtime (128 + 16)। 128-বাইট inode-এর পুরনো ডিস্কে জায়গা নেই → 0 (অজানা, "Created: -")। */
#define EXT2_XTRA_ISIZE  32u
#define EXT2_CRTIME_OFF  16u                     /* বাড়তি অংশের শুরু থেকে */
static uint32_t read_crtime(struct ext2_fs *fs, uint32_t ino)
{
    uint8_t x[20];
    uint32_t extra;
    if (fs->inode_size < 128 + EXT2_XTRA_ISIZE) return 0;
    if (journal_read(fs->j, fs->dev, inode_offset(fs, ino) + 128, x, sizeof(x)) < 0) return 0;
    extra = (uint32_t)x[0] | ((uint32_t)x[1] << 8);
    if (extra < EXT2_CRTIME_OFF + 4 || 128 + extra > fs->inode_size) return 0;
    return (uint32_t)x[16] | ((uint32_t)x[17] << 8) | ((uint32_t)x[18] << 16) | ((uint32_t)x[19] << 24);
}

/* নতুন inode-এর বাড়তি অংশ (raw = পুরো inode-এর বাফার, শূন্য করা) */
static void put_crtime(uint8_t *raw, uint32_t isz, uint32_t t)
{
    if (isz < 128 + EXT2_XTRA_ISIZE) return;
    raw[128] = (uint8_t)EXT2_XTRA_ISIZE;
    raw[129] = 0;
    raw[128 + EXT2_CRTIME_OFF + 0] = (uint8_t)t;
    raw[128 + EXT2_CRTIME_OFF + 1] = (uint8_t)(t >> 8);
    raw[128 + EXT2_CRTIME_OFF + 2] = (uint8_t)(t >> 16);
    raw[128 + EXT2_CRTIME_OFF + 3] = (uint8_t)(t >> 24);
}

/* ধাপ ৪২ড: মালিক Linux-এর জায়গায় — নিচের ১৬ বিট uid/gid ঘরে, ওপরের ১৬ বিট osd2-র ৪ আর ৬ নম্বর বাইটে
 * (l_i_uid_high, l_i_gid_high)। আগের সব ফাইলে সবগুলো 0 = root */
static uint32_t inode_uid(const struct ext2_inode *i) { return i->uid | (uint32_t)i->osd2[4] << 16 | (uint32_t)i->osd2[5] << 24; }
static uint32_t inode_gid(const struct ext2_inode *i) { return i->gid | (uint32_t)i->osd2[6] << 16 | (uint32_t)i->osd2[7] << 24; }
static void inode_set_owner(struct ext2_inode *i, uint32_t uid, uint32_t gid)
{
    i->uid = (uint16_t)uid;
    i->gid = (uint16_t)gid;
    i->osd2[4] = (uint8_t)(uid >> 16);
    i->osd2[5] = (uint8_t)(uid >> 24);
    i->osd2[6] = (uint8_t)(gid >> 16);
    i->osd2[7] = (uint8_t)(gid >> 24);
}

static void sync_vnode_fields(struct ext2_vnode *ev)
{
    struct vnode *vn = &ev->vn;
    uint16_t fmt = ev->inode.mode & S_IFMT;
    vn->type = (fmt == S_IFDIR) ? VNODE_DIR : (fmt == S_IFCHR) ? VNODE_CHARDEV :
               (fmt == S_IFLNK) ? VNODE_SYMLINK : VNODE_FILE;   /* ধাপ ৪১ঞ: symlink (আগে সাধারণ ফাইল) */
    vn->mode = ev->inode.mode & 0xFFF;
    vn->size = ev->inode.size;
    if (fmt == S_IFREG && (ev->fs->sb->feature_ro_compat & EXT2_RO_LARGE_FILE)) {
        vn->size |= (uint64_t)ev->inode.size_high << 32;
    }
    vn->mtime = ev->inode.mtime;
    vn->atime = ev->inode.atime;                 /* ধাপ ৩৮ছ */
    vn->nlink = ev->inode.links;
    vn->flags = ev->inode.flags & EXT2_IMMUTABLE_FL;   /* ধাপ ১৯ছ */
    vn->uid = inode_uid(&ev->inode);             /* ধাপ ৪২ড */
    vn->gid = inode_gid(&ev->inode);
}

/* ---------- bitmap বরাদ্দ ---------- */

/* ধাপ ৪১ঠ: from-এর আগে সব ভরা। ৪১থ: busy (NULL হতে পারে)-তে ভরা bit-ও নেওয়া যায় না */
static int find_and_set_bit(uint8_t *bm, const uint8_t *busy, uint32_t count, uint32_t from)
{
    uint32_t i;
    for (i = from; i < count; i++) {
        if ((i & 7) == 0 && i + 8 <= count && bm[i >> 3] == 0xFF) {
            i += 7;
            continue;
        }
        if (!((bm[i >> 3] | (busy ? busy[i >> 3] : 0)) & (1u << (i & 7)))) {
            bm[i >> 3] |= (uint8_t)(1u << (i & 7));
            return (int)i;
        }
    }
    return -1;
}

static uint32_t blocks_in_group(struct ext2_fs *fs, uint32_t g)
{
    uint32_t start = fs->sb->first_data_block + g * fs->sb->blocks_per_group;
    uint32_t n = fs->sb->blocks_count - start;
    return n < fs->sb->blocks_per_group ? n : fs->sb->blocks_per_group;
}

/* ---------- ধাপ ৪১ঠ: block bitmap একসাথে ----------
 * আগে প্রতিটা ব্লক নিতে/ছাড়তে bitmap পড়া + লেখা, group descriptor আর superblock লেখা হতো (৭০০ MB কপিতে প্রায়
 * ৯ লাখ ছোট লেখা)। এখন bm_begin/bm_end-এর ভেতরে বদলগুলো হাতের bitmap-এ জমে, group বদলালে বা শেষে একবার লেখা।
 * bm_end-এর পরে হাতের কপি আর বৈধ নয় — block cache-ই আসল। সব mount-এর lock-এর ভেতরে। */
static int bm_flush(struct ext2_fs *fs)
{
    int e1, e2, e3;
    if (!fs->bm_dirty) return 0;
    fs->bm_dirty = 0;
    e1 = write_block(fs, fs->gdt[fs->bm_group].block_bitmap, fs->bm);
    e2 = write_gd(fs, fs->bm_group);
    e3 = write_super(fs);
    return e1 < 0 || e2 < 0 || e3 < 0 ? -EIO : 0;
}

static void bm_begin(struct ext2_fs *fs) { fs->bm_depth++; }

static int bm_end(struct ext2_fs *fs)
{
    int err;
    if (--fs->bm_depth > 0) return 0;
    err = bm_flush(fs);
    fs->bm_valid = 0;
    return err;
}

/* group g-এর bitmap হাতে আনা (bm_begin-এর ভেতরে) */
static int bm_load(struct ext2_fs *fs, uint32_t g)
{
    int err;
    if (fs->bm_valid && fs->bm_group == g) return 0;
    if ((err = bm_flush(fs)) < 0) return err;
    fs->bm_valid = 0;
    if (!fs->bm && !(fs->bm = (uint8_t *)kmalloc(fs->block_size))) return -ENOMEM;
    if (read_block(fs, fs->gdt[g].block_bitmap, fs->bm) < 0) return -EIO;
    if (fs->j) {
        /* ধাপ ৪১থ: এখনো commit না হওয়া মোছার block আবার দেওয়া যাবে না — বিদ্যুৎ গেলে পুরোনো ফাইলটা ফিরে আসে, তার
         * block-এ তখন অন্যের ডেটা থাকত। তাই ডিস্কে commit হওয়া চেহারায় যা ব্যবহৃত তা-ও "ভরা" */
        if (!fs->busy && !(fs->busy = (uint8_t *)kmalloc(fs->block_size))) return -ENOMEM;
        memcpy(fs->busy, fs->bm, fs->block_size);
        journal_older(fs->j, fs->gdt[g].block_bitmap, fs->busy);
        if (fs->jgen != journal_gen(fs->j)) {           /* commit হয়েছে: আটকে থাকা block এখন পাওয়া যাবে */
            fs->jgen = journal_gen(fs->j);
            fs->hint_bit = 0;
        }
    }
    fs->bm_group = g;
    fs->bm_valid = 1;
    return 0;
}

/* শূন্য-করা একটা নতুন ব্লক; ব্যর্থ হলে 0।
 * ধাপ ২৫খ: zero = 0 হলে শূন্য লেখা বাদ — যে ডেটা-ব্লক এখনই পুরোটা নতুন ডেটায় ঢাকা পড়বে */
static uint32_t alloc_block(struct ext2_fs *fs, uint32_t goal_group, int zero)
{
    uint8_t *z = NULL;
    uint32_t i, result = 0;
    int io = 0;                                         /* ধাপ ৪১জ: ডিস্ক পড়া/লেখা ব্যর্থ হয়েছিল */

    fs->werr = -ENOSPC;
    if (fs->sb->free_blocks_count == 0) {
        return 0;
    }
    if (zero && !(z = (uint8_t *)kzalloc(fs->block_size))) {
        fs->werr = -ENOMEM;
        return 0;
    }
    bm_begin(fs);                                       /* ধাপ ৪১ঠ */
    for (i = 0; i < fs->groups && !result; i++) {
        uint32_t g = (goal_group + i) % fs->groups;
        int bit, err;
        if (fs->gdt[g].free_blocks == 0) {
            continue;
        }
        err = bm_load(fs, g);
        if (err == -ENOMEM) {
            bm_end(fs);
            kfree(z);
            fs->werr = -ENOMEM;
            return 0;
        }
        if (err < 0) {
            io = 1;
            continue;
        }
        bit = find_and_set_bit(fs->bm, fs->j ? fs->busy : NULL, blocks_in_group(fs, g), fs->hint_group == g ? fs->hint_bit : 0);
        if (bit < 0) {
            continue;
        }
        fs->hint_group = g;
        fs->hint_bit = (uint32_t)bit + 1;
        fs->bm_dirty = 1;
        fs->gdt[g].free_blocks--;
        fs->sb->free_blocks_count--;
        result = fs->sb->first_data_block + g * fs->sb->blocks_per_group + (uint32_t)bit;
    }
    if (bm_end(fs) < 0) {
        io = 1;
        result = 0;
    }
    /* ৪১থ: শূন্য সরাসরি (journal-এ নয়): commit হওয়া চেহারায় block-টা খালি, আর commit-এর আগেই এটা ডিস্কে যায় */
    if (result && zero) block_write_bytes(fs->dev, (uint64_t)result * fs->block_size, z, fs->block_size);
    kfree(z);
    if (result) fs->werr = 0;
    else if (io) fs->werr = -EIO;                       /* ধাপ ৪১জ: আগে ডিস্কের ভুলও "জায়গা নেই" */
    return result;
}

/* meta (ধাপ ৪১থ): indirect বা ফোল্ডারের block — journal-এ এর কপি থাকতে পারে */
static void free_block(struct ext2_fs *fs, uint32_t blk, int meta)
{
    uint32_t g, bit;

    if (blk < fs->sb->first_data_block || blk >= fs->sb->blocks_count) {
        return;
    }
    g = (blk - fs->sb->first_data_block) / fs->sb->blocks_per_group;
    bit = (blk - fs->sb->first_data_block) % fs->sb->blocks_per_group;
    bm_begin(fs);                                       /* ধাপ ৪১ঠ */
    if (bm_load(fs, g) == 0 && (fs->bm[bit >> 3] & (1u << (bit & 7)))) {
        fs->bm[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
        fs->bm_dirty = 1;
        fs->gdt[g].free_blocks++;
        fs->sb->free_blocks_count++;
        if (fs->hint_group == g && bit < fs->hint_bit) fs->hint_bit = bit;
        if (meta) journal_forget(fs->j, blk);
    }
    bm_end(fs);
}

static uint32_t alloc_inode(struct ext2_fs *fs, int is_dir, uint32_t goal_group)
{
    uint8_t *bm;
    uint32_t i, result = 0;
    int io = 0;                                         /* ধাপ ৪১জ */

    fs->werr = -ENOSPC;
    if (fs->sb->free_inodes_count == 0) {
        return 0;
    }
    bm = (uint8_t *)kmalloc(fs->block_size);
    if (!bm) {
        fs->werr = -ENOMEM;
        return 0;
    }
    for (i = 0; i < fs->groups && !result; i++) {
        uint32_t g = (goal_group + i) % fs->groups;
        int bit;
        if (fs->gdt[g].free_inodes == 0) {
            continue;
        }
        if (read_block(fs, fs->gdt[g].inode_bitmap, bm) < 0) {
            io = 1;
            continue;
        }
        bit = find_and_set_bit(bm, NULL, fs->sb->inodes_per_group, 0);
        if (bit < 0 || g * fs->sb->inodes_per_group + (uint32_t)bit + 1 < fs->sb->first_ino) {
            continue;                                   /* সংরক্ষিত inode কখনো নয় */
        }
        if (write_block(fs, fs->gdt[g].inode_bitmap, bm) < 0) {
            io = 1;
            break;
        }
        fs->gdt[g].free_inodes--;
        if (is_dir) {
            fs->gdt[g].used_dirs++;
        }
        fs->sb->free_inodes_count--;
        write_gd(fs, g);
        write_super(fs);
        result = g * fs->sb->inodes_per_group + (uint32_t)bit + 1;
    }
    kfree(bm);
    if (result) fs->werr = 0;
    else if (io) fs->werr = -EIO;
    return result;
}

static void free_inode(struct ext2_fs *fs, uint32_t ino, int is_dir)
{
    uint8_t *bm;
    uint32_t g = (ino - 1) / fs->sb->inodes_per_group;
    uint32_t bit = (ino - 1) % fs->sb->inodes_per_group;

    if (ino == 0 || ino > fs->sb->inodes_count) return;   /* ধাপ ৩৬য */
    bm = (uint8_t *)kmalloc(fs->block_size);
    if (!bm || read_block(fs, fs->gdt[g].inode_bitmap, bm) < 0) {
        kfree(bm);
        return;
    }
    if (bm[bit >> 3] & (1u << (bit & 7))) {
        bm[bit >> 3] &= (uint8_t)~(1u << (bit & 7));
        write_block(fs, fs->gdt[g].inode_bitmap, bm);
        fs->gdt[g].free_inodes++;
        if (is_dir && fs->gdt[g].used_dirs) {
            fs->gdt[g].used_dirs--;
        }
        fs->sb->free_inodes_count++;
        write_gd(fs, g);
        write_super(fs);
    }
    kfree(bm);
}

/* ---------- logical → physical ব্লক ---------- */

static uint32_t group_of_inode(struct ext2_fs *fs, uint32_t ino)
{
    return (ino - 1) / fs->sb->inodes_per_group;
}

/* *slot শূন্য হলে create = 1 এ নতুন ব্লক বসায়; ফেরত ব্লক নম্বর (0 = নেই/ব্যর্থ)।
 * ধাপ ২৫খ: zero = 0 → নতুন ব্লক শূন্য করা হয় না (get_block-এর create = 2) */
static uint32_t ensure_slot(struct ext2_vnode *ev, uint32_t *slot, int create, int *dirty, int zero)
{
    if (*slot == 0 && create) {
        uint32_t b = alloc_block(ev->fs, group_of_inode(ev->fs, ev->ino), zero);
        if (b) {
            *slot = b;
            ev->inode.blocks += ev->fs->block_size / 512;
            *dirty = 1;
        }
    }
    return *slot;
}

/* create: 0 = শুধু খোঁজা, 1 = না থাকলে নতুন (শূন্য-করা), 2 = ধাপ ২৫খ: নতুন ডেটা-ব্লক
 * শূন্য না করে (লেখক পুরো ব্লক এখনই লিখবে; indirect ব্লক সবসময় শূন্য) */
/* ধাপ ৪১ঙ: block[]-এ ব্লক নম্বর নেই — ছোট symlink (লেখা block[]-এর ভেতরেই) আর ডিভাইস/FIFO/socket inode (সেখানে ডিভাইস
 * নম্বর)। Linux-এর ডিস্কে এদের ব্লক ভেবে পড়া/লেখা/মুক্ত করলে অন্য ফাইলের ডেটা নষ্ট হতো */
static int no_block_map(const struct ext2_vnode *ev)
{
    uint16_t ft = ev->inode.mode & S_IFMT;
    if (ft == S_IFREG || ft == S_IFDIR) return 0;
    if (ft == S_IFLNK && ev->inode.blocks > (ev->inode.file_acl ? ev->fs->block_size / 512 : 0)) return 0;   /* বড় symlink */
    return 1;
}

/* ধাপ ৪১ঠ: lblock থেকে শুরু করে ডিস্কে পাশাপাশি যতগুলো ব্লক (max পর্যন্ত, একই indirect ব্লকের ভেতরে), *cnt-এ;
 * ফেরত প্রথমটা (0 = নেই)। আগে প্রতিটা ব্লকের জন্য indirect ব্লক আলাদা পড়া, লেখা আর inode লেখা হতো।
 * create-এ শেষে নেওয়া ব্লকটা পাশাপাশি না হলেও ফাইলেই বসে — লেখক পরের বারে সেটা পায় (আগের মতোই)। */
static uint32_t get_run(struct ext2_vnode *ev, uint32_t lblock, int create, uint32_t max, uint32_t *cnt)
{
    struct ext2_fs *fs = ev->fs;
    uint32_t P = fs->ptrs_per_block, path[3], depth, top, blk, i;
    uint32_t *buf;
    int dirty = 0;

    *cnt = 1;
    fs->maperr = 0;                              /* ধাপ ৪২ঞ */
    if (no_block_map(ev)) return 0;              /* ধাপ ৪১ঙ */
    if (lblock < EXT2_NDIR_BLOCKS) {
        blk = ensure_slot(ev, &ev->inode.block[lblock], create, &dirty, create != 2);
        while (blk && *cnt < max && lblock + *cnt < EXT2_NDIR_BLOCKS) {
            uint32_t nb = ensure_slot(ev, &ev->inode.block[lblock + *cnt], create, &dirty, create != 2);
            if (nb != blk + *cnt || nb >= fs->sb->blocks_count) break;
            (*cnt)++;
        }
        if (dirty) write_inode(ev);
        return blk && blk_bad(fs, blk, "data") ? 0 : blk;   /* ধাপ ৩৬য: নষ্ট নম্বর = ফাঁকা (লেখায় "ভরা") */
    }
    lblock -= EXT2_NDIR_BLOCKS;
    if (lblock < P) {
        depth = 1; top = 12; path[0] = lblock;
    } else if ((lblock -= P) < P * P) {
        depth = 2; top = 13; path[0] = lblock / P; path[1] = lblock % P;
    } else {
        lblock -= P * P;
        if (lblock / (P * P) >= P) return 0;            /* সীমার বাইরে */
        depth = 3; top = 14; path[0] = lblock / (P * P); path[1] = (lblock / P) % P; path[2] = lblock % P;
    }

    blk = ensure_slot(ev, &ev->inode.block[top], create, &dirty, 1);
    if (dirty) write_inode(ev);
    if (!blk) return 0;

    buf = (uint32_t *)kmalloc(fs->block_size);
    if (!buf) { fs->maperr = -ENOMEM; return 0; }
    for (i = 0; i < depth; i++) {
        int bdirty = 0;
        if (read_block(fs, blk, buf) < 0) { fs->maperr = -EIO; blk = 0; break; }   /* ধাপ ৪২ঞ: আগে "ফাঁকা" ধরা হতো */
        ensure_slot(ev, &buf[path[i]], create, &bdirty, i + 1 < depth || create != 2);
        if (i + 1 == depth && buf[path[i]]) {
            while (*cnt < max && path[i] + *cnt < P) {
                uint32_t nb = ensure_slot(ev, &buf[path[i] + *cnt], create, &bdirty, create != 2);
                if (nb != buf[path[i]] + *cnt || nb >= fs->sb->blocks_count) break;
                (*cnt)++;
            }
        }
        if (bdirty) {
            write_block(fs, blk, buf);
            write_inode(ev);
        }
        blk = buf[path[i]];
        if (!blk) break;
    }
    kfree(buf);
    return blk && blk_bad(fs, blk, "data") ? 0 : blk;   /* ধাপ ৩৬য */
}

static uint32_t get_block(struct ext2_vnode *ev, uint32_t lblock, int create)
{
    uint32_t cnt;
    return get_run(ev, lblock, create, 1, &cnt);
}

/* first_lblock থেকে শুরু করে সব ব্লক মুক্ত (truncate) — level = এই ব্লকের নিচে কয় স্তর */
static int free_tree(struct ext2_vnode *ev, uint32_t blk, uint32_t level, uint64_t base, uint64_t first)
{
    struct ext2_fs *fs = ev->fs;
    uint32_t P = fs->ptrs_per_block, i;
    uint64_t span = 1;
    uint32_t *buf = (uint32_t *)kmalloc(fs->block_size);
    int changed = 0;

    for (i = 1; i < level; i++) span *= P;
    if (!buf || read_block(fs, blk, buf) < 0) {
        kfree(buf);
        return 0;
    }
    for (i = 0; i < P; i++) {
        uint64_t cbase = base + (uint64_t)i * span;
        if (cbase + span <= first || !buf[i]) {
            continue;
        }
        if (level > 1) {
            free_tree(ev, buf[i], level - 1, cbase, first);
        }
        if (cbase >= first) {
            free_block(fs, buf[i], level > 1 || (ev->inode.mode & S_IFMT) == S_IFDIR);
            ev->inode.blocks -= fs->block_size / 512;
            buf[i] = 0;
            changed = 1;
        }
    }
    if (changed) write_block(fs, blk, buf);
    kfree(buf);
    return 0;
}

static void free_blocks_from(struct ext2_vnode *ev, uint64_t first)
{
    struct ext2_fs *fs = ev->fs;
    uint64_t P = fs->ptrs_per_block;
    uint64_t base[3];
    uint32_t i;
    uint16_t ft = ev->inode.mode & S_IFMT;

    /* ছোট symlink ও device ফাইলে block[]-এ ব্লক নম্বর নয়, লেখা/নম্বর থাকে — মুক্ত করা যাবে না */
    if (ft != S_IFREG && ft != S_IFDIR && !(ft == S_IFLNK &&
        ev->inode.blocks > (ev->inode.file_acl ? fs->block_size / 512 : 0))) return;

    bm_begin(fs);                                       /* ধাপ ৪১ঠ: সব ছাড়া একসাথে */
    for (i = (uint32_t)(first < EXT2_NDIR_BLOCKS ? first : EXT2_NDIR_BLOCKS); i < EXT2_NDIR_BLOCKS; i++) {
        if (ev->inode.block[i]) {
            free_block(fs, ev->inode.block[i], ft == S_IFDIR);
            ev->inode.blocks -= fs->block_size / 512;
            ev->inode.block[i] = 0;
        }
    }
    base[0] = EXT2_NDIR_BLOCKS;
    base[1] = base[0] + P;
    base[2] = base[1] + P * P;
    for (i = 0; i < 3; i++) {
        uint32_t *slot = &ev->inode.block[12 + i];
        if (!*slot) continue;
        free_tree(ev, *slot, i + 1, base[i], first);
        if (base[i] >= first) {
            free_block(fs, *slot, 1);
            ev->inode.blocks -= fs->block_size / 512;
            *slot = 0;
        }
    }
    bm_end(fs);
    write_inode(ev);
}

/* ---------- vnode cache ---------- */

/* ধাপ ৪১ঝ: আগে একবার দেখা প্রতিটা ফাইল চিরকাল তালিকায় থাকত আর খোঁজা হতো এক এক করে (লাখ ফাইলে RAM আর সময়
 * দুটোই বাড়ত)। এখন inode নম্বরের hash, আর VCACHE_MAX পেরোলে নতুন VCACHE_KEEP-টার পরের কেউ-ব্যবহার-না-করা
 * সাধারণ ফাইলের vnode বাদ (ext2 inode সাথে সাথে ডিস্কে লেখে, তাই হারানোর কিছু নেই; ফোল্ডার থাকে — তাদের
 * vn.parent-এ অন্যরা দেখে)। umount-এ সব মুক্ত */
#define VCACHE_MAX  4096
#define VCACHE_KEEP 1024
#define VHASH_SIZE  4096

static void vhash_remove(struct ext2_fs *fs, struct ext2_vnode *ev)
{
    struct ext2_vnode **pp;
    if (!fs->vhash) return;
    for (pp = &fs->vhash[ev->ino & (VHASH_SIZE - 1)]; *pp; pp = &(*pp)->hnext) {
        if (*pp == ev) { *pp = ev->hnext; ev->hnext = NULL; return; }
    }
}

static void trim_vcache(struct ext2_fs *fs)
{
    struct ext2_vnode **pp = &fs->vnodes, *ev;
    uint32_t pos = 0;
    if (fs->vcount <= VCACHE_MAX) return;
    while ((ev = *pp) != NULL) {
        if (pos++ >= VCACHE_KEEP && ev->vn.refcount == 0 && ev->vn.type == VNODE_FILE && ev->inode.links > 0 &&
            ev->ino != EXT2_ROOT_INO) {
            *pp = ev->next;
            vhash_remove(fs, ev);
            fs->vcount--;
            kfree(ev);
            continue;
        }
        pp = &ev->next;
    }
}

static struct ext2_vnode *get_vnode(struct ext2_fs *fs, uint32_t ino, struct vnode *parent)
{
    struct ext2_vnode *ev;
    if (!fs->vhash) fs->vhash = (struct ext2_vnode **)kzalloc(VHASH_SIZE * sizeof(*fs->vhash));   /* ধাপ ৪১ঝ */
    for (ev = fs->vhash ? fs->vhash[ino & (VHASH_SIZE - 1)] : fs->vnodes; ev; ev = fs->vhash ? ev->hnext : ev->next) {
        if (ev->ino == ino) {
            vnode_ref(&ev->vn);
            return ev;
        }
    }
    ev = (struct ext2_vnode *)kzalloc(sizeof(*ev));
    if (!ev) return NULL;
    if (read_inode(fs, ino, &ev->inode) < 0) {
        kfree(ev);
        return NULL;
    }
    ev->fs = fs;
    ev->ino = ino;
    ev->vn.ops = &ext2_ops;
    ev->vn.fs_data = fs;
    ev->vn.inode = ino;
    ev->vn.refcount = 1;
    sync_vnode_fields(ev);
    ev->vn.btime = read_crtime(fs, ino);         /* ধাপ ৩৮ছ */
    if (ev->vn.type == VNODE_DIR) {
        ev->vn.parent = parent;
    }
    if (parent) {
        ev->vn.mount = parent->mount;
    }
    ev->next = fs->vnodes;
    fs->vnodes = ev;
    if (fs->vhash) {                             /* ধাপ ৪১ঝ */
        ev->hnext = fs->vhash[ino & (VHASH_SIZE - 1)];
        fs->vhash[ino & (VHASH_SIZE - 1)] = ev;
    }
    fs->vcount++;
    trim_vcache(fs);
    return ev;
}

static void drop_from_cache(struct ext2_vnode *ev)
{
    struct ext2_vnode **pp;
    for (pp = &ev->fs->vnodes; *pp; pp = &(*pp)->next) {
        if (*pp == ev) {
            *pp = ev->next;
            vhash_remove(ev->fs, ev);            /* ধাপ ৪১ঝ */
            ev->fs->vcount--;
            return;
        }
    }
}

/* ধাপ ৪১থ: নাম নেই অথচ খোলা (links = 0) — বিদ্যুৎ গেলে জায়গাটা যেন ফেরে: s_last_orphan → inode → তার dtime-এ পরেরটা।
 * তালিকার সবার vnode মেমোরিতেই থাকে (খোলা)। mount-এ ext2_orphans মুক্ত করে */
#define EXT2_SB_ORPHAN 232

static uint32_t get_le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static void orphan_add(struct ext2_vnode *ev)
{
    struct ext2_fs *fs = ev->fs;
    if (!fs->j || ev->orphan) return;
    ev->orphan = 1;
    ev->inode.dtime = get_le32(fs->sb_raw + EXT2_SB_ORPHAN);
    write_inode(ev);
    put_le32(fs->sb_raw + EXT2_SB_ORPHAN, ev->ino);
    write_super(fs);
}

static void orphan_del(struct ext2_vnode *ev)
{
    struct ext2_fs *fs = ev->fs;
    struct ext2_vnode *p;
    if (!ev->orphan) return;
    ev->orphan = 0;
    if (get_le32(fs->sb_raw + EXT2_SB_ORPHAN) == ev->ino) {
        put_le32(fs->sb_raw + EXT2_SB_ORPHAN, ev->inode.dtime);
        write_super(fs);
        return;
    }
    for (p = fs->vnodes; p; p = p->next) {
        if (p->orphan && p->inode.dtime == ev->ino) {
            p->inode.dtime = ev->inode.dtime;
            write_inode(p);
            return;
        }
    }
}

/* লিংক শূন্য: ব্লক ও inode মুক্ত */
static void destroy_inode(struct ext2_vnode *ev)
{
    int is_dir = (ev->inode.mode & S_IFMT) == S_IFDIR;
    orphan_del(ev);                                     /* ধাপ ৪১থ */
    free_blocks_from(ev, 0);
    ev->inode.size = 0;
    ev->inode.size_high = 0;
    ev->inode.dtime = now32();
    write_inode(ev);
    free_inode(ev->fs, ev->ino, is_dir);
    drop_from_cache(ev);
    kfree(ev);
}

/* ---------- ফাইল অপারেশন ---------- */

/* ধাপ ৩৮ছ-এর relatime: এখন পড়লে atime লিখতে হবে? */
static int atime_due(const struct ext2_vnode *ev, uint32_t now)
{
    uint32_t at = ev->inode.atime;
    return !ev->fs->read_only && !(ev->inode.flags & EXT2_IMMUTABLE_FL) && now &&
           (at <= ev->inode.mtime || at <= ev->inode.ctime || now - at >= 86400u || at > now);
}

static int64_t ext2_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    struct ext2_vnode *ev = EV(vn);
    struct ext2_fs *fs = ev->fs;
    uint8_t *out = (uint8_t *)buf;
    size_t done = 0;

    if (off >= vn->size) return 0;
    if (len > vn->size - off) len = (size_t)(vn->size - off);
    if (no_block_map(ev)) {                      /* ধাপ ৪১ঙ: ছোট symlink-এর লেখা block[]-এ (৬০ বাইট পর্যন্ত) */
        if ((ev->inode.mode & S_IFMT) != S_IFLNK || off >= sizeof(ev->inode.block)) return 0;
        if (len > sizeof(ev->inode.block) - off) len = (size_t)(sizeof(ev->inode.block) - off);
        memcpy(out, (const uint8_t *)ev->inode.block + off, len);
        return (int64_t)len;
    }

    while (done < len) {
        uint32_t lblock = (uint32_t)((off + done) / fs->block_size);
        uint32_t in = (uint32_t)((off + done) % fs->block_size);
        size_t n = fs->block_size - in;
        /* ধাপ ৩৬প: ডিস্কে পাশাপাশি পরের ব্লকগুলোও (২৫৬ KiB পর্যন্ত) একবারে — আগে প্রতিটা
         * ব্লক আলাদা ডাক (block_lock প্রতিবার); block layer-এর read-ahead-ও পুরো মাপ দেখে */
        uint32_t nb, maxnb = (uint32_t)((256 * 1024) / fs->block_size);
        uint32_t need = (uint32_t)((in + (len - done) + fs->block_size - 1) / fs->block_size);
        uint32_t pblk = get_run(ev, lblock, 0, need < maxnb ? need : maxnb, &nb);   /* ধাপ ৪১ঠ */
        if (n > len - done) n = len - done;
        if (pblk == 0) {
            /* ধাপ ৪২ঞ: ব্লকের তালিকা পড়া যায়নি (ডিস্ক নষ্ট বা খুলে নেওয়া) — আগে এখানে শূন্য যেত, কপি চুপচাপ নষ্ট হতো */
            if (fs->maperr) return done ? (int64_t)done : fs->maperr;
            memset(out + done, 0, n);                  /* sparse ফাইলের ফাঁকা অংশ */
        } else {
            n += (size_t)(nb - 1) * fs->block_size;
            if (n > len - done) n = len - done;
            if (block_read_bytes(fs->dev, (uint64_t)pblk * fs->block_size + in, out + done, n) < 0) {
                return done ? (int64_t)done : -EIO;
            }
        }
        done += n;
    }
    /* ধাপ ৩৮ছ: শেষ পড়ার সময় — Linux-এর relatime: পড়া আগের পরিবর্তনের চেয়ে পুরনো হলে বা ২৪ ঘণ্টা
     * পেরোলে তবেই inode লেখা (প্রতি পড়ায় নয়) */
    if (done) {
        uint32_t now = now32();
        if (atime_due(ev, now)) {
            ev->inode.atime = now;
            vn->atime = now;
            write_inode(ev);
        }
    }
    return (int64_t)done;
}

/* ধাপ ৪১ঠ: off থেকে ডিস্কে পাশাপাশি কত বাইট (vfs.c-র wait_unlocked) */
static int64_t ext2_map(struct vnode *vn, uint64_t off, size_t len, uint64_t *dev_off)
{
    struct ext2_vnode *ev = EV(vn);
    uint32_t bs = ev->fs->block_size, in = (uint32_t)(off % bs), cnt, pblk;
    uint64_t n;
    if (no_block_map(ev) || off >= vn->size) return 0;
    if (len > EXT2_RUN_BYTES) len = EXT2_RUN_BYTES;
    if (len > vn->size - off) len = (size_t)(vn->size - off);
    pblk = get_run(ev, (uint32_t)(off / bs), 0, (uint32_t)((in + len + bs - 1) / bs), &cnt);
    if (!pblk) return 0;
    *dev_off = (uint64_t)pblk * bs + in;
    n = (uint64_t)cnt * bs - in;
    return (int64_t)(n < len ? n : len);
}

/* ধাপ ৪২ঝ: vfs.c shared_read — atime লিখতে হলে সাধারণ পথ (তার পরের পড়াগুলো আর নয়) */
static int64_t ext2_share_map(struct vnode *vn, uint64_t off, size_t len, uint64_t *dev_off)
{
    return atime_due(EV(vn), now32()) ? 0 : ext2_map(vn, off, len, dev_off);
}

static int64_t ext2_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    struct ext2_vnode *ev = EV(vn);
    struct ext2_fs *fs = ev->fs;
    const uint8_t *in_buf = (const uint8_t *)buf;
    size_t done = 0;
    int err = -ENOSPC;                                  /* ধাপ ৪১জ: ব্যর্থ হলে কারণ */

    if (fs->read_only) return -EROFS;
    if (len == 0) return 0;
    if (no_block_map(ev)) return -EPERM;         /* ধাপ ৪১ঙ: symlink/ডিভাইস inode-এ লেখা নয় */
    if (off >= ext2_max_file(fs)) return -EFBIG;                     /* ধাপ ৩৭ড: সীমা ext2_max_file() */
    if (off + len > ext2_max_file(fs)) len = (size_t)(ext2_max_file(fs) - off);   /* যতটা ধরে (আধা লেখা) */

    while (done < len) {
        uint32_t lblock = (uint32_t)((off + done) / fs->block_size);
        uint32_t in = (uint32_t)((off + done) % fs->block_size);
        size_t n = fs->block_size - in;
        uint32_t pblk;
        if (in == 0 && len - done >= 2 * (size_t)fs->block_size) {
            /* ধাপ ২৫খ: পুরো ব্লকগুলো — ডিস্কে পাশাপাশি যতগুলো পড়ে (২৫৬ KiB পর্যন্ত) এক লেখায়,
             * তাতে block layer এক USB কমান্ডে পাঠায়। আগে প্রতি ব্লক আলাদা লেখা ছিল।
             * নতুন ব্লক শূন্য করা হয় না (create = 2) — এখনই পুরোটা লেখা হচ্ছে। */
            uint32_t run_max = EXT2_RUN_BYTES / fs->block_size, cnt = 1;
            if (run_max > (len - done) / fs->block_size) run_max = (uint32_t)((len - done) / fs->block_size);
            fs->werr = 0;
            bm_begin(fs);                               /* ধাপ ৪১ঠ: ব্লকগুলো একসাথে নেওয়া, ডেটার আগে হিসাব লেখা */
            pblk = get_run(ev, lblock, 2, run_max, &cnt);
            if (bm_end(fs) < 0) { err = -EIO; break; }
            if (!pblk) { err = fs->werr ? fs->werr : -EIO; break; }   /* ডিস্ক ভরা (৪১জ: বা ডিস্কের ভুল) */
            if (block_write_bytes(fs->dev, (uint64_t)pblk * fs->block_size, in_buf + done,
                                  (size_t)cnt * fs->block_size) < 0) {
                err = -EIO;                             /* ধাপ ৪১জ */
                break;
            }
            done += (size_t)cnt * fs->block_size;
            continue;
        }
        if (n > len - done) n = len - done;
        fs->werr = 0;
        pblk = get_block(ev, lblock, (in == 0 && n == fs->block_size) ? 2 : 1);
        if (!pblk) { err = fs->werr ? fs->werr : -EIO; break; }   /* ডিস্ক ভরা (৪১জ: বা ডিস্কের ভুল) */
        if (block_write_bytes(fs->dev, (uint64_t)pblk * fs->block_size + in, in_buf + done, n) < 0) {
            err = -EIO;                                 /* ধাপ ৪১জ */
            break;
        }
        done += n;
    }
    if (off + done > vn->size) {
        vn->size = off + done;
        ext2_set_size(ev, vn->size);                    /* ধাপ ৩৭ড: ৪ GiB-এর ওপরেও */
    }
    ev->inode.mtime = ev->inode.ctime = now32();
    vn->mtime = ev->inode.mtime;
    write_inode(ev);
    return done ? (int64_t)done : err;
}

static int ext2_truncate(struct vnode *vn, uint64_t size)
{
    struct ext2_vnode *ev = EV(vn);
    struct ext2_fs *fs = ev->fs;

    if (fs->read_only) return -EROFS;
    if (size > ext2_max_file(fs)) return -EFBIG;       /* ধাপ ৩৭ড */
    if (size < vn->size) {
        uint64_t keep = (size + fs->block_size - 1) / fs->block_size;
        uint32_t tail = (uint32_t)(size % fs->block_size);
        free_blocks_from(ev, keep);
        if (tail) {                                     /* শেষ ব্লকের বাকি অংশ শূন্য */
            uint32_t pblk = get_block(ev, (uint32_t)(size / fs->block_size), 0);
            if (pblk) {
                uint8_t *z = (uint8_t *)kzalloc(fs->block_size - tail);
                if (z) {
                    block_write_bytes(fs->dev, (uint64_t)pblk * fs->block_size + tail, z, fs->block_size - tail);
                    kfree(z);
                }
            }
        }
    }
    vn->size = size;
    ext2_set_size(ev, size);                            /* ধাপ ৩৭ড */
    ev->inode.mtime = ev->inode.ctime = now32();
    vn->mtime = ev->inode.mtime;
    return write_inode(ev);
}

/* ---------- ডিরেক্টরি ---------- */

typedef int (*dir_visit_t)(struct ext2_dirent *e, void *ctx);

/* সব এন্ট্রিতে visit; visit 1 ফেরত দিলে থামে (1 ফেরত দেয়), ত্রুটি হলে <0 */
static int walk_dir(struct ext2_vnode *dir, dir_visit_t visit, void *ctx)
{
    struct ext2_fs *fs = dir->fs;
    uint32_t nblocks = (uint32_t)((dir->vn.size + fs->block_size - 1) / fs->block_size), b;
    uint8_t *buf = (uint8_t *)kmalloc(fs->block_size);
    int r = 0, err = 0;

    if (!buf) return -ENOMEM;
    for (b = 0; b < nblocks && r == 0; b++) {
        uint32_t pblk = get_block(dir, b, 0), pos = 0;
        /* ধাপ ৪২ঞ: না-পড়া ব্লক বাদ দিয়ে বাকিগুলো দেখা, কিন্তু না মিললে "নেই" নয়, ভুল (আগে ভরা ফোল্ডারও খালি মনে হতো) */
        if (!pblk) { if (fs->maperr) err = fs->maperr; continue; }
        if (read_block(fs, pblk, buf) < 0) { err = -EIO; continue; }
        while (pos + 8 <= fs->block_size) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + pos);
            if (e->rec_len < 8 || pos + e->rec_len > fs->block_size) break;   /* নষ্ট এন্ট্রি */
            if (e->inode && 8u + e->name_len > e->rec_len) break;            /* ধাপ ৩৬য: নাম এন্ট্রির বাইরে */
            if (e->inode && (r = visit(e, ctx)) != 0) break;
            pos += e->rec_len;
        }
    }
    kfree(buf);
    return r ? r : err;
}

struct find_ctx {
    const char *name;
    size_t len;
    uint32_t ino;
    uint8_t type;
};

static int find_visit(struct ext2_dirent *e, void *ctx)
{
    struct find_ctx *f = (struct find_ctx *)ctx;
    if (e->name_len == f->len && !memcmp(e->name, f->name, f->len)) {
        f->ino = e->inode;
        f->type = e->file_type;
        return 1;
    }
    return 0;
}

static int ext2_lookup(struct vnode *dir, const char *name, struct vnode **out)
{
    struct find_ctx f;
    struct ext2_vnode *child;
    int r;

    f.name = name;
    f.len = strlen(name);
    f.ino = 0;
    if (f.len > 255) return -ENAMETOOLONG;
    r = walk_dir(EV(dir), find_visit, &f);
    if (r < 0) return r;                         /* ধাপ ৪২ঞ */
    if (!r || !f.ino) return -ENOENT;
    child = get_vnode(EV(dir)->fs, f.ino, dir);
    if (!child) return -EIO;
    *out = &child->vn;
    return 0;
}

struct readdir_ctx {
    uint64_t want;
    uint64_t seen;
    struct vfs_dirent *out;
    struct ext2_fs *fs;
};

static int readdir_visit(struct ext2_dirent *e, void *ctx)
{
    struct readdir_ctx *r = (struct readdir_ctx *)ctx;
    if ((e->name_len == 1 && e->name[0] == '.') ||
        (e->name_len == 2 && e->name[0] == '.' && e->name[1] == '.')) {
        return 0;                                       /* "." ও ".." দেখানো হয় না */
    }
    if (r->seen++ == r->want) {
        struct ext2_inode ino;
        memcpy(r->out->name, e->name, e->name_len);
        r->out->name[e->name_len] = '\0';
        r->out->inode = e->inode;
        r->out->size = 0;
        r->out->type = (e->file_type == FT_DIR) ? VNODE_DIR : (e->file_type == FT_SYMLINK) ? VNODE_SYMLINK : VNODE_FILE;
        if (read_inode(r->fs, e->inode, &ino) == 0) {
            r->out->size = ino.size;
            r->out->type = ((ino.mode & S_IFMT) == S_IFDIR) ? VNODE_DIR :
                           ((ino.mode & S_IFMT) == S_IFLNK) ? VNODE_SYMLINK : VNODE_FILE;   /* ধাপ ৪১ঞ */
        }
        return 1;
    }
    return 0;
}

static int ext2_readdir(struct vnode *dir, uint64_t index, struct vfs_dirent *out)
{
    struct readdir_ctx r;
    int res;
    r.want = index;
    r.seen = 0;
    r.out = out;
    r.fs = EV(dir)->fs;
    res = walk_dir(EV(dir), readdir_visit, &r);
    return res;                                         /* 1 = পাওয়া গেছে, 0 = শেষ, <0 = ত্রুটি */
}

/* ধাপ ৪১ছ: অবস্থান = ফোল্ডারের ভেতরের বাইট। মোছা এন্ট্রি আগেরটার rec_len-এ ঢুকে যায় (তার বাইট থেকে যায়), তাই প্রতিবার
 * ব্লকের শুরু থেকে আসল সীমানা ধরে হাঁটা, আর *pos বা তার পরের প্রথম জীবিত এন্ট্রি নেওয়া */
/* ধাপ ৪২aq: না-পড়া ব্লক পেরিয়ে পরের ব্লকে নাম পেলে ভুলটা হারিয়ে যেত (শেষ ব্লক নষ্ট হলেই শুধু জানা যেত)। এখন অবস্থানে
 * এই চিহ্ন থাকে: বাকি সব নাম দেখানোর পরে -EIO। rewind (lseek 0) চিহ্নও মোছে */
#define RDPOS_ERR (1ULL << 62)

static int ext2_readdir_pos(struct vnode *dir, uint64_t *pos, struct vfs_dirent *out)
{
    struct ext2_vnode *ev = EV(dir);
    struct ext2_fs *fs = ev->fs;
    uint32_t bs = fs->block_size, nblocks = (uint32_t)((dir->size + bs - 1) / bs), b;
    uint8_t *buf = (uint8_t *)kmalloc(bs);
    uint64_t at = *pos & ~RDPOS_ERR;
    int r = 0, err = (*pos & RDPOS_ERR) ? -EIO : 0;

    if (!buf) return -ENOMEM;
    for (b = (uint32_t)(at / bs); b < nblocks && r == 0; b++) {
        uint32_t pblk = get_block(ev, b, 0), q = 0, from = (b == at / bs) ? (uint32_t)(at % bs) : 0;
        if (!pblk) { if (fs->maperr) err = fs->maperr; continue; }               /* ধাপ ৪২ঞ: walk_dir-এর মতো */
        if (read_block(fs, pblk, buf) < 0) { err = -EIO; continue; }
        while (q + 8 <= bs) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + q);
            if (e->rec_len < 8 || q + e->rec_len > bs) break;                  /* নষ্ট এন্ট্রি */
            if (e->inode && 8u + e->name_len > e->rec_len) break;
            if (q >= from && e->inode) {
                struct readdir_ctx rc;
                rc.want = 0;
                rc.seen = 0;
                rc.out = out;
                rc.fs = fs;
                if (readdir_visit(e, &rc) == 1) {                             /* "." আর ".." বাদ দেয় */
                    *pos = ((uint64_t)b * bs + q + e->rec_len) | (err ? RDPOS_ERR : 0);
                    r = 1;
                    break;
                }
            }
            q += e->rec_len;
        }
    }
    kfree(buf);
    if (r == 0 && err) return err;               /* ধাপ ৪২ঞ: বাকি সব নাম দেখানোর পরে; *pos থাকে, তাই আবার ডাকলেও ভুল */
    if (r == 0) *pos = (uint64_t)nblocks * bs;
    return r;
}

/* ধাপ ৪১ছ: utimensat — inode-এর atime/mtime ডিস্কে (ctime = এখন) */
static int ext2_settimes(struct vnode *vn, int64_t at, int64_t mt)
{
    struct ext2_vnode *ev = EV(vn);
    if (ev->fs->read_only) return -EROFS;
    if (at != VFS_TIME_OMIT) { ev->inode.atime = (uint32_t)at; vn->atime = (uint64_t)(uint32_t)at; }
    if (mt != VFS_TIME_OMIT) { ev->inode.mtime = (uint32_t)mt; vn->mtime = (uint64_t)(uint32_t)mt; }
    ev->inode.ctime = now32();
    return write_inode(ev) < 0 ? -EIO : 0;
}

static uint16_t rec_len_for(size_t name_len)
{
    return (uint16_t)((8 + name_len + 3) & ~3u);
}

/* ডিরেক্টরিতে এন্ট্রি যোগ (জায়গা না থাকলে নতুন ব্লক) */
static int add_entry(struct ext2_vnode *dir, const char *name, uint32_t ino, uint8_t ftype)
{
    struct ext2_fs *fs = dir->fs;
    size_t len = strlen(name);
    uint16_t need = rec_len_for(len);
    uint32_t nblocks = (uint32_t)(dir->vn.size / fs->block_size), b;
    uint8_t *buf = (uint8_t *)kmalloc(fs->block_size);
    int done = 0;

    if (!buf) return -ENOMEM;
    for (b = 0; b < nblocks && !done; b++) {
        uint32_t pblk = get_block(dir, b, 0), pos = 0;
        if (!pblk && !fs->maperr) continue;
        if (!pblk || read_block(fs, pblk, buf) < 0) {   /* ধাপ ৪২ঞ: ওখানে একই নাম আছে কিনা জানা নেই */
            kfree(buf);
            return -EIO;
        }
        while (pos + 8 <= fs->block_size) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + pos);
            uint16_t used = e->inode ? rec_len_for(e->name_len) : 0;
            if (e->rec_len < 8) break;
            /* ধাপ ৩৬য: নষ্ট এন্ট্রি — ব্লকের বাইরে, ৪-এর গুণিতক নয়, বা নাম এন্ট্রির বাইরে; এখানে লিখলে বাফারের বাইরে লেখা হত */
            if (pos + e->rec_len > fs->block_size || (e->rec_len & 3) || used > e->rec_len) break;
            if (e->rec_len - used >= need) {
                struct ext2_dirent *n = e;
                if (e->inode) {
                    n = (struct ext2_dirent *)(buf + pos + used);
                    n->rec_len = (uint16_t)(e->rec_len - used);
                    e->rec_len = used;
                }
                n->inode = ino;
                n->name_len = (uint8_t)len;
                n->file_type = ftype;
                memcpy(n->name, name, len);
                write_block(fs, pblk, buf);
                done = 1;
                break;
            }
            pos += e->rec_len;
        }
    }
    if (!done) {                                        /* নতুন ব্লক */
        uint32_t pblk;
        struct ext2_dirent *n = (struct ext2_dirent *)buf;
        fs->werr = 0;
        pblk = get_block(dir, nblocks, 1);
        if (!pblk) {
            kfree(buf);
            return fs->werr ? fs->werr : -EIO;          /* ধাপ ৪১জ: আগে সবসময় -ENOSPC */
        }
        memset(buf, 0, fs->block_size);
        n->inode = ino;
        n->rec_len = (uint16_t)fs->block_size;
        n->name_len = (uint8_t)len;
        n->file_type = ftype;
        memcpy(n->name, name, len);
        write_block(fs, pblk, buf);
        dir->vn.size += fs->block_size;
        dir->inode.size = (uint32_t)dir->vn.size;
    }
    kfree(buf);
    dir->inode.flags &= ~EXT2_INDEX_FL;                /* htree আর সঠিক নয় */
    dir->inode.mtime = dir->inode.ctime = now32();
    dir->vn.mtime = dir->inode.mtime;
    return write_inode(dir);
}

static int remove_entry(struct ext2_vnode *dir, const char *name)
{
    struct ext2_fs *fs = dir->fs;
    size_t len = strlen(name);
    uint32_t nblocks = (uint32_t)(dir->vn.size / fs->block_size), b;
    uint8_t *buf = (uint8_t *)kmalloc(fs->block_size);
    int found = 0;

    if (!buf) return -ENOMEM;
    for (b = 0; b < nblocks && !found; b++) {
        uint32_t pblk = get_block(dir, b, 0), pos = 0;
        struct ext2_dirent *prev = NULL;
        if (!pblk || read_block(fs, pblk, buf) < 0) continue;
        while (pos + 8 <= fs->block_size) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + pos);
            if (e->rec_len < 8) break;
            if (pos + e->rec_len > fs->block_size || 8u + e->name_len > e->rec_len) break;   /* ধাপ ৩৬য */
            if (e->inode && e->name_len == len && !memcmp(e->name, name, len)) {
                if (prev) {
                    prev->rec_len = (uint16_t)(prev->rec_len + e->rec_len);
                } else {
                    e->inode = 0;                       /* ব্লকের প্রথম এন্ট্রি — শুধু খালি চিহ্ন */
                }
                write_block(fs, pblk, buf);
                found = 1;
                break;
            }
            prev = e;
            pos += e->rec_len;
        }
    }
    kfree(buf);
    if (!found) return -ENOENT;
    dir->inode.flags &= ~EXT2_INDEX_FL;
    dir->inode.mtime = dir->inode.ctime = now32();
    dir->vn.mtime = dir->inode.mtime;
    return write_inode(dir);
}

/* ধাপ ৪১ঝ: rename-এ পুরোনো ফাইলের ওপর — এন্ট্রির inode নম্বর এক লেখায় নতুন ফাইলেরটা (আগে আগে মোছা হতো, তারপর
 * নতুন নাম বসত — মাঝখানে বিদ্যুৎ গেলে নামটাই থাকত না) */
static int retarget_entry(struct ext2_vnode *dir, const char *name, uint32_t ino, uint8_t ftype)
{
    struct ext2_fs *fs = dir->fs;
    size_t len = strlen(name);
    uint32_t nblocks = (uint32_t)(dir->vn.size / fs->block_size), b;
    uint8_t *buf = (uint8_t *)kmalloc(fs->block_size);
    int found = 0, err = 0;

    if (!buf) return -ENOMEM;
    for (b = 0; b < nblocks && !found; b++) {
        uint32_t pblk = get_block(dir, b, 0), pos = 0;
        if (!pblk || read_block(fs, pblk, buf) < 0) continue;
        while (pos + 8 <= fs->block_size) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + pos);
            if (e->rec_len < 8) break;
            if (pos + e->rec_len > fs->block_size || 8u + e->name_len > e->rec_len) break;
            if (e->inode && e->name_len == len && !memcmp(e->name, name, len)) {
                e->inode = ino;
                e->file_type = ftype;
                err = write_block(fs, pblk, buf);
                found = 1;
                break;
            }
            pos += e->rec_len;
        }
    }
    kfree(buf);
    if (!found) return -ENOENT;
    if (err < 0) return -EIO;
    dir->inode.mtime = dir->inode.ctime = now32();
    dir->vn.mtime = dir->inode.mtime;
    return write_inode(dir);
}

static int ext2_create(struct vnode *dirvn, const char *name, enum vnode_type type, struct vnode **out)
{
    struct ext2_vnode *dir = EV(dirvn), *child;
    struct ext2_fs *fs = dir->fs;
    struct find_ctx f;
    struct ext2_inode ino;
    uint32_t inum, t = now32();
    int is_dir = (type == VNODE_DIR), err;
    size_t len = strlen(name);

    if (fs->read_only) return -EROFS;
    if (type != VNODE_FILE && type != VNODE_DIR) return -EINVAL;
    if (len == 0 || len > 255 || strchr(name, '/')) return -EINVAL;
    f.name = name; f.len = len; f.ino = 0;
    err = walk_dir(dir, find_visit, &f);
    if (err) return err > 0 ? -EEXIST : err;     /* ধাপ ৪২ঞ: ফোল্ডার পড়া না গেলে একই নাম দুবার নয় */

    inum = alloc_inode(fs, is_dir, group_of_inode(fs, dir->ino));
    if (!inum) return fs->werr ? fs->werr : -ENOSPC;   /* ধাপ ৪১জ: ডিস্কের ভুল হলে -EIO */

    memset(&ino, 0, sizeof(ino));
    ino.mode = (uint16_t)(is_dir ? (S_IFDIR | 0755) : (S_IFREG | 0644));
    ino.links = (uint16_t)(is_dir ? 2 : 1);
    ino.atime = ino.ctime = ino.mtime = t;
    {
        struct vnode who;                        /* ধাপ ৪২ড: যে বানাচ্ছে সে-ই মালিক */
        memset(&who, 0, sizeof(who));
        vfs_new_owner(&who);
        inode_set_owner(&ino, who.uid, who.gid);
    }
    {
        /* পুরো inode (128 বাইটের বড় হলেও) শূন্য করে লেখা — আগের মুছে ফেলা inode-এর
         * পুরনো বাড়তি ফিল্ড যেন না থেকে যায় */
        uint8_t *raw = (uint8_t *)kzalloc(fs->inode_size);
        int werr;
        if (!raw) {
            free_inode(fs, inum, is_dir);
            return -ENOMEM;
        }
        memcpy(raw, &ino, sizeof(ino));
        put_crtime(raw, fs->inode_size, t);      /* ধাপ ৩৮ছ: তৈরির সময় (বড় inode হলে) */
        werr = journal_write(fs->j, fs->dev, inode_offset(fs, inum), raw, fs->inode_size);
        kfree(raw);
        if (werr < 0) {
            free_inode(fs, inum, is_dir);
            return -EIO;
        }
    }

    child = get_vnode(fs, inum, dirvn);
    if (!child) {
        free_inode(fs, inum, is_dir);
        return -ENOMEM;
    }

    if (is_dir) {
        /* "." ও ".." */
        uint8_t *buf = (uint8_t *)kzalloc(fs->block_size);
        uint32_t pblk;
        struct ext2_dirent *d1, *d2;
        fs->werr = buf ? 0 : -ENOMEM;
        pblk = buf ? get_block(child, 0, 1) : 0;
        if (!pblk) {
            int e = fs->werr ? fs->werr : -EIO;         /* ধাপ ৪১জ: আগে সবসময় -ENOSPC */
            kfree(buf);
            child->inode.links = 0;
            vnode_unref(&child->vn);
            destroy_inode(child);
            return e;
        }
        d1 = (struct ext2_dirent *)buf;
        d1->inode = inum; d1->rec_len = 12; d1->name_len = 1; d1->file_type = FT_DIR; d1->name[0] = '.';
        d2 = (struct ext2_dirent *)(buf + 12);
        d2->inode = dir->ino; d2->rec_len = (uint16_t)(fs->block_size - 12); d2->name_len = 2;
        d2->file_type = FT_DIR; d2->name[0] = '.'; d2->name[1] = '.';
        write_block(fs, pblk, buf);
        kfree(buf);
        child->inode.size = fs->block_size;
        write_inode(child);
        sync_vnode_fields(child);
    }

    err = add_entry(dir, name, inum, (uint8_t)(is_dir ? FT_DIR : FT_REG));
    if (err < 0) {
        /* vn.nlink আগের মানেই থাকে, তাই unref-এ release হয় না — destroy একবারই */
        child->inode.links = 0;
        vnode_unref(&child->vn);
        destroy_inode(child);
        return err;
    }
    if (is_dir) {
        dir->inode.links++;                             /* নতুন ডিরেক্টরির ".." */
        dir->vn.nlink = dir->inode.links;
        write_inode(dir);
    }
    *out = &child->vn;
    return 0;
}

static int ext2_unlink(struct vnode *dirvn, const char *name);
#ifndef EMLINK
#define EMLINK 31
#endif

/* ধাপ ৪১ঞ: symlink — নতুন inode (S_IFLNK, 0777)। ৬০ বাইটের কম লেখা inode-এর block[]-এ ("fast", ব্লক নেই — Linux-এর
 * মতো), বড় হলে সাধারণ ডেটা-ব্লকে। ডিরেক্টরি-এন্ট্রির ধরন ৭ */
static int ext2_symlink(struct vnode *dirvn, const char *name, const char *target)
{
    struct ext2_vnode *dir = EV(dirvn), *child;
    struct vnode *vn;
    size_t tl = strlen(target);
    int err;
    if (dir->fs->read_only) return -EROFS;
    if (tl == 0 || tl >= dir->fs->block_size) return -ENAMETOOLONG;
    err = ext2_create(dirvn, name, VNODE_FILE, &vn);
    if (err < 0) return err;
    child = EV(vn);
    if (tl < sizeof(child->inode.block)) {
        memset(child->inode.block, 0, sizeof(child->inode.block));
        memcpy(child->inode.block, target, tl);
        child->inode.size = (uint32_t)tl;
    } else {
        int64_t w = ext2_write(vn, 0, target, tl);   /* এখনো S_IFREG — সাধারণ লেখা */
        if (w != (int64_t)tl) err = w < 0 ? (int)w : -EIO;
    }
    child->inode.mode = (uint16_t)(S_IFLNK | 0777);
    if (!err) err = write_inode(child) < 0 ? -EIO : 0;
    sync_vnode_fields(child);
    if (!err) err = retarget_entry(dir, name, child->ino, FT_SYMLINK);
    vnode_unref(vn);
    if (err < 0) ext2_unlink(dirvn, name);       /* অর্ধেক তৈরি — বাদ */
    return err;
}

/* ধাপ ৪১ঞ: hard link — একই inode-এর আরেকটা নাম (links বাড়ে); ফোল্ডার নয় (vfs_link দেখে) */
static int ext2_link(struct vnode *dirvn, const char *name, struct vnode *target)
{
    struct ext2_vnode *dir = EV(dirvn), *t = EV(target);
    uint16_t fmt = t->inode.mode & S_IFMT;
    size_t len = strlen(name);
    int err;
    if (dir->fs->read_only) return -EROFS;
    if (t->fs != dir->fs) return -EXDEV;
    if (fmt == S_IFDIR) return -EPERM;
    if (t->inode.links == 0) return -ENOENT;
    if (t->inode.links >= 65000) return -EMLINK;
    if (len == 0 || len > 255 || strchr(name, '/')) return -EINVAL;
    err = add_entry(dir, name, t->ino, (uint8_t)(fmt == S_IFLNK ? FT_SYMLINK : FT_REG));
    if (err < 0) return err;
    t->inode.links++;
    t->inode.ctime = now32();
    target->nlink = t->inode.links;
    return write_inode(t) < 0 ? -EIO : 0;
}

static int ext2_unlink(struct vnode *dirvn, const char *name)
{
    struct ext2_vnode *dir = EV(dirvn), *child;
    struct vnode *cvn;
    int is_dir, err;

    if (dir->fs->read_only) return -EROFS;
    err = ext2_lookup(dirvn, name, &cvn);
    if (err < 0) return err;
    child = EV(cvn);
    is_dir = (child->inode.mode & S_IFMT) == S_IFDIR;

    err = remove_entry(dir, name);
    if (err < 0) {
        vnode_unref(cvn);
        return err;
    }
    if (is_dir) {
        child->inode.links = 0;                         /* "." আর parent-এর এন্ট্রি দুটোই গেল */
        if (dir->inode.links > 2) dir->inode.links--;   /* ".." */
        dir->vn.nlink = dir->inode.links;
        write_inode(dir);
    } else if (child->inode.links) {
        child->inode.links--;
    }
    child->inode.ctime = now32();
    write_inode(child);
    child->vn.nlink = child->inode.links;
    if (!child->inode.links && cvn->refcount > 1) orphan_add(child);   /* ধাপ ৪১থ */
    /* কেউ খুলে না রাখলে এখনই মুক্ত হবে (release), নইলে শেষ close-এ */
    vnode_unref(cvn);
    return 0;
}

/* ধাপ ১৫ক: ডিরেক্টরির ".." নতুন parent-এ */
static int set_dotdot(struct ext2_vnode *dir, uint32_t parent_ino)
{
    struct ext2_fs *fs = dir->fs;
    uint32_t pblk = get_block(dir, 0, 0), pos = 0;
    uint8_t *buf;
    int done = 0;
    if (!pblk) return -EIO;
    buf = (uint8_t *)kmalloc(fs->block_size);
    if (!buf) return -ENOMEM;
    if (read_block(fs, pblk, buf) == 0) {
        while (pos + 8 <= fs->block_size) {
            struct ext2_dirent *e = (struct ext2_dirent *)(buf + pos);
            if (e->rec_len < 8 || pos + e->rec_len > fs->block_size) break;   /* ধাপ ৩৬য */
            if (e->inode && e->name_len == 2 && e->name[0] == '.' && e->name[1] == '.') {
                e->inode = parent_ino;
                done = write_block(fs, pblk, buf) == 0;
                break;
            }
            pos += e->rec_len;
        }
    }
    kfree(buf);
    return done ? 0 : -EIO;
}

/* ধাপ ১৫ক: নাম বদল / সরানো — নতুন এন্ট্রি যোগ, পুরোনোটা সরানো (inode একই থাকে) */
static int ext2_rename(struct vnode *odvn, const char *oname, struct vnode *ndvn, const char *nname)
{
    struct ext2_vnode *od = EV(odvn), *nd = EV(ndvn), *c;
    struct ext2_fs *fs = od->fs;
    struct find_ctx f, g;
    struct ext2_inode ino;
    size_t nl = strlen(nname);
    int is_dir, err;

    if (fs->read_only) return -EROFS;
    if (nd->fs != fs) return -EXDEV;
    if (nl == 0 || nl > 255 || strchr(nname, '/')) return -EINVAL;
    f.name = oname; f.len = strlen(oname); f.ino = 0;
    err = walk_dir(od, find_visit, &f);
    if (err < 0) return err;                     /* ধাপ ৪২ঞ */
    if (!err || !f.ino) return -ENOENT;
    if (read_inode(fs, f.ino, &ino) < 0) return -EIO;
    is_dir = (ino.mode & S_IFMT) == S_IFDIR;
    g.name = nname; g.len = nl; g.ino = 0;
    err = walk_dir(nd, find_visit, &g);
    if (err < 0) return err;                     /* ধাপ ৪২ঞ */
    if (err > 0 && g.ino) {
        struct ext2_inode t;
        struct vnode *cvn;
        struct ext2_vnode *child;
        if (g.ino == f.ino) return 0;
        if (read_inode(fs, g.ino, &t) < 0) return -EIO;
        if ((t.mode & S_IFMT) == S_IFDIR || is_dir) return -EEXIST;
        /* ধাপ ৪১ঝ: আগের ফাইল বদলে যায় — নামটা এক লেখায় নতুন inode-এ, তারপর পুরোনো নাম মোছা, শেষে আগের
         * ফাইলের একটা link কমানো (কেউ খুলে না রাখলে তখনই মুক্ত)। মাঝখানে বিদ্যুৎ গেলেও নতুন নামটা থাকে */
        err = ext2_lookup(ndvn, nname, &cvn);
        if (err < 0) return err;
        child = EV(cvn);
        err = retarget_entry(nd, nname, f.ino, f.type);
        if (err < 0) {
            vnode_unref(cvn);
            return err;
        }
        err = remove_entry(od, oname);
        if (child->inode.links) child->inode.links--;
        child->inode.ctime = now32();
        write_inode(child);
        child->vn.nlink = child->inode.links;
        if (!child->inode.links && cvn->refcount > 1) orphan_add(child);   /* ধাপ ৪১থ */
        vnode_unref(cvn);
        return err < 0 ? err : 0;
    }
    err = add_entry(nd, nname, f.ino, f.type);
    if (err < 0) return err;
    err = remove_entry(od, oname);
    if (err < 0) {
        remove_entry(nd, nname);
        return err;
    }
    if (is_dir && od != nd) {
        for (c = fs->vnodes; c; c = c->next) {
            if (c->ino == f.ino) { c->vn.parent = ndvn; break; }
        }
        if (!c) {
            struct ext2_vnode *tmp = get_vnode(fs, f.ino, ndvn);
            if (tmp) {
                set_dotdot(tmp, nd->ino);
                vnode_unref(&tmp->vn);
            }
        } else {
            set_dotdot(c, nd->ino);
        }
        if (od->inode.links > 2) od->inode.links--;
        od->vn.nlink = od->inode.links;
        write_inode(od);
        nd->inode.links++;
        nd->vn.nlink = nd->inode.links;
        write_inode(nd);
    }
    return 0;
}

static void ext2_release(struct vnode *vn)
{
    struct ext2_vnode *ev = EV(vn);
    if (ev->inode.links == 0) {
        destroy_inode(ev);
    }
}

/* ধাপ ১৯ছ: immutable flag inode-এ লেখা (Linux-এ chattr +i যা করে) */
static int ext2_setflags(struct vnode *vn, uint32_t flags)
{
    struct ext2_vnode *ev = (struct ext2_vnode *)vn;
    ev->inode.flags = (ev->inode.flags & ~EXT2_IMMUTABLE_FL) | (flags & EXT2_IMMUTABLE_FL);
    vn->flags = flags & VN_IMMUTABLE;
    return write_inode(ev);
}

/* ধাপ ৪০ঝ: chmod — inode-এর অনুমতির বিট (ধরনের বিট একই থাকে) */
static int ext2_setmode(struct vnode *vn, uint32_t mode)
{
    struct ext2_vnode *ev = (struct ext2_vnode *)vn;
    if (ev->fs->read_only) return -EROFS;
    ev->inode.mode = (uint16_t)((ev->inode.mode & 0xF000) | (mode & 07777));
    vn->mode = ev->inode.mode & 0xFFF;
    return write_inode(ev);
}

/* ধাপ ৪২ড: chown */
static int ext2_setowner(struct vnode *vn, uint32_t uid, uint32_t gid)
{
    struct ext2_vnode *ev = (struct ext2_vnode *)vn;
    if (ev->fs->read_only) return -EROFS;
    inode_set_owner(&ev->inode, uid, gid);
    ev->inode.ctime = now32();
    vn->uid = uid;
    vn->gid = gid;
    return write_inode(ev);
}

/* ধাপ ৩৭প: ক্র্যাশ-লগ — ফাইলের ব্লক ডিস্কের কোন sector-এ (partition-এর শুরু যোগ করে আসল ডিস্কের)।
 * ext2_ops-এর পরে সংজ্ঞা লাগে বলে আগে ঘোষণা আছে; vfs_bmap (mount-এর lock ধরে) থেকে ডাকা */
int ext2_bmap(struct vnode *vn, uint64_t lblock, struct block_device **disk, uint64_t *lba, uint32_t *nsec)
{
    struct ext2_vnode *ev = (struct ext2_vnode *)vn;
    struct ext2_fs *fs;
    struct block_device *d;
    uint32_t blk, ss;
    if (vn->ops != &ext2_ops) return -EOPNOTSUPP;
    fs = ev->fs;
    d = fs->dev->parent ? fs->dev->parent : fs->dev;
    ss = d->sector_size ? d->sector_size : 512;
    if (lblock > 0xFFFFFFFFull) return -EINVAL;
    if (fs->block_size < ss || fs->block_size % ss) return -EOPNOTSUPP;
    blk = get_block(ev, (uint32_t)lblock, 0);
    if (!blk) return -ENOENT;
    *disk = d;
    *lba = (fs->dev->parent ? fs->dev->start_lba : 0) + (uint64_t)blk * (fs->block_size / ss);
    *nsec = fs->block_size / ss;
    return 0;
}

/* ---------- ধাপ ৪১থ: একটা VFS কাজ = একটা transaction-এর ভেতরে ----------
 * শুরুতে জায়গা দেখা (চলতিটা বড় হলে আগে commit); কাজের মাঝে কখনো commit নয়। জায়গা না থাকলে (-ENOSPC) commit করে একবার
 * আবার: সদ্য মোছা ফাইলের block commit-এর পরেই পাওয়া যায়। journal ছাড়া ডিস্কে শুধু আসল ফাংশনটা চলে। */
static struct ext2_fs *op_begin(struct vnode *vn)
{
    struct ext2_fs *fs = EV(vn)->fs;
    if (fs->j && fs->jdepth++ == 0) journal_room(fs->j);
    return fs;
}

static int op_again(struct ext2_fs *fs, int64_t r)
{
    return r == -ENOSPC && fs->j && fs->jdepth == 1 && journal_commit_now(fs->j);
}

#define J_OP(type, vn, call) do { \
    struct ext2_fs *fs = op_begin(vn); \
    type r = call; \
    if (op_again(fs, r)) r = call; \
    if (fs->j) fs->jdepth--; \
    return r; \
} while (0)

static int64_t jop_read(struct vnode *vn, uint64_t off, void *buf, size_t len) { J_OP(int64_t, vn, ext2_read(vn, off, buf, len)); }
static int64_t jop_write(struct vnode *vn, uint64_t off, const void *buf, size_t len) { J_OP(int64_t, vn, ext2_write(vn, off, buf, len)); }
static int jop_truncate(struct vnode *vn, uint64_t size) { J_OP(int, vn, ext2_truncate(vn, size)); }
static int jop_create(struct vnode *d, const char *name, enum vnode_type t, struct vnode **out) { J_OP(int, d, ext2_create(d, name, t, out)); }
static int jop_unlink(struct vnode *d, const char *name) { J_OP(int, d, ext2_unlink(d, name)); }
static int jop_rename(struct vnode *od, const char *on, struct vnode *nd, const char *nn) { J_OP(int, od, ext2_rename(od, on, nd, nn)); }
static int jop_setflags(struct vnode *vn, uint32_t flags) { J_OP(int, vn, ext2_setflags(vn, flags)); }
static int jop_setmode(struct vnode *vn, uint32_t mode) { J_OP(int, vn, ext2_setmode(vn, mode)); }
static int jop_setowner(struct vnode *vn, uint32_t uid, uint32_t gid) { J_OP(int, vn, ext2_setowner(vn, uid, gid)); }   /* ধাপ ৪২ড */
static int jop_settimes(struct vnode *vn, int64_t at, int64_t mt) { J_OP(int, vn, ext2_settimes(vn, at, mt)); }
static int jop_symlink(struct vnode *d, const char *name, const char *target) { J_OP(int, d, ext2_symlink(d, name, target)); }
static int jop_link(struct vnode *d, const char *name, struct vnode *t) { J_OP(int, d, ext2_link(d, name, t)); }

static void jop_release(struct vnode *vn)                /* vn এখানে মুক্ত হয়ে যেতে পারে */
{
    struct ext2_fs *fs = op_begin(vn);
    ext2_release(vn);
    if (fs->j) fs->jdepth--;
}

static const struct vnode_ops ext2_ops = {
    jop_read, jop_write, jop_truncate, ext2_lookup, jop_create,
    jop_unlink, ext2_readdir, jop_release, NULL,
    jop_rename,                                         /* ধাপ ১৫ক */
    jop_setflags,                                       /* ধাপ ১৯ছ */
    jop_setmode                                         /* ধাপ ৪০ঝ */
};

/* ---------- ধাপ ৩৭প: বুটে যাচাই (fsck) আর "clean" চিহ্ন ----------
 * rw mount-এ superblock-এর state থেকে "clean" (বিট ০) মোছা হয়; restart/poweroff-এ (sys_reboot, sync-এর পরে)
 * আবার বসে। পরের mount-এ "clean" না থাকলে (বিদ্যুৎ গেছে, প্যানিক, reset বোতাম) ফাইলসিস্টেম ব্যবহারের আগে যাচাই।
 *
 * ধাপ ৪১ড: আগে শুধু হিসাব ঠিক হতো আর block "ব্যবহৃত" চিহ্নিত হতো; এখন e2fsck-এর পর্ব ১ আর ৫:
 *   পর্ব ১ (fsck_scan): সব inode পড়ে কোন block কার — শূন্য থেকে মানচিত্র (used)। সীমার বাইরের block নম্বর, একই
 *      block দুই জায়গায়, ভুল মাপ/i_blocks/dtime গোনা হয় (fix = 0, কিছু লেখা হয় না)। কিছু পেলে fix = 1-এ দ্বিতীয়বার:
 *      নম্বর মোছা, ভাগের block-এর আলাদা কপি, মাপ ঠিক; তারপর আবার গোনা (সর্বোচ্চ ৩ দফা)।
 *   পর্ব ২, ৩, ৪ (fsck_names, ধাপ ৪১ঢ): ফোল্ডারের নাম, lost+found, link সংখ্যা।
 *   পর্ব ৫: used থেকে block বিটম্যাপ, inode বিটম্যাপ, group আর superblock-এর হিসাব — আটকে থাকা জায়গা মুক্ত হয়।
 * নিরাপত্তা:
 *   - কোথাও পড়া না গেলে, RAM কম হলে বা মানচিত্র নিয়ে সন্দেহ থাকলে (c->unsafe) কিছুই মুক্ত হয় না, আগের মতো শুধু চিহ্ন।
 *   - links = 0 অথচ বিটম্যাপে ব্যবহৃত inode, সংরক্ষিত inode আর অচেনা ধরনের inode বদলানো হয় না, তাদের block ধরা থাকে
 *     (weak)। links = 0-গুলো ছাড়া হয় ফোল্ডার যাচাইয়ের (পর্ব ২) পরে: ফোল্ডারে নাম থেকে গেলে নম্বরটা অন্য ফাইল পেত।
 *   - আগে inode আর block ডিস্কে, তারপর বিটম্যাপ; মাঝে বিদ্যুৎ গেলে পরের বুটে আবার চলে। */
static struct ext2_fs *ext2_mounted;
static struct kmutex mounted_lock = KMUTEX_INIT("ext2list");   /* ধাপ ৪১স: শুধু এই তালিকা (একেকটা fs তার mount-এর lock-এ) */
static struct ext2_fs *ext2_find(const struct block_device *dev);
static int mkfs_has_super(uint32_t g);
static uint8_t fsck_ft(uint16_t mode);

#define FSCK_CHUNK     (256u * 1024)                    /* inode table একবারে কতটা পড়া */
#define EXT2_EA_MAGIC  0xEA020000u                      /* extended attribute ব্লকের শুরু */
#define EXT2_COMPAT_SPARSE_SUPER2 0x0200                 /* superblock-এর কপি শুধু s_backup_bgs-এর দুটো group-এ */
#define SB_BACKUP_BGS  0x24C

struct fsck_ctx {
    struct ext2_fs *fs;
    uint8_t *bm, *ibm;                                  /* ডিস্কের block আর inode বিটম্যাপ, সব group পরপর (group × block_size) */
    uint8_t *gdirty;                                    /* বিট ০: block বিটম্যাপ বদলেছে, ১: inode বিটম্যাপ বদলেছে, ২: inode বিটম্যাপ পড়া যায়নি */
    uint32_t *dirs;                                     /* group-এ কয়টা ফোল্ডার */
    uint8_t *used;                                      /* নতুন মানচিত্র: metadata + ফাইলের block (unsafe-এ বিকল্প না থাকলে = bm) */
    uint8_t *dup;                                       /* একাধিক দাবিদার (প্রথম দরকারে নেওয়া) */
    uint8_t *weak;                                      /* না-বদলানো inode-গুলোর block (প্রথম দরকারে) */
    uint8_t *ea;                                        /* extended attribute block — ভাগ করা বৈধ (প্রথম দরকারে) */
    uint8_t *taken;                                     /* fix-এ: ভাগের block-এর মালিক ঠিক হয়েছে */
    uint32_t *ind;                                      /* indirect পড়ার বাফার (৩ স্তর) */
    uint8_t *copy;                                      /* একটা block কপির বাফার */
    int      fix, unsafe;
    uint32_t next;                                      /* নতুন block খোঁজা এখান থেকে */
    uint64_t budget;                                    /* নষ্ট indirect-এর চক্রে অনন্ত ঘোরা ঠেকাতে */
    uint64_t problems, inodes, orphans, odd;            /* odd: অচেনা ধরনের inode (শুধু জানানো হয়) */
    uint64_t f_ptr, f_dup, f_size, f_blocks, f_other;   /* কী কী সারানো হলো */
    /* ধাপ ৪১ঢ: পর্ব ২–৪ */
    uint8_t  *kind;                                     /* প্রতি inode: FK_* */
    uint16_t *rem;                                      /* প্রতি inode: links − পাওয়া নাম (শেষে 0 হওয়ার কথা) */
    uint32_t *dino, *dpar, *ddot;                       /* ফোল্ডারের তালিকা: inode, যেখানে নাম আছে (0 = কোথাও না), ".."-এর মান */
    uint8_t  *dgood;                                    /* root থেকে পৌঁছানো যায় */
    uint8_t  *dbuf, *dout;
    uint32_t ndir, ndir_sorted, lf;                     /* lf = lost+found-এর inode */
    int      full, again;                               /* full: পুরো inode table পড়া; again: পর্ব ১ থেকে আবার */
    uint64_t broken, f_dir, f_names, f_found, f_links, f_freed;
};

struct fsck_ino {
    uint64_t nblk;                                      /* ফাইলের দখলে কয়টা block (indirect-সহ) */
    int64_t  last;                                      /* শেষ ডেটা block-এর লজিক্যাল নম্বর, -1 = নেই */
    uint64_t dir_from;                                  /* ফোল্ডার: এর পরের block মাপের বাইরে ছিল */
    int      weak;
};

static int fsck_ok(struct ext2_fs *fs, uint32_t blk)
{
    return blk != 0 && blk >= fs->sb->first_data_block && blk < fs->sb->blocks_count;
}

/* blk → group-ভিত্তিক মানচিত্রের বাইট আর বিট */
static uint8_t *fsck_bit(struct ext2_fs *fs, uint8_t *map, uint32_t blk, uint8_t *mask)
{
    uint32_t r = blk - fs->sb->first_data_block, bit = r % fs->sb->blocks_per_group;
    *mask = (uint8_t)(1u << (bit & 7));
    return map + (size_t)(r / fs->sb->blocks_per_group) * fs->block_size + (bit >> 3);
}

static int fsck_test(struct ext2_fs *fs, uint8_t *map, uint32_t blk)
{
    uint8_t m, *p;
    if (!map) return 0;
    p = fsck_bit(fs, map, blk, &m);
    return (*p & m) != 0;
}

static void fsck_set(struct ext2_fs *fs, uint8_t *map, uint32_t blk)
{
    uint8_t m, *p = fsck_bit(fs, map, blk, &m);
    *p |= m;
}

/* প্রথম দরকারে মানচিত্র নেওয়া; RAM না থাকলে NULL আর unsafe */
static uint8_t *fsck_map(struct fsck_ctx *c, uint8_t **map)
{
    if (!*map && !(*map = (uint8_t *)kzalloc((size_t)c->fs->groups * c->fs->block_size))) c->unsafe = 1;
    return *map;
}

/* ফাইলসিস্টেমের নিজের block: superblock + group table (আর backup), বিটম্যাপ, inode table */
static void fsck_meta(struct fsck_ctx *c, uint8_t *map, int verify)
{
    struct ext2_fs *fs = c->fs;
    uint32_t bs = fs->block_size, g, i;
    uint32_t desc = (uint32_t)(((uint64_t)fs->groups * sizeof(struct ext2_gd) + bs - 1) / bs);
    uint32_t itb = (uint32_t)(((uint64_t)fs->sb->inodes_per_group * fs->inode_size + bs - 1) / bs);
    uint32_t resv = (fs->sb->feature_compat & 0x0010) ? (uint32_t)fs->sb_raw[206] | ((uint32_t)fs->sb_raw[207] << 8) : 0;

    if (resv > fs->ptrs_per_block) { c->unsafe = 1; resv = 0; }
    for (g = 0; g < fs->groups; g++) {
        uint32_t start = fs->sb->first_data_block + g * fs->sb->blocks_per_group;
        const struct ext2_gd *d = &fs->gdt[g];
        for (i = 0; i < 3; i++) {
            uint32_t b = i == 0 ? start : i == 1 ? d->block_bitmap : d->inode_table;
            uint32_t n = i == 0 ? 1 + desc + resv : i == 1 ? 1 : itb;
            if (i == 0 && (fs->sb->feature_compat & EXT2_COMPAT_SPARSE_SUPER2)) {   /* ধাপ ৪১ফ */
                if (g && g != get_le32(fs->sb_raw + SB_BACKUP_BGS) && g != get_le32(fs->sb_raw + SB_BACKUP_BGS + 4)) continue;
            } else if (i == 0 && (fs->sb->feature_ro_compat & EXT2_RO_SPARSE_SUPER) && !mkfs_has_super(g)) continue;
            for (; n; n--, b++) {
                if (!fsck_ok(fs, b) && !(i == 0 && g == 0 && b == 0)) { c->unsafe = 1; break; }
                if (verify && fsck_test(fs, map, b)) c->unsafe = 1;   /* দুটো metadata একই জায়গায় — group table নষ্ট */
                fsck_set(fs, map, b);
            }
        }
        if (verify && fsck_test(fs, map, d->inode_bitmap)) c->unsafe = 1;
        fsck_set(fs, map, d->inode_bitmap);
    }
}

/* ধাপ ৪১ণ: journal-এর block-ও metadata — অন্য ফাইল ভাগ বসালে সে কপি পায়, journal নড়ে না */
static void fsck_meta_tree(struct fsck_ctx *c, uint8_t *map, uint32_t blk, int level, int verify)
{
    struct ext2_fs *fs = c->fs;
    uint32_t *buf, i;
    if (!blk) return;
    if (!fsck_ok(fs, blk) || (verify && fsck_test(fs, map, blk))) { c->unsafe = 1; return; }
    fsck_set(fs, map, blk);
    if (level == 0) return;
    if (!(buf = (uint32_t *)kmalloc(fs->block_size))) { c->unsafe = 1; return; }
    if (read_block(fs, blk, buf) < 0) c->unsafe = 1;
    else for (i = 0; i < fs->ptrs_per_block && !c->unsafe; i++) fsck_meta_tree(c, map, buf[i], level - 1, verify);
    kfree(buf);
}

static void fsck_journal(struct fsck_ctx *c, uint8_t *map, int verify)
{
    struct ext2_fs *fs = c->fs;
    struct ext2_inode in;
    uint32_t ino = fs->sb_raw[224], k;                  /* s_journal_inum: সংরক্ষিত inode, সাধারণত 8 */
    if (!(fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL) || ino <= EXT2_ROOT_INO || ino >= fs->sb->first_ino) return;
    if (read_inode(fs, ino, &in) < 0) { c->unsafe = 1; return; }
    if (!in.links || (in.mode & S_IFMT) != S_IFREG) return;
    for (k = 0; k < 15; k++) fsck_meta_tree(c, map, in.block[k], k < 12 ? 0 : (int)k - 11, verify);
}

/* কারও নয় এমন একটা block; 0 = নেই। পুরো ডিস্ক একবার ঘোরে, পরেরবার সেখান থেকেই। */
static uint32_t fsck_new_block(struct fsck_ctx *c)
{
    struct ext2_fs *fs = c->fs;
    uint32_t first = fs->sb->first_data_block ? fs->sb->first_data_block : 1, n;
    if (c->next < first || c->next >= fs->sb->blocks_count) c->next = first;
    for (n = fs->sb->blocks_count - first; n; n--) {
        uint32_t b = c->next++;
        if (c->next >= fs->sb->blocks_count) c->next = first;
        if (fsck_test(fs, c->used, b) || fsck_test(fs, c->weak, b)) continue;
        fsck_set(fs, c->used, b);
        return b;
    }
    return 0;
}

/* ফোল্ডারের যে block আগে মাপের বাইরে ছিল: এন্ট্রির শিকল ঠিক না হলে "খালি" এন্ট্রি (নইলে পুরনো আবর্জনা নাম হয়ে দেখা দিত) */
static void fsck_dir_block(struct fsck_ctx *c, uint32_t blk)
{
    struct ext2_fs *fs = c->fs;
    uint32_t pos = 0;
    struct ext2_dirent *e;
    if (fs->block_size > 32768) return;
    if (read_block(fs, blk, c->copy) < 0) { c->unsafe = 1; return; }
    while (pos + 8 <= fs->block_size) {
        e = (struct ext2_dirent *)(c->copy + pos);
        if (e->rec_len < 8 || (e->rec_len & 3) || pos + e->rec_len > fs->block_size) break;
        if (e->inode && 8u + e->name_len > e->rec_len) break;
        pos += e->rec_len;
    }
    if (pos == fs->block_size) return;
    memset(c->copy, 0, fs->block_size);
    ((struct ext2_dirent *)c->copy)->rec_len = (uint16_t)fs->block_size;
    if (write_block(fs, blk, c->copy) < 0) c->unsafe = 1;
}

/* একটা block-পয়েন্টার (level 0 = ডেটা, 1–3 = indirect-এর গভীরতা, lb = প্রথম লজিক্যাল block)। *slot শুধু মেমোরিতে বদলায়;
 * ফেরত 1 = বদলেছে (fix-এ যার slot সে লিখবে)। fix = 0-তে কোনো কিছুই ডিস্কে লেখা হয় না। */
static int fsck_slot(struct fsck_ctx *c, struct fsck_ino *I, uint32_t *slot, int level, uint64_t lb)
{
    struct ext2_fs *fs = c->fs;
    uint32_t blk = *slot, P = fs->ptrs_per_block, i, *buf = NULL;
    int changed = 0, shared, ch = 0;

    if (!blk) return 0;
    if (!fsck_ok(fs, blk)) {
        if (I->weak) return 0;
        c->problems++;
        if (c->fix) c->f_ptr++;
        *slot = 0;
        return 1;
    }
    if (c->budget == 0) { c->unsafe = 1; return 0; }
    c->budget--;
    if (level > 0) {
        uint32_t nz = 0, bad = 0;
        buf = c->ind + (size_t)(level - 1) * P;
        if (read_block(fs, blk, buf) < 0) {
            c->unsafe = 1;
            buf = NULL;                                 /* নিচে block-টা ধরা থাকবে, ভেতরে যাওয়া হবে না */
        } else if (!I->weak) {
            for (i = 0; i < P; i++) if (buf[i]) { nz++; if (!fsck_ok(fs, buf[i])) bad++; }
            if (bad * 2 > nz) {                         /* অর্ধেকের বেশি আজেবাজে: এটা indirect block-ই নয় — ছোঁয়া হয় না, পয়েন্টারটা বাদ */
                c->problems++;
                if (c->fix) c->f_ptr++;
                *slot = 0;
                return 1;
            }
        }
    }
    if (I->weak) {
        uint8_t *w = fsck_map(c, &c->weak);
        fsck_set(fs, w ? w : c->used, blk);
        for (i = 0; buf && i < P; i++) if (buf[i]) fsck_slot(c, I, &buf[i], level - 1, 0);
        return 0;
    }
    shared = c->fix && fsck_test(fs, c->dup, blk);
    if (!c->fix) {
        if (!fsck_test(fs, c->used, blk)) {
            fsck_set(fs, c->used, blk);
        } else if (!c->unsafe) {
            uint8_t *d = fsck_map(c, &c->dup);
            if (d) fsck_set(fs, d, blk);
            c->problems++;
        }
    } else if (shared) {
        /* প্রথম ফাইল block-টা রাখে, বাকিরা কপি পায়। indirect block সবসময় কপি: এর ভেতরে লেখা হতে পারে, আর সেটা অন্য ফাইলের ডেটা */
        if (level == 0 && !fsck_test(fs, c->taken, blk)) {
            fsck_set(fs, c->taken, blk);
        } else {
            uint32_t nb = 0;
            if (level > 0 || read_block(fs, blk, c->copy) == 0) nb = fsck_new_block(c);
            if (nb && write_block(fs, nb, level > 0 ? (const void *)buf : c->copy) == 0) {
                *slot = nb;
                changed = 1;
                shared = 0;
                c->f_dup++;
            }                                           /* না হলে (ডিস্ক ভরা) ভাগেই থাকে, block মুক্ত হয় না */
        }
    }
    I->nblk++;
    if (level == 0) {
        if (I->last < (int64_t)lb) I->last = (int64_t)lb;
        if (c->fix && !shared && lb >= I->dir_from) fsck_dir_block(c, *slot);
        return changed;
    }
    {
        uint64_t span = 1;
        for (i = 1; i < (uint32_t)level; i++) span *= P;
        for (i = 0; buf && i < P; i++) if (buf[i]) ch |= fsck_slot(c, I, &buf[i], level - 1, lb + (uint64_t)i * span);
    }
    if (c->fix && ch && !shared && write_block(fs, *slot, buf) < 0) c->unsafe = 1;
    return changed;
}

/* ধাপ ৪১ঢ: symlink-এর লেখা মাপের সাথে মেলে কিনা (e2fsck-এর নিয়ম)। না মিললে লেখাটা ডিস্কে পৌঁছায়নি — ভেতরে উদ্ধারের কিছু নেই */
static int fsck_symlink_ok(struct fsck_ctx *c, const struct ext2_inode *in, int map)
{
    uint32_t bs = c->fs->block_size, k;
    const uint8_t *text = (const uint8_t *)in->block;
    if (in->size == 0 || in->size >= (map ? bs : 60u)) return 0;
    if (map) {
        for (k = 1; k < 15; k++) if (in->block[k]) return 0;
        if (!in->block[0]) return 0;
        if (read_block(c->fs, in->block[0], c->copy) < 0) { c->unsafe = 1; return 1; }
        text = c->copy;
    }
    for (k = 0; k < in->size; k++) if (!text[k]) return 0;
    return text[k] == 0;
}

/* একটা inode; marked = বিটম্যাপে ব্যবহৃত। ফেরত 1 = in বদলেছে (fix-এ ডিস্কে লিখতে হবে), *live = 1: ব্যবহৃত inode */
static int fsck_inode(struct fsck_ctx *c, uint32_t ino, struct ext2_inode *in, int marked, int *live)
{
    struct ext2_fs *fs = c->fs;
    uint32_t bs = fs->block_size, per = bs / 512, k;
    uint16_t type = in->mode & S_IFMT;
    int reserved = ino < fs->sb->first_ino && ino != EXT2_ROOT_INO, changed = 0, map, special;
    struct fsck_ino I;
    uint64_t base, size;

    *live = 0;
    /* ধাপ ৪১ধ: journal যোগ বা সরানোর মাঝে বিদ্যুৎ গিয়েছিল — has_journal নেই, অথচ inode 8-এ তার block (e2fsck-ও মোছে) */
    if (ino == 8 && reserved && type == S_IFREG && !(fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL)) {
        memset(in, 0, sizeof(*in));
        c->problems++;
        if (c->fix) c->f_other++;
        return 1;
    }
    if (in->links == 0 && !marked) {
        /* ধাপ ৪১ফ: inode-সংখ্যার চেয়ে ছোট dtime সময় নয়, orphan তালিকার পরেরটার নম্বর (তালিকাটা এই যাচাইয়ে বাতিল) — e2fsck-এর নিয়ম */
        if (reserved || !in->mode || in->dtime >= c->fs->sb->inodes_count) return 0;
        in->dtime = now32();                            /* ধাপ ৪১ঢ: মোছা, অথচ মোছার সময় নেই (e2fsck চায়) */
        c->problems++;
        if (c->fix) c->f_other++;
        return 1;
    }
    if (in->links == 0 && !reserved) c->orphans++;
    memset(&I, 0, sizeof(I));
    I.last = -1;
    I.dir_from = ~0ULL;
    map = type == S_IFREG || type == S_IFDIR;
    special = type == S_IFCHR || type == 0x6000 || type == 0x1000 || type == 0xC000;
    if (type == S_IFLNK) {                              /* ছোট symlink-এর লেখা block[]-এই; বড়টার একটা block */
        map = in->size >= 60;
        if (!map && in->blocks > (in->file_acl ? per : 0) && fsck_ok(fs, in->block[0])) {
            for (k = 1; k < 15 && !in->block[k]; k++) {}
            map = k == 15;
        }
        special = !map;
    }
    I.weak = reserved || in->links == 0 || (!map && !special);
    if (!I.weak || marked) *live = 1;
    if (I.weak && !reserved && in->links) c->odd++;
    if (c->kind && !c->fix && !reserved) {              /* ধাপ ৪১ঢ: 0x10 = FK_LIVE, 0x20 = FK_ORPHAN, 0x40 = FK_ODD */
        c->kind[ino] = in->links == 0 ? 0x20 : I.weak ? 0x40 : (uint8_t)(0x10 | fsck_ft(in->mode));
        c->rem[ino] = in->links;
    }
    if (!I.weak) {
        c->inodes++;
        if (type == S_IFDIR) {
            c->dirs[(ino - 1) / fs->sb->inodes_per_group]++;
            I.dir_from = in->size / bs;
        }
    }
    if (in->file_acl) {                                 /* extended attribute block: একই block কয়েকটা ফাইলের হতে পারে */
        uint32_t a = in->file_acl, magic = 0;
        int ok = fsck_ok(fs, a);
        if (I.weak) {
            uint8_t *w = ok ? fsck_map(c, &c->weak) : NULL;
            if (ok) fsck_set(fs, w ? w : c->used, a);
        } else {
            if (ok && !fsck_test(fs, c->ea, a)) {
                if (block_read_bytes(fs->dev, (uint64_t)a * bs, &magic, 4) < 0) c->unsafe = 1;
                else ok = magic == EXT2_EA_MAGIC;
                if (ok && !c->fix) {
                    uint8_t *e = fsck_map(c, &c->ea), *d;
                    if (e) fsck_set(fs, e, a);
                    if (!fsck_test(fs, c->used, a)) fsck_set(fs, c->used, a);
                    else if (!c->unsafe) {
                        if ((d = fsck_map(c, &c->dup)) != NULL) fsck_set(fs, d, a);
                        c->problems++;
                    }
                }
            }
            if (ok) I.nblk++;
            else {
                in->file_acl = 0;
                changed = 1;
                c->problems++;
                if (c->fix) c->f_ptr++;
            }
        }
    }
    if (map || (I.weak && !special)) {
        for (k = 0; k < EXT2_NDIR_BLOCKS; k++) changed |= fsck_slot(c, &I, &in->block[k], 0, k);
        for (base = EXT2_NDIR_BLOCKS, k = 0; k < 3; k++) {
            uint64_t span = fs->ptrs_per_block;
            changed |= fsck_slot(c, &I, &in->block[12 + k], (int)k + 1, base);
            if (k >= 1) span *= fs->ptrs_per_block;
            base += span;
        }
    }
    if (I.weak || c->unsafe) return I.weak ? 0 : changed;

    if (in->dtime) {                                    /* মোছার সময় লেখা, অথচ link আছে */
        in->dtime = 0;
        changed = 1;
        c->problems++;
        if (c->fix) c->f_other++;
    }
    if (in->blocks != (uint32_t)(I.nblk * per)) {
        in->blocks = (uint32_t)(I.nblk * per);
        changed = 1;
        c->problems++;
        if (c->fix) c->f_blocks++;
    }
    if (type == S_IFLNK && !fsck_symlink_ok(c, in, map)) {   /* মোছা ধরা হয়; নাম আর inode যায় পর্ব ২ আর ৪-এ */
        in->links = 0;
        in->dtime = now32();
        changed = 1;
        c->problems++;
        if (c->fix) c->f_other++;
    }
    if (type == S_IFREG || (type == S_IFDIR && I.last >= 0)) {
        uint64_t end = (uint64_t)(I.last + 1) * bs;
        int bad, big = type == S_IFREG && fs->sb->rev_level >= 1;
        size = in->size | (big ? (uint64_t)in->size_high << 32 : 0);
        if (type == S_IFDIR) bad = size != end;
        else bad = (I.last >= 0 && size < (uint64_t)I.last * bs) || size > ext2_max_file(fs);   /* e2fsck-এর নিয়ম */
        if (bad) {
            in->size = (uint32_t)end;
            if (big) in->size_high = (uint32_t)(end >> 32);
            size = end;
            changed = 1;
            c->problems++;
            if (c->fix) c->f_size++;
        }
        if (big && size > 0x7FFFFFFFULL && !(fs->sb->feature_ro_compat & EXT2_RO_LARGE_FILE)) {
            c->problems++;
            if (c->fix) { fs->sb->feature_ro_compat |= EXT2_RO_LARGE_FILE; c->f_other++; }   /* superblock শেষে লেখা হয় */
        }
    }
    return changed;
}

/* সব inode একবার। fix = 0: মানচিত্র আর সমস্যা গোনা; fix = 1: ঠিক করে লেখা।
 * প্রতি group-এ বিটম্যাপের শেষ ব্যবহৃত inode + এক টুকরো (২৫৬ KiB) পর্যন্ত; বিটম্যাপ আর group-এর হিসাব না মিললে, বা চিহ্ন ছাড়া
 * ব্যবহৃত inode পেলে পুরো table (বড় ডিস্কের খালি inode table পড়তে মিনিট লাগত)। */
static void fsck_scan(struct fsck_ctx *c, int fix, uint8_t *itb)
{
    struct ext2_fs *fs = c->fs;
    size_t mapsz = (size_t)fs->groups * fs->block_size;
    uint32_t ipg = fs->sb->inodes_per_group, isz = fs->inode_size, per = FSCK_CHUNK / isz, g;

    c->fix = fix;
    c->problems = c->inodes = c->orphans = c->odd = 0;
    c->budget = (uint64_t)fs->sb->blocks_count * 4 + 65536;
    memset(c->dirs, 0, (size_t)fs->groups * sizeof(uint32_t));
    if (!fix) {
        if (c->used != c->bm) memset(c->used, 0, mapsz);
        if (c->dup) memset(c->dup, 0, mapsz);
        if (c->weak) memset(c->weak, 0, mapsz);
        if (c->ea) memset(c->ea, 0, mapsz);
        if (c->kind) memset(c->kind, 0, (size_t)fs->sb->inodes_count + 1);
        fsck_meta(c, c->used, c->used != c->bm);
        fsck_journal(c, c->used, c->used != c->bm);
    } else {
        memset(c->taken, 0, mapsz);
        if (c->ea) memcpy(c->taken, c->ea, mapsz);
        fsck_meta(c, c->taken, 0);
        fsck_journal(c, c->taken, 0);
    }
    for (g = 0; g < fs->groups; g++) {
        uint8_t *ibm = c->ibm + (size_t)g * fs->block_size;
        uint32_t i, j, n, fi = 0, limit = 0;
        for (i = 0; i < ipg; i++) {
            if (ibm[i >> 3] & (1u << (i & 7))) limit = i + 1; else fi++;
        }
        limit = c->full || (c->gdirty[g] & 6) || fi != fs->gdt[g].free_inodes ? ipg : (limit + per - 1) / per * per + per;
        for (i = 0; i < ipg && i < limit; i += n) {
            uint64_t off = (uint64_t)fs->gdt[g].inode_table * fs->block_size + (uint64_t)i * isz;
            int rd;
            n = ipg - i < per ? ipg - i : per;
            rd = block_read_bytes(fs->dev, off, itb, (size_t)n * isz);
            for (j = 0; j < n; j++) {
                uint32_t ino = g * ipg + i + j + 1, b = i + j;
                struct ext2_inode *in = (struct ext2_inode *)(itb + (size_t)j * isz);
                int live, marked = (ibm[b >> 3] >> (b & 7)) & 1;
                if (ino > fs->sb->inodes_count) break;
                if (rd < 0 && block_read_bytes(fs->dev, off + (uint64_t)j * isz, in, sizeof(*in)) < 0) {
                    c->unsafe = 1;                      /* এই inode-এর block জানা নেই — কিছু মুক্ত করা যাবে না */
                    continue;
                }
                if (fsck_inode(c, ino, in, marked, &live) && fix &&
                    block_write_bytes(fs->dev, off + (uint64_t)j * isz, in, sizeof(*in)) < 0) c->unsafe = 1;
                if ((live || ino < fs->sb->first_ino) && !marked) {
                    ibm[b >> 3] |= (uint8_t)(1u << (b & 7));
                    c->gdirty[g] |= 2;
                    limit = ipg;
                }
            }
        }
    }
}

/* ---------- ধাপ ৪১ঢ: পর্ব ২, ৩, ৪ — ফোল্ডারের নাম, হারানো ফোল্ডার, link সংখ্যা ----------
 * পর্ব ১ শেষ হলে (কোনো সমস্যা বাকি নেই, unsafe নয়) চলে। প্রথমে fix = 0-তে সব পড়ে শুধু গোনা; কিছু পেলে আর সব পড়া গেলে
 * তবেই fix = 1-এ লেখা। নতুন block আর inode fsck-এর নিজের মানচিত্র থেকে (ডিস্কের বিটম্যাপ তখনো পুরোনো)।
 *   পর্ব ২ক: প্রতিটা ফোল্ডারের প্রতিটা নাম — নেই/মোছা inode-এর নাম, ফোল্ডারের দ্বিতীয় নাম বাদ; ধরন, "." ঠিক।
 *   পর্ব ২খ: শিকল-ভাঙা block আবার সাজানো। ভাঙার পরের লেখা থেকে শুধু সেই নাম ফেরে যার inode-এর একটা নাম কম পড়ছে
 *            (নইলে আগে মোছা নাম ফিরে আসত)।
 *   পর্ব ৩: root থেকে পৌঁছানো যায় না এমন ফোল্ডার lost+found-এ; ".." ঠিক।
 *   পর্ব ৪: link সংখ্যা; নামহীন ফাইল lost+found-এ (একদম খালি হলে মুক্ত); links = 0 inode মুক্ত। */
#define FK_TYPE    0x07                                 /* ডিরেক্টরি এন্ট্রির ধরন (FT_*) */
#define FK_LIVE    0x10                                 /* links > 0, চেনা ধরন */
#define FK_ORPHAN  0x20                                 /* links = 0 অথচ বিটম্যাপে ব্যবহৃত */
#define FK_ODD     0x40                                 /* অচেনা ধরন — নাম থাকে, কিছু বদলানো হয় না */
#define FK_NAMED   0x80                                 /* একটা নাম পাওয়া গেছে */

static uint8_t fsck_ft(uint16_t mode)
{
    switch (mode & S_IFMT) {
    case S_IFREG: return FT_REG;
    case S_IFDIR: return FT_DIR;
    case S_IFCHR: return 3;
    case 0x6000:  return 4;                             /* block device */
    case 0x1000:  return 5;                             /* FIFO */
    case 0xC000:  return 6;                             /* socket */
    case S_IFLNK: return FT_SYMLINK;
    }
    return 0;
}

static void fsck_put_inode(struct fsck_ctx *c, uint32_t ino, const struct ext2_inode *in)
{
    if (block_write_bytes(c->fs->dev, inode_offset(c->fs, ino), in, sizeof(*in)) < 0) c->unsafe = 1;
}

/* ফোল্ডারের তালিকায় ino কত নম্বরে (-1 = নেই)। তালিকা ino-র ক্রমে; নতুন বানানো lost+found সবার শেষে */
static int64_t fsck_didx(struct fsck_ctx *c, uint32_t ino)
{
    uint32_t lo = 0, hi = c->ndir_sorted;
    if (c->ndir > c->ndir_sorted && c->dino[c->ndir - 1] == ino) return c->ndir - 1;
    while (lo < hi) {
        uint32_t m = lo + (hi - lo) / 2;
        if (c->dino[m] == ino) return m;
        if (c->dino[m] < ino) lo = m + 1; else hi = m;
    }
    return -1;
}

/* ফোল্ডারের lb নম্বর block; alloc = 1 হলে না থাকলে (মাঝের indirect-সহ) নতুন, শূন্য করা। *in বদলালে লেখা কলকারীর কাজ */
static uint32_t fsck_bmap(struct fsck_ctx *c, struct ext2_inode *in, uint32_t lb, int alloc)
{
    struct ext2_fs *fs = c->fs;
    uint64_t P = fs->ptrs_per_block, r = lb, span = 1;
    uint32_t *slot, cur = 0, lv = 0;
    if (lb < EXT2_NDIR_BLOCKS) {
        slot = &in->block[lb];
    } else {
        r -= EXT2_NDIR_BLOCKS;
        for (lv = 1, span = P; lv < 3 && r >= span; lv++) { r -= span; span *= P; }
        if (r >= span) return 0;
        slot = &in->block[11 + lv];
    }
    for (;; lv--) {
        uint32_t next = *slot;
        if (!next) {
            if (!alloc || !(next = fsck_new_block(c))) return 0;
            memset(c->copy, 0, fs->block_size);
            if (write_block(fs, next, c->copy) < 0) { c->unsafe = 1; return 0; }
            *slot = next;
            in->blocks += fs->block_size / 512;
            if (cur && write_block(fs, cur, c->ind) < 0) { c->unsafe = 1; return 0; }
        }
        cur = next;
        if (lv == 0) return cur;
        if (read_block(fs, cur, c->ind) < 0) { c->unsafe = 1; return 0; }
        span /= P;
        slot = &c->ind[r / span];
        r %= span;
    }
}

static int fsck_dot(const struct ext2_dirent *e)        /* 1 = ".", 2 = ".." */
{
    if (e->name_len == 1 && e->name[0] == '.') return 1;
    return e->name_len == 2 && e->name[0] == '.' && e->name[1] == '.' ? 2 : 0;
}

/* pos-এর এন্ট্রির মাপ ঠিক আছে কিনা (এর পরে শিকল ধরে যাওয়া যায়); নাম মাপের বাইরে হলেও ভাঙা, inode = 0 ছাড়া */
static int fsck_link_ok(uint32_t bs, const uint8_t *buf, uint32_t pos)
{
    const struct ext2_dirent *e = (const struct ext2_dirent *)(buf + pos);
    uint32_t end;
    if (pos + 12 > bs) return 0;
    end = pos + e->rec_len;
    if (e->rec_len < 12 || (e->rec_len & 3) || (end != bs && end + 12 > bs)) return 0;
    return !e->inode || 8u + e->name_len <= e->rec_len;
}

/* প্রথম block-এর শুরু "." আর ".." কিনা */
static int fsck_dots_ok(uint32_t bs, const uint8_t *buf)
{
    const struct ext2_dirent *a = (const struct ext2_dirent *)buf, *b = (const struct ext2_dirent *)(buf + 12);
    return a->rec_len == 12 && fsck_dot(a) == 1 && fsck_link_ok(bs, buf, 12) && fsck_dot(b) == 2;
}

/* ফোল্ডার d-র একটা নাম: ফেরত 1 = বাদ দিতে হবে; *ch = এন্ট্রি বদলেছে */
static int fsck_name(struct fsck_ctx *c, uint32_t d, struct ext2_dirent *e, int *ch)
{
    struct ext2_fs *fs = c->fs;
    uint32_t ino = e->inode, i;
    uint8_t k;
    if (e->name_len == 0 || fsck_dot(e)) return 1;
    if (ino > fs->sb->inodes_count || ino < fs->sb->first_ino) return 1;
    k = c->kind[ino];
    if (!k) {                                           /* পর্ব ১ একে দেখেনি: সত্যিই খালি, নাকি বিটম্যাপের পরের না-পড়া অংশে? */
        struct ext2_inode in;
        if (read_inode(fs, ino, &in) < 0) { c->unsafe = 1; return 0; }
        if (in.links == 0) return 1;
        if (c->full) c->unsafe = 1;
        c->full = c->again = 1;                         /* পুরো inode table পড়ে আবার শুরু */
        return 0;
    }
    if (k & FK_ORPHAN) return 1;
    if (k & FK_LIVE) {
        if ((k & FK_TYPE) == FT_DIR) {
            int64_t x = fsck_didx(c, ino);
            if (x < 0) { c->unsafe = 1; return 0; }
            if (c->dpar[x] || ino == c->dino[d]) return 1;   /* ফোল্ডারের একটাই নাম */
            c->dpar[x] = c->dino[d];
            if (c->dino[d] == EXT2_ROOT_INO && e->name_len == 10 && !memcmp(e->name, "lost+found", 10)) c->lf = ino;
        } else {
            c->rem[ino]--;
        }
        if ((fs->sb->feature_incompat & EXT2_INCOMPAT_FILETYPE) && e->file_type != (k & FK_TYPE)) {
            e->file_type = k & FK_TYPE;
            *ch = 1;
        }
    }
    c->kind[ino] |= FK_NAMED;
    for (i = 0; i < e->name_len; i++) if (e->name[i] == '/' || e->name[i] == 0) { e->name[i] = '_'; *ch = 1; }
    return 0;
}

/* খালি block, বা (first) "." আর ".." */
static void fsck_blank(struct fsck_ctx *c, uint8_t *buf, uint32_t self, int first)
{
    struct ext2_dirent *e = (struct ext2_dirent *)buf;
    uint8_t ft = (c->fs->sb->feature_incompat & EXT2_INCOMPAT_FILETYPE) ? FT_DIR : 0;
    memset(buf, 0, c->fs->block_size);
    e->rec_len = (uint16_t)c->fs->block_size;
    if (!first) return;
    e->inode = self;
    e->rec_len = 12;
    e->name_len = 1;
    e->file_type = ft;
    e->name[0] = '.';
    e = (struct ext2_dirent *)(buf + 12);
    e->rec_len = (uint16_t)(c->fs->block_size - 12);    /* inode পরে (পর্ব ৩) */
    e->name_len = 2;
    e->file_type = ft;
    e->name[0] = e->name[1] = '.';
}

static uint32_t fsck_dir_blocks(struct fsck_ctx *c, const struct ext2_inode *in)
{
    uint32_t n = in->size / c->fs->block_size;
    return n ? n : 1;                                   /* একটাও block নেই: প্রথমটা বানাতে হবে */
}

/* একই ফোল্ডারে একই নাম দুবার কিনা: নামের ৬৪-বিট hash-এর টেবিল (মাপ ২-এর ঘাত)। add = 0 দেখা, 1 বসানো; ফেরত 1 = আছে */
static int fsck_seen(uint64_t *tab, uint32_t slots, const struct ext2_dirent *e, int add)
{
    uint64_t h = 1469598103934665603ULL;
    uint32_t i;
    for (i = 0; i < e->name_len; i++) h = (h ^ (uint8_t)e->name[i]) * 1099511628211ULL;
    if (!h) h = 1;
    for (i = (uint32_t)(h ^ (h >> 32)) & (slots - 1); tab[i]; i = (i + 1) & (slots - 1)) if (tab[i] == h) return 1;
    if (add) tab[i] = h;
    return 0;
}

/* পর্ব ২ক: ফোল্ডার d */
static void fsck_dir_blks(struct fsck_ctx *c, uint32_t d, struct ext2_inode *inp, uint64_t *seen, uint32_t slots)
{
    struct ext2_fs *fs = c->fs;
    uint32_t bs = fs->block_size, self = c->dino[d], b, nb, pos;
    int inch = 0;
    nb = fsck_dir_blocks(c, inp);
    for (b = 0; b < nb; b++) {
        uint32_t blk = fsck_bmap(c, inp, b, 0);
        int ch = 0, dotbad = 0;
        if (c->unsafe) return;
        if (!blk) {                                     /* ফোল্ডারের মাঝে ফাঁকা block */
            c->problems++;
            if (!c->fix) continue;
            blk = fsck_bmap(c, inp, b, 1);
            inch = 1;
            if (!blk) continue;
            fsck_blank(c, c->dbuf, self, b == 0);
            if (write_block(fs, blk, c->dbuf) < 0) c->unsafe = 1;
            if (inp->size < (b + 1) * bs) inp->size = (b + 1) * bs;
            c->f_dir++;
            continue;
        }
        if (read_block(fs, blk, c->dbuf) < 0) { c->unsafe = 1; return; }
        pos = 0;
        if (b == 0) {
            struct ext2_dirent *e1 = (struct ext2_dirent *)c->dbuf, *e2 = (struct ext2_dirent *)(c->dbuf + 12);
            if (!fsck_dots_ok(bs, c->dbuf)) {
                dotbad = 1;
            } else {
                if (e1->inode != self) { e1->inode = self; ch = 1; }
                if ((fs->sb->feature_incompat & EXT2_INCOMPAT_FILETYPE) &&
                    (e1->file_type != FT_DIR || e2->file_type != FT_DIR)) {
                    e1->file_type = e2->file_type = FT_DIR;
                    ch = 1;
                }
                if (e1->name[1] || e2->name[2]) {   /* "." আর ".."-এর পরে শূন্য বাইট (e2fsck চায়) */
                    e1->name[1] = e2->name[2] = 0;
                    ch = 1;
                }
                c->ddot[d] = e2->inode;
                pos = 12 + e2->rec_len;
            }
        }
        while (pos < bs && fsck_link_ok(bs, c->dbuf, pos)) {
            struct ext2_dirent *e = (struct ext2_dirent *)(c->dbuf + pos);
            if (!e->inode) {
                if (8u + e->name_len > e->rec_len) { e->name_len = 0; ch = 1; }
            } else if (!(dotbad && fsck_dot(e))) {      /* একই নাম দ্বিতীয়বার: নাম বাদ, ফাইলটা পর্ব ৪-এ lost+found-এ */
                if (fsck_seen(seen, slots, e, 0) || fsck_name(c, d, e, &ch)) {
                    e->inode = 0;
                    ch = 1;
                    if (c->fix) c->f_names++;
                } else {
                    fsck_seen(seen, slots, e, 1);
                }
            }
            pos += e->rec_len;
        }
        if (pos != bs || dotbad) {                      /* পর্ব ২খ-তে সাজানো হবে */
            c->problems++;
            c->broken++;
        }
        if (ch) {
            c->problems++;
            if (c->fix && write_block(fs, blk, c->dbuf) < 0) c->unsafe = 1;
        }
    }
    if (inch) fsck_put_inode(c, self, inp);
}

static void fsck_dir(struct fsck_ctx *c, uint32_t d)
{
    struct ext2_inode in;
    uint32_t slots = 512;                               /* এন্ট্রি কমপক্ষে ১২ বাইট, তাই মাপ/৮ ঘর কখনো ভরে না */
    uint64_t *seen;
    if (read_inode(c->fs, c->dino[d], &in) < 0) { c->unsafe = 1; return; }
    while (slots < in.size / 8 || slots < c->fs->block_size / 8) slots *= 2;
    seen = (uint64_t *)kzalloc((size_t)slots * 8);
    if (!seen) { c->unsafe = 1; return; }
    fsck_dir_blks(c, d, &in, seen, slots);
    kfree(seen);
}

/* dout-এর শেষে একটা নাম (*at = শেষ এন্ট্রি, *end = কতটা ভরা); 0 = জায়গা নেই */
static int fsck_pack(struct fsck_ctx *c, const struct ext2_dirent *e, uint32_t *at, uint32_t *end)
{
    struct ext2_dirent *n = (struct ext2_dirent *)(c->dout + *end);
    uint16_t need = rec_len_for(e->name_len);
    if (*end + need > c->fs->block_size) return 0;
    if (*end) ((struct ext2_dirent *)(c->dout + *at))->rec_len = (uint16_t)(*end - *at);
    n->inode = e->inode;
    n->name_len = e->name_len;
    n->file_type = e->file_type;
    memcpy(n->name, e->name, e->name_len);
    n->rec_len = (uint16_t)(c->fs->block_size - *end);
    *at = *end;
    *end += need;
    return 1;
}

/* পর্ব ২খ: ফোল্ডার d-র শিকল-ভাঙা block-গুলো আবার সাজানো */
static void fsck_salvage(struct fsck_ctx *c, uint32_t d)
{
    struct ext2_fs *fs = c->fs;
    uint32_t bs = fs->block_size, self = c->dino[d], b, nb, pos;
    struct ext2_inode in;
    if (read_inode(fs, self, &in) < 0) { c->unsafe = 1; return; }
    nb = fsck_dir_blocks(c, &in);
    for (b = 0; b < nb && !c->unsafe; b++) {
        uint32_t blk = fsck_bmap(c, &in, b, 0), at = 0, end = 0;
        int dotbad, ch = 0;
        if (!blk) continue;
        if (read_block(fs, blk, c->dbuf) < 0) { c->unsafe = 1; return; }
        dotbad = b == 0 && !fsck_dots_ok(bs, c->dbuf);
        for (pos = 0; pos < bs && fsck_link_ok(bs, c->dbuf, pos);) pos += ((struct ext2_dirent *)(c->dbuf + pos))->rec_len;
        if (pos == bs && !dotbad) continue;
        fsck_blank(c, c->dout, self, b == 0);
        if (b == 0) {
            at = 12;
            end = 24;
            c->ddot[d] = 0;
        }
        for (pos = 0; pos < bs && fsck_link_ok(bs, c->dbuf, pos);) {   /* ভাঙার আগের নাম — ২ক-তে দেখা হয়েছে */
            struct ext2_dirent *e = (struct ext2_dirent *)(c->dbuf + pos);
            pos += e->rec_len;
            if (!e->inode || fsck_dot(e) || fsck_pack(c, e, &at, &end)) continue;
            if ((c->kind[e->inode] & (FK_LIVE | FK_TYPE)) == (FK_LIVE | FT_DIR)) {   /* আঁটল না: lost+found-এ যাবে */
                c->dpar[fsck_didx(c, e->inode)] = 0;
            } else if (c->kind[e->inode] & FK_LIVE) {
                uint32_t x = e->inode;
                struct ext2_inode t;
                c->rem[x]++;
                if (read_inode(fs, x, &t) < 0) c->unsafe = 1;
                else if (t.links == c->rem[x]) c->kind[x] &= (uint8_t)~FK_NAMED;
            }
            c->f_names++;
        }
        while (pos + 12 <= bs) {                        /* পরের অংশে ঠিক দেখতে নাম খোঁজা */
            struct ext2_dirent *e = (struct ext2_dirent *)(c->dbuf + pos);
            uint32_t ino = e->inode, i;
            uint8_t k = ino >= fs->sb->first_ino && ino <= fs->sb->inodes_count ? c->kind[ino] : 0;
            int ok = (k & FK_LIVE) && e->name_len && pos + 8 + e->name_len <= bs && !fsck_dot(e);
            if (ok && (fs->sb->feature_incompat & EXT2_INCOMPAT_FILETYPE)) ok = e->file_type == (k & FK_TYPE);
            for (i = 0; ok && i < e->name_len; i++) ok = e->name[i] != '/' && e->name[i] != 0;
            if (ok && (k & FK_TYPE) == FT_DIR) ok = c->dpar[fsck_didx(c, ino)] == 0 && ino != self && ino != EXT2_ROOT_INO;
            else if (ok) ok = c->rem[ino] != 0 && c->rem[ino] <= 65000;   /* একটা নাম কম পড়ছে */
            if (ok && end + rec_len_for(e->name_len) <= bs && !fsck_name(c, d, e, &ch)) {
                fsck_pack(c, e, &at, &end);
                pos += rec_len_for(e->name_len);
            } else {
                pos += 4;
            }
        }
        if (write_block(fs, blk, c->dout) < 0) c->unsafe = 1;
        c->f_dir++;
        if (in.flags & EXT2_INDEX_FL) {
            in.flags &= ~EXT2_INDEX_FL;
            fsck_put_inode(c, self, &in);
        }
    }
}

/* ফোল্ডার dir-এ নাম বসানো (শেষে দরকারে নতুন block); 1 = হলো, 0 = জায়গা নেই/ভুল, -1 = নামটা আছে */
static int fsck_add(struct fsck_ctx *c, uint32_t dir, const char *name, uint32_t ino)
{
    struct ext2_fs *fs = c->fs;
    uint32_t bs = fs->block_size, b, nb, pos, blk = 0, hole = 0, hpos = 0;
    size_t len = strlen(name);
    uint16_t need = rec_len_for(len), used;
    struct ext2_inode in;
    struct ext2_dirent *e;
    if (read_inode(fs, dir, &in) < 0) { c->unsafe = 1; return 0; }
    nb = fsck_dir_blocks(c, &in);
    for (b = 0; b < nb; b++) {
        if (!(blk = fsck_bmap(c, &in, b, 0))) continue;
        if (read_block(fs, blk, c->dbuf) < 0) { c->unsafe = 1; return 0; }
        for (pos = 0; pos < bs && fsck_link_ok(bs, c->dbuf, pos); pos += e->rec_len) {
            e = (struct ext2_dirent *)(c->dbuf + pos);
            if (e->inode && e->name_len == len && !memcmp(e->name, name, len)) return -1;
            used = e->inode ? rec_len_for(e->name_len) : 0;
            if (!hole && e->rec_len >= used + need) { hole = blk; hpos = pos; }
        }
    }
    if (!hole) {
        if (!(hole = fsck_bmap(c, &in, nb, 1))) return 0;
        in.size = (nb + 1) * bs;
        fsck_blank(c, c->dbuf, 0, 0);
        hpos = 0;
    } else if (read_block(fs, hole, c->dbuf) < 0) {
        c->unsafe = 1;
        return 0;
    }
    e = (struct ext2_dirent *)(c->dbuf + hpos);
    if (e->inode) {
        struct ext2_dirent *n;
        used = rec_len_for(e->name_len);
        n = (struct ext2_dirent *)(c->dbuf + hpos + used);
        n->rec_len = (uint16_t)(e->rec_len - used);
        e->rec_len = used;
        e = n;
    }
    e->inode = ino;
    e->name_len = (uint8_t)len;
    e->file_type = (fs->sb->feature_incompat & EXT2_INCOMPAT_FILETYPE) ? c->kind[ino] & FK_TYPE : 0;
    memcpy(e->name, name, len);
    if (write_block(fs, hole, c->dbuf) < 0) { c->unsafe = 1; return 0; }
    in.flags &= ~EXT2_INDEX_FL;
    fsck_put_inode(c, dir, &in);
    return 1;
}

/* /lost+found না থাকলে বানানো; 0 = হলো না */
static uint32_t fsck_lostfound(struct fsck_ctx *c)
{
    struct ext2_fs *fs = c->fs;
    uint32_t ipg = fs->sb->inodes_per_group, ino, blk;
    struct ext2_inode in;
    uint8_t *raw;
    if (c->lf) return c->lf;
    for (ino = fs->sb->first_ino; ino <= fs->sb->inodes_count; ino++) {
        uint32_t g = (ino - 1) / ipg, i = (ino - 1) % ipg;
        if (!c->kind[ino] && !(c->ibm[(size_t)g * fs->block_size + (i >> 3)] & (1u << (i & 7)))) {
            if (read_inode(fs, ino, &in) == 0 && in.links == 0) break;
        }
    }
    if (ino > fs->sb->inodes_count || !(blk = fsck_new_block(c))) return 0;
    if (!(raw = (uint8_t *)kzalloc(fs->inode_size))) return 0;
    fsck_blank(c, c->dbuf, ino, 1);
    memset(&in, 0, sizeof(in));
    in.mode = S_IFDIR | 0700;
    in.links = 2;
    in.size = fs->block_size;
    in.blocks = fs->block_size / 512;
    in.block[0] = blk;
    in.atime = in.ctime = in.mtime = now32();
    memcpy(raw, &in, sizeof(in));
    put_crtime(raw, fs->inode_size, in.ctime);
    if (write_block(fs, blk, c->dbuf) < 0 ||
        block_write_bytes(fs->dev, inode_offset(fs, ino), raw, fs->inode_size) < 0) c->unsafe = 1;
    kfree(raw);
    c->kind[ino] = FK_LIVE | FK_NAMED | FT_DIR;
    if (c->unsafe || fsck_add(c, EXT2_ROOT_INO, "lost+found", ino) != 1) {
        c->kind[ino] = 0;
        in.links = 0;                                   /* নাম বসল না ("lost+found" নামে ফাইল আছে বা জায়গা নেই) */
        in.dtime = now32();
        fsck_put_inode(c, ino, &in);
        return 0;
    }
    c->ibm[(size_t)((ino - 1) / ipg) * fs->block_size + ((ino - 1) % ipg >> 3)] |= (uint8_t)(1u << ((ino - 1) % ipg & 7));
    c->gdirty[(ino - 1) / ipg] |= 2;
    c->rem[ino] = 2;
    c->dino[c->ndir] = ino;
    c->dpar[c->ndir] = EXT2_ROOT_INO;
    c->ddot[c->ndir] = 0;
    c->dgood[c->ndir++] = 1;
    return c->lf = ino;
}

static int fsck_connect(struct fsck_ctx *c, uint32_t ino)
{
    char name[32];
    int i, r = -1;
    if (!fsck_lostfound(c)) return 0;
    for (i = 0; i < 100 && r < 0; i++) {
        if (i) ksnprintf(name, sizeof(name), "#%u_%d", (unsigned)ino, i);
        else ksnprintf(name, sizeof(name), "#%u", (unsigned)ino);
        r = fsck_add(c, c->lf, name, ino);
    }
    if (r == 1) c->f_found++;
    return r == 1;
}

/* চক্র ভাঙা: ফোল্ডার dir থেকে ino-র নাম মোছা; অথবা (ino = 0) ".." = to */
static void fsck_edit(struct fsck_ctx *c, uint32_t dir, uint32_t ino, uint32_t to)
{
    struct ext2_fs *fs = c->fs;
    uint32_t b, nb, pos;
    struct ext2_inode in;
    if (read_inode(fs, dir, &in) < 0) { c->unsafe = 1; return; }
    nb = fsck_dir_blocks(c, &in);
    for (b = 0; b < nb; b++) {
        uint32_t blk = fsck_bmap(c, &in, b, 0);
        if (!blk) continue;
        if (read_block(fs, blk, c->dbuf) < 0) { c->unsafe = 1; return; }
        for (pos = 0; pos < fs->block_size && fsck_link_ok(fs->block_size, c->dbuf, pos);) {
            struct ext2_dirent *e = (struct ext2_dirent *)(c->dbuf + pos);
            int dot = b == 0 && pos <= 12 ? fsck_dot(e) : 0;
            if (ino ? !dot && e->inode == ino : dot == 2) {
                e->inode = ino ? 0 : to;
                if (write_block(fs, blk, c->dbuf) < 0) c->unsafe = 1;
                return;
            }
            pos += e->rec_len;
        }
    }
}

/* পর্ব ৩ */
static void fsck_tree(struct fsck_ctx *c)
{
    uint32_t i, n = c->ndir;
    for (i = 0; i < n && !c->unsafe; i++) {
        while (!c->dgood[i] && !c->unsafe) {
            uint32_t x = i, steps = 0;
            while (!c->dgood[x] && c->dpar[x] && steps <= n) {
                int64_t p = fsck_didx(c, c->dpar[x]);
                if (p < 0) { c->unsafe = 1; return; }
                x = (uint32_t)p;
                steps++;
            }
            if (c->dgood[x]) {                          /* পৌঁছানো গেছে: পথের সবাই ঠিক */
                for (x = i; !c->dgood[x]; x = (uint32_t)fsck_didx(c, c->dpar[x])) c->dgood[x] = 1;
                break;
            }
            c->problems++;
            if (c->fix) {
                if (c->dpar[x]) {                       /* চক্র: একে অন্যের ভেতরে */
                    fsck_edit(c, c->dpar[x], c->dino[x], 0);
                    c->dpar[x] = 0;
                }
                if (fsck_connect(c, c->dino[x])) c->dpar[x] = c->lf;
            }
            c->dgood[x] = 1;
        }
    }
    for (i = 0; i < c->ndir && !c->unsafe; i++) {
        c->rem[c->dino[i]] -= 2;                        /* নিজের নাম আর "." */
        if (c->dpar[i] && c->dino[i] != EXT2_ROOT_INO) c->rem[c->dpar[i]]--;   /* এর ".." */
        if (c->dpar[i] && c->ddot[i] != c->dpar[i]) {
            c->problems++;
            if (c->fix) {
                fsck_edit(c, c->dino[i], 0, c->dpar[i]);
                c->f_dir++;
            }
        }
    }
}

/* পর্ব ৪ */
static void fsck_links(struct fsck_ctx *c)
{
    struct ext2_fs *fs = c->fs;
    uint32_t ino, ipg = fs->sb->inodes_per_group;
    for (ino = EXT2_ROOT_INO; ino <= fs->sb->inodes_count && !c->unsafe; ino++) {
        uint8_t k = c->kind[ino];
        struct ext2_inode in;
        int is_free = (k & FK_ORPHAN) != 0;
        if (!is_free && (!(k & FK_LIVE) || (c->rem[ino] == 0 && ((k & FK_NAMED) || (k & FK_TYPE) == FT_DIR)))) continue;
        c->problems++;
        if (!c->fix) continue;
        if (read_inode(fs, ino, &in) < 0) { c->unsafe = 1; return; }
        if (!is_free && (k & FK_TYPE) != FT_DIR && !(k & FK_NAMED)) {
            if ((k & FK_TYPE) == FT_REG && !in.size && !in.size_high && !in.blocks) is_free = 1;   /* একদম খালি, নাম নেই */
            else if (fsck_connect(c, ino)) c->rem[ino]--;
            else continue;
        }
        if (is_free) {
            uint32_t g = (ino - 1) / ipg, i = (ino - 1) % ipg;
            in.links = 0;
            if (in.dtime < fs->sb->inodes_count) in.dtime = now32();
            fsck_put_inode(c, ino, &in);
            c->ibm[(size_t)g * fs->block_size + (i >> 3)] &= (uint8_t)~(1u << (i & 7));
            c->gdirty[g] |= 2;
            c->kind[ino] = 0;
            c->f_freed++;
        } else if (c->rem[ino]) {
            in.links = (uint16_t)(in.links - c->rem[ino]);
            fsck_put_inode(c, ino, &in);
            c->f_links++;
        }
    }
}

/* পর্ব ২ থেকে ৪; ফেরত কয়টা সমস্যা। fix = 1-এর আগে fsck_scan(0) দিয়ে kind/rem নতুন করে ভরা লাগে */
static uint64_t fsck_names(struct fsck_ctx *c, int fix)
{
    struct ext2_fs *fs = c->fs;
    uint32_t ino, n = 0, bs = fs->block_size;
    c->fix = fix;
    c->problems = 0;
    c->broken = 0;
    c->lf = 0;
    for (ino = EXT2_ROOT_INO; ino <= fs->sb->inodes_count; ino++)
        if ((c->kind[ino] & (FK_LIVE | FK_TYPE)) == (FK_LIVE | FT_DIR)) n++;
    kfree(c->dino);
    c->dino = (uint32_t *)kzalloc(((size_t)n + 1) * 13);    /* তিনটা uint32_t আর একটা বাইট, lost+found-এর জন্য একটা বেশি */
    if (!c->dino) { c->unsafe = 1; return 0; }
    c->dpar = c->dino + n + 1;
    c->ddot = c->dpar + n + 1;
    c->dgood = (uint8_t *)(c->ddot + n + 1);
    c->ndir = c->ndir_sorted = n;
    for (n = 0, ino = EXT2_ROOT_INO; ino <= fs->sb->inodes_count; ino++)
        if ((c->kind[ino] & (FK_LIVE | FK_TYPE)) == (FK_LIVE | FT_DIR)) c->dino[n++] = ino;
    if (!n || c->dino[0] != EXT2_ROOT_INO) { c->unsafe = 1; return 0; }
    c->dpar[0] = EXT2_ROOT_INO;
    c->dgood[0] = 1;
    if (!c->dbuf) c->dbuf = (uint8_t *)kmalloc(bs);
    if (!c->dout) c->dout = (uint8_t *)kmalloc(bs);
    if (!c->dbuf || !c->dout) { c->unsafe = 1; return 0; }
    for (n = 0; n < c->ndir && !c->unsafe; n++) fsck_dir(c, n);
    if (c->again) return 0;
    if (fix && c->broken) for (n = 0; n < c->ndir && !c->unsafe; n++) fsck_salvage(c, n);
    if (!c->unsafe) fsck_tree(c);
    if (!c->unsafe) fsck_links(c);
    return c->problems;
}

static uint32_t fsck_popcount(uint8_t v)
{
    uint32_t n = 0;
    for (; v; v &= (uint8_t)(v - 1)) n++;
    return n;
}

static void ext2_check(struct ext2_fs *fs)
{
    struct fsck_ctx c;
    uint32_t g, i, round, pass, ipg = fs->sb->inodes_per_group, bs = fs->block_size;
    uint64_t t0 = timer_uptime_ms(), fixed_counts = 0, freeb = 0, freei = 0, marked = 0, freed = 0;
    size_t mapsz = (size_t)fs->groups * bs;
    uint8_t *itb = NULL;

    kprintf("[ext2] %s: not cleanly shut down - checking the filesystem...\n", fs->dev->name);
    memset(&c, 0, sizeof(c));
    c.fs = fs;
    c.bm = (uint8_t *)kmalloc(mapsz);
    c.ibm = (uint8_t *)kzalloc(mapsz);
    c.gdirty = (uint8_t *)kzalloc(fs->groups);
    c.dirs = (uint32_t *)kzalloc((size_t)fs->groups * sizeof(uint32_t));
    c.ind = (uint32_t *)kmalloc((size_t)3 * bs);
    c.copy = (uint8_t *)kmalloc(bs);
    itb = (uint8_t *)kmalloc(FSCK_CHUNK);
    if (!c.bm || !c.ibm || !c.gdirty || !c.dirs || !c.ind || !c.copy || !itb) {
        kprintf("[ext2] %s: not enough memory for the check (%u groups) - skipped\n", fs->dev->name, fs->groups);
        goto out;
    }
    for (g = 0; g < fs->groups; g++) {
        if (read_block(fs, fs->gdt[g].block_bitmap, c.bm + (size_t)g * bs) < 0) {
            kprintf("[ext2] %s: cannot read the block bitmap of group %u - check stopped\n", fs->dev->name, g);
            goto out;
        }
        if (read_block(fs, fs->gdt[g].inode_bitmap, c.ibm + (size_t)g * bs) < 0) {
            memset(c.ibm + (size_t)g * bs, 0, bs);
            c.gdirty[g] |= 4;
            c.unsafe = 1;
        }
    }
    if (bs == 1024 && fs->sb->first_data_block == 0)
        c.unsafe = 1;                                   /* backup superblock কোথায় নিশ্চিত নয় */
    c.used = (uint8_t *)kmalloc(mapsz);
    if (!c.used) {                                      /* RAM কম: আগের মতো শুধু চিহ্ন, সোজা বিটম্যাপে */
        c.used = c.bm;
        c.unsafe = 1;
        for (g = 0; g < fs->groups; g++) c.gdirty[g] |= 1;
    }
    if (bs <= 32768 && !c.unsafe) {                     /* ধাপ ৪১ঢ: পর্ব ২–৪-এর হিসাব, প্রতি inode-এ ৩ বাইট */
        c.kind = (uint8_t *)kzalloc((size_t)fs->sb->inodes_count + 1);
        c.rem = (uint16_t *)kzalloc(((size_t)fs->sb->inodes_count + 1) * 2);
        if (!c.kind || !c.rem) {
            kfree(c.kind);
            c.kind = NULL;
            c.unsafe = 1;
        }
    }
    for (pass = 0; pass < 4; pass++) {
        /* পর্ব ১ */
        c.again = 0;
        fsck_scan(&c, 0, itb);
        for (round = 0; round < 3 && c.problems && !c.unsafe; round++) {
            if (!c.taken && !(c.taken = (uint8_t *)kmalloc(mapsz))) { c.unsafe = 1; break; }
            fsck_scan(&c, 1, itb);
            block_sync(fs->dev);                        /* inode আগে, বিটম্যাপ পরে */
            if (!c.unsafe) fsck_scan(&c, 0, itb);
        }
        /* পর্ব ২–৪ (ধাপ ৪১ঢ): আগে শুধু দেখা, সব পড়া গেলে তবেই লেখা; লেখা হলে পর্ব ১ আবার (নতুন block, মুক্ত inode) */
        if (c.unsafe || c.problems || !c.kind) break;
        if (!fsck_names(&c, 0) && !c.again) break;
        if (c.again && pass == 3) c.unsafe = 1;         /* না-দেখা inode আছে — মানচিত্র অসম্পূর্ণ */
        if (c.unsafe || pass == 3) break;
        if (c.again) continue;
        fsck_scan(&c, 0, itb);
        if (c.unsafe) break;
        fsck_names(&c, 1);
        block_sync(fs->dev);
        if (c.unsafe) break;
    }
    /* পর্ব ৫: বিটম্যাপ */
    for (g = 0; g < fs->groups; g++) {
        uint8_t *bm = c.bm + (size_t)g * bs, *ibm = c.ibm + (size_t)g * bs;
        uint32_t nb = blocks_in_group(fs, g);
        for (i = 0; i < bs; i++) {
            size_t at = (size_t)g * bs + i;
            uint8_t old = bm[i], pad = i * 8 >= nb ? 0xFF : i * 8 + 8 <= nb ? 0 : (uint8_t)(0xFFu << (nb & 7)), v, ipad;
            v = (uint8_t)(c.used[at] | (c.weak ? c.weak[at] : 0) | pad);   /* group-এর শেষের পরের বিট সবসময় 1 */
            if (c.unsafe) v |= old;
            if (v != old) {
                marked += fsck_popcount((uint8_t)(v & ~old & ~pad));
                freed += fsck_popcount((uint8_t)(old & ~v));
                bm[i] = v;
                c.gdirty[g] |= 1;
            }
            ipad = i * 8 >= ipg ? 0xFF : i * 8 + 8 <= ipg ? 0 : (uint8_t)(0xFFu << (ipg & 7));
            if ((ibm[i] | ipad) != ibm[i]) {
                ibm[i] |= ipad;
                c.gdirty[g] |= 2;
            }
        }
        if ((c.gdirty[g] & 1) && write_block(fs, fs->gdt[g].block_bitmap, bm) < 0) c.unsafe = 1;
        if ((c.gdirty[g] & 6) == 2 && write_block(fs, fs->gdt[g].inode_bitmap, ibm) < 0) c.unsafe = 1;
    }
    /* হিসাব — বিটম্যাপ গুনে */
    for (g = 0; g < fs->groups; g++) {
        uint32_t nb = blocks_in_group(fs, g), fb = 0, fi = 0, nd = c.unsafe ? fs->gdt[g].used_dirs : c.dirs[g];
        const uint8_t *bm = c.bm + (size_t)g * bs, *ibm = c.ibm + (size_t)g * bs;
        for (i = 0; i < nb; i++) if (!(bm[i >> 3] & (1u << (i & 7)))) fb++;
        if (c.gdirty[g] & 4) fi = fs->gdt[g].free_inodes;
        else for (i = 0; i < ipg && g * ipg + i < fs->sb->inodes_count; i++) if (!(ibm[i >> 3] & (1u << (i & 7)))) fi++;
        if (fb > 0xFFFF) fb = 0xFFFF;
        if (fi > 0xFFFF) fi = 0xFFFF;
        if (nd > 0xFFFF) nd = 0xFFFF;
        if (fs->gdt[g].free_blocks != fb || fs->gdt[g].free_inodes != fi || fs->gdt[g].used_dirs != nd) {
            fs->gdt[g].free_blocks = (uint16_t)fb;
            fs->gdt[g].free_inodes = (uint16_t)fi;
            fs->gdt[g].used_dirs = (uint16_t)nd;
            write_gd(fs, g);
            fixed_counts++;
        }
        freeb += fb;
        freei += fi;
    }
    if (fs->sb->free_blocks_count != freeb || fs->sb->free_inodes_count != freei) {
        fs->sb->free_blocks_count = (uint32_t)freeb;
        fs->sb->free_inodes_count = (uint32_t)freei;
        fixed_counts++;
    }
    fs->sb->lastcheck = now32();
    fs->unsure = c.unsafe || c.problems;                /* ধাপ ৪১ধ */
    if (!c.unsafe && !c.problems) fs->sb->state &= (uint16_t)~2u;   /* ধাপ ৪১থ: "ভুল পাওয়া গেছে" চিহ্ন — সারানো হয়েছে */
    write_super(fs);
    block_sync(fs->dev);
    if (c.f_ptr || c.f_dup || c.f_size || c.f_blocks || c.f_other)
        kprintf("[ext2] %s: repaired %llu bad pointer(s), %llu shared block(s), %llu file size(s), %llu block count(s), "
                "%llu other\n", fs->dev->name, (unsigned long long)c.f_ptr, (unsigned long long)c.f_dup,
                (unsigned long long)c.f_size, (unsigned long long)c.f_blocks, (unsigned long long)c.f_other);
    if (c.f_dir || c.f_names || c.f_found || c.f_links || c.f_freed)   /* ধাপ ৪১ঢ */
        kprintf("[ext2] %s: folders: %llu repair(s), %llu name(s) removed, %llu item(s) moved to /lost+found, "
                "%llu link count(s) fixed, %llu deleted file(s) released\n", fs->dev->name, (unsigned long long)c.f_dir,
                (unsigned long long)c.f_names, (unsigned long long)c.f_found, (unsigned long long)c.f_links,
                (unsigned long long)c.f_freed);
    if (c.odd)
        kprintf("[ext2] %s: %llu file(s) of an unknown type left as they are - run e2fsck on a PC\n", fs->dev->name,
                (unsigned long long)c.odd);
    if (c.unsafe || c.problems)
        kprintf("[ext2] %s: %s - run e2fsck on a PC\n", fs->dev->name, c.unsafe ?
                "part of the disk could not be checked, so nothing was freed" : "some problems could not be repaired");
    kprintf("[ext2] %s: check done in %llu ms - %llu inodes; free counts fixed in %llu place(s), %llu block(s) "
            "marked in use, %llu block(s) freed, %llu unlinked inode(s) left\n", fs->dev->name,
            (unsigned long long)(timer_uptime_ms() - t0), (unsigned long long)c.inodes, (unsigned long long)fixed_counts,
            (unsigned long long)marked, (unsigned long long)freed, (unsigned long long)c.orphans);
out:
    if (c.used != c.bm) kfree(c.used);
    kfree(c.bm);
    kfree(c.ibm);
    kfree(c.gdirty);
    kfree(c.dirs);
    kfree(c.dup);
    kfree(c.weak);
    kfree(c.ea);
    kfree(c.taken);
    kfree(c.ind);
    kfree(c.copy);
    kfree(c.kind);
    kfree(c.rem);
    kfree(c.dino);
    kfree(c.dbuf);
    kfree(c.dout);
    kfree(itb);
}

/* ধাপ ৪১থ: শেষ লেখা — "clean" চিহ্ন (block_sync ডাকা জায়গায়)। journal থাকলে আগে সেটা খালি করা; এরপর আর লেখা নয় */
static void ext2_close(struct ext2_fs *fs)
{
    if (fs->j) {
        struct journal *j = fs->j;
        int r;
        if (!fs->read_only) {                           /* আর কোনো open-অথচ-মোছা ফাইল পরের mount-এ মুক্ত হবে (তালিকায় আছে) */
            fs->sb->state |= 1;
            write_super(fs);
        }
        r = journal_stop(j);
        fs->j = NULL;
        if (fs->read_only) return;                      /* journal বাতিল হয়েছিল — চিহ্ন যেমন আছে */
        fs->read_only = 1;
        if (r < 0) fs->sb->state = (uint16_t)((fs->sb->state & ~1u) | 2);
    } else fs->sb->state |= 1;
    write_super(fs);
}

/* restart/poweroff: sync-এর পরে প্রতিটা লেখা-যায় ext2-তে "clean" */
void ext2_mark_clean_all(void)
{
    struct block_device *list[BLOCK_MAX_DEVICES];
    struct ext2_fs *fs;
    size_t n = 0, i;
    kmutex_lock(&mounted_lock);
    for (fs = ext2_mounted; fs && n < BLOCK_MAX_DEVICES; fs = fs->next_mounted) list[n++] = fs->dev;
    kmutex_unlock(&mounted_lock);
    for (i = 0; i < n; i++) {                           /* ধাপ ৪১স: একবারে একটা ডিস্কের lock */
        struct kmutex *l = vfs_dev_hold(list[i]);
        fs = ext2_find(list[i]);
        /* jbusy — ধাপ ৪১ধ: নেওয়া block এখনো কারও নয়, পরের বুটের যাচাই ফেরত নেবে */
        if (fs && !fs->read_only && !fs->dev->offline && !fs->jbusy) ext2_close(fs);
        vfs_hold_drop(l);
    }
}

/* ---------- ধাপ ৪১ণ: orphan তালিকা (ext3) ----------
 * খোলা অবস্থায় মোছা ফাইল (links = 0) আর মাঝপথে থামা truncate — superblock-এর s_last_orphan থেকে শুরু, প্রতিটার dtime-এ
 * পরেরটার নম্বর। replay-র পরে এদের কাজ শেষ করা (Linux-ও mount-এ তাই করে)। ভুল নম্বর পেলে -EIO — তখন পুরো যাচাই। */
/* fix = 0: শুধু তালিকা ঠিক আছে কিনা; 1: মুক্ত করা (ধাপ ৪১থ: প্রতিটা একটা transaction, তালিকার মাথা সাথে সাথে সরে) */
static int ext2_orphans(struct ext2_fs *fs, int fix)
{
    uint32_t ino, n = 0, freed = 0, cut = 0;
    if (!(fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL)) {
        put_le32(fs->sb_raw + EXT2_SB_ORPHAN, 0);
        return 0;
    }
    if (!(ino = get_le32(fs->sb_raw + EXT2_SB_ORPHAN))) return 0;
    while (ino) {
        struct ext2_vnode *ev;
        struct ext2_inode in;
        uint32_t g = (ino - 1) / fs->sb->inodes_per_group, i = (ino - 1) % fs->sb->inodes_per_group;
        uint8_t bits;
        if (ino < fs->sb->first_ino || ino > fs->sb->inodes_count || n++ > fs->sb->inodes_count) return -EIO;
        if (journal_read(fs->j, fs->dev, (uint64_t)fs->gdt[g].inode_bitmap * fs->block_size + (i >> 3), &bits, 1) < 0 ||
            !(bits & (1u << (i & 7))) || read_inode(fs, ino, &in) < 0) return -EIO;   /* আগেই মুক্ত */
        ino = in.dtime;
        if (!fix) continue;
        journal_room(fs->j);
        if (!(ev = get_vnode(fs, (g * fs->sb->inodes_per_group) + i + 1, NULL))) return -EIO;
        put_le32(fs->sb_raw + EXT2_SB_ORPHAN, ino);
        write_super(fs);
        fs->jdepth++;                                   /* release-এর ভেতরে commit নয় */
        if (ev->inode.links) {
            ev->inode.dtime = 0;
            if ((ev->inode.mode & S_IFMT) == S_IFREG) free_blocks_from(ev, (ev->vn.size + fs->block_size - 1) / fs->block_size);
            write_inode(ev);
            cut++;
        } else freed++;
        vnode_unref(&ev->vn);                           /* links = 0 হলে এখানেই মুক্ত (ext2_release) */
        fs->jdepth--;
    }
    if (fix) kprintf("[ext2] %s: %u deleted file(s) released, %u truncate(s) finished\n", fs->dev->name, freed, cut);
    return 0;
}

/* ---------- mount / statfs ---------- */

static uint32_t ext2_max_op(const struct ext2_fs *fs);

static int ext2_mount(const void *arg, struct vnode **root)
{
    vfs_nobkl_ops(&ext2_ops);                  /* ধাপ ৩৪ঙ-৪: এই ফাইলসিস্টেমের op BKL ছাড়া চলে (সব mount-এর lock-এ) */
    vfs_readdir_pos_ops(&ext2_ops, ext2_readdir_pos);   /* ধাপ ৪১ছ */
    vfs_settimes_ops(&ext2_ops, jop_settimes);         /* ধাপ ৪১ছ */
    vfs_map_ops(&ext2_ops, ext2_map);                   /* ধাপ ৪১ঠ */
    vfs_share_ops(&ext2_ops, ext2_share_map);           /* ধাপ ৪২ঝ */
    vfs_link_ops(&ext2_ops, jop_symlink, jop_link);   /* ধাপ ৪১ঞ */
    vfs_setowner_ops(&ext2_ops, jop_setowner);        /* ধাপ ৪২ড */
    struct block_device *dev = block_find((const char *)arg);
    struct ext2_fs *fs;
    struct ext2_vnode *r;
    uint32_t gdt_bytes;

    if (!dev) return -ENODEV;
    fs = (struct ext2_fs *)kzalloc(sizeof(*fs));
    if (!fs) return -ENOMEM;
    fs->dev = dev;
    fs->sb = (struct ext2_super *)fs->sb_raw;
    if (block_read_bytes(dev, 1024, fs->sb_raw, 1024) < 0 || fs->sb->magic != EXT2_MAGIC) {
        kfree(fs);
        return -EINVAL;
    }
    if (fs->sb->feature_incompat & ~(EXT2_INCOMPAT_FILETYPE | EXT2_INCOMPAT_FLEX_BG | EXT2_INCOMPAT_RECOVER)) {
        kfree(fs);
        return -EINVAL;                                 /* ext4 extents, আলাদা ডিস্কের journal ইত্যাদি */
    }
    if (fs->sb->feature_incompat & EXT2_INCOMPAT_RECOVER) {
        /* ধাপ ৪১ণ: journal-এর বদলগুলো না বসিয়ে ডিস্কটা ব্যবহার করা যায় না। লেখা না গেলে (সুরক্ষিত ডিস্ক) বা অচেনা ro_compat
         * (metadata_csum …) থাকলে আগের মতোই mount নয় */
        int err = -EINVAL;
        if (!block_is_read_only(dev) &&
            !(fs->sb->feature_ro_compat & ~(EXT2_RO_SPARSE_SUPER | EXT2_RO_LARGE_FILE | EXT2_RO_BTREE_DIR)))
            err = journal_recover(dev, fs->sb_raw);
        if (err < 0) {
            kfree(fs);
            return err;
        }
        if (fs->sb->feature_incompat & ~(EXT2_INCOMPAT_FILETYPE | EXT2_INCOMPAT_FLEX_BG)) {
            kfree(fs);
            return -EINVAL;
        }
    }
    if (fs->sb->feature_ro_compat & ~(EXT2_RO_SPARSE_SUPER | EXT2_RO_LARGE_FILE | EXT2_RO_BTREE_DIR)) {
        fs->read_only = 1;
    }
    if (block_is_read_only(dev)) {
        fs->read_only = 1;                              /* ধাপ ১৫খ: সুরক্ষিত ডিস্ক */
    }

    /* ধাপ ৩৬য (hardening ১): superblock-এর সংখ্যা ভাগ/shift-এর আগে যাচাই। আগে blocks_per_group = 0 হলে শূন্য দিয়ে
     * ভাগ (কার্নেল থামত), বড় log_block_size-এ shift উপচানো, বিশাল group সংখ্যায় gdt_bytes উপচে ছোট বাফার আর
     * পরে তার বাইরে পড়া-লেখা, inodes_per_group > বিটম্যাপের বিট হলে বিটম্যাপ বাফারের বাইরে। */
    {
        const struct ext2_super *sb = fs->sb;
        const char *why = NULL;
        uint32_t bs = sb->log_block_size <= 6 ? 1024u << sb->log_block_size : 0;
        uint32_t isz = sb->rev_level >= 1 ? sb->inode_size : 128;
        uint64_t ngroups = 0;
        if (!bs) why = "block size";
        else if (sb->blocks_per_group == 0 || sb->blocks_per_group > 8 * bs) why = "blocks per group";
        else if (sb->inodes_per_group == 0 || sb->inodes_per_group > 8 * bs) why = "inodes per group";
        else if (sb->first_data_block >= sb->blocks_count || sb->first_data_block > 1) why = "first data block";
        else if (isz < 128 || isz > bs || (isz & (isz - 1))) why = "inode size";
        else {
            ngroups = ((uint64_t)sb->blocks_count - sb->first_data_block + sb->blocks_per_group - 1) / sb->blocks_per_group;
            if (ngroups == 0 || ngroups * sizeof(struct ext2_gd) > 16u * 1024 * 1024) why = "group count";
            else if (sb->inodes_count == 0 || (uint64_t)sb->inodes_count > ngroups * sb->inodes_per_group) why = "inode count";
            else if (sb->rev_level >= 1 && (sb->first_ino < 11 || sb->first_ino > sb->inodes_count)) why = "first inode";
            else if (((uint64_t)sb->first_data_block + 1) * bs + ngroups * sizeof(struct ext2_gd) >
                     (uint64_t)sb->blocks_count * bs) why = "group table outside the filesystem";
        }
        if (why) {
            kprintf("[ext2] %s: damaged superblock (%s) - not mounted\n", dev->name, why);
            kfree(fs);
            return -EINVAL;
        }
    }

    fs->block_size = 1024u << fs->sb->log_block_size;
    fs->ptrs_per_block = fs->block_size / 4;
    fs->inode_size = fs->sb->rev_level >= 1 ? fs->sb->inode_size : 128;
    fs->groups = (fs->sb->blocks_count - fs->sb->first_data_block + fs->sb->blocks_per_group - 1) /
                 fs->sb->blocks_per_group;
    fs->gdt_block = fs->sb->first_data_block + 1;
    if (fs->inode_size < 128 || fs->block_size > 65536 || fs->groups == 0) {
        kfree(fs);
        return -EINVAL;
    }
    if (fs->sb->rev_level == 0) {
        fs->sb->first_ino = 11;
    }

    gdt_bytes = fs->groups * (uint32_t)sizeof(struct ext2_gd);
    fs->gdt = (struct ext2_gd *)kmalloc(gdt_bytes);
    if (!fs->gdt ||
        block_read_bytes(dev, (uint64_t)fs->gdt_block * fs->block_size, fs->gdt, gdt_bytes) < 0) {
        kfree(fs->gdt);
        kfree(fs);
        return -EIO;
    }
    /* ধাপ ৩৬য: প্রতিটা group-এর বিটম্যাপ আর inode table ফাইলসিস্টেমের ভেতরে কিনা (Linux-এর ext2_check_descriptors-এর
     * মতো)। না হলে mount হয়, কিন্তু শুধু-পড়া — ফাইল উদ্ধার করা যায়, বিটম্যাপ ভেবে অন্য জায়গায় লেখা হয় না। */
    {
        uint32_t g, itb = (uint32_t)(((uint64_t)fs->sb->inodes_per_group * fs->inode_size + fs->block_size - 1) /
                                     fs->block_size);
        for (g = 0; g < fs->groups; g++) {
            const struct ext2_gd *d = &fs->gdt[g];
            if (d->block_bitmap <= fs->sb->first_data_block || d->block_bitmap >= fs->sb->blocks_count ||
                d->inode_bitmap <= fs->sb->first_data_block || d->inode_bitmap >= fs->sb->blocks_count ||
                d->inode_table <= fs->sb->first_data_block ||
                (uint64_t)d->inode_table + itb > fs->sb->blocks_count) {
                kprintf("[ext2] %s: group %u has bad bitmap/inode-table blocks (%u %u %u) - mounted read-only\n",
                        dev->name, g, d->block_bitmap, d->inode_bitmap, d->inode_table);
                fs->read_only = 1;
                break;
            }
        }
    }

    r = get_vnode(fs, EXT2_ROOT_INO, NULL);
    if (!r || r->vn.type != VNODE_DIR) {
        kfree(fs->gdt);
        kfree(fs);
        return -EINVAL;
    }
    if (!fs->read_only) {
        /* ধাপ ৩৭প: আগের বার ঠিকমতো বন্ধ না হলে আগে যাচাই; তারপর "চলছে" (clean নয়) চিহ্ন */
        int clean;
        if ((fs->sb->state & 1) && ext2_orphans(fs, 0) < 0) {   /* ধাপ ৪১ণ; ৪১থ: আগে শুধু দেখা */
            fs->sb->state &= (uint16_t)~1u;
            write_super(fs);
            block_sync(fs->dev);
        }
        if (!(fs->sb->state & 1)) put_le32(fs->sb_raw + EXT2_SB_ORPHAN, 0);   /* যাচাই নিজেই এদের মুক্ত করে */
        if (!(fs->sb->state & 1) && !kernel_cmdline_has("nofsck")) {
            ext2_check(fs);
            /* ধাপ ৪১ড: root-এর vnode যাচাইয়ের আগে পড়া — যাচাই inode বদলে থাকলে নতুনটা */
            if (read_inode(fs, EXT2_ROOT_INO, &r->inode) == 0) sync_vnode_fields(r);
        }
        /* ধাপ ৪১থ: journal চললে "clean" চিহ্নটা থাকে (Linux-এর মতো) — বিদ্যুৎ গেলে replay-ই যথেষ্ট, পুরো যাচাই লাগে না।
         * যাচাই বাদ দেওয়া হয়ে থাকলে (nofsck) চিহ্ন বসে না */
        clean = (fs->sb->state & 1) || !kernel_cmdline_has("nofsck");
        if (!clean) fs->unsure = 1;                     /* ধাপ ৪১ধ */
        fs->err_seq = block_dev_err_seq(dev);
        if (fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL) {
            if (kernel_cmdline_has("nojournal"))        /* ধাপ ৪১ধ: replay হয়, লেখা হয় না — ext2-র মতো চলে */
                kprintf("[ext2] %s: journal not used: boot option nojournal\n", dev->name);
            else fs->j = journal_start(dev, fs->sb_raw, ext2_max_op(fs), &fs->read_only);
        }
        if (!fs->j && get_le32(fs->sb_raw + EXT2_SB_ORPHAN)) {   /* journal ছাড়া: মাঝে বিদ্যুৎ গেলে পুরো যাচাই */
            fs->sb->state &= (uint16_t)~1u;
            write_super(fs);
            block_sync(fs->dev);
        }
        ext2_orphans(fs, 1);
        if (fs->j && clean) fs->sb->state |= 1;
        else fs->sb->state &= (uint16_t)~1u;
        fs->sb->mnt_count++;
        fs->sb->mtime = now32();
        write_super(fs);
        if (fs->j) journal_commit_now(fs->j);
        else block_sync(fs->dev);
        kmutex_lock(&mounted_lock);
        fs->next_mounted = ext2_mounted;
        ext2_mounted = fs;
        kmutex_unlock(&mounted_lock);
    }
    *root = &r->vn;
    return 0;
}

static int ext2_statfs(struct vnode *root, struct vfs_statfs *out)
{
    struct ext2_fs *fs = EV(root)->fs;
    size_t n = strlen(fs->dev->name);
    out->block_size = fs->block_size;
    out->total_blocks = fs->sb->blocks_count;
    out->free_blocks = fs->sb->free_blocks_count;
    out->total_inodes = fs->sb->inodes_count;
    out->free_inodes = fs->sb->free_inodes_count;
    out->read_only = fs->read_only;
    if (n >= sizeof(out->source)) n = sizeof(out->source) - 1;
    memcpy(out->source, fs->dev->name, n);
    out->source[n] = '\0';
    return 0;
}

/* ধাপ ১১খ: kmon-এর `disks`-এ বিস্তারিত (superblock থেকে) */
static void print_time(const char *what, uint32_t t)
{
    char buf[40];
    if (t == 0) {
        kprintf("      %-15s never\n", what);
        return;
    }
    clock_format((int64_t)t, buf, sizeof(buf));
    kprintf("      %-15s %s\n", what, buf);
}

static void ext2_info(struct vnode *root)
{
    struct ext2_fs *fs = EV(root)->fs;
    struct ext2_super *sb = fs->sb;
    static const char *const os[] = { "Linux", "Hurd", "Masix", "FreeBSD", "Lites" };
    char label[17];
    unsigned i;
    memcpy(label, sb->volume_name, 16);
    label[16] = '\0';
    kprintf("      type            ext2, revision %u.%u%s\n", (unsigned)sb->rev_level,
            (unsigned)sb->minor_rev_level, fs->read_only ? "  (read-only: unknown features)" : "");
    kprintf("      label           \"%s\"\n", label);
    kprintf("      UUID            ");
    for (i = 0; i < 16; i++) {
        kprintf("%02x%s", (unsigned)sb->uuid[i], (i == 3 || i == 5 || i == 7 || i == 9) ? "-" : "");
    }
    kprintf("\n");
    kprintf("      state           %s, errors: %s\n", (sb->state & 1) ? "clean" : "not clean",
            sb->errors == 1 ? "continue" : sb->errors == 2 ? "remount read-only" : sb->errors == 3 ? "panic" : "?");
    kprintf("      block size      %u bytes\n", (unsigned)fs->block_size);
    kprintf("      blocks          %u total, %u free, %u reserved for root\n", (unsigned)sb->blocks_count,
            (unsigned)sb->free_blocks_count, (unsigned)sb->r_blocks_count);
    kprintf("      inodes          %u total, %u free, %u bytes each, first usable %u\n",
            (unsigned)sb->inodes_count, (unsigned)sb->free_inodes_count, (unsigned)fs->inode_size,
            (unsigned)sb->first_ino);
    kprintf("      groups          %u (%u blocks, %u inodes per group), first data block %u\n",
            (unsigned)fs->groups, (unsigned)sb->blocks_per_group, (unsigned)sb->inodes_per_group,
            (unsigned)sb->first_data_block);
    kprintf("      features        compat 0x%x, incompat 0x%x%s, ro_compat 0x%x%s%s%s\n",
            (unsigned)sb->feature_compat, (unsigned)sb->feature_incompat,
            (sb->feature_incompat & EXT2_INCOMPAT_FILETYPE) ? " (filetype)" : "",
            (unsigned)sb->feature_ro_compat,
            (sb->feature_ro_compat & EXT2_RO_SPARSE_SUPER) ? " (sparse_super)" : "",
            (sb->feature_ro_compat & EXT2_RO_LARGE_FILE) ? " (large_file)" : "",
            (sb->feature_ro_compat & EXT2_RO_BTREE_DIR) ? " (btree_dir)" : "");
    journal_info(fs->j);                         /* ধাপ ৪১থ */
    kprintf("      mounts          %u (check after %d)\n", (unsigned)sb->mnt_count, (int)(int16_t)sb->max_mnt_count);
    print_time("last mounted", sb->mtime);
    print_time("last written", sb->wtime);
    print_time("last checked", sb->lastcheck);
    kprintf("      created by      %s\n", sb->creator_os < 5 ? os[sb->creator_os] : "?");
}

/* ধাপ ১৫ক: umount-এর আগে — root ছাড়া কোনো vnode কেউ ধরে রাখলে ব্যস্ত */
static int ext2_umount(struct vnode *root)
{
    struct ext2_vnode *ev;
    struct ext2_fs *fs = EV(root)->fs, **pp;
    if (fs->jbusy) return -EBUSY;                /* ধাপ ৪১ধ */
    for (ev = EV(root)->fs->vnodes; ev; ev = ev->next) {
        if (&ev->vn != root && ev->vn.refcount > 0) return -EBUSY;
    }
    {                                            /* ধাপ ৪১ঝ: root ছাড়া সব vnode ফেরত (আগে থেকে যেত) */
        struct ext2_vnode *nx;
        for (ev = fs->vnodes; ev; ev = nx) {
            nx = ev->next;
            if (&ev->vn != root) kfree(ev);
        }
        fs->vnodes = EV(root);
        EV(root)->next = NULL;
        EV(root)->hnext = NULL;
        kfree(fs->vhash);
        kfree(fs->bm);                           /* ধাপ ৪১ঠ */
        fs->bm = NULL;
        fs->vhash = NULL;
        fs->vcount = 1;
    }
    /* ধাপ ৩৭প: ঠিকমতো খুলে নেওয়া = "clean" (পরের mount-এ যাচাই লাগে না); বন্ধের তালিকা থেকে বাদ */
    kmutex_lock(&mounted_lock);
    for (pp = &ext2_mounted; *pp; pp = &(*pp)->next_mounted) {
        if (*pp == fs) { *pp = fs->next_mounted; break; }
    }
    kmutex_unlock(&mounted_lock);
    if (fs->j || (!fs->read_only && !fs->dev->offline)) {   /* ৪১থ: j থাকলে সবসময় (মেমোরি আর তালিকা ছাড়া) */
        block_sync(fs->dev);
        ext2_close(fs);
        block_sync(fs->dev);
    }
    kfree(fs->busy);
    fs->busy = NULL;
    return 0;
}

/* ধাপ ২৪ঘ: volume name */
static const char *ext2_label(struct vnode *root)
{
    struct ext2_fs *fs = EV(root)->fs;
    static char name[17];
    memcpy(name, fs->sb->volume_name, 16);
    name[16] = '\0';
    return name;
}

const struct filesystem ext2_filesystem = { "ext2", ext2_mount, ext2_statfs, ext2_info, ext2_umount, ext2_label };

/* ---------- ধাপ ২৪খ: ext2 বানানো (mkfs) ----------
 * পেন ড্রাইভের স্থায়ী জায়গার জন্য: block 4096, প্রতি group 32768 block (128 MiB) আর
 * 1024 inode (128 বাইট), sparse_super + large_file + filetype; root (2) আর lost+found (11)।
 * সব bitmap আর inode table শূন্য দিয়ে লেখা হয় (৬৪ GB-এ ~৬৫ MB লেখা, শুধু প্রথমবার)। */
#define MKFS_BS      4096u
#define MKFS_BPG     32768u
#define MKFS_IPG     1024u
#define MKFS_FLEX    16u                                 /* ধাপ ৪১ন: superblock-এর s_log_groups_per_flex = 4 */
#define MKFS_ISZ     256u                                /* ধাপ ৩৮ছ: 128 থেকে — বাড়তি অংশে তৈরির সময় (ext4-এর মতো) */
#define MKFS_ITB     (MKFS_IPG * MKFS_ISZ / MKFS_BS)     /* inode table: 64 block (আগে 32) */

static int mkfs_has_super(uint32_t g)
{
    uint32_t p;
    if (g <= 1) return 1;
    for (p = 3; p <= g; p *= 3) if (p == g) return 1;
    for (p = 5; p <= g; p *= 5) if (p == g) return 1;
    for (p = 7; p <= g; p *= 7) if (p == g) return 1;
    return 0;
}

static int mkfs_zero(struct block_device *dev, uint64_t off, uint64_t len, uint8_t *zero, size_t zlen)
{
    while (len) {
        size_t n = len > zlen ? zlen : (size_t)len;
        if (block_write_direct(dev, off, zero, n) < 0) return -EIO;   /* ধাপ ২৪গ: দ্রুত */
        off += n;
        len -= n;
    }
    return 0;
}

int ext2_mkfs(struct block_device *dev, const char *label, void (*progress)(unsigned done, unsigned total))
{
    uint64_t bytes = dev->sector_count * dev->sector_size;
    uint32_t blocks, groups, gdt_blocks, g, flex, root_blk, lf_blk;
    uint32_t free_blocks_total = 0, free_inodes_total = 0;
    struct ext2_gd *gdt;
    uint8_t *buf, *zero;
    uint8_t sbraw[1024];
    struct ext2_super *sb = (struct ext2_super *)sbraw;
    struct ext2_inode ino;
    struct ext2_dirent *de;
    int err = 0;
    const size_t zlen = 256 * 1024;

    if (bytes / MKFS_BS > 0xFFFFFFF0ull) bytes = 0xFFFFFFF0ull * MKFS_BS;     /* ১৬ TB সীমা */
    blocks = (uint32_t)(bytes / MKFS_BS);
    groups = (blocks + MKFS_BPG - 1) / MKFS_BPG;
    gdt_blocks = (groups * 32 + MKFS_BS - 1) / MKFS_BS;
    /* শেষ group খুব ছোট হলে বাদ (metadata + কিছু ডেটার জায়গা লাগে) */
    if (groups > 1 && blocks - (groups - 1) * MKFS_BPG < 1 + gdt_blocks + 2 + MKFS_ITB + 64) {
        groups--;
        blocks = groups * MKFS_BPG;
        gdt_blocks = (groups * 32 + MKFS_BS - 1) / MKFS_BS;
    }
    if (groups == 0 || blocks < 1 + gdt_blocks + 2 + MKFS_ITB + 64) return -ENOSPC;
    /* ধাপ ২৪ঘ: সব metadata group 0-তে, যতক্ষণ ধরে (~৬২ GiB পর্যন্ত)। ধাপ ৪১ন: তার চেয়ে বড় হলে আগে ফাইলসিস্টেমই ছোট হতো
     * (বাকি জায়গা নষ্ট); এখন প্রতি MKFS_FLEX-টা group-এর metadata সেই দলের প্রথমটায় (ext4-এর মতো) */
    flex = 1 + gdt_blocks + (uint64_t)groups * (2 + MKFS_ITB) + 2 + 64 > MKFS_BPG ? MKFS_FLEX : groups;

    gdt = (struct ext2_gd *)kzalloc((size_t)gdt_blocks * MKFS_BS);
    buf = (uint8_t *)kmalloc(MKFS_BS);
    zero = (uint8_t *)kzalloc(zlen);
    if (!gdt || !buf || !zero) { err = -ENOMEM; goto out; }

    /* ধাপ ২৪ঘ: flex_bg বিন্যাস — সব group-এর block bitmap, inode bitmap আর inode table
     * group 0-তে পাশাপাশি। আগে প্রতি ১২৮ MiB-তে ছড়িয়ে ছিল: ধীর পেন ড্রাইভে ছড়ানো ছোট
     * লেখা খুব ধীর (প্রতিটায় erase block), এখন একটানা বড় লেখা। ধাপ ৪১ন: flex-টা করে group-এর দল */
    for (g = 0; g < groups; g++) {
        uint32_t i = g % flex, first = g - i, n = groups - first < flex ? groups - first : flex;
        uint32_t meta = first * MKFS_BPG + (mkfs_has_super(first) ? 1 + gdt_blocks : 0);
        gdt[g].block_bitmap = meta + i;
        gdt[g].inode_bitmap = meta + n + i;
        gdt[g].inode_table = meta + 2 * n + i * MKFS_ITB;
    }
    root_blk = gdt[0].block_bitmap + (groups < flex ? groups : flex) * (2 + MKFS_ITB);
    lf_blk = root_blk + 1;
    block_batch_begin(dev);
    for (g = 0; g < groups; g++) {
        uint32_t start = g * MKFS_BPG;
        uint32_t nblk = (g == groups - 1) ? blocks - start : MKFS_BPG;
        uint32_t used = 0, i, lo, hi;
        memset(buf, 0, MKFS_BS);
        if (mkfs_has_super(g)) {                              /* superblock (কপি) + GDT */
            for (i = 0; i < 1 + gdt_blocks; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
            used += 1 + gdt_blocks;
        }
        if (g % flex == 0) {                                  /* দলের metadata এলাকা (+ root/lost+found) */
            lo = gdt[g].block_bitmap - start;
            hi = lo + (groups - g < flex ? groups - g : flex) * (2 + MKFS_ITB) + (g == 0 ? 2 : 0);
            for (i = lo; i < hi; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
            used += hi - lo;
        }
        for (i = nblk; i < MKFS_BPG; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
        gdt[g].free_blocks = (uint16_t)(nblk - used);
        gdt[g].free_inodes = (uint16_t)(g == 0 ? MKFS_IPG - 11 : MKFS_IPG);
        gdt[g].used_dirs = (uint16_t)(g == 0 ? 2 : 0);
        free_blocks_total += nblk - used;
        free_inodes_total += gdt[g].free_inodes;
        if ((err = block_write_bytes(dev, (uint64_t)gdt[g].block_bitmap * MKFS_BS, buf, MKFS_BS)) < 0) break;
        memset(buf, 0, MKFS_BS);
        if (g == 0) for (i = 0; i < 11; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
        for (i = MKFS_IPG; i < MKFS_BS * 8; i++) buf[i >> 3] |= (uint8_t)(1u << (i & 7));
        if ((err = block_write_bytes(dev, (uint64_t)gdt[g].inode_bitmap * MKFS_BS, buf, MKFS_BS)) < 0) break;
        if (progress && g % 16 == 0) progress(g / 4, groups);   /* bitmap: প্রথম ২৫% */
    }
    if (block_batch_end(dev) < 0 && !err) err = -EIO;
    if (err < 0) goto out;
    /* সব inode table শূন্য: দলের ভেতরে একটানা (টুকরো করে, অগ্রগতি দেখিয়ে) */
    {
        uint64_t total = (uint64_t)groups * MKFS_ITB * MKFS_BS, done = 0;
        for (g = 0; g < groups; g += flex) {
            uint64_t off = (uint64_t)gdt[g].inode_table * MKFS_BS;
            uint64_t left = (uint64_t)(groups - g < flex ? groups - g : flex) * MKFS_ITB * MKFS_BS;
            while (left) {
                uint64_t n = left > 4ull * 1024 * 1024 ? 4ull * 1024 * 1024 : left;
                if ((err = mkfs_zero(dev, off, n, zero, zlen)) < 0) goto out;
                off += n;
                left -= n;
                done += n;
                if (progress) progress((unsigned)(groups / 4 + (uint64_t)(groups - groups / 4) * done / total), groups);
            }
        }
    }

    /* root ডিরেক্টরি: . .. lost+found */
    memset(buf, 0, MKFS_BS);
    de = (struct ext2_dirent *)buf;
    de->inode = EXT2_ROOT_INO; de->rec_len = 12; de->name_len = 1; de->file_type = FT_DIR; de->name[0] = '.';
    de = (struct ext2_dirent *)(buf + 12);
    de->inode = EXT2_ROOT_INO; de->rec_len = 12; de->name_len = 2; de->file_type = FT_DIR;
    de->name[0] = '.'; de->name[1] = '.';
    de = (struct ext2_dirent *)(buf + 24);
    de->inode = 11; de->rec_len = (uint16_t)(MKFS_BS - 24); de->name_len = 10; de->file_type = FT_DIR;
    memcpy(de->name, "lost+found", 10);
    if ((err = block_write_bytes(dev, (uint64_t)root_blk * MKFS_BS, buf, MKFS_BS)) < 0) goto out;
    memset(buf, 0, MKFS_BS);
    de = (struct ext2_dirent *)buf;
    de->inode = 11; de->rec_len = 12; de->name_len = 1; de->file_type = FT_DIR; de->name[0] = '.';
    de = (struct ext2_dirent *)(buf + 12);
    de->inode = EXT2_ROOT_INO; de->rec_len = (uint16_t)(MKFS_BS - 12); de->name_len = 2; de->file_type = FT_DIR;
    de->name[0] = '.'; de->name[1] = '.';
    if ((err = block_write_bytes(dev, (uint64_t)lf_blk * MKFS_BS, buf, MKFS_BS)) < 0) goto out;

    /* inode 2 আর 11 */
    memset(&ino, 0, sizeof(ino));
    ino.mode = (uint16_t)(S_IFDIR | 0755);
    ino.size = MKFS_BS;
    ino.atime = ino.ctime = ino.mtime = now32();
    ino.links = 3;
    ino.blocks = MKFS_BS / 512;
    ino.block[0] = root_blk;
    {                                            /* ধাপ ৩৮ছ: পুরো 256 বাইট, বাড়তি অংশে তৈরির সময় */
        uint8_t raw[MKFS_ISZ];
        memset(raw, 0, sizeof(raw));
        memcpy(raw, &ino, sizeof(ino));
        put_crtime(raw, MKFS_ISZ, ino.ctime);
        if ((err = block_write_bytes(dev, (uint64_t)gdt[0].inode_table * MKFS_BS + 1 * MKFS_ISZ, raw, MKFS_ISZ)) < 0) goto out;
        ino.mode = (uint16_t)(S_IFDIR | 0700);
        ino.links = 2;
        ino.block[0] = lf_blk;
        memcpy(raw, &ino, sizeof(ino));
        if ((err = block_write_bytes(dev, (uint64_t)gdt[0].inode_table * MKFS_BS + 10 * MKFS_ISZ, raw, MKFS_ISZ)) < 0) goto out;
    }

    /* superblock আর group descriptor (sparse_super-এর group-গুলোতে কপি) */
    memset(sbraw, 0, sizeof(sbraw));
    sb->inodes_count = groups * MKFS_IPG;
    sb->blocks_count = blocks;
    sb->free_blocks_count = free_blocks_total;
    sb->free_inodes_count = free_inodes_total;
    sb->first_data_block = 0;
    sb->log_block_size = 2;
    sb->log_frag_size = 2;
    sb->blocks_per_group = MKFS_BPG;
    sb->frags_per_group = MKFS_BPG;
    sb->inodes_per_group = MKFS_IPG;
    sb->wtime = sb->lastcheck = now32();
    sb->max_mnt_count = 0xFFFF;
    sb->magic = EXT2_MAGIC;
    sb->state = 1;
    sb->errors = 1;
    sb->rev_level = 1;
    sb->first_ino = 11;
    sb->inode_size = MKFS_ISZ;                   /* ধাপ ৩৮ছ */
    sb->feature_incompat = EXT2_INCOMPAT_FILETYPE | EXT2_INCOMPAT_FLEX_BG;
    sbraw[0x15C] = (uint8_t)EXT2_XTRA_ISIZE;            /* ধাপ ৩৮ছ: s_min_extra_isize */
    sbraw[0x15E] = (uint8_t)EXT2_XTRA_ISIZE;            /* s_want_extra_isize */
    sbraw[0x174] = 4;                                   /* s_log_groups_per_flex (e2fsck-এর জন্য) */
    sb->feature_ro_compat = EXT2_RO_SPARSE_SUPER | EXT2_RO_LARGE_FILE;
    random_get(sb->uuid, sizeof(sb->uuid));
    strncpy(sb->volume_name, label ? label : "", sizeof(sb->volume_name));
    for (g = 0; g < groups; g++) {
        uint64_t base = (uint64_t)g * MKFS_BPG * MKFS_BS;
        if (!mkfs_has_super(g)) continue;
        sb->block_group_nr = (uint16_t)g;
        if (g == 0) {
            memset(buf, 0, MKFS_BS);                        /* block 0: প্রথম 1024 বাইট boot এলাকা */
            memcpy(buf + 1024, sbraw, 1024);
            if ((err = block_write_bytes(dev, 0, buf, MKFS_BS)) < 0) goto out;
        } else {
            memset(buf, 0, MKFS_BS);
            memcpy(buf, sbraw, 1024);
            if ((err = block_write_bytes(dev, base, buf, MKFS_BS)) < 0) goto out;
        }
        if ((err = block_write_bytes(dev, base + MKFS_BS, gdt, (size_t)gdt_blocks * MKFS_BS)) < 0) goto out;
    }
    block_sync(dev);
out:
    kfree(gdt);
    kfree(buf);
    kfree(zero);
    return err < 0 ? err : 0;
}

/* ---------- ধাপ ৪১ধ: journal বানানো আর সরানো (চলতি ফাইলসিস্টেমে, "/"-তেও) ----------
 * যোগ: (১) lock-এ block-গুলো বিটম্যাপে নেওয়া; (২) lock ছাড়া শূন্য করা, indirect block আর খালি journal superblock লেখা — এগুলো
 * এখনো কারও নয়; (৩) lock-এ inode 8, তারপর superblock-এ has_journal, তারপর journal_start। has_journal-ই সবার শেষে: এর আগে
 * বিদ্যুৎ গেলে ডিস্ক ext2-ই থাকে (চলতি ext2 "clean" নয়, তাই বুটের যাচাই block আর inode 8 ফেরত নেয়)।
 * সরানো উল্টো ক্রমে: journal খালি, has_journal মোছা, তারপর block মুক্ত। */
#define EXT2_JOURNAL_INO   8u
#define SB_JNL_INUM        224                          /* s_journal_inum */
#define SB_JNL_BACKUP_TYPE 253                          /* 1 = নিচেরটা আছে */
#define SB_JNL_BLOCKS      268                          /* inode 8-এর block[15], size_high, size (e2fsck-এর উদ্ধারের জন্য) */

/* একটা কাজে সবচেয়ে বেশি যত metadata block বদলাতে পারে (বিশাল ফাইল মোছা) */
static uint32_t ext2_ops_for(uint32_t groups, uint32_t blocks, uint32_t bs)
{
    uint32_t op = groups + groups / (bs / 32) + blocks / (bs / 4) / (bs / 4);
    return op + op / 32 + 32;
}

static uint32_t ext2_max_op(const struct ext2_fs *fs)
{
    return ext2_ops_for(fs->groups, fs->sb->blocks_count, fs->block_size);
}

/* vfs_dev_hold(dev) ধরে ডাকা */
static struct ext2_fs *ext2_find(const struct block_device *dev)
{
    struct ext2_fs *fs;
    kmutex_lock(&mounted_lock);
    for (fs = ext2_mounted; fs && fs->dev != dev; fs = fs->next_mounted) {}
    kmutex_unlock(&mounted_lock);
    return fs;
}

/* journal চালু করে অবস্থার চিহ্ন (mount আর যোগ দুই জায়গার একই কাজ নয়: এখানে ডিস্ক আগেই যাচাই করা) */
static void journal_live(struct ext2_fs *fs)
{
    struct ext2_vnode *ev;
    fs->j = journal_start(fs->dev, fs->sb_raw, ext2_max_op(fs), &fs->read_only);
    if (!fs->j) return;
    fs->hint_bit = 0;
    for (ev = fs->vnodes; ev; ev = ev->next)            /* এখন খোলা অথচ মোছা ফাইল: বিদ্যুৎ গেলে জায়গা যেন ফেরে */
        if (!ev->inode.links && ev->vn.refcount > 0) orphan_add(ev);
    fs->sb->state |= 1;
    write_super(fs);
    journal_commit_now(fs->j);
}

static void jtree_free(struct ext2_fs *fs, uint32_t blk, int level)
{
    uint32_t *b, i;
    if (!blk) return;
    if (level) {
        b = (uint32_t *)kmalloc(fs->block_size);
        if (b && read_block(fs, blk, b) == 0)
            for (i = 0; i < fs->ptrs_per_block; i++) jtree_free(fs, b[i], level - 1);
        else fs->sb->state |= 2;                        /* ভেতরেরগুলো থেকে গেল — পরের বুটের যাচাই ফেরত নেবে */
        kfree(b);
    }
    free_block(fs, blk, 0);
}

/* fs->j বন্ধ থাকা অবস্থায়: has_journal মোছা, তারপর journal-এর inode আর block মুক্ত */
static int journal_drop(struct ext2_fs *fs)
{
    struct ext2_inode in, none;
    uint32_t ino = get_le32(fs->sb_raw + SB_JNL_INUM), k;
    int err;
    if ((err = read_inode(fs, ino, &in)) < 0) return err;
    fs->sb->state &= (uint16_t)~1u;                     /* চলতি ext2: বিদ্যুৎ গেলে পুরো যাচাই */
    fs->sb->feature_compat &= ~(uint32_t)EXT2_COMPAT_HAS_JOURNAL;
    fs->sb->feature_incompat &= ~(uint32_t)EXT2_INCOMPAT_RECOVER;
    put_le32(fs->sb_raw + SB_JNL_INUM, 0);
    put_le32(fs->sb_raw + EXT2_SB_ORPHAN, 0);
    fs->sb_raw[SB_JNL_BACKUP_TYPE] = 0;
    memset(fs->sb_raw + SB_JNL_BLOCKS, 0, 17 * 4);
    if (write_super(fs) < 0 || block_sync(fs->dev) < 0) return -EIO;
    memset(&none, 0, sizeof(none));
    if (block_write_bytes(fs->dev, inode_offset(fs, ino), &none, sizeof(none)) < 0) return -EIO;
    bm_begin(fs);
    for (k = 0; k < 15; k++) jtree_free(fs, in.block[k], k < 12 ? 0 : (int)k - 11);
    if (bm_end(fs) < 0) return -EIO;
    return block_sync(fs->dev) < 0 ? -EIO : 0;
}

/* list[0 .. nind) = indirect block, তারপর n-টা journal-এর block। ডিস্কে লেখা (lock ছাড়া); in->block ভরা */
static int journal_format(struct ext2_fs *fs, const uint32_t *list, uint32_t nind, uint32_t n, struct ext2_inode *in)
{
    struct block_device *disk = fs->dev;
    uint32_t bs = fs->block_size, P = fs->ptrs_per_block, i, k, run, at = 0, *b = NULL, *top = NULL;
    const uint32_t *d = list + nind;
    const uint32_t zmax = 256 * 1024 / bs;
    uint8_t *z = (uint8_t *)kzalloc(256 * 1024);
    int err = 0, direct;
    while (disk->parent) disk = disk->parent;
    direct = bs % (disk->sector_size ? disk->sector_size : 512) == 0;
    b = (uint32_t *)kmalloc(bs);
    top = (uint32_t *)kzalloc(bs);
    if (!z || !b || !top) { err = -ENOMEM; goto out; }
    for (i = 0; !err && i < n; i += run) {              /* পুরোনো journal-এর লেখা থেকে গেলে replay তাকে আসল ভাবতে পারত */
        for (run = 1; run < zmax && i + run < n && d[i + run] == d[i] + run; run++) {}
        err = direct ? block_write_direct(fs->dev, (uint64_t)d[i] * bs, z, (size_t)run * bs)
                     : block_write_bytes(fs->dev, (uint64_t)d[i] * bs, z, (size_t)run * bs);
    }
    for (i = 0; i < 12 && i < n; i++) in->block[i] = d[i];
    for (k = 0; !err && i < n; k++) {                   /* k = 0: single indirect; তারপর double-এর ভেতরেরগুলো */
        uint32_t c = n - i < P ? n - i : P, me = list[at++];
        memset(b, 0, bs);
        memcpy(b, d + i, (size_t)c * 4);
        i += c;
        if (k == 0) in->block[12] = me;
        else top[k - 1] = me;
        if (block_write_bytes(fs->dev, (uint64_t)me * bs, b, bs) < 0) err = -EIO;
    }
    if (!err && k > 1) {
        in->block[13] = list[at++];
        if (block_write_bytes(fs->dev, (uint64_t)in->block[13] * bs, top, bs) < 0) err = -EIO;
    }
    if (!err) err = journal_blank(fs->dev, (uint64_t)d[0] * bs, bs, n, fs->sb->uuid);
    if (!err && block_sync(fs->dev) < 0) err = -EIO;
out:
    kfree(z);
    kfree(b);
    kfree(top);
    return err < 0 ? err : 0;
}

int ext2_journal_add(struct block_device *dev)
{
    struct kmutex *l;
    struct ext2_fs *fs;
    struct ext2_inode in;
    uint32_t n, nind, total, i, g, goal = 0, P, bs, *list = NULL;
    uint64_t bytes;
    int err = 0, wrote = 0;

    l = vfs_dev_hold(dev);
    fs = ext2_find(dev);
    if (!fs) err = block_is_read_only(dev) ? -EROFS : -ENXIO;   /* mount নেই (বা শুধু-পড়া) */
    else if (fs->read_only || dev->offline) err = -EROFS;
    else if (fs->jbusy) err = -EBUSY;
    else if (fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL) err = -EEXIST;
    else if (fs->sb->rev_level < 1 || fs->sb->first_ino <= EXT2_JOURNAL_INO) err = -EOPNOTSUPP;
    else if (fs->unsure || (fs->sb->state & 2) || block_dev_err_seq(dev) != fs->err_seq) err = -EUCLEAN;   /* আগে সারানো দরকার */
    if (err) goto unlock;

    bs = fs->block_size;
    P = fs->ptrs_per_block;
    bytes = (uint64_t)fs->sb->blocks_count * bs;
    n = (bytes < 128ull << 20 ? 4u : bytes < 1ull << 30 ? 16u : bytes < 2ull << 30 ? 32u : bytes < 32ull << 30 ? 64u :
         bytes < 256ull << 30 ? 128u : 256u) * ((1u << 20) / bs);
    {   /* journal_start-এর শর্ত; ধাপ ৪১ফ: পরে growfs পুরো partition নিলেও যেন ধরে */
        uint64_t db = dev->sector_count * dev->sector_size / bs;
        uint32_t full = db > 0xFFFFFFF0ull ? 0xFFFFFFF0u : (uint32_t)db;
        if (full < fs->sb->blocks_count) full = fs->sb->blocks_count;
        i = 4 * (ext2_ops_for(full / fs->sb->blocks_per_group + 1, full, bs) + 64) + 8;
    }
    if (n < i) n = i;
    if (n < 1024) n = 1024;
    nind = n <= 12 + P ? 1 : 2 + (n - 12 - P + P - 1) / P;
    if (n > 12 + P + P * P) { err = -EFBIG; goto unlock; }   /* ছোট block-এর বিশাল ডিস্ক */
    total = n + nind;
    if (fs->sb->free_blocks_count < total + total / 4 + 64) { err = -ENOSPC; goto unlock; }
    if (!(list = (uint32_t *)kzalloc((size_t)total * 4))) { err = -ENOMEM; goto unlock; }
    for (g = 1; g < fs->groups; g++) if (fs->gdt[g].free_blocks > fs->gdt[goal].free_blocks) goal = g;
    bm_begin(fs);
    for (i = 0; i < total && !err; i++)
        if (!(list[i] = alloc_block(fs, goal, 0))) err = fs->werr ? fs->werr : -ENOSPC;
    if (bm_end(fs) < 0 && !err) err = -EIO;
    if (err) goto undo;
    fs->jbusy = 1;                                      /* umount নয়, "clean" চিহ্ন নয় */
    vfs_hold_drop(l);

    memset(&in, 0, sizeof(in));
    err = journal_format(fs, list, nind, n, &in);

    l = vfs_dev_hold(dev);
    fs->jbusy = 0;
    if (!err && (fs->read_only || dev->offline || block_dev_err_seq(dev) != fs->err_seq)) err = -EIO;
    if (err) goto undo;
    {
        uint8_t *raw = (uint8_t *)kzalloc(fs->inode_size);
        if (!raw) { err = -ENOMEM; goto undo; }
        in.mode = (uint16_t)(S_IFREG | 0600);
        in.links = 1;
        in.size = n * bs;                               /* সর্বোচ্চ ৫১২ MiB-র কাছাকাছি, ৩২ বিটে ধরে */
        in.blocks = total * (bs / 512);
        in.atime = in.ctime = in.mtime = now32();
        memcpy(raw, &in, sizeof(in));
        put_crtime(raw, fs->inode_size, in.ctime);
        wrote = 1;
        if (block_write_bytes(dev, inode_offset(fs, EXT2_JOURNAL_INO), raw, fs->inode_size) < 0 || block_sync(dev) < 0) err = -EIO;
        kfree(raw);
        if (err) goto undo;
    }
    fs->sb->feature_compat |= EXT2_COMPAT_HAS_JOURNAL;
    put_le32(fs->sb_raw + SB_JNL_INUM, EXT2_JOURNAL_INO);
    put_le32(fs->sb_raw + EXT2_SB_ORPHAN, 0);
    fs->sb_raw[SB_JNL_BACKUP_TYPE] = 1;
    memcpy(fs->sb_raw + SB_JNL_BLOCKS, in.block, 15 * 4);
    put_le32(fs->sb_raw + SB_JNL_BLOCKS + 15 * 4, 0);
    put_le32(fs->sb_raw + SB_JNL_BLOCKS + 16 * 4, in.size);
    if (write_super(fs) < 0 || block_sync(dev) < 0) err = -EIO;
    if (!err && !kernel_cmdline_has("nojournal")) {
        journal_live(fs);
        if (!fs->j) err = -EIO;
    }
    if (err) {
        journal_drop(fs);
        goto unlock;
    }
    kprintf("[ext2] %s: journal added (%u MiB)\n", dev->name, (unsigned)((uint64_t)n * bs >> 20));
    goto unlock;
undo:
    if (wrote) {
        memset(&in, 0, sizeof(in));
        block_write_bytes(dev, inode_offset(fs, EXT2_JOURNAL_INO), &in, sizeof(in));
    }
    bm_begin(fs);
    for (i = 0; i < total; i++) if (list[i]) free_block(fs, list[i], 0);
    bm_end(fs);
unlock:
    vfs_hold_drop(l);
    kfree(list);
    return err;
}

int ext2_journal_remove(struct block_device *dev)
{
    struct kmutex *l;
    struct ext2_fs *fs;
    struct ext2_vnode *ev;
    uint32_t ino;
    int err = 0;
    l = vfs_dev_hold(dev);
    fs = ext2_find(dev);
    if (!fs) err = block_is_read_only(dev) ? -EROFS : -ENXIO;
    else if (fs->read_only || dev->offline) err = -EROFS;
    else if (fs->jbusy) err = -EBUSY;
    else if (!(fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL)) err = -ENOENT;
    else {
        ino = get_le32(fs->sb_raw + SB_JNL_INUM);
        if (ino <= EXT2_ROOT_INO || ino >= fs->sb->first_ino || (fs->sb->state & 2)) err = -EUCLEAN;
        else if ((err = journal_size(dev, fs->sb_raw)) >= 0) err = 0;
        else if (err == -EINVAL) err = -EUCLEAN;        /* নষ্ট journal-এর block মুক্ত করা নিরাপদ নয় */
    }
    if (err) goto out;
    if (fs->j) {
        for (ev = fs->vnodes; ev; ev = ev->next) if (ev->orphan) {   /* ext2-তে এই তালিকা নেই */
            ev->orphan = 0;
            ev->inode.dtime = 0;
            write_inode(ev);
        }
        put_le32(fs->sb_raw + EXT2_SB_ORPHAN, 0);
        fs->sb->state &= (uint16_t)~1u;                 /* তালিকা ছাড়া: এর পরে বিদ্যুৎ গেলে পুরো যাচাই */
        write_super(fs);
        err = journal_stop(fs->j);
        fs->j = NULL;
        fs->hint_bit = 0;
        if (err < 0 || fs->read_only) {
            fs->read_only = 1;
            err = -EIO;
            goto out;
        }
    }
    err = journal_drop(fs);
    if (!err) kprintf("[ext2] %s: journal removed\n", dev->name);
out:
    vfs_hold_drop(l);
    return err;
}

/* ফেরত: 1 = আছে, 2 = চালু, 4 = ভুলের পরে বন্ধ; মাপ (MiB) << 8; <0 = ext2 হিসেবে mount নেই */
int ext2_journal_status(struct block_device *dev)
{
    struct kmutex *l;
    struct ext2_fs *fs;
    int r;
    l = vfs_dev_hold(dev);
    fs = ext2_find(dev);
    if (!fs) r = -ENXIO;
    else if (!(fs->sb->feature_compat & EXT2_COMPAT_HAS_JOURNAL)) r = 0;
    else {
        struct ext2_inode in;
        r = 1 | (fs->j ? (fs->read_only ? 4 : 2) : 0);
        if (read_inode(fs, get_le32(fs->sb_raw + SB_JNL_INUM), &in) == 0) r |= (int)(in.size >> 20) << 8;
    }
    vfs_hold_drop(l);
    return r;
}

/* নতুন ext2, সাথে journal: mkfs-এর পরে নিজে mount করে ওপরের একই পথে যোগ (dev কোথাও mount নেই — কলকারী দেখেছে) */
int ext2_mkfs_journal(struct block_device *dev, const char *label)
{
    struct kmutex *l;
    struct vnode *root = NULL;
    int err = ext2_mkfs(dev, label, NULL), e2;
    if (err < 0) return err;
    l = vfs_dev_hold(dev);
    err = ext2_mount(dev->name, &root);
    vfs_hold_drop(l);
    if (err < 0) return err;
    err = ext2_journal_add(dev);
    l = vfs_dev_hold(dev);
    {
        struct ext2_fs *fs = EV(root)->fs;
        e2 = ext2_umount(root);
        if (e2 == 0) {
            kfree(fs->gdt);
            kfree(EV(root));
            kfree(fs);
        }
    }
    vfs_hold_drop(l);
    return err < 0 ? err : e2;
}

/* ---------- ধাপ ৪১ফ: ফাইলসিস্টেম বড় করা (চলতি অবস্থায়, "/"-তেও) ----------
 * ধাপ ৪১ন-এর আগের mkfs ~৬২ GiB-এর বেশি বানাত না; partition-এর বাকিটা এখানে যোগ হয়। বাধা দুটো: লম্বা group table-এর জায়গায়
 * group 0-তে bitmap আছে, আর superblock-এর কপিওয়ালা group-গুলোতে কপির ঠিক পরে ফাইলের ডেটা থাকতে পারে। তাই bitmap-গুলো নতুন
 * জায়গায় সরে, আর পুরোনো কপিগুলো বাদ দিয়ে শেষ group-এ একটা কপি (sparse_super2) — ফাইলের কোনো block নড়ে না।
 *   (১) lock ছাড়া: নতুন group-এর bitmap, শূন্য inode table — সব পুরোনো ফাইলসিস্টেমের বাইরে
 *   (২) transaction ক: মাপ একই, bitmap-গুলো পুরোনো অংশেরই খালি জায়গায়; group table-এর নতুন জায়গা এখন খালি
 *   (৩) সরাসরি: লম্বা group table-এর নতুন অংশ (পুরোনো মাপে এটা কেউ দেখে না), তারপর block_sync
 *   (৪) transaction খ: superblock (নতুন মাপ), group table, বদলানো bitmap
 * ক্রমটা জরুরি: journal replay-র আগেই mount আর e2fsck superblock ও পুরো group table যাচাই করে, তাই superblock-এর নতুন মাপ
 * আসল জায়গায় পৌঁছানোর আগে টেবিলের নতুন অংশ সেখানে থাকতে হবে। (২)-(৪) একটানা mount-এর lock-এ।
 * journal ছাড়া হয় না। ফেরত 0, -EALREADY (বাড়ানোর জায়গা নেই), -ENOLINK (আগে journal চাই), -E2BIG (নতুন মাপের জন্য journal ছোট) */
static uint32_t bm_bit(const uint8_t *b, uint32_t i) { return b[i >> 3] & (1u << (i & 7)); }

int ext2_grow(struct block_device *dev)
{
    struct kmutex *l;
    struct ext2_fs *fs;
    struct ext2_gd *ngd = NULL;
    uint8_t *bm = NULL, *zero = NULL, *sbc = NULL;
    uint32_t bs, bpg, ipg, itb, og, ng, ogb, ngb, ob, nb, g, i, k, nmove = 0, *old_at = NULL, *new_at, last, backup = 0;
    uint64_t dev_blocks, add_free = 0;
    int err = 0, lock = 1, busy = 0;

    l = vfs_dev_hold(dev);
    fs = ext2_find(dev);
    if (!fs) err = block_is_read_only(dev) ? -EROFS : -ENXIO;
    else if (fs->read_only || dev->offline) err = -EROFS;
    else if (fs->jbusy) err = -EBUSY;
    else if (fs->unsure || (fs->sb->state & 2) || block_dev_err_seq(dev) != fs->err_seq) err = -EUCLEAN;
    /* শুধু rozOS-এর mkfs-এর বিন্যাস: 4 KiB block, resize_inode নেই */
    else if (fs->block_size != 4096 || fs->sb->rev_level < 1 || (fs->sb->feature_compat & 0x0010) ||
             !(fs->sb->feature_ro_compat & EXT2_RO_SPARSE_SUPER) || !(fs->sb->feature_incompat & EXT2_INCOMPAT_FLEX_BG)) err = -EOPNOTSUPP;
    if (err) goto out;

    bs = fs->block_size;
    bpg = fs->sb->blocks_per_group;
    ipg = fs->sb->inodes_per_group;
    itb = (ipg * fs->inode_size + bs - 1) / bs;
    og = fs->groups;
    ob = fs->sb->blocks_count;
    ogb = (og * 32 + bs - 1) / bs;
    dev_blocks = dev->sector_count * dev->sector_size / bs;
    nb = dev_blocks > 0xFFFFFFF0ull ? 0xFFFFFFF0u : (uint32_t)dev_blocks;
    /* লম্বা group table inode table পর্যন্ত পৌঁছালে সেখানেই থামা (bitmap সরানো যায়, inode table নয়) */
    for (k = bpg, g = 0; g < og; g++) if (fs->gdt[g].inode_table < k) k = fs->gdt[g].inode_table;
    if (k > 1 && (uint64_t)(k - 1) * (bs / 32) * bpg < nb) nb = (k - 1) * (bs / 32) * bpg;
    if ((uint64_t)(nb / bpg + 1) * ipg > 0xFFFFFFF0ull) nb = (uint32_t)(0xFFFFFFF0ull / ipg - 1) * bpg;
    ng = (uint32_t)(((uint64_t)nb + bpg - 1) / bpg);
    ngb = (ng * 32 + bs - 1) / bs;
    if (ng > og && nb - (ng - 1) * bpg < 1 + ngb + 2 + itb + 64) {   /* শেষেরটা খুব ছোট */
        ng--;
        nb = ng * bpg;
        ngb = (ng * 32 + bs - 1) / bs;
    }
    if (nb <= ob) { err = -EALREADY; goto out; }
    if (!fs->j) { err = -ENOLINK; goto out; }
    {
        uint32_t op = ext2_ops_for(ng, nb, bs);
        if (!journal_fits(fs->j, op) || ngb * 2 + 64 > op + 4096) { err = -E2BIG; goto out; }
    }
    last = ng - 1;

    ngd = (struct ext2_gd *)kzalloc((size_t)ngb * bs);
    bm = (uint8_t *)kmalloc(bs);
    sbc = (uint8_t *)kmalloc(bs);
    zero = (uint8_t *)kzalloc(256 * 1024);
    old_at = (uint32_t *)kzalloc((size_t)(ngb - ogb + 1) * 8);
    if (!ngd || !bm || !sbc || !zero || !old_at) { err = -ENOMEM; goto out; }

    /* নতুন group table-এর জায়গার প্রতিটা block কোনো group-এর bitmap হতে হবে */
    for (g = 0; g < og; g++)
        for (i = 0; i < 2; i++) {
            uint32_t b = i ? fs->gdt[g].inode_bitmap : fs->gdt[g].block_bitmap;
            if (b > ogb && b <= ngb) old_at[nmove++] = b;
            if (nmove > ngb - ogb) { err = -EOPNOTSUPP; goto out; }
        }
    new_at = old_at + nmove + 1;
    if (nmove != ngb - ogb) { err = -EOPNOTSUPP; goto out; }
    fs->jbusy = busy = 1;
    vfs_hold_drop(l);
    lock = 0;

    /* (১) নতুন group: ১৬টার দল, metadata দলের প্রথমটায় */
    for (g = og; g < ng; g++) {
        uint32_t x = (g - og) % 16, first = g - x, n = ng - first < 16 ? ng - first : 16;
        uint32_t meta = first * bpg + (first == last ? 1 + ngb : 0);
        ngd[g].block_bitmap = meta + x;
        ngd[g].inode_bitmap = meta + n + x;
        ngd[g].inode_table = meta + 2 * n + x * itb;
    }
    for (g = og; g < ng && !err; g++) {
        uint32_t start = g * bpg, nblk = g == last ? nb - start : bpg, used = 0;
        memset(bm, 0, bs);
        if (g == last) for (; used < 1 + ngb; used++) bm[used >> 3] |= (uint8_t)(1u << (used & 7));
        if ((g - og) % 16 == 0) {
            uint32_t n = ng - g < 16 ? ng - g : 16, lo = ngd[g].block_bitmap - start, hi = lo + n * (2 + itb);
            if (hi + 32 > nblk) { err = -ENOSPC; break; }
            for (i = lo; i < hi; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
            used += hi - lo;
            err = mkfs_zero(dev, (uint64_t)ngd[g].inode_table * bs, (uint64_t)n * itb * bs, zero, 256 * 1024);
            if (err) break;
        }
        for (i = nblk; i < bs * 8; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
        ngd[g].free_blocks = (uint16_t)(nblk - used);
        ngd[g].free_inodes = (uint16_t)ipg;
        add_free += nblk - used;
        err = block_write_bytes(dev, (uint64_t)ngd[g].block_bitmap * bs, bm, bs);
        memset(bm, 0, bs);
        for (i = ipg; i < bs * 8; i++) bm[i >> 3] |= (uint8_t)(1u << (i & 7));
        if (!err) err = block_write_bytes(dev, (uint64_t)ngd[g].inode_bitmap * bs, bm, bs);
    }
    if (!err && block_sync(dev) < 0) err = -EIO;

    /* (২) */
    l = vfs_dev_hold(dev);
    lock = 1;
    fs->jbusy = busy = 0;
    if (!err && (fs->read_only || dev->offline || block_dev_err_seq(dev) != fs->err_seq)) err = -EIO;
    if (err) goto out;
    journal_commit_now(fs->j);                          /* আগে মুক্ত হওয়া block যেন পাওয়া যায় */
    for (k = 0; k < nmove; k++)
        if (!(new_at[k] = alloc_block(fs, 0, 0))) {
            err = fs->werr;
            while (k) free_block(fs, new_at[--k], 0);
            goto out;
        }
    for (k = 0; k < nmove && !err; k++) {
        /* নতুন জায়গায় আগে সরাসরি একটা কপি: journal_older এটাকেই "আগের চেহারা" ধরে */
        if (read_block(fs, old_at[k], bm) < 0 || block_write_bytes(dev, (uint64_t)new_at[k] * bs, bm, bs) < 0 ||
            write_block(fs, new_at[k], bm) < 0) { err = -EIO; break; }
        for (g = 0; g < og; g++) {
            if (fs->gdt[g].block_bitmap == old_at[k]) fs->gdt[g].block_bitmap = new_at[k];
            else if (fs->gdt[g].inode_bitmap == old_at[k]) fs->gdt[g].inode_bitmap = new_at[k];
            else continue;
            if (write_gd(fs, g) < 0) err = -EIO;
        }
    }
    for (k = 0; k < nmove && !err; k++) free_block(fs, old_at[k], 1);
    if (err && !fs->read_only) journal_give_up(fs->j);
    if (!err) journal_commit_now(fs->j);
    if (fs->read_only) err = -EIO;
    if (err) goto out;

    /* (৩) পুরোনো অংশের descriptor হুবহু একই থাকে, নতুনগুলো পুরোনো মাপের পরে */
    memcpy(ngd, fs->gdt, (size_t)og * sizeof(*ngd));
    for (i = ogb - 1; i < ngb && !err; i++)
        if (block_write_bytes(dev, (uint64_t)(fs->gdt_block + i) * bs, (uint8_t *)ngd + (size_t)i * bs, bs) < 0) err = -EIO;
    if (!err && block_sync(dev) < 0) err = -EIO;
    if (err || fs->read_only) { if (!err) err = -EIO; goto out; }

    /* (৪) এখান থেকে সব journal-এ; মাঝে ভুল হলে journal নিজে বাতিল হয় (শুধু-পড়া), ডিস্কে পুরোনো মাপ থাকে */
    {
        struct ext2_gd *t = fs->gdt;
        uint32_t oldlast = blocks_in_group(fs, og - 1), n;
        uint8_t was[sizeof(uint32_t) * 2];
        int two = (fs->sb->feature_compat & EXT2_COMPAT_SPARSE_SUPER2) != 0;
        fs->gdt = ngd;
        ngd = t;                                        /* পুরোনোটা শেষে মুক্ত */
        memcpy(was, fs->sb_raw + SB_BACKUP_BGS, sizeof(was));
        fs->sb->blocks_count = nb;
        fs->sb->inodes_count = ng * ipg;
        fs->sb->free_blocks_count += (uint32_t)add_free;
        fs->sb->free_inodes_count += (ng - og) * ipg;
        fs->groups = ng;
        journal_resized(fs->j, ext2_max_op(fs));
        for (g = 0; g < og; g++) {
            int copy = g && ng > og && (two ? g == get_le32(was) || g == get_le32(was + 4) : mkfs_has_super(g));
            n = 0;
            if (g && !copy && !(g == og - 1 && blocks_in_group(fs, g) > oldlast)) continue;
            if (read_block(fs, fs->gdt[g].block_bitmap, bm) < 0) { err = -EIO; continue; }   /* কিছু মুক্ত হয় না */
            if (!g) for (i = 1 + ogb; i < 1 + ngb; i++) { bm[i >> 3] |= (uint8_t)(1u << (i & 7)); n--; }   /* সবগুলো (২)-এ খালি হয়েছে */
            for (i = 0; copy && i < 1 + ogb; i++) if (bm_bit(bm, i)) { bm[i >> 3] &= (uint8_t)~(1u << (i & 7)); n++; }
            if (g == og - 1) for (i = oldlast; i < blocks_in_group(fs, g); i++) if (bm_bit(bm, i)) { bm[i >> 3] &= (uint8_t)~(1u << (i & 7)); n++; }
            fs->gdt[g].free_blocks = (uint16_t)(fs->gdt[g].free_blocks + n);
            fs->sb->free_blocks_count += n;
            if (write_block(fs, fs->gdt[g].block_bitmap, bm) < 0) err = -EIO;
        }
        if (ng > og) {
            fs->sb->feature_compat |= EXT2_COMPAT_SPARSE_SUPER2;
            put_le32(fs->sb_raw + SB_BACKUP_BGS, last);
            put_le32(fs->sb_raw + SB_BACKUP_BGS + 4, 0);
            backup = last;
        } else if (two) backup = get_le32(was);
        for (i = 0; i < ogb; i++) if (write_block(fs, fs->gdt_block + i, (uint8_t *)fs->gdt + (size_t)i * bs) < 0) err = -EIO;
        if (write_super(fs) < 0) err = -EIO;
        fs->bm_valid = 0;
        fs->hint_bit = 0;
        /* কপিটা journal-এ নয়: জায়গাটা আগে থেকেই ধরা, আর e2fsck মূলটা নষ্ট হলে তবেই এটা দেখে */
        if (backup) {
            memset(sbc, 0, bs);
            memcpy(sbc, fs->sb_raw, 1024);
            sbc[96] &= (uint8_t)~4u;                    /* needs_recovery */
            sbc[90] = (uint8_t)backup;                  /* s_block_group_nr */
            sbc[91] = (uint8_t)(backup >> 8);
            block_write_bytes(dev, (uint64_t)backup * bpg * bs, sbc, bs);
            for (i = 0; i < ngb; i++) block_write_bytes(dev, ((uint64_t)backup * bpg + 1 + i) * bs, (uint8_t *)fs->gdt + (size_t)i * bs, bs);
        }
        if (err && !fs->read_only) journal_give_up(fs->j);   /* আধা-বদল commit হতে দেওয়া যাবে না */
        if (!err) journal_commit_now(fs->j);
        if (fs->read_only) err = -EIO;
    }
    if (!err) kprintf("[ext2] %s: grown from %u MiB to %u MiB\n", dev->name, (unsigned)(ob >> 8), (unsigned)(nb >> 8));
out:
    if (busy) fs->jbusy = 0;
    if (lock) vfs_hold_drop(l);
    kfree(ngd);
    kfree(bm);
    kfree(sbc);
    kfree(zero);
    kfree(old_at);
    return err;
}

/* ধাপ ২৪খ: ডিভাইসে ext2 আছে আর তার নাম (volume name) label কিনা */
int ext2_has_label(struct block_device *dev, const char *label)
{
    uint8_t raw[1024];
    struct ext2_super *sb = (struct ext2_super *)raw;
    char name[17];
    if (block_read_bytes(dev, 1024, raw, sizeof(raw)) < 0 || sb->magic != EXT2_MAGIC) return 0;
    memcpy(name, sb->volume_name, 16);
    name[16] = '\0';
    return !strcmp(name, label);
}

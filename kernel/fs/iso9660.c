/* rozOS — ISO9660, শুধু পড়া (ধাপ ৪১ল): CD, DVD আর .iso-র ফাইলসিস্টেম
 *
 * বিন্যাস (সংক্ষেপে), সব জায়গা ২০৪৮ বাইটের sector-এ:
 *   sector ১৬ থেকে volume descriptor: ধরন ১ = primary, ২ = supplementary (Joliet হলে escape "%/@", "%/C", "%/E"),
 *     ২৫৫ = শেষ। কয়েক দফায় লেখা (multisession) ডিস্কে শেষ session-এর শুরু থেকে গোনা — dev->session_lba
 *   ডিরেক্টরি = পাশাপাশি record: দৈর্ঘ্য, ডেটার শুরু আর মাপ, সময়, flag (১ লুকানো, ২ ডিরেক্টরি, ৪ associated,
 *     ০x৮০ = একই ফাইলের আরো অংশ পরের record-এ), নাম; তারপর Rock Ridge-এর ঘর। record কখনো sector পেরোয় না
 * লম্বা নাম, বাংলা নাম:
 *   Rock Ridge (Linux-এ বানানো): NM নাম, PX অনুমতি, TF সময়, SL symlink, CL/RE সরানো গভীর ফোল্ডার, CE = বাকিটা অন্যখানে
 *   Joliet (Windows-এ বানানো): আলাদা ডিরেক্টরি-গাছ, নাম UTF-16 (big-endian)
 *   দুটোই না থাকলে মূল নাম ("README.TXT;1") ছোট অক্ষরে, ";1" বাদ দিয়ে
 *   দুটোই থাকলে Rock Ridge
 * যা নেই: UDF, interleaved ফাইল (-EIO), zisofs খোলা, লেখা।
 * অবস্থা সব struct iso_fs-এ (কোনো global নেই); প্রতিটা জায়গা আর মাপ ডিস্কের সীমায় যাচাই হয়। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/vfs.h>
#include <rozos/block.h>
#include <rozos/errno.h>
#include <rozos/heap.h>
#include <rozos/string.h>
#include <rozos/printf.h>

#define SECT        2048u
#define MAX_DIR     (64u * 1024 * 1024)      /* একটা ডিরেক্টরির মাপ এর বেশি মানে নষ্ট */
#define LINK_MAX    1023
#define VCACHE_MAX  4096                     /* ntfs.c-র মতো */
#define VCACHE_KEEP 1024

enum { NAMES_ISO, NAMES_JOLIET, NAMES_RR };

struct iso_vnode;

struct iso_fs {
    struct block_device *dev;
    uint64_t dev_bytes;
    uint32_t bs;                             /* logical block (প্রায় সবসময় ২০৪৮) */
    uint32_t blocks;                         /* volume-এর মাপ */
    int      names;
    uint32_t susp_skip;                      /* Rock Ridge: প্রতি record-এ এত বাইট বাদ (SP) */
    char     label[100];
    struct iso_vnode *vnodes;
    uint32_t vcount;
};

struct iso_vnode {
    struct vnode vn;                         /* প্রথম সদস্য */
    struct iso_fs *fs;
    uint64_t start;                          /* ডেটা (ফাইল বা ডিরেক্টরি) ডিভাইসে কোথায়, বাইট */
    int      bad;                            /* interleaved বা ছড়ানো ফাইল: পড়া যায় না */
    char    *link;                           /* symlink-এর লক্ষ্য */
    struct iso_vnode *next;
};

/* একটা ফাইল বা ফোল্ডার, record (আর Rock Ridge) থেকে */
struct dent {
    uint64_t ino, start, size;
    int      isdir, islnk, hide, bad;
    uint32_t mode;
    uint64_t mtime;
    char     name[VFS_NAME_MAX + 1];
};

static const struct vnode_ops iso_ops;
static inline struct iso_vnode *IV(struct vnode *vn) { return (struct iso_vnode *)vn; }
static inline uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

/* ডিভাইসের সীমার ভেতরে হলে তবেই পড়া */
static int rd(struct iso_fs *fs, uint64_t off, void *buf, size_t len)
{
    if (off > fs->dev_bytes || len > fs->dev_bytes - off) return -EIO;
    return block_read_bytes(fs->dev, off, buf, len) < 0 ? -EIO : 0;
}

/* ---------- সময় আর নাম ---------- */

/* record-এর ৭ বাইট: ১৯০০ থেকে বছর, মাস, দিন, ঘণ্টা, মিনিট, সেকেন্ড, GMT থেকে ১৫ মিনিটের ঘর → UNIX সেকেন্ড */
static uint64_t iso_time(const uint8_t *t)
{
    int64_t y = 1900 + t[0], m = t[1], d = t[2], era, yoe, doy, s;
    if (m < 1 || m > 12 || d < 1 || d > 31) return 0;
    y -= m <= 2;
    era = y / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    s = (era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468) * 86400;
    s += (int64_t)t[3] * 3600 + (int64_t)t[4] * 60 + t[5] - (int64_t)(int8_t)t[6] * 900;
    return s > 0 ? (uint64_t)s : 0;
}

static size_t put_utf8(char *out, size_t pos, size_t size, uint32_t c)
{
    if (c < 0x80) {
        if (pos + 1 < size) out[pos++] = (char)c;
    } else if (c < 0x800) {
        if (pos + 2 < size) { out[pos++] = (char)(0xC0 | (c >> 6)); out[pos++] = (char)(0x80 | (c & 0x3F)); }
    } else if (c < 0x10000) {
        if (pos + 3 < size) {
            out[pos++] = (char)(0xE0 | (c >> 12));
            out[pos++] = (char)(0x80 | ((c >> 6) & 0x3F));
            out[pos++] = (char)(0x80 | (c & 0x3F));
        }
    } else if (pos + 4 < size) {
        out[pos++] = (char)(0xF0 | (c >> 18));
        out[pos++] = (char)(0x80 | ((c >> 12) & 0x3F));
        out[pos++] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[pos++] = (char)(0x80 | (c & 0x3F));
    }
    return pos;
}

/* Joliet: UTF-16 big-endian → UTF-8 */
static void ucs2_name(const uint8_t *p, size_t n, char *out, size_t size)
{
    size_t i, pos = 0;
    for (i = 0; i + 1 < n; i += 2) {
        uint32_t c = ((uint32_t)p[i] << 8) | p[i + 1];
        if (c >= 0xD800 && c < 0xDC00 && i + 3 < n) {
            uint32_t lo = ((uint32_t)p[i + 2] << 8) | p[i + 3];
            if (lo >= 0xDC00 && lo < 0xE000) { c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); i += 2; }
            else c = '?';
        } else if (c >= 0xD800 && c < 0xE000) c = '?';
        if (c == 0) break;
        pos = put_utf8(out, pos, size, c);
    }
    out[pos] = '\0';
}

/* শেষের ";1" (সংস্করণ) বাদ */
static void cut_version(char *s)
{
    size_t n = strlen(s), k = n;
    while (k && s[k - 1] >= '0' && s[k - 1] <= '9') k--;
    if (k && k < n && s[k - 1] == ';') s[k - 1] = '\0';
}

static void trim_label(char *s)
{
    size_t n = strlen(s), i;
    while (n && s[n - 1] == ' ') s[--n] = '\0';
    for (i = 0; i < n; i++) if ((uint8_t)s[i] < 0x20) s[i] = ' ';     /* `mount`-এর এক সারি না ভাঙে */
}

static int name_eq(const char *a, const char *b)          /* ASCII case বাদ দিয়ে */
{
    while (*a && *b) {
        char x = *a++, y = *b++;
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (char)(y + 32);
        if (x != y) return 0;
    }
    return *a == *b;
}

/* ---------- Rock Ridge ---------- */

struct rr {
    int      sp, rock, nm, px, sl, cl, re;
    uint32_t skip, mode, cl_lba;
    uint64_t mtime;
    size_t   nlen, llen;
    int      lcont;                          /* symlink: আগের টুকরোটা এখনো শেষ হয়নি */
    char    *name;                           /* VFS_NAME_MAX + 1 */
    char    *link;                           /* LINK_MAX + 1, বা NULL */
};

static void link_put(struct rr *r, const char *s, size_t n)
{
    while (n-- && r->llen < LINK_MAX) r->link[r->llen++] = *s++;
}

static void rr_link(struct rr *r, const uint8_t *p, size_t n)       /* SL-এর টুকরোগুলো */
{
    size_t i = 0;
    while (i + 2 <= n) {
        size_t cl = p[i + 1];
        int f = p[i];
        if (i + 2 + cl > n) break;
        if (r->llen && !r->lcont && r->link[r->llen - 1] != '/') link_put(r, "/", 1);
        if (f & 8) link_put(r, "/", 1);
        else if (f & 4) link_put(r, "..", 2);
        else if (f & 2) link_put(r, ".", 1);
        else link_put(r, (const char *)p + i + 2, cl);
        r->lcont = f & 1;
        i += 2 + cl;
    }
}

/* off থেকে len বাইটের ঘরগুলো; CE থাকলে তার জায়গাতেও। নষ্ট ডিস্কে চিরকাল নয়: মোট ঘরের সীমা */
static void susp_walk(struct iso_fs *fs, uint64_t off, uint32_t len, struct rr *r)
{
    uint8_t e[256];
    uint64_t ce_off = 0;
    uint32_t ce_len = 0;
    int budget = 256, jumps = 0;
    for (;;) {
        while (len >= 4 && budget-- > 0) {
            uint32_t n;
            if (rd(fs, off, e, 4) < 0) return;
            n = e[2];
            if (n < 4 || n > len) break;
            if (n > 4 && rd(fs, off + 4, e + 4, n - 4) < 0) return;
            if (e[0] == 'S' && e[1] == 'P' && n >= 7 && e[4] == 0xBE && e[5] == 0xEF) { r->sp = 1; r->skip = e[6]; }
            else if (e[0] == 'C' && e[1] == 'E' && n >= 28) {
                ce_off = (uint64_t)le32(e + 4) * fs->bs + le32(e + 12);
                ce_len = le32(e + 20);
            } else if (e[0] == 'S' && e[1] == 'T') break;
            else if ((e[0] == 'R' && e[1] == 'R') || (e[0] == 'E' && e[1] == 'R')) r->rock = 1;
            else if (e[0] == 'P' && e[1] == 'X' && n >= 12) { r->rock = r->px = 1; r->mode = le32(e + 4); }
            else if (e[0] == 'N' && e[1] == 'M' && n >= 5) {
                if (!(e[4] & 6)) {
                    size_t k = n - 5;
                    if (k > VFS_NAME_MAX - r->nlen) k = VFS_NAME_MAX - r->nlen;
                    memcpy(r->name + r->nlen, e + 5, k);
                    r->nlen += k;
                    r->nm = 1;
                }
            } else if (e[0] == 'T' && e[1] == 'F' && n >= 5 && !(e[4] & 0x80)) {
                uint32_t at = 5 + ((e[4] & 1) ? 7 : 0);
                if ((e[4] & 2) && at + 7 <= n) r->mtime = iso_time(e + at);
            } else if (e[0] == 'S' && e[1] == 'L' && n >= 5) {
                r->sl = 1;
                if (r->link) rr_link(r, e + 5, n - 5);
            } else if (e[0] == 'C' && e[1] == 'L' && n >= 12) { r->cl = 1; r->cl_lba = le32(e + 4); }
            else if (e[0] == 'R' && e[1] == 'E') r->re = 1;
            off += n;
            len -= n;
        }
        if (!ce_len || ce_len > SECT || budget <= 0 || ++jumps > 32) return;
        off = ce_off;
        len = ce_len;
        ce_len = 0;
    }
}

/* ---------- ডিরেক্টরি ---------- */

/* *pos (ডিরেক্টরির ভেতরের বাইট) থেকে পরের record; r = ২৫৫ বাইটের বাফার। ফেরত ১, ০ = শেষ, <০ = ভুল */
static int next_rec(struct iso_fs *fs, uint64_t start, uint64_t size, uint64_t *pos, uint8_t *r)
{
    for (;;) {
        uint32_t left;
        if (*pos + 34 > size) {
            if (*pos / SECT + 1 >= (size + SECT - 1) / SECT) return 0;
            *pos = (*pos / SECT + 1) * SECT;
            continue;
        }
        if (rd(fs, start + *pos, r, 1) < 0) return -EIO;
        left = SECT - (uint32_t)(*pos % SECT);
        if (r[0] < 34 || r[0] > left || *pos + r[0] > size) {        /* ০ = এই sector-এ আর নেই (বা নষ্ট) */
            *pos = (*pos / SECT + 1) * SECT;
            continue;
        }
        if (rd(fs, start + *pos, r, r[0]) < 0) return -EIO;
        *pos += r[0];
        if (33u + r[32] > r[0]) continue;
        return 1;
    }
}

/* CL: সরানো ফোল্ডার — মাপ তার নিজের "." record-এ */
static uint32_t dir_size_at(struct iso_fs *fs, uint64_t start)
{
    uint8_t r[34];
    if (rd(fs, start, r, sizeof(r)) < 0 || r[0] < 34 || r[32] != 1 || r[33] != 0) return 0;
    return le32(r + 10);
}

/* পরের দেখানোর মতো জিনিস ("." আর ".." বাদে)। link != NULL হলে symlink-এর লক্ষ্যও (LINK_MAX + 1)। ফেরত next_rec-এর মতো */
static int next_dent(struct iso_fs *fs, uint64_t start, uint64_t size, uint64_t *pos, struct dent *d, char *link)
{
    uint8_t rec[256], more[256];
    int e;
    while ((e = next_rec(fs, start, size, pos, rec)) == 1) {
        uint64_t at = start + *pos - rec[0], end;
        uint32_t nl = rec[32], sys;
        size_t i;
        if (rec[25] & 4) continue;                               /* associated (Mac-এর resource) */
        if (nl == 1 && rec[33] <= 1 && (rec[25] & 2)) continue;  /* "." আর ".." */
        memset(d, 0, sizeof(*d));
        d->isdir = (rec[25] & 2) != 0;
        d->start = ((uint64_t)le32(rec + 2) + rec[1]) * fs->bs;  /* rec[1] = extended attribute-এর ব্লক, ডেটার আগে */
        d->size = le32(rec + 10);
        d->ino = d->isdir ? d->start : at;
        d->mtime = iso_time(rec + 18);
        d->mode = d->isdir ? 0555 : 0444;
        d->bad = rec[26] || rec[27];
        if (fs->names == NAMES_JOLIET) ucs2_name(rec + 33, nl, d->name, sizeof(d->name));
        else {
            memcpy(d->name, rec + 33, nl);
            d->name[nl] = '\0';
        }
        cut_version(d->name);
        if (fs->names != NAMES_JOLIET) {
            size_t n = strlen(d->name);
            for (i = 0; i < n; i++) if (d->name[i] >= 'A' && d->name[i] <= 'Z') d->name[i] = (char)(d->name[i] + 32);
            if (n > 1 && d->name[n - 1] == '.') d->name[n - 1] = '\0';
        }
        if (fs->names == NAMES_RR) {
            struct rr r;
            char nm[VFS_NAME_MAX + 1];
            memset(&r, 0, sizeof(r));
            r.name = nm;
            r.link = link;
            sys = 33 + nl + !(nl & 1) + fs->susp_skip;
            if (sys + 4 <= rec[0]) susp_walk(fs, at + sys, rec[0] - sys, &r);
            if (r.re) continue;                                  /* সরানো ফোল্ডার: আসল জায়গায় CL-এ দেখা যাবে */
            if (r.nm && r.nlen) { nm[r.nlen] = '\0'; memcpy(d->name, nm, r.nlen + 1); }
            if (r.mtime) d->mtime = r.mtime;
            if (r.cl) {
                d->isdir = 1;
                d->start = (uint64_t)r.cl_lba * fs->bs;
                d->size = dir_size_at(fs, d->start);
                d->ino = d->start;
                d->mode = 0555;
            } else if (r.sl && (r.mode & 0170000) == 0120000) {
                d->islnk = 1;
                d->mode = 0777;
                d->size = 0;
                if (link) { link[r.llen] = '\0'; d->size = r.llen; }
            } else if (r.px && !d->isdir) d->mode = 0444 | (r.mode & 0111);
        }
        end = d->start + d->size;
        while ((rec[25] & 0x80) && !d->isdir) {                  /* ৪ GiB-এর বড় ফাইল: কয়েক record, পাশাপাশি থাকার কথা */
            uint8_t fl;
            if (next_rec(fs, start, size, pos, more) != 1) { d->bad = 1; break; }
            if ((uint64_t)le32(more + 2) * fs->bs != (end + fs->bs - 1) / fs->bs * fs->bs || end % fs->bs) d->bad = 1;
            d->size += le32(more + 10);
            end = d->start + d->size;
            fl = more[25];
            if (!(fl & 0x80)) break;
        }
        if (d->isdir && d->size > MAX_DIR) d->size = MAX_DIR;
        for (i = 0; d->name[i]; i++) if (d->name[i] == '/' || (uint8_t)d->name[i] < 0x20) d->name[i] = '_';
        if (!d->name[0] || !strcmp(d->name, ".") || !strcmp(d->name, "..")) continue;
        return 1;
    }
    return e;
}

/* ---------- vnode ---------- */

static void trim_vcache(struct iso_fs *fs)
{
    struct iso_vnode **pp = &fs->vnodes, *v;
    uint32_t pos = 0;
    if (fs->vcount <= VCACHE_MAX) return;
    while ((v = *pp) != NULL) {
        if (pos++ >= VCACHE_KEEP && v->vn.refcount == 0 && v->vn.type != VNODE_DIR) {
            *pp = v->next;
            fs->vcount--;
            if (v->link) kfree(v->link);
            kfree(v);
            continue;
        }
        pp = &v->next;
    }
}

static int64_t iso_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    struct iso_vnode *v = IV(vn);
    if (vn->type == VNODE_DIR) return -EISDIR;
    if (off >= vn->size) return 0;
    if (len > vn->size - off) len = (size_t)(vn->size - off);
    if (v->link) { memcpy(buf, v->link + off, len); return (int64_t)len; }
    if (v->bad) return -EIO;
    return rd(v->fs, v->start + off, buf, len) < 0 ? -EIO : (int64_t)len;
}

/* vfs.c: wait_unlocked — ডিস্ক ঘুরতে কয়েক সেকেন্ড লাগলেও অন্য ফাইলের কাজ থেমে না থাকে */
static int64_t iso_map(struct vnode *vn, uint64_t off, size_t len, uint64_t *dev_off)
{
    struct iso_vnode *v = IV(vn);
    uint64_t at = v->start + off;
    if (vn->type != VNODE_FILE || v->bad || off >= vn->size) return 0;
    if (len > vn->size - off) len = (size_t)(vn->size - off);
    if (at > v->fs->dev_bytes || len > v->fs->dev_bytes - at) return 0;
    *dev_off = at;
    return (int64_t)len;
}

static int iso_lookup(struct vnode *dirvn, const char *name, struct vnode **out)
{
    struct iso_vnode *dir = IV(dirvn), *v;
    struct iso_fs *fs = dir->fs;
    struct dent *d;
    char *link;
    uint64_t pos = 0;
    int e;
    if (dirvn->type != VNODE_DIR) return -ENOTDIR;
    d = (struct dent *)kmalloc(sizeof(*d) + LINK_MAX + 1);
    if (!d) return -ENOMEM;
    link = (char *)(d + 1);
    while ((e = next_dent(fs, dir->start, dir->vn.size, &pos, d, link)) == 1)
        if (fs->names == NAMES_RR ? !strcmp(d->name, name) : name_eq(d->name, name)) break;
    if (e != 1) { kfree(d); return e < 0 ? e : -ENOENT; }
    for (v = fs->vnodes; v; v = v->next) {
        if (v->vn.inode == d->ino && (v->vn.type == VNODE_DIR) == (d->isdir != 0)) {
            vnode_ref(&v->vn);
            kfree(d);
            *out = &v->vn;
            return 0;
        }
    }
    v = (struct iso_vnode *)kzalloc(sizeof(*v));
    if (v && d->islnk) {
        v->link = (char *)kmalloc((size_t)d->size + 1);
        if (!v->link) { kfree(v); v = NULL; }
        else memcpy(v->link, link, (size_t)d->size + 1);
    }
    if (!v) { kfree(d); return -ENOMEM; }
    v->fs = fs;
    v->start = d->start;
    v->bad = d->bad;
    v->vn.type = d->isdir ? VNODE_DIR : d->islnk ? VNODE_SYMLINK : VNODE_FILE;
    v->vn.mode = d->mode;
    v->vn.size = d->size;
    v->vn.inode = d->ino;
    v->vn.mtime = d->mtime;
    v->vn.nlink = 1;
    v->vn.refcount = 1;
    v->vn.ops = &iso_ops;
    v->vn.fs_data = fs;
    if (d->isdir) v->vn.parent = dirvn;
    v->vn.mount = dirvn->mount;
    v->next = fs->vnodes;
    fs->vnodes = v;
    fs->vcount++;
    trim_vcache(fs);
    kfree(d);
    *out = &v->vn;
    return 0;
}

static int iso_readdir_pos(struct vnode *dirvn, uint64_t *pos, struct vfs_dirent *out)
{
    struct iso_vnode *dir = IV(dirvn);
    struct dent *d = (struct dent *)kmalloc(sizeof(*d));
    int e;
    if (!d) return -ENOMEM;
    e = next_dent(dir->fs, dir->start, dir->vn.size, pos, d, NULL);
    if (e == 1) {
        memcpy(out->name, d->name, sizeof(out->name));
        out->type = d->isdir ? VNODE_DIR : d->islnk ? VNODE_SYMLINK : VNODE_FILE;
        out->inode = d->ino;
        out->size = d->isdir ? 0 : d->size;
    }
    kfree(d);
    return e;
}

static int iso_readdir(struct vnode *dirvn, uint64_t index, struct vfs_dirent *out)
{
    uint64_t pos = 0;
    int e;
    do e = iso_readdir_pos(dirvn, &pos, out); while (e == 1 && index--);
    return e;
}

static int64_t iso_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    (void)vn; (void)off; (void)buf; (void)len;
    return -EROFS;
}
static int iso_truncate(struct vnode *vn, uint64_t size) { (void)vn; (void)size; return -EROFS; }
static int iso_create(struct vnode *d, const char *n, enum vnode_type t, struct vnode **o)
{
    (void)d; (void)n; (void)t; (void)o;
    return -EROFS;
}
static int iso_unlink(struct vnode *d, const char *n) { (void)d; (void)n; return -EROFS; }
static int iso_rename(struct vnode *a, const char *b, struct vnode *c, const char *d)
{
    (void)a; (void)b; (void)c; (void)d;
    return -EROFS;
}
static void iso_release(struct vnode *vn) { (void)vn; }   /* cache-এ থাকে (umount পর্যন্ত) */

static const struct vnode_ops iso_ops = {
    iso_read, iso_write, iso_truncate, iso_lookup, iso_create,
    iso_unlink, iso_readdir, iso_release, NULL, iso_rename, NULL, NULL
};

/* ---------- mount ---------- */

/* base sector থেকে descriptor-গুলো; ০ = primary পাওয়া গেছে, root[] = পছন্দের গাছের root record */
static int read_descriptors(struct iso_fs *fs, uint64_t base, uint8_t *b, uint8_t root[34])
{
    int i, pvd = 0;
    char lab[100];
    for (i = 16; i < 80; i++) {
        if (rd(fs, (base + (uint64_t)i) * SECT, b, SECT) < 0) break;
        if (memcmp(b + 1, "CD001", 5) || b[0] == 255) break;
        if (b[0] == 1 && !pvd) {
            uint32_t bs = b[128] | ((uint32_t)b[129] << 8);
            if (bs != 512 && bs != 1024 && bs != 2048) return -EINVAL;
            pvd = 1;
            fs->bs = bs;
            fs->blocks = le32(b + 80);
            memcpy(fs->label, b + 40, 32);
            fs->label[32] = '\0';
            trim_label(fs->label);
            memcpy(root, b + 156, 34);
            /* Rock Ridge আছে কিনা: root-এর "." record-এ SP */
            {
                uint64_t at = (uint64_t)le32(root + 2) * bs;
                uint8_t r[34];
                struct rr rr;
                char nm[VFS_NAME_MAX + 1];
                memset(&rr, 0, sizeof(rr));
                rr.name = nm;
                if (rd(fs, at, r, 34) == 0 && r[0] > 34 + 4 && r[32] == 1) {
                    susp_walk(fs, at + 34, r[0] - 34u, &rr);
                    if (rr.sp && rr.rock) { fs->names = NAMES_RR; fs->susp_skip = rr.skip; }
                }
            }
        } else if (b[0] == 2 && pvd && b[88] == '%' && b[89] == '/' && (b[90] == '@' || b[90] == 'C' || b[90] == 'E')) {
            ucs2_name(b + 40, 32, lab, sizeof(lab));
            trim_label(lab);
            if (strlen(lab) >= strlen(fs->label) || fs->names == NAMES_ISO) if (lab[0]) memcpy(fs->label, lab, sizeof(lab));
            if (fs->names == NAMES_ISO) {
                fs->names = NAMES_JOLIET;
                memcpy(root, b + 156, 34);
            }
        }
    }
    return pvd ? 0 : -EINVAL;
}

static int iso_mount(const void *arg, struct vnode **root)
{
    struct block_device *dev = block_find((const char *)arg);
    struct iso_fs *fs;
    struct iso_vnode *r;
    uint8_t *b, rr[34];
    int err;
    vfs_nobkl_ops(&iso_ops);
    vfs_readdir_pos_ops(&iso_ops, iso_readdir_pos);
    vfs_map_ops(&iso_ops, iso_map);
    if (!dev) return -ENODEV;
    fs = (struct iso_fs *)kzalloc(sizeof(*fs));
    r = (struct iso_vnode *)kzalloc(sizeof(*r));
    b = (uint8_t *)kmalloc(SECT);
    if (!fs || !r || !b) { err = -ENOMEM; goto fail; }
    fs->dev = dev;
    fs->dev_bytes = dev->sector_count * dev->sector_size;
    err = read_descriptors(fs, dev->session_lba, b, rr);
    if (err < 0 && dev->session_lba) {                   /* শেষ session-এ ফাইলসিস্টেম নেই: প্রথমটা */
        fs->names = NAMES_ISO;
        err = read_descriptors(fs, 0, b, rr);
    }
    if (err < 0) goto fail;
    r->start = ((uint64_t)le32(rr + 2) + rr[1]) * fs->bs;
    r->vn.size = le32(rr + 10);
    if (!(rr[25] & 2) || r->vn.size < 34 || r->vn.size > MAX_DIR || r->start >= fs->dev_bytes ||
        r->vn.size > fs->dev_bytes - r->start) {
        kprintf("[iso9660] %s: damaged volume descriptor - not mounted\n", dev->name);
        err = -EINVAL;
        goto fail;
    }
    r->fs = fs;
    r->vn.type = VNODE_DIR;
    r->vn.mode = 0555;
    r->vn.inode = r->start;
    r->vn.mtime = iso_time(rr + 18);
    r->vn.nlink = 1;
    r->vn.refcount = 1;
    r->vn.ops = &iso_ops;
    r->vn.fs_data = fs;
    fs->vnodes = r;
    fs->vcount = 1;
    kfree(b);
    *root = &r->vn;
    return 0;
fail:
    if (b) kfree(b);
    if (r) kfree(r);
    if (fs) kfree(fs);
    return err;
}

static int iso_statfs(struct vnode *root, struct vfs_statfs *out)
{
    struct iso_fs *fs = IV(root)->fs;
    size_t n = strlen(fs->dev->name);
    out->block_size = fs->bs;
    out->total_blocks = fs->blocks;
    out->free_blocks = 0;
    out->total_inodes = 0;
    out->free_inodes = 0;
    out->read_only = 1;
    if (n >= sizeof(out->source)) n = sizeof(out->source) - 1;
    memcpy(out->source, fs->dev->name, n);
    out->source[n] = '\0';
    return 0;
}

static void iso_info(struct vnode *root)
{
    struct iso_fs *fs = IV(root)->fs;
    kprintf("      type            ISO9660 (read-only), names: %s\n",
            fs->names == NAMES_RR ? "Rock Ridge" : fs->names == NAMES_JOLIET ? "Joliet" : "plain");
    kprintf("      label           \"%s\"\n", fs->label);
    kprintf("      size            %u blocks of %u bytes (%llu MiB), last session at sector %u\n", (unsigned)fs->blocks,
            (unsigned)fs->bs, (unsigned long long)((uint64_t)fs->blocks * fs->bs / (1024 * 1024)), (unsigned)fs->dev->session_lba);
}

static int iso_umount(struct vnode *root)
{
    struct iso_fs *fs = IV(root)->fs;
    struct iso_vnode *v, *nx;
    for (v = fs->vnodes; v; v = v->next)
        if (&v->vn != root && v->vn.refcount > 0) return -EBUSY;
    for (v = fs->vnodes; v; v = nx) {                    /* সব vnode ফেরত (root vfs ছাড়বে) */
        nx = v->next;
        if (&v->vn == root) continue;
        if (v->link) kfree(v->link);
        kfree(v);
    }
    fs->vnodes = IV(root);
    IV(root)->next = NULL;
    fs->vcount = 1;
    return 0;
}

static const char *iso_label(struct vnode *root) { return IV(root)->fs->label; }

const struct filesystem iso9660_filesystem = { "iso9660", iso_mount, iso_statfs, iso_info, iso_umount, iso_label };

/* ড্রাইভে কী ধরনের ডিস্ক: "iso9660", "udf" (চেনা, পড়া যায় না), বা NULL */
const char *iso_probe(struct block_device *dev)
{
    uint8_t b[8];
    uint64_t s, base = dev->session_lba;
    int udf = 0;
    if (block_read_bytes(dev, (base + 16) * SECT, b, 6) == 0 && !memcmp(b + 1, "CD001", 5)) return "iso9660";
    if (base && block_read_bytes(dev, 16 * SECT, b, 6) == 0 && !memcmp(b + 1, "CD001", 5)) return "iso9660";
    for (s = base + 16; s < base + 32 && !udf; s++) {
        if (block_read_bytes(dev, s * SECT, b, 6) < 0) break;
        if (!memcmp(b + 1, "NSR0", 4)) udf = 1;
    }
    return udf ? "udf" : NULL;
}

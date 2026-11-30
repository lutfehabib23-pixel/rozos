/* rozOS — librozthumb: থাম্বনেইলের RAM + ডিস্ক ক্যাশ আর EXIF (ধাপ ২৮চ-১) — rozthumb.h দেখো */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "rozgfx.h"
#include "rozthumb.h"

#define RAM_CAP     (96L * 1024 * 1024)     /* RAM-এ থাম্বনেইল (~২৫০০টা) */
#define DISK_CAP    (256LL * 1024 * 1024)   /* ইউজারের চাওয়া: ২৫৬ MB */
#define NBUCKET     4096
#define EXIF_READ   (128 * 1024)

struct ent {
    struct ent *next;
    char *path;
    long size, mtime;
    gfx_surface *s;
    unsigned char state;
    long used_ms;
};

static struct ent *bucket[NBUCKET];
static long ram_bytes;
static int n_ram, n_disk, n_exif, n_full;
static long long disk_bytes = -1;               /* -1 = এখনো গোনা হয়নি */

/* ---------- চাবি ---------- */
static uint64_t key_of(const char *path, long size, long mtime)
{
    uint64_t h = 1469598103934665603ULL;
    const unsigned char *p = (const unsigned char *)path;
    int i;
    while (*p) { h ^= *p++; h *= 1099511628211ULL; }
    for (i = 0; i < 8; i++) { h ^= (uint64_t)(((unsigned long)size >> (i * 8)) & 0xFF); h *= 1099511628211ULL; }
    for (i = 0; i < 8; i++) { h ^= (uint64_t)(((unsigned long)mtime >> (i * 8)) & 0xFF); h *= 1099511628211ULL; }
    return h;
}

static struct ent *find(const char *path, long size, long mtime, int create)
{
    uint64_t k = key_of(path, size, mtime);
    struct ent *e;
    for (e = bucket[k % NBUCKET]; e; e = e->next)
        if (e->size == size && e->mtime == mtime && !strcmp(e->path, path)) return e;
    if (!create) return NULL;
    e = (struct ent *)calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->path = strdup(path);
    if (!e->path) { free(e); return NULL; }
    e->size = size;
    e->mtime = mtime;
    e->next = bucket[k % NBUCKET];
    bucket[k % NBUCKET] = e;
    return e;
}

/* RAM বেশি হলে — ৩ সেকেন্ড দেখা হয়নি এমন পুরোনোগুলো ছাড়া (এই ফ্রেমের কোনোটা নয়) */
static void ram_trim(void)
{
    long now = gfx_ticks_ms();
    while (ram_bytes > RAM_CAP) {
        struct ent *old = NULL, *e;
        int b;
        for (b = 0; b < NBUCKET; b++)
            for (e = bucket[b]; e; e = e->next)
                if (e->s && now - e->used_ms > 3000 && (!old || e->used_ms < old->used_ms)) old = e;
        if (!old) return;
        ram_bytes -= (long)old->s->w * old->s->h * 4;
        gfx_surface_free(old->s);
        old->s = NULL;
        old->state = ROZTHUMB_NONE;
        n_ram--;
    }
}

/* ---------- ছোট করা: অনুপাত ঠিক রেখে, ক্ষেত্রফলের গড় (ঝকঝকে) ---------- */
static gfx_surface *fit(const gfx_surface *img, int bw, int bh)
{
    int tw = bw, th = bh, x, y;
    gfx_surface *t;
    if (img->w * th > img->h * tw) th = img->h * tw / img->w; else tw = img->w * th / img->h;
    if (tw < 1) tw = 1;
    if (th < 1) th = 1;
    if (img->w <= tw && img->h <= th) { tw = img->w; th = img->h; }
    t = gfx_surface_new(tw, th);
    if (!t) return NULL;
    for (y = 0; y < th; y++) {
        int y0 = y * img->h / th, y1 = (y + 1) * img->h / th;
        if (y1 <= y0) y1 = y0 + 1;
        for (x = 0; x < tw; x++) {
            int x0 = x * img->w / tw, x1 = (x + 1) * img->w / tw, sx, sy, n = 0;
            unsigned long r = 0, g = 0, b = 0;
            if (x1 <= x0) x1 = x0 + 1;
            for (sy = y0; sy < y1; sy += (y1 - y0 > 4 ? (y1 - y0) / 4 : 1))
                for (sx = x0; sx < x1; sx += (x1 - x0 > 4 ? (x1 - x0) / 4 : 1)) {
                    uint32_t c = img->px[(size_t)sy * img->stride + sx];
                    r += GFX_R(c); g += GFX_G(c); b += GFX_B(c);
                    n++;
                }
            t->px[(size_t)y * t->stride + x] = GFX_RGB(r / n, g / n, b / n);
        }
    }
    return t;
}

/* ---------- EXIF-এর ভেতরের ছোট JPEG (IFD1: 0x0201 অবস্থান, 0x0202 মাপ) ---------- */
static unsigned rd16(const unsigned char *p, int le) { return le ? (unsigned)(p[0] | p[1] << 8) : (unsigned)(p[0] << 8 | p[1]); }
static unsigned long rd32(const unsigned char *p, int le)
{
    return le ? (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24
              : (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | (unsigned long)p[3];
}

static gfx_surface *exif_thumb(const unsigned char *b, long n)
{
    long p = 2;
    if (n < 4 || b[0] != 0xFF || b[1] != 0xD8) return NULL;
    while (p + 4 <= n) {
        int m;
        long len;
        if (b[p] != 0xFF) return NULL;
        m = b[p + 1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { p += 2; continue; }
        if (m == 0xDA || m == 0xD9) return NULL;           /* ছবির ডেটা শুরু — EXIF নেই */
        len = (long)(b[p + 2] << 8 | b[p + 3]);
        if (len < 2) return NULL;
        if (m == 0xE1 && len >= 16 && p + 10 <= n && !memcmp(b + p + 4, "Exif\0\0", 6)) {
            const unsigned char *t = b + p + 10;
            long tl = len - 8, ifd0, ifd1, next;
            unsigned cnt, i;
            unsigned long off = 0, ln = 0;
            int le;
            if (p + 10 + tl > n) tl = n - (p + 10);
            if (tl < 8) return NULL;
            le = t[0] == 'I';
            ifd0 = (long)rd32(t + 4, le);
            if (ifd0 < 8 || ifd0 + 2 > tl) return NULL;
            cnt = rd16(t + ifd0, le);
            next = ifd0 + 2 + (long)cnt * 12;
            if (next + 4 > tl) return NULL;
            ifd1 = (long)rd32(t + next, le);
            if (ifd1 < 8 || ifd1 + 2 > tl) return NULL;
            cnt = rd16(t + ifd1, le);
            for (i = 0; i < cnt; i++) {
                const unsigned char *e = t + ifd1 + 2 + (long)i * 12;
                unsigned tag;
                if (e + 12 > t + tl) break;
                tag = rd16(e, le);
                if (tag == 0x0201) off = rd32(e + 8, le);
                else if (tag == 0x0202) ln = rd32(e + 8, le);
            }
            if (off && ln && (long)(off + ln) <= tl) return gfx_load_image_stb(t + off, (long)ln);
            return NULL;
        }
        p += 2 + len;
    }
    return NULL;
}

/* ---------- ডিস্ক-ক্যাশ ---------- */
/* ফাইল: "RZT1" | u16 w | u16 h | u16 পথের মাপ | i64 size | i64 mtime | পথ | w*h*3 RGB */
static void cache_dir(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.cache/thumbnails", home && home[0] ? home : "/home");
}

static void cache_file(char *out, size_t n, const char *path, long size, long mtime)
{
    char d[300];
    cache_dir(d, sizeof(d));
    snprintf(out, n, "%s/%016llx.rzt", d, (unsigned long long)key_of(path, size, mtime));
}

/* লুকানো (নামের কোনো অংশ '.' দিয়ে শুরু) — ডিস্কে রাখা নয় */
static int private_path(const char *path)
{
    const char *p = path;
    while ((p = strchr(p, '/')) != NULL) {
        p++;
        if (*p == '.') return 1;
    }
    return 0;
}

static gfx_surface *disk_load(const char *path, long size, long mtime)
{
    char f[400];
    unsigned char h[18];
    int fd, w, hh, pl;
    gfx_surface *s = NULL;
    unsigned char *rgb = NULL;
    char *pp = NULL;
    long long sz, mt;
    cache_file(f, sizeof(f), path, size, mtime);
    fd = open(f, O_RDONLY);
    if (fd < 0) return NULL;
    if (read(fd, h, 18) != 18 || memcmp(h, "RZT1", 4)) goto out;
    w = h[4] | h[5] << 8;
    hh = h[6] | h[7] << 8;
    pl = h[8] | h[9] << 8;
    memcpy(&sz, h + 10, 8);
    if (w < 1 || hh < 1 || w > 512 || hh > 512 || pl > 4096) goto out;
    if (read(fd, &mt, 8) != 8 || sz != size || mt != mtime) goto out;
    pp = (char *)malloc((size_t)pl + 1);
    rgb = (unsigned char *)malloc((size_t)w * hh * 3);
    if (!pp || !rgb) goto out;
    if (read(fd, pp, (size_t)pl) != pl) goto out;
    pp[pl] = 0;
    if (strcmp(pp, path)) goto out;                   /* hash মিলেছে কিন্তু অন্য ছবি */
    if (read(fd, rgb, (size_t)w * hh * 3) != (ssize_t)((size_t)w * hh * 3)) goto out;
    s = gfx_surface_new(w, hh);
    if (s) {
        int x, y;
        const unsigned char *q = rgb;
        for (y = 0; y < hh; y++)
            for (x = 0; x < w; x++, q += 3) s->px[(size_t)y * s->stride + x] = GFX_RGB(q[0], q[1], q[2]);
    }
out:
    free(pp);
    free(rgb);
    close(fd);
    return s;
}

static int by_mtime(const void *a, const void *b)
{
    long x = *(const long *)a, y = *(const long *)b;
    return x < y ? -1 : x > y;
}

/* ২৫৬ MB পেরোলে পুরোনোগুলো (তৈরির সময় ধরে) মুছে ২০০ MB-তে নামানো */
static void disk_trim(void)
{
    char d[300], p[600];
    DIR *dd;
    struct dirent *de;
    struct stat st;
    long *ages = NULL;
    int n = 0, cap = 0;
    long long total = 0;
    cache_dir(d, sizeof(d));
    if ((dd = opendir(d)) == NULL) { disk_bytes = 0; return; }
    while ((de = readdir(dd)) != NULL) {
        if (!strstr(de->d_name, ".rzt")) continue;
        snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
        if (stat(p, &st) < 0) continue;
        total += st.st_size;
        if (n >= cap) {
            long *na;
            cap = cap ? cap * 2 : 256;
            na = (long *)realloc(ages, (size_t)cap * sizeof(long));
            if (!na) break;
            ages = na;
        }
        ages[n++] = (long)st.st_mtime;
    }
    closedir(dd);
    disk_bytes = total;
    if (total > DISK_CAP && n) {
        long limit;
        long long want = total - DISK_CAP * 200 / 256, freed = 0;
        qsort(ages, (size_t)n, sizeof(long), by_mtime);
        limit = ages[n / 3];                         /* প্রথমে পুরোনো এক-তৃতীয়াংশ পর্যন্ত */
        if ((dd = opendir(d)) != NULL) {
            while ((de = readdir(dd)) != NULL && freed < want) {
                if (!strstr(de->d_name, ".rzt")) continue;
                snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
                if (stat(p, &st) == 0 && (long)st.st_mtime <= limit && unlink(p) == 0) freed += st.st_size;
            }
            closedir(dd);
        }
        disk_bytes = total - freed;
    }
    free(ages);
}

static void disk_save(const char *path, long size, long mtime, const gfx_surface *s)
{
    char f[400], tmp[420], d[300];
    unsigned char *buf;
    size_t pl = strlen(path), n = 26 + pl + (size_t)s->w * s->h * 3, o;
    long long sz = size, mt = mtime;
    int fd, x, y;
    if (private_path(path) || pl > 4096) return;
    if (disk_bytes < 0) disk_trim();
    cache_dir(d, sizeof(d));
    {
        char parent[300];
        snprintf(parent, sizeof(parent), "%s", d);
        *strrchr(parent, '/') = 0;                   /* $HOME/.cache */
        mkdir(parent, 0700);
        mkdir(d, 0700);
    }
    buf = (unsigned char *)malloc(n);
    if (!buf) return;
    memcpy(buf, "RZT1", 4);
    buf[4] = (unsigned char)s->w; buf[5] = (unsigned char)(s->w >> 8);
    buf[6] = (unsigned char)s->h; buf[7] = (unsigned char)(s->h >> 8);
    buf[8] = (unsigned char)pl; buf[9] = (unsigned char)(pl >> 8);
    memcpy(buf + 10, &sz, 8);
    memcpy(buf + 18, &mt, 8);
    memcpy(buf + 26, path, pl);
    o = 26 + pl;
    for (y = 0; y < s->h; y++)
        for (x = 0; x < s->w; x++) {
            uint32_t c = s->px[(size_t)y * s->stride + x];
            buf[o++] = (unsigned char)GFX_R(c);
            buf[o++] = (unsigned char)GFX_G(c);
            buf[o++] = (unsigned char)GFX_B(c);
        }
    cache_file(f, sizeof(f), path, size, mtime);
    snprintf(tmp, sizeof(tmp), "%s.%d", f, (int)getpid());
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd >= 0) {
        if (write(fd, buf, n) == (ssize_t)n && close(fd) == 0 && rename(tmp, f) == 0) disk_bytes += (long long)n;
        else unlink(tmp);
    }
    free(buf);
    if (disk_bytes > DISK_CAP) disk_trim();
}

/* ---------- API ---------- */
const gfx_surface *rozthumb_peek(const char *path, long size, long mtime, int *state)
{
    struct ent *e = find(path, size, mtime, 0);
    if (!e) { if (state) *state = ROZTHUMB_NONE; return NULL; }
    e->used_ms = gfx_ticks_ms();
    if (state) *state = e->state;
    return e->state == ROZTHUMB_OK ? e->s : NULL;
}

int rozthumb_make(const char *path, long size, long mtime)
{
    struct ent *e = find(path, size, mtime, 1);
    gfx_surface *img, *t = NULL;
    if (!e) return ROZTHUMB_BAD;
    if (e->state != ROZTHUMB_NONE) return e->state;
    e->used_ms = gfx_ticks_ms();
    /* ১. ডিস্ক-ক্যাশ */
    if (!private_path(path) && (t = disk_load(path, size, mtime)) != NULL) {
        n_disk++;
    } else {
        /* ২. JPEG হলে EXIF-এর ছোট ছবি — পুরো ছবি খোলার চেয়ে বহুগুণ দ্রুত */
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            unsigned char *b = (unsigned char *)malloc(EXIF_READ);
            if (b) {
                ssize_t r = read(fd, b, EXIF_READ);
                if (r > 4 && b[0] == 0xFF && b[1] == 0xD8 && (img = exif_thumb(b, (long)r)) != NULL) {
                    if (img->w >= 64) { t = fit(img, ROZTHUMB_W, ROZTHUMB_H); n_exif++; }
                    gfx_surface_free(img);
                }
                free(b);
            }
            close(fd);
        }
        /* ৩. পুরো ছবি */
        if (!t && (img = gfx_load_image(path)) != NULL) {
            t = fit(img, ROZTHUMB_W, ROZTHUMB_H);
            gfx_surface_free(img);
            if (t) n_full++;
        }
        if (t) disk_save(path, size, mtime, t);
    }
    if (!t) { e->state = ROZTHUMB_BAD; return ROZTHUMB_BAD; }
    e->s = t;
    e->state = ROZTHUMB_OK;
    ram_bytes += (long)t->w * t->h * 4;
    n_ram++;
    ram_trim();
    return ROZTHUMB_OK;
}

void rozthumb_forget_dir(const char *dir)
{
    char d[300], p[600], pre[600];
    DIR *dd;
    struct dirent *de;
    size_t L;
    int b;
    snprintf(pre, sizeof(pre), "%s/", dir);
    L = strlen(pre);
    for (b = 0; b < NBUCKET; b++) {
        struct ent *e;
        for (e = bucket[b]; e; e = e->next)
            if (!strncmp(e->path, pre, L) && e->s) {
                ram_bytes -= (long)e->s->w * e->s->h * 4;
                gfx_surface_free(e->s);
                e->s = NULL;
                e->state = ROZTHUMB_NONE;
                n_ram--;
            }
    }
    cache_dir(d, sizeof(d));
    if ((dd = opendir(d)) == NULL) return;
    while ((de = readdir(dd)) != NULL) {
        unsigned char h[26];
        int fd, pl;
        char *pp;
        if (!strstr(de->d_name, ".rzt")) continue;
        snprintf(p, sizeof(p), "%s/%s", d, de->d_name);
        if ((fd = open(p, O_RDONLY)) < 0) continue;
        if (read(fd, h, 26) == 26 && !memcmp(h, "RZT1", 4)) {
            pl = h[8] | h[9] << 8;
            pp = (char *)malloc((size_t)pl + 1);
            if (pp && read(fd, pp, (size_t)pl) == pl) {
                pp[pl] = 0;
                if (!strncmp(pp, pre, L)) { close(fd); fd = -1; unlink(p); }
            }
            free(pp);
        }
        if (fd >= 0) close(fd);
    }
    closedir(dd);
    disk_bytes = -1;
}

void rozthumb_stats(int *in_ram, int *from_disk, int *from_exif, int *from_full)
{
    if (in_ram) *in_ram = n_ram;
    if (from_disk) *from_disk = n_disk;
    if (from_exif) *from_exif = n_exif;
    if (from_full) *from_full = n_full;
}

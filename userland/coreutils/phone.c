/* rozOS — phone: USB-তে লাগানো ফোন বা ক্যামেরার ফাইল দেখা আর কপি (ধাপ ৪১ভ; userland/lib/rozmtp.c)
 *
 *   phone [info]                 ফোনের নাম আর জায়গা
 *   phone ls [-R] [ফোল্ডার]        তালিকা
 *   phone get [-f] ফাইল|ফোল্ডার... [কোথায়]
 *   phone put ফাইল... [ফোনের ফোল্ডার/]
 *   phone -T                     স্ব-পরীক্ষা (নকল ফোন; systest চালায়)
 *
 * মোছার কমান্ড ইচ্ছা করেই নেই। get আগে "নাম.part"-এ লেখে, পুরোটা এলে নাম বদলায় — মাঝপথে তার খুলে
 * গেলে আধা ফাইল আসল নামে থাকে না। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <utime.h>
#include <sys/stat.h>
#include "rozmtp.h"

static volatile sig_atomic_t stop;
static int tty;
static void on_int(int s) { (void)s; stop = 1; }

static void human(uint64_t b, char *o, size_t n)
{
    static const char *const u[] = { "B", "KB", "MB", "GB", "TB" };
    double v = (double)b;
    int i = 0;
    while (v >= 1024 && i < 4) { v /= 1024; i++; }
    snprintf(o, n, i && v < 100 ? "%.1f %s" : "%.0f %s", v, u[i]);
}

/* ---------- অগ্রগতি ---------- */
struct bar { const char *name; struct timespec t0; uint64_t shown; int drawn; };

static double secs(const struct timespec *t0)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)(t.tv_sec - t0->tv_sec) + (double)(t.tv_nsec - t0->tv_nsec) / 1e9;
}

static int progress(void *ctx, uint64_t done, uint64_t total)
{
    struct bar *b = (struct bar *)ctx;
    double s = secs(&b->t0);
    uint64_t tick = (uint64_t)(s * 5) + 1;
    if (tty && tick != b->shown && s > 0.3) {
        char d[24], t[24];
        human(done, d, sizeof(d));
        human(total, t, sizeof(t));
        printf("\r  %s: %s of %s (%d%%), %.1f MB/s   ", b->name, d, t, total ? (int)(done * 100 / total) : 100, (double)done / 1048576 / s);
        fflush(stdout);
        b->shown = tick;
        b->drawn = 1;
    }
    return stop;
}

static void bar_start(struct mtp *m, struct bar *b, const char *name)
{
    memset(b, 0, sizeof(*b));
    b->name = name;
    clock_gettime(CLOCK_MONOTONIC, &b->t0);
    mtp_set_progress(m, progress, b);
}

static void bar_end(struct mtp *m, struct bar *b, const char *to, uint64_t size)
{
    char h[24];
    double s = secs(&b->t0);
    mtp_set_progress(m, NULL, NULL);
    if (b->drawn) printf("\r\033[K");
    if (!to) return;
    human(size, h, sizeof(h));
    if (s > 0.5) printf("  %s -> %s (%s, %.1f MB/s)\n", b->name, to, h, (double)size / 1048576 / s);
    else printf("  %s -> %s (%s)\n", b->name, to, h);
}

/* ---------- info, ls ---------- */
static int do_info(struct mtp *m)
{
    struct mtp_storage st[MTP_MAX_STORAGE];
    int n, i;
    printf("%s %s", mtp_maker(m), mtp_model(m));
    if (mtp_version(m)[0]) printf(" (%s)", mtp_version(m));
    printf("\n");
    n = mtp_storages(m, st, MTP_MAX_STORAGE);
    if (n < 0) { fprintf(stderr, "phone: %s\n", mtp_error(m)); return 1; }
    if (!n) { printf("  No storage is shown: unlock the phone and tap \"Allow\", then try again.\n"); return 1; }
    for (i = 0; i < n; i++) {
        char f[24], c[24];
        human(st[i].free_bytes, f, sizeof(f));
        human(st[i].capacity, c, sizeof(c));
        printf("  %d:/  %s, %s free of %s%s\n", i + 1, st[i].name, f, c, st[i].read_only ? " (read-only)" : "");
    }
    return 0;
}

struct walk {
    struct mtp *m;
    uint32_t storage;
    int recurse, depth, force, files, dirs, bad;
    uint64_t bytes;
    char path[4096];                              /* ls: ফোনের পথ; get: rozOS-এর পথ */
};

static int push(struct walk *w, const char *name, size_t *was)
{
    *was = strlen(w->path);
    if (*was + strlen(name) + 2 > sizeof(w->path) || w->depth >= 32) return -1;
    snprintf(w->path + *was, sizeof(w->path) - *was, "%s%s", *was && w->path[*was - 1] != '/' ? "/" : "", name);
    w->depth++;
    return 0;
}

static void pop(struct walk *w, size_t was) { w->path[was] = '\0'; w->depth--; }

static int ls_one(void *ctx, const struct mtp_obj *o)
{
    struct walk *w = (struct walk *)ctx;
    char name[256], when[24] = "-", h[24] = "folder";
    if (stop) return 1;
    mtp_safe_name(o->name, name, sizeof(name));
    if (o->mtime) { struct tm *t = localtime(&o->mtime); if (t) strftime(when, sizeof(when), "%Y-%m-%d %H:%M", t); }
    if (o->is_dir) w->dirs++;
    else { w->files++; w->bytes += o->size; human(o->size, h, sizeof(h)); }
    printf("%9s  %-16s  %s%s%s%s\n", h, when, w->recurse ? w->path : "", w->recurse && w->path[0] ? "/" : "", name, o->is_dir ? "/" : "");
    if (o->is_dir && w->recurse) {
        size_t was;
        int r;
        uint32_t handle = o->handle;
        if (push(w, name, &was) < 0) { w->bad++; return 0; }
        r = mtp_list(w->m, w->storage, handle, ls_one, w);
        pop(w, was);
        if (r) return r;
    }
    return 0;
}

static int do_ls(struct mtp *m, const char *path, int recurse)
{
    struct mtp_obj *o = (struct mtp_obj *)malloc(sizeof(*o));
    struct walk *w = (struct walk *)calloc(1, sizeof(*w));
    char h[24];
    int r = -1;
    if (o && w && mtp_find(m, path, o) == 0) {
        w->m = m;
        w->storage = o->storage;
        w->recurse = recurse;
        r = o->is_dir ? mtp_list(m, o->storage, o->handle, ls_one, w) : ls_one(w, o);
        human(w->bytes, h, sizeof(h));
        if (r == 0) printf("%d file%s (%s), %d folder%s\n", w->files, w->files == 1 ? "" : "s", h, w->dirs, w->dirs == 1 ? "" : "s");
    }
    if (r < 0) fprintf(stderr, "phone: %s: %s\n", path[0] ? path : "/", mtp_error(m));
    free(o);
    free(w);
    return r ? 1 : 0;
}

/* ---------- get ---------- */
static int get_file(struct walk *w, const struct mtp_obj *o)     /* w->path = গন্তব্য; <0 = আর এগোনো যাবে না */
{
    char part[4096 + 8], name[256];
    struct bar b;
    struct stat st;
    int fd, r;
    if (!w->force && stat(w->path, &st) == 0) {
        printf("  %s is already here, skipped (-f copies it again)\n", w->path);
        return 0;
    }
    snprintf(part, sizeof(part), "%s.part", w->path);
    fd = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { fprintf(stderr, "phone: %s: %s\n", part, strerror(errno)); w->bad++; return -1; }
    mtp_safe_name(o->name, name, sizeof(name));
    bar_start(w->m, &b, name);
    r = mtp_get(w->m, o, fd);
    if (close(fd) < 0 && r == 0) { r = -1; bar_end(w->m, &b, NULL, 0); fprintf(stderr, "phone: %s: %s\n", part, strerror(errno)); }
    else {
        bar_end(w->m, &b, r ? NULL : w->path, o->size);
        if (r) fprintf(stderr, "phone: %s: %s\n", name, mtp_error(w->m));
    }
    if (r == 0) {
        if (o->mtime) { struct utimbuf u; u.actime = u.modtime = o->mtime; utime(part, &u); }
        if (rename(part, w->path) < 0) { fprintf(stderr, "phone: %s: %s\n", w->path, strerror(errno)); r = -1; }
    }
    if (r) { unlink(part); w->bad++; return stop ? -1 : 0; }
    w->files++;
    w->bytes += o->size;
    return 0;
}

static int get_one(void *ctx, const struct mtp_obj *o)
{
    struct walk *w = (struct walk *)ctx;
    char name[256];
    size_t was;
    int r;
    if (stop) return -1;
    mtp_safe_name(o->name, name, 250);           /* ".part"-এর জায়গা */
    if (push(w, name, &was) < 0) { fprintf(stderr, "phone: %s/%s: path is too long\n", w->path, name); w->bad++; return 0; }
    if (!o->is_dir) r = get_file(w, o);
    else if (mkdir(w->path, 0755) < 0 && errno != EEXIST) { fprintf(stderr, "phone: %s: %s\n", w->path, strerror(errno)); w->bad++; r = -1; }
    else r = mtp_list(w->m, w->storage, o->handle, get_one, w);
    pop(w, was);
    return r;
}

static int do_get(struct mtp *m, char **src, int n, const char *dest, int force)
{
    struct walk *w = (struct walk *)calloc(1, sizeof(*w));
    struct mtp_obj *o = (struct mtp_obj *)malloc(sizeof(*o));
    struct stat st;
    int i, bad = 0, isdir = stat(dest, &st) == 0 && S_ISDIR(st.st_mode);
    if (!w || !o) { fprintf(stderr, "phone: out of memory\n"); free(w); free(o); return 1; }
    w->m = m;
    w->force = force;
    if (!isdir && (n > 1 || dest[strlen(dest) - 1] == '/')) { fprintf(stderr, "phone: %s is not a folder\n", dest); bad = 1; }
    for (i = 0; i < n && !stop && !(bad && !isdir); i++) {
        int r;
        if (mtp_find(m, src[i], o) < 0) { fprintf(stderr, "phone: %s: %s\n", src[i], mtp_error(m)); bad = 1; continue; }
        snprintf(w->path, sizeof(w->path), "%s", dest);
        w->storage = o->storage;
        if (o->handle == MTP_ROOT) r = isdir ? mtp_list(m, o->storage, o->handle, get_one, w) : -1;
        else if (isdir) r = get_one(w, o);
        else if (o->is_dir) { fprintf(stderr, "phone: %s is not a folder here\n", dest); r = -2; }
        else r = get_file(w, o);
        if (r == -1 && !w->bad && !stop) fprintf(stderr, "phone: %s: %s\n", src[i], mtp_error(m));
        if (r) bad = 1;
    }
    if (w->files > 1) { char h[24]; human(w->bytes, h, sizeof(h)); printf("%d files copied (%s)\n", w->files, h); }
    if (stop) fprintf(stderr, "phone: stopped\n");
    bad |= w->bad != 0 || stop;
    free(w);
    free(o);
    return bad;
}

/* ---------- put ---------- */
static int do_put(struct mtp *m, char **src, int n, const char *dest)
{
    struct mtp_obj *o = (struct mtp_obj *)malloc(sizeof(*o));
    int i, bad = 0;
    if (!o) return 1;
    if (!dest) dest = mtp_find(m, "Download", o) == 0 && o->is_dir ? "Download" : "";
    if (mtp_find(m, dest, o) < 0 || !o->is_dir) {
        fprintf(stderr, "phone: %s: %s\n", dest, o->is_dir || mtp_error(m)[0] ? mtp_error(m) : "not a folder on the phone");
        free(o);
        return 1;
    }
    for (i = 0; i < n && !stop; i++) {
        const char *base = strrchr(src[i], '/') ? strrchr(src[i], '/') + 1 : src[i];
        struct stat st;
        struct bar b;
        char to[1100];
        int r, fd = open(src[i], O_RDONLY);
        if (fd < 0 || fstat(fd, &st) < 0) { fprintf(stderr, "phone: %s: %s\n", src[i], strerror(errno)); bad = 1; if (fd >= 0) close(fd); continue; }
        if (!S_ISREG(st.st_mode)) { fprintf(stderr, "phone: %s: only files can be sent, not folders\n", src[i]); bad = 1; close(fd); continue; }
        snprintf(to, sizeof(to), "phone:/%s%s%s", dest, dest[0] && dest[strlen(dest) - 1] != '/' ? "/" : "", base);
        bar_start(m, &b, base);
        r = mtp_put(m, o->storage, o->handle, base, fd, (uint64_t)st.st_size, st.st_mtime);
        bar_end(m, &b, r ? NULL : to, (uint64_t)st.st_size);
        if (r) { fprintf(stderr, "phone: %s: %s\n", base, mtp_error(m)); bad = 1; }
        close(fd);
    }
    free(o);
    return bad || stop;
}

/* ================= স্ব-পরীক্ষা: স্মৃতিতে একটা নকল ফোন ================= */
struct fobj { uint32_t h, parent; int dir, live; char name[64]; uint8_t *data; uint32_t size; };
struct fake {
    struct fobj o[24];
    int n;
    uint8_t *q;                                   /* ফোন → আমরা: [দৈর্ঘ্য u32][বাইট]... = একেকটা phase */
    size_t qn, qat, qcap;
    int zlp, split, was_open, locked, opens, need_zero;
    unsigned noise;                               /* >0: এত বাইটে একবার ভুল */
    uint32_t seed, op, tx, par[5], sent_h, reads;
    uint8_t *in;
    size_t in_n;
};

static uint32_t rnd(struct fake *f) { f->seed = f->seed * 1103515245u + 12345u; return f->seed >> 8; }
static void f32(uint8_t *p, uint32_t v) { int i; for (i = 0; i < 4; i++) p[i] = (uint8_t)(v >> (8 * i)); }
static uint32_t u32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

static void phase(struct fake *f, const uint8_t *p, size_t n)
{
    size_t i;
    while (f->qn + n + 4 > f->qcap) {
        f->qcap = f->qcap ? f->qcap * 2 : 65536;
        f->q = (uint8_t *)realloc(f->q, f->qcap);
        if (!f->q) exit(2);
    }
    f32(f->q + f->qn, (uint32_t)n);
    memcpy(f->q + f->qn + 4, p, n);
    if (f->noise) for (i = 0; i < n; i++) if (rnd(f) % f->noise == 0) f->q[f->qn + 4 + i] = (uint8_t)rnd(f);
    f->qn += n + 4;
}

static void reply(struct fake *f, int type, unsigned code, const uint8_t *p, size_t n)
{
    uint8_t *b = (uint8_t *)malloc(n + 12);
    if (!b) exit(2);
    f32(b, (uint32_t)(n + 12));
    b[4] = (uint8_t)type; b[5] = 0; b[6] = (uint8_t)code; b[7] = (uint8_t)(code >> 8);
    f32(b + 8, f->tx);
    if (n) memcpy(b + 12, p, n);
    if (type == 2 && f->split) { phase(f, b, 12); phase(f, b + 12, n); }
    else phase(f, b, n + 12);
    free(b);
}

static size_t fstr(uint8_t *o, const char *s)     /* শুধু ASCII, আর '#' = 😀, '@' = "ছবি" */
{
    static const uint16_t bn[] = { 0x099B, 0x09AC, 0x09BF };
    uint16_t u[80];
    size_t k = 0, i;
    if (!*s) { o[0] = 0; return 1; }
    for (; *s; s++) {
        if (*s == '#') { u[k++] = 0xD83D; u[k++] = 0xDE00; }
        else if (*s == '@') for (i = 0; i < 3; i++) u[k++] = bn[i];
        else u[k++] = (uint16_t)(uint8_t)*s;
    }
    u[k++] = 0;
    o[0] = (uint8_t)k;
    for (i = 0; i < k; i++) { o[1 + 2 * i] = (uint8_t)u[i]; o[2 + 2 * i] = (uint8_t)(u[i] >> 8); }
    return 1 + 2 * k;
}

static struct fobj *fget(struct fake *f, uint32_t h)
{
    int i;
    for (i = 0; i < f->n; i++) if (f->o[i].h == h && f->o[i].live) return &f->o[i];
    return NULL;
}

static struct fobj *fadd(struct fake *f, uint32_t parent, int dir, const char *name, uint32_t size)
{
    struct fobj *o = &f->o[f->n];
    uint32_t i;
    memset(o, 0, sizeof(*o));
    o->h = (uint32_t)++f->n;
    o->parent = parent; o->dir = dir; o->live = 1; o->size = size;
    snprintf(o->name, sizeof(o->name), "%s", name);
    o->data = (uint8_t *)malloc(size + 1);
    if (!o->data) exit(2);
    for (i = 0; i < size; i++) o->data[i] = (uint8_t)(i * 7 + (i >> 8));
    return o;
}

static void fake_run(struct fake *f)
{
    uint8_t b[1024], r[12];
    unsigned rc = 0x2001;
    size_t n = 0;
    struct fobj *o;
    int i, rn = 0;
    memset(b, 0, sizeof(b));
    memset(r, 0, sizeof(r));
    switch (f->op) {
    case 0x1002: f->opens++; if (f->was_open) rc = 0x201E; f->was_open = 1; break;
    case 0x1003: f->was_open = 0; break;
    case 0x1001: {
        static const uint16_t ops[] = { 0x1001, 0x1002, 0x1003, 0x1004, 0x1005, 0x1007, 0x1008, 0x1009, 0x100C, 0x100D, 0x101B, 0x100A };
        n = 8;
        n += fstr(b + n, "android.com");
        n += 2;
        f32(b + n, 12); n += 4;
        for (i = 0; i < 12; i++) { b[n++] = (uint8_t)ops[i]; b[n++] = (uint8_t)(ops[i] >> 8); }
        n += 16;
        n += fstr(b + n, "samsung"); n += fstr(b + n, "SM-TEST"); n += fstr(b + n, "1.0"); n += fstr(b + n, "123");
        reply(f, 2, 0x1001, b, n);
        break;
    }
    case 0x1004: f32(b, f->locked ? 0 : 1); f32(b + 4, 0x10001); reply(f, 2, 0x1004, b, f->locked ? 4 : 8); break;
    case 0x1005:
        b[0] = 3; b[2] = 2; f32(b + 10, 100); f32(b + 18, 5);          /* ১০০ × ৪ GiB, ৫ × ৪ GiB */
        f32(b + 6, 0); f32(b + 14, 0);
        n = 26; n += fstr(b + n, "Internal storage"); n += fstr(b + n, "");
        reply(f, 2, 0x1005, b, n);
        break;
    case 0x1007: {
        uint32_t want = f->par[2] == 0xFFFFFFFFu ? 0 : f->par[2], k = 0;
        for (i = 0; i < f->n; i++) if (f->o[i].live && f->o[i].parent == want) f32(b + 4 + 4 * k++, f->o[i].h);
        f32(b, k);
        reply(f, 2, 0x1007, b, 4 + 4 * k);
        break;
    }
    case 0x1008:
        if (!(o = fget(f, f->par[0]))) { rc = 0x2009; break; }
        f32(b, 0x10001);
        b[4] = o->dir ? 1 : 0; b[5] = 0x30;
        f32(b + 8, o->size);
        f32(b + 38, o->parent);
        n = 52; n += fstr(b + n, o->name); n += fstr(b + n, ""); n += fstr(b + n, "20261230T101500"); n += fstr(b + n, "");
        reply(f, 2, 0x1008, b, n);
        break;
    case 0x101B:
        f->reads++;
        if (!(o = fget(f, f->par[0]))) { rc = 0x2009; break; }
        if (f->par[1] > o->size) { rc = 0x201D; break; }
        n = o->size - f->par[1];
        if (n > f->par[2]) n = f->par[2];
        reply(f, 2, 0x101B, o->data + f->par[1], n);
        f32(r, (uint32_t)n); rn = 4;
        break;
    case 0x100A: if (!fget(f, f->par[0])) { rc = 0x2009; break; } if (f->par[0] != 3) { rc = 0x2010; break; } reply(f, 2, 0x100A, (const uint8_t *)"small", 5); break;
    case 0x100B: if ((o = fget(f, f->par[0]))) o->live = 0; break;
    case 0x100C: {
        char nm[64];
        size_t k = f->in_n > 65 ? f->in[64] : 0, j;
        if (f->n >= 24 || k > 60 || 65 + 2 * k > f->in_n) { rc = 0x2002; break; }
        for (j = 0; j < k; j++) nm[j] = (char)f->in[65 + 2 * j];
        nm[k] = '\0';
        o = fadd(f, f->par[1] == 0xFFFFFFFFu ? 0 : f->par[1], 0, nm, 0);
        f->sent_h = o->h;
        f32(r, 0x10001); f32(r + 4, f->par[1]); f32(r + 8, o->h); rn = 12;
        break;
    }
    case 0x100D:
        if (!(o = fget(f, f->sent_h)) || f->in_n < 12 || u32(f->in) != f->in_n) { rc = 0x2007; break; }
        free(o->data);
        o->size = (uint32_t)f->in_n - 12;
        o->data = (uint8_t *)malloc(o->size + 1);
        if (!o->data) exit(2);
        memcpy(o->data, f->in + 12, o->size);
        break;
    default: rc = 0x2005;
    }
    reply(f, 3, rc, r, (size_t)rn);
    f->op = 0;
}

static long fake_wr(void *c, const void *buf, size_t n, int last)
{
    struct fake *f = (struct fake *)c;
    const uint8_t *p = (const uint8_t *)buf;
    size_t i;
    if (!f->op) {
        if (n < 12) { errno = EIO; return -1; }
        f->op = p[6] | (uint32_t)p[7] << 8;
        f->tx = u32(p + 8);
        for (i = 0; i < 5; i++) f->par[i] = 12 + 4 * i + 4 <= n ? u32(p + 12 + 4 * i) : 0;
        f->in_n = 0;
        if (f->op == 0x100C || f->op == 0x100D) return (long)n;
    } else {
        f->in = (uint8_t *)realloc(f->in, f->in_n + n);
        if (!f->in) exit(2);
        memcpy(f->in + f->in_n, p, n);
        f->in_n += n;
        if (!last) return (long)n;
    }
    fake_run(f);
    return (long)n;
}

static long fake_rd(void *c, void *buf, size_t n, int ms)
{
    struct fake *f = (struct fake *)c;
    uint32_t left;
    (void)ms;
    if (f->need_zero) { f->need_zero = 0; return 0; }
    if (f->qat >= f->qn) { f->qat = f->qn = 0; errno = ETIMEDOUT; return -1; }
    left = u32(f->q + f->qat);
    if (n > left) n = left;
    memcpy(buf, f->q + f->qat + 4, n);
    if (n == left) { f->qat += 4 + n; if (f->zlp && n == 65536) f->need_zero = 1; }
    else { f->qat += n; f32(f->q + f->qat, left - (uint32_t)n); }
    return (long)n;
}

static int fake_cancel(void *c, uint32_t tx) { struct fake *f = (struct fake *)c; (void)tx; f->op = 0; f->in_n = 0; return 0; }

static void fake_new(struct fake *f, struct mtp_io *io)
{
    memset(f, 0, sizeof(*f));
    f->seed = 1;
    fadd(f, 0, 1, "DCIM", 0);                     /* 1 */
    fadd(f, 1, 1, "Camera", 0);                   /* 2 */
    fadd(f, 2, 0, "@ #.jpg", 3000000);            /* 3 */
    fadd(f, 2, 0, "empty.txt", 0);                /* 4 */
    fadd(f, 2, 0, "edge.bin", 65536 - 12);        /* 5: মাথাসহ ঠিক এক বাফার */
    fadd(f, 0, 0, "..", 10);                      /* 6: দুষ্ট নাম */
    memset(io, 0, sizeof(*io));
    io->ctx = f; io->rd = fake_rd; io->wr = fake_wr; io->cancel = fake_cancel;
}

static void fake_free(struct fake *f) { int i; for (i = 0; i < f->n; i++) free(f->o[i].data); free(f->q); free(f->in); }

static int t_pass, t_fail;
static void ok(int c, const char *what) { if (c) t_pass++; else { t_fail++; printf("  FAIL %s\n", what); } }
static int count_cb(void *c, const struct mtp_obj *o) { (void)o; ++*(int *)c; return 0; }
static int stop_cb(void *c, uint64_t done, uint64_t total) { (void)c; (void)total; return done > 1000000; }

static int same_data(int fd, const struct fobj *o)
{
    uint8_t *b = (uint8_t *)malloc(o->size + 1);
    int r = b && lseek(fd, 0, SEEK_END) == (off_t)o->size && lseek(fd, 0, SEEK_SET) == 0 &&
            (o->size == 0 || read(fd, b, o->size) == (ssize_t)o->size) && !memcmp(b, o->data, o->size);
    free(b);
    return r;
}

static int self_test(void)
{
    static struct fake f;
    static struct mtp_obj o;
    struct mtp_io io;
    struct mtp_storage st[MTP_MAX_STORAGE];
    struct mtp *m;
    char err[200], s[256], tmp[64], big[600];
    int v, fd, n, i;
    snprintf(tmp, sizeof(tmp), "/tmp/.phone-test-%d", (int)getpid());
    fd = open(tmp, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) { perror(tmp); return 1; }
    unlink(tmp);
    for (v = 0; v < 4; v++) {                     /* শূন্য packet আছে/নেই × মাথা আলাদা packet-এ আছে/নেই */
        fake_new(&f, &io);
        f.zlp = v & 1;
        f.split = v >> 1;
        f.was_open = v == 1;                      /* আগের প্রোগ্রাম session খোলা রেখে গেছে */
        m = mtp_open_io(&io, err, sizeof(err));
        ok(m != NULL, "open");
        if (!m) { fake_free(&f); continue; }
        ok(!strcmp(mtp_maker(m), "samsung") && !strcmp(mtp_model(m), "SM-TEST"), "maker and model");
        ok(mtp_storages(m, st, MTP_MAX_STORAGE) == 1 && st[0].capacity == 100ull << 32 && st[0].free_bytes == 5ull << 32 && !strcmp(st[0].name, "Internal storage"), "storage");
        ok(mtp_find(m, "/DCIM/Camera/", &o) == 0 && o.is_dir && o.handle == 2, "find a folder");
        n = 0;
        ok(mtp_list(m, o.storage, 2, count_cb, &n) == 0 && n == 3, "list a folder");
        ok(mtp_find(m, "dcim/CAMERA/ছবি 😀.jpg", &o) == 0 && o.size == 3000000 && o.mtime != 0, "find by a Bangla and emoji name, any case");
        ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);
        ok(mtp_get(m, &o, fd) == 0 && same_data(fd, &f.o[2]) && f.reads == 3, "read a file in pieces");
        ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);   /* ধাপ ৪১ম */
        ok(mtp_get_start(m, &o, 1000, fd) == 0 && lseek(fd, 0, SEEK_END) == 1000 && mtp_get_thumb(m, 3, fd) == 0 && lseek(fd, 0, SEEK_END) == 1005 && mtp_get_thumb(m, 4, fd) < 0 && mtp_ok(m), "the start of a file and the small picture");
        ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);
        ok(mtp_find(m, "1:/DCIM/Camera/edge.bin", &o) == 0 && mtp_get(m, &o, fd) == 0 && same_data(fd, &f.o[4]), "a file that ends with the buffer");
        ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);
        ok(mtp_find(m, "DCIM/Camera/empty.txt", &o) == 0 && mtp_get(m, &o, fd) == 0 && lseek(fd, 0, SEEK_END) == 0, "an empty file");
        ok(mtp_find(m, "DCIM/none", &o) < 0 && mtp_find(m, "DCIM/Camera/edge.bin/x", &o) < 0 && mtp_find(m, "2:/DCIM", &o) < 0, "wrong paths fail");
        /* পাঠানো: মাপ ০, ১ বাফার, অনেক */
        for (i = 0; i < 3; i++) {
            uint32_t size = i == 0 ? 0 : i == 1 ? 65536 - 12 : 300000, k;
            uint8_t *b = (uint8_t *)malloc(size + 1);
            for (k = 0; b && k < size; k++) b[k] = (uint8_t)(k * 13);
            ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);
            if (b && size) write(fd, b, size);
            lseek(fd, 0, SEEK_SET);
            snprintf(s, sizeof(s), "sent%d.bin", i);
            ok(mtp_put(m, 0x10001, 2, s, fd, size, 1700000000) == 0 && f.o[f.n - 1].size == size && !memcmp(f.o[f.n - 1].data, b, size) && same_data(fd, &f.o[f.n - 1]), "send a file");
            free(b);
        }
        lseek(fd, 0, SEEK_SET);
        ok(mtp_put(m, 0x10001, 2, "SENT2.bin", fd, 300000, 0) < 0 && strstr(mtp_error(m), "already"), "no overwriting on the phone");
        /* মাঝপথে থামানো */
        mtp_find(m, "DCIM/Camera/ছবি 😀.jpg", &o);
        ftruncate(fd, 0); lseek(fd, 0, SEEK_SET);
        mtp_set_progress(m, stop_cb, NULL);
        ok(mtp_get(m, &o, fd) < 0 && !strcmp(mtp_error(m), "stopped"), "stop while reading");
        ftruncate(fd, 2000000); lseek(fd, 0, SEEK_SET);
        ok(mtp_put(m, 0x10001, 2, "half.bin", fd, 2000000, 0) < 0 && !f.o[f.n - 1].live, "stop while sending leaves nothing behind");
        mtp_set_progress(m, NULL, NULL);
        ok(mtp_find(m, "DCIM/Camera/half.bin", &o) < 0 && mtp_find(m, "DCIM", &o) == 0, "the phone still answers after a stop");
        mtp_close(m);
        ok(!f.was_open, "the session is closed");
        fake_free(&f);
    }
    fake_new(&f, &io);                            /* লক করা ফোন */
    f.locked = 1;
    m = mtp_open_io(&io, err, sizeof(err));
    ok(m && mtp_storages(m, st, MTP_MAX_STORAGE) == 0 && mtp_find(m, "DCIM", &o) < 0 && strstr(mtp_error(m), "unlock"), "a locked phone is explained");
    mtp_close(m);
    fake_free(&f);
    /* নষ্ট উত্তর: ভুল হতে পারে, ভাঙা বা আটকে থাকা নয় */
    for (i = 0; i < 400; i++) {
        fake_new(&f, &io);
        f.seed = (uint32_t)i * 7919 + 3;
        f.noise = 8u << (i % 8);
        f.split = i & 1;
        m = mtp_open_io(&io, err, sizeof(err));
        if (m) {
            mtp_storages(m, st, MTP_MAX_STORAGE);
            n = 0;
            mtp_list(m, 0x10001, MTP_ROOT, count_cb, &n);
            mtp_list(m, 0x10001, 2, count_cb, &n);
            if (mtp_find(m, "DCIM/Camera/edge.bin", &o) == 0) { ftruncate(fd, 0); lseek(fd, 0, SEEK_SET); mtp_get(m, &o, fd); }
            mtp_close(m);
        }
        fake_free(&f);
    }
    ok(1, "damaged answers");
    /* নাম */
    mtp_safe_name("..", s, sizeof(s)); ok(!strcmp(s, "_"), "name ..");
    mtp_safe_name("a/../b\n", s, sizeof(s)); ok(!strcmp(s, "a_.._b_"), "name with / and newline");
    for (i = 0; i + 3 < 590; i += 3) memcpy(big + i, "ক", 3);
    snprintf(big + i, sizeof(big) - (size_t)i, ".jpg");
    mtp_safe_name(big, s, 250); ok(strlen(s) < 250 && strlen(s) > 240 && (strlen(s) - 4) % 3 == 0 && !strcmp(s + strlen(s) - 4, ".jpg"), "a long name keeps its extension");
    close(fd);
    printf("phone: %d passed, %d failed\n", t_pass, t_fail);
    return t_fail != 0;
}

static int usage(void)
{
    fprintf(stderr, "usage: phone [info]                       the phone and its free space\n"
                    "       phone ls [-R] [FOLDER]             list files, for example: phone ls DCIM/Camera\n"
                    "       phone get [-f] FILE|FOLDER... [TO]  copy from the phone (to this folder)\n"
                    "       phone put FILE... [FOLDER/]        copy to the phone (to Download)\n"
                    "More: rozhelp phone\n");
    return 2;
}

int main(int argc, char **argv)
{
    const char *cmd = argc > 1 ? argv[1] : "info", *dest = NULL;
    char err[200];
    int i = 2, flag = 0, rc;
    struct sigaction sa;
    struct stat st;
    struct mtp *m;
    if (!strcmp(cmd, "-T")) return self_test();
    if (strcmp(cmd, "info") && strcmp(cmd, "ls") && strcmp(cmd, "get") && strcmp(cmd, "put")) return usage();
    if (argc > 2 && ((!strcmp(cmd, "ls") && !strcmp(argv[2], "-R")) || (!strcmp(cmd, "get") && !strcmp(argv[2], "-f")))) { flag = 1; i = 3; }
    if (i < argc && argv[i][0] == '-' && argv[i][1]) return usage();
    if ((!strcmp(cmd, "get") || !strcmp(cmd, "put")) && i >= argc) return usage();
    if (!strcmp(cmd, "ls") && argc - i > 1) return usage();
    tty = isatty(1);
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_int;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGHUP, &sa, NULL);
    m = mtp_open(err, sizeof(err));
    if (!m) { fprintf(stderr, "phone: %s\n", err); return 1; }
    if (!strcmp(cmd, "info")) rc = do_info(m);
    else if (!strcmp(cmd, "ls")) {
        if (i < argc) rc = do_ls(m, argv[i], flag);
        else {                                    /* পথ ছাড়া: সব storage */
            struct mtp_storage s[MTP_MAX_STORAGE];
            int n = mtp_storages(m, s, MTP_MAX_STORAGE), k;
            rc = n <= 0;
            if (n < 0) fprintf(stderr, "phone: %s\n", mtp_error(m));
            if (n == 0) fprintf(stderr, "phone: the phone shows no files - unlock it and tap Allow\n");
            for (k = 0; k < n && !stop; k++) {
                char p[16];
                snprintf(p, sizeof(p), "%d:/", k + 1);
                if (n > 1) printf("%s%s %s\n", k ? "\n" : "", p, s[k].name);
                rc |= do_ls(m, p, flag);
            }
        }
    } else if (!strcmp(cmd, "get")) {
        int n = argc - i;
        dest = ".";
        if (n > 1) dest = argv[--argc], n--;
        rc = do_get(m, argv + i, n, dest[0] ? dest : ".", flag);
    } else {
        int n = argc - i;
        /* শেষেরটা গন্তব্য, যদি "/" দিয়ে শেষ হয় বা এখানে ওই নামের কিছু না থাকে */
        if (n > 1 && (argv[argc - 1][strlen(argv[argc - 1]) ? strlen(argv[argc - 1]) - 1 : 0] == '/' || stat(argv[argc - 1], &st) < 0)) { dest = argv[argc - 1]; n--; }
        rc = do_put(m, argv + i, n, dest);
    }
    mtp_close(m);
    return stop ? 130 : rc;
}

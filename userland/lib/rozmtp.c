/* rozOS — librozmtp (ধাপ ৪১ভ); rozmtp.h দেখুন
 *
 * MTP = "container"-এর আদান-প্রদান: ১২ বাইটের মাথা (দৈর্ঘ্য, ধরন, code, কাজের নম্বর), তারপর ডেটা।
 * একটা কাজ: command → (ডেটা) → response। সব সংখ্যা little-endian; লেখা = গোনা + UTF-16।
 * ফোনের পাঠানো কোনো দৈর্ঘ্য বিশ্বাস করা হয় না: struct rd সীমার বাইরে পড়লে bad বসায়, শূন্য দেয়। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/file.h>
#include "rozmtp.h"

#define IOBUF     65536                  /* কার্নেলের এক দফার সীমা */
#define PIECE     (1024 * 1024)          /* পড়া ১ MiB করে — মাঝখানে থামানো যায় */
#define DATA_MAX  (16 * 1024 * 1024)     /* তালিকা বা বিবরণ এর বড় হতে পারে না */

enum { T_CMD = 1, T_DATA = 2, T_RESP = 3, T_EVENT = 4 };
#define OP_DEVINFO    0x1001
#define OP_OPEN       0x1002
#define OP_CLOSE      0x1003
#define OP_STORAGES   0x1004
#define OP_STOREINFO  0x1005
#define OP_HANDLES    0x1007
#define OP_OBJINFO    0x1008
#define OP_GET        0x1009
#define OP_THUMB      0x100A
#define OP_DELETE     0x100B             /* শুধু নিজের আধা-পাঠানো ফাইলে (mtp_put) */
#define OP_SENDINFO   0x100C
#define OP_SEND       0x100D
#define OP_PARTIAL    0x101B
#define OP_PROPVALUE  0x9803
#define OP_PARTIAL64  0x95C1             /* Android: ৪ GiB-এর বড় ফাইল */
#define RC_OK         0x2001
#define RC_SESSION    0x201E

struct mtp {
    struct mtp_io io;
    uint8_t *buf;
    size_t have, pos;
    int last_short;
    uint32_t tx;
    int session, broken, nocheck;
    uint32_t resp[5];
    uint16_t *ops;
    int nops;
    char maker[128], model[128], version[128];
    char err[200];
    int (*prog)(void *, uint64_t, uint64_t);
    void *pctx;
};

/* ---------- ছোট সাহায্য ---------- */
static uint32_t g32(const uint8_t *p) { return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static void p16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void p32(uint8_t *p, uint32_t v) { p16(p, v & 0xFFFF); p16(p + 2, v >> 16); }

struct rd { const uint8_t *p; size_t n; int bad; };

static uint64_t take(struct rd *r, int bytes)
{
    uint64_t v = 0;
    int i;
    if (r->n < (size_t)bytes) { r->bad = 1; r->n = 0; return 0; }
    for (i = 0; i < bytes; i++) v |= (uint64_t)r->p[i] << (8 * i);
    r->p += bytes;
    r->n -= (size_t)bytes;
    return v;
}

static size_t put_utf8(char *o, uint32_t c)
{
    if (c < 0x80) { o[0] = (char)c; return 1; }
    if (c < 0x800) { o[0] = (char)(0xC0 | c >> 6); o[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { o[0] = (char)(0xE0 | c >> 12); o[1] = (char)(0x80 | (c >> 6 & 63)); o[2] = (char)(0x80 | (c & 63)); return 3; }
    o[0] = (char)(0xF0 | c >> 18); o[1] = (char)(0x80 | (c >> 12 & 63)); o[2] = (char)(0x80 | (c >> 6 & 63)); o[3] = (char)(0x80 | (c & 63));
    return 4;
}

static void take_str(struct rd *r, char *out, size_t n)
{
    unsigned k = (unsigned)take(r, 1), i;
    size_t o = 0;
    int end = 0;
    for (i = 0; i < k && !r->bad; i++) {
        uint32_t c = (uint32_t)take(r, 2);
        char t[4];
        size_t l;
        if (r->bad) break;
        if (!c) end = 1;
        if (end) continue;
        if (c >= 0xD800 && c < 0xDC00 && i + 1 < k && r->n >= 2) {
            uint32_t lo = r->p[0] | (uint32_t)r->p[1] << 8;
            if (lo >= 0xDC00 && lo < 0xE000) { take(r, 2); i++; c = 0x10000 + ((c - 0xD800) << 10) + (lo - 0xDC00); }
            else c = 0xFFFD;
        } else if (c >= 0xD800 && c < 0xE000) c = 0xFFFD;
        l = put_utf8(t, c);
        if (o + l < n) { memcpy(out + o, t, l); o += l; } else end = 1;
    }
    if (n) out[o] = '\0';
}

/* UTF-8 → MTP লেখা; ফেরত বাইট, 0 = ২৫৪ এককের বড় বা ভুল UTF-8 */
static size_t put_str(uint8_t *o, const char *s)
{
    const uint8_t *p = (const uint8_t *)s;
    size_t k = 0;
    if (!*p) { o[0] = 0; return 1; }
    while (*p) {
        uint32_t c = *p++;
        int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
        if (more < 0) return 0;
        if (more) c &= 0x3Fu >> more;
        while (more--) { if ((*p & 0xC0) != 0x80) return 0; c = c << 6 | (*p++ & 63); }
        if (k + 2 > 254 || c > 0x10FFFF) return 0;
        if (c >= 0x10000) {
            c -= 0x10000;
            p16(o + 1 + 2 * k++, 0xD800 + (c >> 10));
            c = 0xDC00 + (c & 0x3FF);
        }
        p16(o + 1 + 2 * k++, c);
    }
    p16(o + 1 + 2 * k++, 0);
    o[0] = (uint8_t)k;
    return 1 + 2 * k;
}

static time_t parse_time(const char *s)          /* "20261230T061500" (ফোনের স্থানীয় সময়) */
{
    struct tm t;
    memset(&t, 0, sizeof(t));
    if (sscanf(s, "%4d%2d%2dT%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6) return 0;
    if (t.tm_year < 1970 || t.tm_mon < 1 || t.tm_mon > 12) return 0;
    t.tm_year -= 1900;
    t.tm_mon--;
    t.tm_isdst = -1;
    return mktime(&t);
}

static int fail(struct mtp *m, const char *what)
{
    snprintf(m->err, sizeof(m->err), "%s", what);
    return -1;
}

static int fail_io(struct mtp *m)
{
    int e = errno;
    m->broken = 1;
    if (e == ENODEV) return fail(m, "the phone was unplugged");
    if (e == ETIMEDOUT) return fail(m, "the phone does not answer - unlock it and plug it in again");
    if (e == EINTR) return fail(m, "stopped");
    snprintf(m->err, sizeof(m->err), "USB error (%s)", strerror(e));
    return -1;
}

static int fail_code(struct mtp *m, unsigned rc)
{
    const char *t = rc == 0x2005 ? "the phone does not support this" : rc == 0x2008 ? "this storage is gone" :
                    rc == 0x2009 ? "the file is no longer there" : rc == 0x200C ? "the phone's storage is full" :
                    rc == 0x200D || rc == 0x200E ? "the phone's storage is read-only" :
                    rc == 0x200F ? "the phone refused access" : rc == 0x2007 ? "the transfer was not complete" :
                    rc == 0x2013 ? "the phone's storage is not available (locked?)" : rc == 0x2019 ? "the phone is busy" : NULL;
    if (t) snprintf(m->err, sizeof(m->err), "%s", t);
    else snprintf(m->err, sizeof(m->err), "the phone answered with error %04x", rc);
    return -1;
}

/* ---------- container ---------- */
static int fill(struct mtp *m, int ms)            /* পরের bulk IN; শূন্য packet বাদ */
{
    int zero;
    m->have = m->pos = 0;
    for (zero = 0; zero < 4; zero++) {
        long r = m->io.rd(m->io.ctx, m->buf, IOBUF, ms);
        if (r < 0) return fail_io(m);
        m->last_short = r < IOBUF;
        if (r > 0) { m->have = (size_t)r; return 0; }
    }
    m->broken = 1;
    return fail(m, "the phone sends empty answers");
}

static int head(struct mtp *m, int ms, uint32_t *len, unsigned *type, unsigned *code, uint32_t *tx)
{
    uint8_t h[12];
    size_t k = 0;
    while (k < 12) {
        size_t c;
        if (m->pos == m->have && fill(m, ms) < 0) return -1;
        c = m->have - m->pos;
        if (c > 12 - k) c = 12 - k;
        memcpy(h + k, m->buf + m->pos, c);
        m->pos += c;
        k += c;
    }
    *len = g32(h);
    *type = h[4] | (unsigned)h[5] << 8;
    *code = h[6] | (unsigned)h[7] << 8;
    *tx = g32(h + 8);
    if (*len < 12 || *type < T_CMD || *type > T_EVENT) {
        m->broken = 1;
        return fail(m, "the phone sent something that is not MTP");
    }
    return 0;
}

/* ডেটা: mem (বাড়তে থাকা জায়গা) অথবা fd; কোনোটাই না হলে ফেলে দেওয়া */
struct sink { uint8_t *mem; size_t n, cap; int fd, use_fd, werr; uint64_t total; };

static int sink_put(struct mtp *m, struct sink *s, const uint8_t *p, size_t n)
{
    if (!s) return 0;
    s->total += n;
    if (s->use_fd) {
        while (n && !s->werr) {                  /* ডিস্ক ভরা হলেও বাকিটা পড়ে ফেলা — ফোন আটকে না থাকুক */
            ssize_t w = write(s->fd, p, n);
            if (w <= 0) { if (w < 0 && errno == EINTR) continue; s->werr = w < 0 ? errno : ENOSPC; break; }
            p += w;
            n -= (size_t)w;
        }
        return 0;
    }
    if (s->n + n > DATA_MAX) { m->broken = 1; return fail(m, "the phone's answer is too large"); }
    if (s->n + n > s->cap) {
        size_t c = s->cap ? s->cap : 4096;
        uint8_t *q;
        while (c < s->n + n) c *= 2;
        q = (uint8_t *)realloc(s->mem, c);
        if (!q) { m->broken = 1; return fail(m, "out of memory"); }
        s->mem = q;
        s->cap = c;
    }
    memcpy(s->mem + s->n, p, n);
    s->n += n;
    return 0;
}

/* container-এর বাকি অংশ (len 0xFFFFFFFF = ছোট packet পর্যন্ত) */
static int body(struct mtp *m, uint32_t len, struct sink *s, int ms)
{
    uint64_t left = len - 12;
    int open_end = len == 0xFFFFFFFFu;
    while (open_end || left) {
        size_t c;
        if (m->pos == m->have) {
            if (open_end && m->last_short) break;
            if (fill(m, ms) < 0) return -1;
        }
        c = m->have - m->pos;
        if (!open_end && c > left) c = (size_t)left;
        if (sink_put(m, s, m->buf + m->pos, c) < 0) return -1;
        m->pos += c;
        left -= c;
    }
    return 0;
}

static int send_cmd(struct mtp *m, unsigned op, int np, const uint32_t *par)
{
    uint8_t c[32];
    int i;
    m->have = m->pos = 0;
    m->tx = op == OP_OPEN || !m->session ? 0 : m->tx + 1;
    p32(c, (uint32_t)(12 + 4 * np));
    p16(c + 4, T_CMD);
    p16(c + 6, op);
    p32(c + 8, m->tx);
    for (i = 0; i < np; i++) p32(c + 12 + 4 * i, par[i]);
    return m->io.wr(m->io.ctx, c, (size_t)(12 + 4 * np), 1) < 0 ? fail_io(m) : 0;
}

/* response পর্যন্ত; মাঝের ডেটা s-এ। আগের থেমে যাওয়া কাজের উত্তর (অন্য নম্বর) বাদ। ফেরত response code বা -1 */
static int finish(struct mtp *m, struct sink *s, int ms)
{
    int stale = 0;
    for (;;) {
        uint32_t len, tx;
        unsigned type, code;
        struct sink r;
        struct rd q;
        int i, bad;
        if (head(m, ms, &len, &type, &code, &tx) < 0) return -1;
        if (type == T_DATA) {
            if (body(m, len, tx == m->tx ? s : NULL, ms) < 0) return -1;
            continue;
        }
        if (len > 512) { m->broken = 1; return fail(m, "the phone sent something that is not MTP"); }
        memset(&r, 0, sizeof(r));
        bad = body(m, len, &r, ms);
        q.p = r.mem; q.n = r.n; q.bad = 0;
        for (i = 0; i < 5; i++) m->resp[i] = q.n >= 4 ? (uint32_t)take(&q, 4) : 0;
        free(r.mem);
        if (bad < 0) return -1;
        if (type != T_RESP || tx != m->tx) {
            if (++stale > 16) { m->broken = 1; return fail(m, "the phone's answers are out of order"); }
            continue;
        }
        return (int)code;
    }
}

static void recover(struct mtp *m, uint32_t tx);

/* ডেটা নেওয়ার বদলে ফোন আগেই না বলে দিতে পারে (শুধু-পড়া, জায়গা নেই): কারণটা response-এ */
static int fail_send(struct mtp *m)
{
    int e = errno, rc;
    char why[sizeof(m->err)];
    if (e == EIO && (rc = finish(m, NULL, 2000)) >= 0) { m->broken = rc == RC_OK; return fail_code(m, (unsigned)rc); }
    errno = e;
    fail_io(m);
    if (e == ENODEV) return -1;
    snprintf(why, sizeof(why), "%s", m->err);    /* পরের ফাইল যেন পাঠানো যায় */
    recover(m, m->tx);
    snprintf(m->err, sizeof(m->err), "%s", why);
    return -1;
}

static int run(struct mtp *m, unsigned op, int np, const uint32_t *par, struct sink *s)
{
    int rc;
    if (m->broken) return -1;                    /* প্রথম কারণটা err-এ থাকে */
    if (send_cmd(m, op, np, par) < 0) return -1;
    rc = finish(m, s, 0);
    if (rc < 0) return -1;
    return rc == RC_OK ? 0 : fail_code(m, (unsigned)rc);
}

/* আগের প্রোগ্রাম মাঝপথে মারা গেলে ফোন এখনো পুরোনো কাজে — বাতিল, জমে থাকা ডেটা ফেলা */
static void recover(struct mtp *m, uint32_t tx)
{
    int i;
    m->io.cancel(m->io.ctx, tx);
    for (i = 0; i < 1024; i++) if (m->io.rd(m->io.ctx, m->buf, IOBUF, 200) < 0) break;
    m->have = m->pos = 0;
    m->broken = 0;
}

static int supports(const struct mtp *m, unsigned op)
{
    int i;
    for (i = 0; i < m->nops; i++) if (m->ops[i] == op) return 1;
    return 0;
}

static int open_session(struct mtp *m)
{
    uint32_t one = 1;
    int rc;
    if (send_cmd(m, OP_OPEN, 1, &one) < 0) return -1;
    rc = finish(m, NULL, 5000);
    if (rc == RC_SESSION) {                      /* আগেরটা খোলা রয়ে গেছে: বন্ধ করে নতুন */
        if (send_cmd(m, OP_CLOSE, 0, NULL) < 0 || finish(m, NULL, 5000) < 0) return -1;
        if (send_cmd(m, OP_OPEN, 1, &one) < 0) return -1;
        rc = finish(m, NULL, 5000);
    }
    if (rc < 0) return -1;
    return rc == RC_OK ? 0 : fail_code(m, (unsigned)rc);
}

static int read_devinfo(struct mtp *m)
{
    struct sink s;
    struct rd r;
    char skip[512];
    uint32_t n, i;
    int k;
    memset(&s, 0, sizeof(s));
    if (run(m, OP_DEVINFO, 0, NULL, &s) < 0) { free(s.mem); return -1; }
    r.p = s.mem; r.n = s.n; r.bad = 0;
    take(&r, 8);
    take_str(&r, skip, sizeof(skip));
    take(&r, 2);
    n = (uint32_t)take(&r, 4);
    if (n > r.n / 2) r.bad = 1;
    if (!r.bad && n) {
        m->ops = (uint16_t *)calloc(n, sizeof(m->ops[0]));
        if (!m->ops) { free(s.mem); return fail(m, "out of memory"); }
        for (i = 0; i < n; i++) m->ops[i] = (uint16_t)take(&r, 2);
        m->nops = (int)n;
    }
    for (k = 0; k < 4 && !r.bad; k++) {          /* event, property, capture আর image format */
        n = (uint32_t)take(&r, 4);
        if (n > r.n / 2) { r.bad = 1; break; }
        for (i = 0; i < n; i++) take(&r, 2);
    }
    if (!r.bad) {
        take_str(&r, m->maker, sizeof(m->maker));
        take_str(&r, m->model, sizeof(m->model));
        take_str(&r, m->version, sizeof(m->version));
    }
    free(s.mem);
    return r.bad ? fail(m, "the phone's description is damaged") : 0;
}

struct mtp *mtp_open_io(const struct mtp_io *io, char *err, size_t errlen)
{
    struct mtp *m = (struct mtp *)calloc(1, sizeof(*m));
    if (m) m->buf = (uint8_t *)malloc(IOBUF);
    if (!m || !m->buf) {
        free(m);
        if (io->shut) io->shut(io->ctx);
        snprintf(err, errlen, "out of memory");
        return NULL;
    }
    m->io = *io;
    if (open_session(m) < 0) {
        recover(m, 0);
        if (open_session(m) < 0) goto bad;
    }
    m->session = 1;
    if (read_devinfo(m) < 0) goto bad;
    return m;
bad:
    snprintf(err, errlen, "%s", m->err);
    mtp_close(m);
    return NULL;
}

void mtp_close(struct mtp *m)
{
    if (!m) return;
    if (m->session) {
        if (m->broken) recover(m, m->tx);
        if (send_cmd(m, OP_CLOSE, 0, NULL) == 0) finish(m, NULL, 1000);
    }
    if (m->io.shut) m->io.shut(m->io.ctx);
    free(m->ops);
    free(m->buf);
    free(m);
}

const char *mtp_error(const struct mtp *m) { return m->err; }
const char *mtp_maker(const struct mtp *m) { return m->maker; }
const char *mtp_model(const struct mtp *m) { return m->model; }
const char *mtp_version(const struct mtp *m) { return m->version; }
void mtp_set_progress(struct mtp *m, int (*fn)(void *, uint64_t, uint64_t), void *ctx) { m->prog = fn; m->pctx = ctx; }

/* ---------- storage আর তালিকা ---------- */
static int get_ids(struct mtp *m, unsigned op, int np, const uint32_t *par, uint32_t **ids, uint32_t *n)
{
    struct sink s;
    uint32_t i;
    *ids = NULL;
    *n = 0;
    memset(&s, 0, sizeof(s));
    if (run(m, op, np, par, &s) < 0) { free(s.mem); return -1; }
    if (s.n < 4) { free(s.mem); return 0; }      /* কিছু যন্ত্র খালি তালিকায় কিছুই পাঠায় না */
    *n = g32(s.mem);
    if (*n > (s.n - 4) / 4) { free(s.mem); *n = 0; return fail(m, "the phone's file list is damaged"); }
    *ids = (uint32_t *)malloc(*n ? *n * sizeof(uint32_t) : 1);
    if (!*ids) { free(s.mem); *n = 0; return fail(m, "out of memory"); }
    for (i = 0; i < *n; i++) (*ids)[i] = g32(s.mem + 4 + 4 * (size_t)i);
    free(s.mem);
    return 0;
}

int mtp_storages(struct mtp *m, struct mtp_storage *out, int max)
{
    uint32_t *ids, n, i;
    int k = 0;
    if (get_ids(m, OP_STORAGES, 0, NULL, &ids, &n) < 0) return -1;
    for (i = 0; i < n && k < max; i++) {
        struct sink s;
        struct rd r;
        char label[128];
        if (!(ids[i] & 0xFFFF)) continue;        /* নিচের ১৬ বিট ০ = কার্ড নেই বা লক */
        memset(&s, 0, sizeof(s));
        if (run(m, OP_STOREINFO, 1, &ids[i], &s) < 0) {
            free(s.mem);
            if (m->broken) { free(ids); return -1; }
            continue;
        }
        memset(&out[k], 0, sizeof(out[k]));
        r.p = s.mem; r.n = s.n; r.bad = 0;
        out[k].id = ids[i];
        take(&r, 4);
        out[k].read_only = take(&r, 2) != 0;
        out[k].capacity = take(&r, 8);
        out[k].free_bytes = take(&r, 8);
        take(&r, 4);
        take_str(&r, out[k].name, sizeof(out[k].name));
        take_str(&r, label, sizeof(label));
        if (!out[k].name[0]) snprintf(out[k].name, sizeof(out[k].name), "%s", label[0] ? label : "Storage");
        free(s.mem);
        k++;
    }
    free(ids);
    return k;
}

static int get_obj(struct mtp *m, uint32_t h, struct mtp_obj *o)
{
    struct sink s;
    struct rd r;
    unsigned fmt;
    char t[64];
    memset(&s, 0, sizeof(s));
    memset(o, 0, sizeof(*o));
    if (run(m, OP_OBJINFO, 1, &h, &s) < 0) { free(s.mem); return -1; }
    r.p = s.mem; r.n = s.n; r.bad = 0;
    o->handle = h;
    o->storage = (uint32_t)take(&r, 4);
    fmt = (unsigned)take(&r, 2);
    take(&r, 2);
    o->size = take(&r, 4);
    take(&r, 2);
    take(&r, 8); take(&r, 8); take(&r, 8);       /* ছোট ছবি আর ছবির মাপ (৬ × ৪ বাইট) */
    o->parent = (uint32_t)take(&r, 4);
    take(&r, 2); take(&r, 8);
    take_str(&r, o->name, sizeof(o->name));
    if (r.bad) { free(s.mem); return fail(m, "the phone's file description is damaged"); }
    take_str(&r, t, sizeof(t));
    if (!r.bad) take_str(&r, t, sizeof(t));      /* বদলানোর সময় */
    o->mtime = r.bad ? 0 : parse_time(t);
    free(s.mem);
    o->is_dir = fmt == 0x3001;
    if (o->is_dir) o->size = 0;
    else if (o->size == 0xFFFFFFFFu && supports(m, OP_PROPVALUE)) {   /* ৪ GiB বা বেশি */
        uint32_t par[2];
        par[0] = h; par[1] = 0xDC04;
        memset(&s, 0, sizeof(s));
        if (run(m, OP_PROPVALUE, 2, par, &s) == 0 && s.n >= 8) { r.p = s.mem; r.n = s.n; r.bad = 0; o->size = take(&r, 8); }
        free(s.mem);
        if (m->broken) return -1;
    }
    return 0;
}

int mtp_list(struct mtp *m, uint32_t storage, uint32_t parent, int (*fn)(void *, const struct mtp_obj *), void *ctx)
{
    uint32_t par[3], *ids, n, i;
    int rc = 0;
    struct mtp_obj *o;
    par[0] = storage; par[1] = 0; par[2] = parent;
    if (get_ids(m, OP_HANDLES, 3, par, &ids, &n) < 0) return -1;
    o = (struct mtp_obj *)malloc(sizeof(*o));
    if (!o) { free(ids); return fail(m, "out of memory"); }
    for (i = 0; i < n && !rc; i++) {
        if (get_obj(m, ids[i], o) < 0) {         /* এর মধ্যে মোছা ফাইল: বাদ */
            if (m->broken) rc = -1;
            continue;
        }
        if (parent == MTP_ROOT && o->parent != 0 && o->parent != MTP_ROOT) continue;   /* কেউ কেউ সব ফোল্ডারেরটা দেয় */
        rc = fn(ctx, o);
    }
    free(o);
    free(ids);
    return rc;
}

struct want { const char *name; size_t len; struct mtp_obj *out; int near; };

static int match(void *ctx, const struct mtp_obj *o)
{
    struct want *w = (struct want *)ctx;
    if (strlen(o->name) != w->len) return 0;
    if (!memcmp(o->name, w->name, w->len)) { *w->out = *o; w->near = 1; return 1; }
    if (!w->near && !strncasecmp(o->name, w->name, w->len)) { *w->out = *o; w->near = 1; }
    return 0;
}

int mtp_find(struct mtp *m, const char *path, struct mtp_obj *out)
{
    struct mtp_storage st[MTP_MAX_STORAGE];
    int n = mtp_storages(m, st, MTP_MAX_STORAGE), k = 0;
    if (n < 0) return -1;
    if (n == 0) return fail(m, "the phone shows no files - unlock it and tap Allow");
    if (path[0] >= '1' && path[0] <= '9' && path[1] == ':') {
        k = path[0] - '1';
        path += 2;
        if (k >= n) return fail(m, "the phone has no storage with that number (phone info)");
    }
    memset(out, 0, sizeof(*out));
    out->storage = st[k].id;
    out->handle = MTP_ROOT;
    out->is_dir = 1;
    for (;;) {
        struct want w;
        struct mtp_obj got;
        uint32_t storage = out->storage;
        int r;
        while (*path == '/') path++;
        if (!*path) return 0;
        if (!out->is_dir) return fail(m, "not a folder on the phone");
        w.name = path;
        w.len = strcspn(path, "/");
        w.out = &got;
        w.near = 0;
        r = mtp_list(m, storage, out->handle, match, &w);
        if (r < 0) return -1;
        if (!w.near) return fail(m, "no such file or folder on the phone");
        *out = got;
        out->storage = storage;
        path += w.len;
    }
}

/* ---------- কপি ---------- */
int mtp_get(struct mtp *m, const struct mtp_obj *o, int fd)
{
    struct sink s;
    int big = o->size > 0xFFFFFFFFull;
    unsigned op = big ? OP_PARTIAL64 : OP_PARTIAL;
    if (o->is_dir) return fail(m, "this is a folder");
    memset(&s, 0, sizeof(s));
    s.fd = fd;
    s.use_fd = 1;
    if (m->prog && m->prog(m->pctx, 0, o->size)) return fail(m, "stopped");
    if (!supports(m, op)) {                      /* পুরোটা এক দফায় — থামানো যায় না */
        if (run(m, OP_GET, 1, &o->handle, &s) < 0) return -1;
    } else while (s.total < o->size) {
        uint32_t par[4];
        uint64_t left = o->size - s.total, was = s.total;
        uint32_t want = left > PIECE ? PIECE : (uint32_t)left;
        int np = 0;
        par[np++] = o->handle;
        par[np++] = (uint32_t)s.total;
        if (big) par[np++] = (uint32_t)(s.total >> 32);
        par[np++] = want;
        if (run(m, op, np, par, &s) < 0) return -1;
        if (s.werr) break;
        if (s.total == was || s.total - was > want) return fail(m, "the phone sent the wrong amount of data");
        if (m->prog && m->prog(m->pctx, s.total, o->size)) return fail(m, "stopped");
    }
    if (s.werr) { snprintf(m->err, sizeof(m->err), "cannot write: %s", strerror(s.werr)); return -1; }
    if (o->size < 0xFFFFFFFFull && s.total != o->size) return fail(m, "the phone sent the wrong amount of data");
    if (m->prog) m->prog(m->pctx, s.total, s.total);
    return 0;
}

/* ---------- ধাপ ৪১ম: থাম্বনেইল ---------- */
int mtp_ok(const struct mtp *m) { return !m->broken; }
void mtp_names_checked(struct mtp *m, int on) { m->nocheck = on; }

int mtp_get_start(struct mtp *m, const struct mtp_obj *o, uint32_t n, int fd)
{
    struct sink s;
    uint32_t par[3];
    if (o->is_dir) return fail(m, "this is a folder");
    if (!supports(m, OP_PARTIAL)) return fail_code(m, 0x2005);
    memset(&s, 0, sizeof(s));
    s.fd = fd;
    s.use_fd = 1;
    par[0] = o->handle; par[1] = 0; par[2] = o->size < n ? (uint32_t)o->size : n;
    if (run(m, OP_PARTIAL, 3, par, &s) < 0) return -1;
    if (s.werr) { snprintf(m->err, sizeof(m->err), "cannot write: %s", strerror(s.werr)); return -1; }
    return 0;
}

int mtp_get_thumb(struct mtp *m, uint32_t handle, int fd)
{
    struct sink s;
    if (!supports(m, OP_THUMB)) return fail_code(m, 0x2005);
    memset(&s, 0, sizeof(s));
    s.fd = fd;
    s.use_fd = 1;
    if (run(m, OP_THUMB, 1, &handle, &s) < 0) return -1;
    if (s.werr) { snprintf(m->err, sizeof(m->err), "cannot write: %s", strerror(s.werr)); return -1; }
    return s.total ? 0 : fail(m, "no small picture");
}

static int same(void *ctx, const struct mtp_obj *o) { return !strcasecmp((const char *)ctx, o->name); }

int mtp_put(struct mtp *m, uint32_t storage, uint32_t parent, const char *name, int fd, uint64_t size, time_t mtime)
{
    uint8_t info[12 + 52 + 3 * 512], *b = m->buf;
    uint32_t par[2], h;
    uint64_t done = 0;
    size_t n = 64, k;
    char when[32] = "";
    struct tm *tm;
    int rc, stop = 0, first = 1, i;
    struct mtp_storage st[MTP_MAX_STORAGE];
    if (m->broken) return -1;
    if (!supports(m, OP_SENDINFO) || !supports(m, OP_SEND)) return fail(m, "this device does not take files");
    rc = mtp_storages(m, st, MTP_MAX_STORAGE);
    if (rc < 0) return -1;
    for (i = 0; i < rc; i++) if (st[i].id == storage) {
        if (st[i].read_only) return fail_code(m, 0x200E);
        if (st[i].free_bytes < size) return fail_code(m, 0x200C);
    }
    rc = m->nocheck ? 0 : mtp_list(m, storage, parent, same, (void *)name);
    if (rc < 0) return -1;
    if (rc) return fail(m, "a file with this name is already on the phone");

    /* ১) বিবরণ */
    memset(info, 0, sizeof(info));
    p32(info + 12, storage);
    p16(info + 16, 0x3000);                      /* ধরন: ফোন নিজে নাম দেখে ঠিক করে */
    p32(info + 20, size > 0xFFFFFFFEull ? 0xFFFFFFFFu : (uint32_t)size);
    p32(info + 12 + 38, parent == MTP_ROOT ? 0 : parent);
    k = put_str(info + n, name);
    if (!k) return fail(m, "the name is too long for the phone or is not UTF-8");
    n += k;
    if (mtime > 0 && (tm = localtime(&mtime)) != NULL) strftime(when, sizeof(when), "%Y%m%dT%H%M%S", tm);
    n += put_str(info + n, when);
    n += put_str(info + n, when);
    n += put_str(info + n, "");
    par[0] = storage; par[1] = parent;
    if (send_cmd(m, OP_SENDINFO, 2, par) < 0) return -1;
    p32(info, (uint32_t)n);
    p16(info + 4, T_DATA);
    p16(info + 6, OP_SENDINFO);
    p32(info + 8, m->tx);
    if (m->io.wr(m->io.ctx, info, n, 1) < 0) return fail_send(m);
    rc = finish(m, NULL, 0);
    if (rc < 0) return -1;
    if (rc != RC_OK) return fail_code(m, (unsigned)rc);
    h = m->resp[2];

    /* ২) ডেটা */
    if (send_cmd(m, OP_SEND, 0, NULL) < 0) return -1;
    p32(b, size > 0xFFFFFFFFull - 12 ? 0xFFFFFFFFu : (uint32_t)(size + 12));
    p16(b + 4, T_DATA);
    p16(b + 6, OP_SEND);
    p32(b + 8, m->tx);
    do {
        size_t at = first ? 12 : 0, want = IOBUF - at;
        if (want > size - done) want = (size_t)(size - done);
        for (k = 0; k < want;) {
            ssize_t r = read(fd, b + at + k, want - k);
            if (r < 0 && errno == EINTR) continue;
            if (r <= 0) { stop = 2; break; }     /* পড়া গেল না, বা ফাইল ছোট হয়ে গেছে */
            k += (size_t)r;
        }
        if (stop) break;
        if (m->io.wr(m->io.ctx, b, at + want, done + want == size) < 0) {
            if (errno == EINTR) { stop = 1; break; }
            return fail_send(m);
        }
        done += want;
        first = 0;
        if (done < size && m->prog && m->prog(m->pctx, done, size)) stop = 1;
    } while (done < size && !stop);
    if (stop) {                                  /* মাঝপথে: বাতিল, আর নিজের আধা ফাইলটা ফোনে না রাখা */
        recover(m, m->tx);
        if (h && run(m, OP_DELETE, 1, &h, NULL) < 0 && mtp_list(m, storage, parent, same, (void *)name) == 1)
            return fail(m, "stopped - an incomplete file with this name is left on the phone");
        return fail(m, stop == 1 ? "stopped" : "cannot read the file");
    }
    rc = finish(m, NULL, 0);
    if (rc < 0) return -1;
    if (rc != RC_OK) return fail_code(m, (unsigned)rc);
    if (m->prog) m->prog(m->pctx, size, size);
    return 0;
}

void mtp_safe_name(const char *name, char *out, size_t n)
{
    size_t i, k = strlen(name);
    const char *ext = strrchr(name, '.');
    size_t el = ext && ext != name ? strlen(ext) : 0;
    if (n > 256) n = 256;
    if (k >= n) {                                /* লম্বা: মাঝখান কাটা, extension থাকে; UTF-8 অক্ষর ভাঙা নয় */
        if (el > 16) el = 0;
        k = n - 1 - el;
        while (k && ((unsigned char)name[k] & 0xC0) == 0x80) k--;
        memcpy(out, name, k);
        memcpy(out + k, name + strlen(name) - el, el);
        k += el;
    } else memcpy(out, name, k);
    out[k] = '\0';
    for (i = 0; i < k; i++) if (out[i] == '/' || (unsigned char)out[i] < 32 || out[i] == 127) out[i] = '_';
    if (!out[0] || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, n, "_");
}

/* ---------- /dev/mtp0 ---------- */
struct dev { int fd, lock; };

static long dev_rd(void *c, void *buf, size_t n, int ms) { return pread(((struct dev *)c)->fd, buf, n, ms); }

static long dev_wr(void *c, const void *buf, size_t n, int last) { return pwrite(((struct dev *)c)->fd, buf, n, last ? 1 : 0); }

static int dev_cancel(void *c, uint32_t tx)
{
    struct dev *d = (struct dev *)c;
    uint8_t b[6], st[4];
    int i;
    p16(b, 0x4001);
    p32(b + 2, tx);
    if (pwrite(d->fd, b, 6, 0x100) < 0) {
        pwrite(d->fd, b, 1, 2);                  /* বোঝে না: ডেটা আগেই শেষ (শূন্য packet) */
        return -1;
    }
    for (i = 0; i < 40; i++) {                   /* ফোন তৈরি হওয়া পর্যন্ত (সর্বোচ্চ ২ s) */
        if (pread(d->fd, st, 4, 0x20001) < 4 || (st[2] | st[3] << 8) != 0x2019) break;
        usleep(50000);
    }
    return 0;
}

static void dev_shut(void *c)
{
    struct dev *d = (struct dev *)c;
    close(d->fd);
    close(d->lock);                              /* flock ছাড়ে */
    free(d);
}

struct mtp *mtp_open(char *err, size_t errlen)
{
    struct mtp_io io;
    struct dev *d = (struct dev *)malloc(sizeof(*d));
    int i, r = -1, w;
    if (!d) { snprintf(err, errlen, "out of memory"); return NULL; }
    d->fd = open("/dev/mtp0", O_RDWR);
    if (d->fd < 0) {
        snprintf(err, errlen, "no phone found - plug it in with a USB cable, unlock it and choose \"File transfer\"");
        free(d);
        return NULL;
    }
    d->lock = open("/tmp/.rozmtp.lock", O_RDWR | O_CREAT, 0666);
    for (i = 0; d->lock >= 0 && (r = flock(d->lock, LOCK_EX | LOCK_NB)) < 0 && i < 15; i++) {   /* ধাপ ৪১ম */
        if (!i && (w = open(MTP_WANT, O_WRONLY | O_CREAT, 0666)) >= 0) close(w);
        usleep(200000);
    }
    if (i) unlink(MTP_WANT);
    if (d->lock < 0 || r < 0) {
        snprintf(err, errlen, "another program is using the phone");
        close(d->fd);
        if (d->lock >= 0) close(d->lock);
        free(d);
        return NULL;
    }
    io.ctx = d;
    io.rd = dev_rd;
    io.wr = dev_wr;
    io.cancel = dev_cancel;
    io.shut = dev_shut;
    return mtp_open_io(&io, err, errlen);
}

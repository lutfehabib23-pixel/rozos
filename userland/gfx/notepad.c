/* rozOS — Notepad (ধাপ ২৮ঘ-১): ট্যাবসহ লেখার এডিটর, খুব বড় ফাইলও (২ GB পর্যন্ত লক্ষ্য)
 *
 *   notepad [FILE...]      প্রতিটা ফাইল আলাদা ট্যাবে (না থাকলে নতুন নামে খালি)
 *
 * কীভাবে বড় ফাইল সামলায়:
 *   - Piece table: লেখা = টুকরোর তালিকা — "মূল ফাইলের এই অংশ" বা "যোগ-বাফারের এই অংশ"।
 *     মূল ফাইল ডিস্কেই থাকে (শুধু পড়া); লেখা/মোছা = তালিকা বদল — ২ GB-তেও সাথে সাথে।
 *   - Block cache: ফাইলের ৬৪ KB টুকরো pread দিয়ে, মোট ৮ MB (LRU) — যা দেখা যায় তা-ই পড়া।
 *   - লাইন গোনা পেছনে: প্রতি ৬৪ KB ব্লকে কয়টা '\n' — খোলার সাথে সাথে প্রথম পাতা, বাকিটা
 *     ফ্রেমে ফ্রেমে গোনা ("Counting lines 43%")। তারপর লাইন নম্বর আর দ্রুত লাফ।
 *   - পর্দার সারি: '\n' পর্যন্ত, তবে এক সারি সর্বোচ্চ ৬৪ KB (মিনিফাই করা বিশাল লাইনেও আটকায় না)।
 *   - ছোট ফাইল (< ১৬ MB) পুরোটা মেমোরিতে নেওয়া হয় — Save-এর পরেও Undo থাকে।
 *     বড় ফাইলে Save-এর পরে ফাইল আবার খোলা হয় (Undo-র ইতিহাস নতুন করে শুরু)।
 *   - Save নিরাপদ: NAME.rozsave~-এ লিখে fsync, তারপর আসল নামে rename।
 * Undo/Redo: টুকরোর তালিকার ছবি (snapshot) — টানা টাইপ এক ধাপ।
 * লাইনের শেষ: Windows (CRLF) বা Unix (LF) — যা ছিল তাই থাকে; UTF-8 BOM থাকলে রাখে।
 * পরে (২৮ঘ-২): Find/Replace, Go to, Word wrap, Zoom, Font, encoding, আগের ট্যাব ফেরা, বাংলা। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#ifndef NOTEPAD_TEST
#include <rozgfx.h>
#include <rozui.h>
#else
long gfx_ticks_ms(void);
#endif

#define BLK        65536u               /* cache/index ব্লক */
#define CACHE_N    128                  /* ৮ MB */
#define ROWMAX     65536                /* এক পর্দা-সারিতে সর্বোচ্চ বাইট */
#define SMALL_MAX  (16u * 1024 * 1024)  /* এর ছোট ফাইল পুরোটা মেমোরিতে */
#define MAXTAB     32
#define TABW       8
#define TAB_H      28
#define STATUS_H   24
#define UNDO_MAX   400

/* ======================= ইঞ্জিন ======================= */

typedef struct { unsigned char src; uint64_t off, len; int64_t nl; } piece;   /* src 0 ফাইল, 1 যোগ-বাফার */
typedef struct { piece *pc; int npc; uint64_t len, cur; unsigned id; } snap;

typedef struct doc {
    char path[512];
    int fd;                     /* -1 = ফাইল থেকে কিছু নেই (সব যোগ-বাফারে) */
    uint64_t fsize, fbase;      /* fbase: BOM বাদ দিয়ে শুরু */
    piece *pc;
    int npc, pcap;
    char *add;
    uint64_t alen, acap, len;
    /* লাইন-সূচি (ফাইলের জন্য): nlpre[i] = ব্লক i-এর আগে কয়টা '\n' */
    uint64_t *nlpre;
    uint32_t nblk;
    uint64_t idx_pos;
    int indexed;
    /* undo */
    snap *us, *rs;
    int nus, nrs;
    unsigned id, saved_id, next_id;
    int group;                  /* ১ = টাইপের ধারায় (নতুন snapshot নয়) */
    long last_ms;
    int crlf, bom, readonly;
    /* দেখা */
    uint64_t cur, anc, top;
    int want_col, hcol;
    char title[80];
} doc;

static unsigned next_doc_id = 1;

/* ---------- block cache ---------- */
static struct { const doc *d; uint32_t blk; uint32_t n; unsigned long use; char *data; } cache[CACHE_N];
static unsigned long cache_clock;

static void cache_drop(const doc *d)
{
    int i;
    for (i = 0; i < CACHE_N; i++) if (cache[i].d == d) cache[i].d = NULL;
}

static const char *file_block(doc *d, uint32_t blk, uint32_t *n)
{
    int i, victim = 0;
    for (i = 0; i < CACHE_N; i++) {
        if (cache[i].d == d && cache[i].blk == blk) { cache[i].use = ++cache_clock; *n = cache[i].n; return cache[i].data; }
        if (!cache[i].d || cache[i].use < cache[victim].use) victim = i;
        if (!cache[i].d) { victim = i; break; }
    }
    if (!cache[victim].data && !(cache[victim].data = (char *)malloc(BLK))) { *n = 0; return NULL; }
    {
        ssize_t r = pread(d->fd, cache[victim].data, BLK, (off_t)blk * BLK);
        if (r < 0) r = 0;
        cache[victim].d = d;
        cache[victim].blk = blk;
        cache[victim].n = (uint32_t)r;
        cache[victim].use = ++cache_clock;
        *n = (uint32_t)r;
    }
    return cache[victim].data;
}

/* ফাইলের [off, off+n) → buf (cache দিয়ে) */
static void file_read(doc *d, uint64_t off, char *buf, uint64_t n)
{
    while (n) {
        uint32_t bn, o = (uint32_t)(off % BLK), take;
        const char *b = file_block(d, (uint32_t)(off / BLK), &bn);
        if (!b || o >= bn) { memset(buf, 0, (size_t)n); return; }
        take = bn - o;
        if (take > n) take = (uint32_t)n;
        memcpy(buf, b + o, take);
        buf += take; off += take; n -= take;
    }
}

static int64_t count_nl_mem(const char *p, uint64_t n)
{
    int64_t c = 0;
    const char *e = p + n;
    while (p < e && (p = (const char *)memchr(p, '\n', (size_t)(e - p))) != NULL) { c++; p++; }
    return c;
}

/* ফাইলের [a,b)-তে কয়টা '\n' (সূচি থাকলে দ্রুত; নইলে -1) */
static int64_t file_nl(doc *d, uint64_t a, uint64_t b)
{
    uint32_t ba, bb;
    int64_t c = 0;
    if (a >= b) return 0;
    if (!d->indexed) return -1;
    ba = (uint32_t)(a / BLK);
    bb = (uint32_t)((b - 1) / BLK);
    if (ba == bb) {
        uint32_t n;
        const char *blk = file_block(d, ba, &n);
        uint32_t s = (uint32_t)(a % BLK), e = (uint32_t)((b - 1) % BLK) + 1;
        return blk && e <= n ? count_nl_mem(blk + s, e - s) : 0;
    }
    {
        uint32_t n;
        const char *blk = file_block(d, ba, &n);
        if (blk && a % BLK < n) c += count_nl_mem(blk + a % BLK, n - a % BLK);
        c += (int64_t)(d->nlpre[bb] - d->nlpre[ba + 1]);
        blk = file_block(d, bb, &n);
        if (blk) c += count_nl_mem(blk, ((b - 1) % BLK) + 1 <= n ? ((b - 1) % BLK) + 1 : n);
    }
    return c;
}

static int64_t piece_nl_range(doc *d, unsigned char src, uint64_t off, uint64_t len)
{
    if (src) return count_nl_mem(d->add + off, len);
    return file_nl(d, off, off + len);
}

/* পেছনে লাইন গোনা — বাজেট ms পর্যন্ত; শেষ হলে 1 */
static int index_step(doc *d, long budget_ms)
{
    static char *buf;
    long t0 = gfx_ticks_ms();
    if (d->indexed || d->fd < 0) return 1;
    if (!buf && !(buf = (char *)malloc(1u << 20))) return 0;
    if (!d->nlpre) {
        d->nblk = (uint32_t)((d->fsize + BLK - 1) / BLK);
        d->nlpre = (uint64_t *)calloc((size_t)d->nblk + 2, sizeof(uint64_t));
        if (!d->nlpre) return 0;
        d->idx_pos = 0;
    }
    while (d->idx_pos < d->fsize && gfx_ticks_ms() - t0 < budget_ms) {
        ssize_t r = pread(d->fd, buf, 1u << 20, (off_t)d->idx_pos);
        uint64_t o;
        if (r <= 0) break;
        for (o = 0; o < (uint64_t)r; o += BLK) {
            uint32_t blk = (uint32_t)((d->idx_pos + o) / BLK);
            uint64_t n = (uint64_t)r - o < BLK ? (uint64_t)r - o : BLK;
            d->nlpre[blk + 1] = d->nlpre[blk] + (uint64_t)count_nl_mem(buf + o, n);
        }
        d->idx_pos += (uint64_t)r;
    }
    if (d->idx_pos >= d->fsize) {
        int i;
        d->indexed = 1;
        for (i = 0; i < d->npc; i++)
            if (d->pc[i].nl < 0) d->pc[i].nl = piece_nl_range(d, d->pc[i].src, d->pc[i].off, d->pc[i].len);
        return 1;
    }
    return 0;
}

/* ---------- piece table ---------- */
static int pc_reserve(doc *d, int n)
{
    if (d->npc + n <= d->pcap) return 0;
    {
        int nc = (d->npc + n) * 2 + 16;
        piece *np = (piece *)realloc(d->pc, (size_t)nc * sizeof(piece));
        if (!np) return -1;
        d->pc = np;
        d->pcap = nc;
    }
    return 0;
}

static int add_append(doc *d, const char *s, uint64_t n)
{
    if (d->alen + n > d->acap) {
        uint64_t nc = (d->alen + n) * 2 + 4096;
        char *na = (char *)realloc(d->add, (size_t)nc);
        if (!na) return -1;
        d->add = na;
        d->acap = nc;
    }
    memcpy(d->add + d->alen, s, (size_t)n);
    d->alen += n;
    return 0;
}

/* off কোন টুকরোয়: ফেরত টুকরোর সূচি, *in = টুকরোর ভেতরে কত (off == len হলে npc, 0) */
static int pc_find(doc *d, uint64_t off, uint64_t *in)
{
    int i;
    uint64_t a = 0;
    for (i = 0; i < d->npc; i++) {
        if (off < a + d->pc[i].len) { *in = off - a; return i; }
        a += d->pc[i].len;
    }
    *in = 0;
    return d->npc;
}

/* off-এ টুকরো ভাঙা — ফেরত: যে সূচি থেকে off শুরু */
static int pc_split(doc *d, uint64_t off)
{
    uint64_t in;
    int i = pc_find(d, off, &in);
    piece L, R;
    if (i >= d->npc || in == 0) return i;
    if (pc_reserve(d, 1) < 0) return -1;
    L = d->pc[i];
    R = L;
    L.len = in;
    R.off += in;
    R.len -= in;
    if (L.nl == 0) R.nl = 0;
    else {
        int64_t ln = piece_nl_range(d, L.src, L.off, L.len);
        if (ln >= 0) {
            R.nl = d->pc[i].nl >= 0 ? d->pc[i].nl - ln : piece_nl_range(d, R.src, R.off, R.len);
            L.nl = ln;
        } else L.nl = R.nl = -1;               /* সূচি তৈরি হলে পরে গোনা হবে */
    }
    memmove(&d->pc[i + 2], &d->pc[i + 1], (size_t)(d->npc - i - 1) * sizeof(piece));
    d->pc[i] = L;
    d->pc[i + 1] = R;
    d->npc++;
    return i + 1;
}

/* [off, off+n) → buf; ফেরত কপি করা বাইট */
static uint64_t doc_read(doc *d, uint64_t off, char *buf, uint64_t n)
{
    uint64_t in, done = 0;
    int i;
    if (off >= d->len) return 0;
    if (off + n > d->len) n = d->len - off;
    i = pc_find(d, off, &in);
    while (done < n && i < d->npc) {
        piece *p = &d->pc[i];
        uint64_t take = p->len - in;
        if (take > n - done) take = n - done;
        if (p->src) memcpy(buf + done, d->add + p->off + in, (size_t)take);
        else file_read(d, p->off + in, buf + done, take);
        done += take;
        in = 0;
        i++;
    }
    return done;
}

static int doc_byte(doc *d, uint64_t off)
{
    char c;
    return doc_read(d, off, &c, 1) == 1 ? (unsigned char)c : -1;
}

/* ---------- undo ---------- */
static void snap_free(snap *s) { free(s->pc); s->pc = NULL; }

static int snap_take(doc *d, snap *s)
{
    s->pc = (piece *)malloc((size_t)(d->npc ? d->npc : 1) * sizeof(piece));
    if (!s->pc) return -1;
    memcpy(s->pc, d->pc, (size_t)d->npc * sizeof(piece));
    s->npc = d->npc;
    s->len = d->len;
    s->cur = d->cur;
    s->id = d->id;
    return 0;
}

static void snap_apply(doc *d, snap *s)
{
    if (pc_reserve(d, s->npc - d->npc > 0 ? s->npc - d->npc : 0) < 0) return;
    memcpy(d->pc, s->pc, (size_t)s->npc * sizeof(piece));
    d->npc = s->npc;
    d->len = s->len;
    d->cur = d->anc = s->cur > d->len ? d->len : s->cur;
    d->id = s->id;
    if (d->indexed) {                             /* সূচির আগের snapshot-এ nl অজানা থাকতে পারে */
        int i;
        for (i = 0; i < d->npc; i++)
            if (d->pc[i].nl < 0) d->pc[i].nl = piece_nl_range(d, d->pc[i].src, d->pc[i].off, d->pc[i].len);
    }
}

static void redo_clear(doc *d)
{
    while (d->nrs) snap_free(&d->rs[--d->nrs]);
}

/* একটা বদলের আগে: typing = টানা টাইপ (এক ধাপে জোড়া) */
static void undo_point(doc *d, int typing)
{
    long now = gfx_ticks_ms();
    if (typing && d->group && now - d->last_ms < 1500) { d->last_ms = now; return; }
    if (!d->us) d->us = (snap *)calloc(UNDO_MAX, sizeof(snap));
    if (!d->rs) d->rs = (snap *)calloc(UNDO_MAX, sizeof(snap));
    if (!d->us || !d->rs) return;
    if (d->nus == UNDO_MAX) { snap_free(&d->us[0]); memmove(d->us, d->us + 1, (UNDO_MAX - 1) * sizeof(snap)); d->nus--; }
    if (snap_take(d, &d->us[d->nus]) == 0) d->nus++;
    redo_clear(d);
    d->group = typing;
    d->last_ms = now;
    d->id = ++d->next_id;
}

static void do_undo(doc *d, int redo)
{
    snap *from = redo ? d->rs : d->us, *to = redo ? d->us : d->rs;
    int *nf = redo ? &d->nrs : &d->nus, *nt = redo ? &d->nus : &d->nrs;
    if (!from || !*nf || !to) return;
    if (*nt == UNDO_MAX) { snap_free(&to[0]); memmove(to, to + 1, (UNDO_MAX - 1) * sizeof(snap)); (*nt)--; }
    if (snap_take(d, &to[*nt]) == 0) (*nt)++;
    (*nf)--;
    snap_apply(d, &from[*nf]);
    snap_free(&from[*nf]);
    d->group = 0;
}

/* ---------- বদল ---------- */
static int doc_insert(doc *d, uint64_t off, const char *s, uint64_t n)
{
    int i;
    uint64_t aoff = d->alen;
    if (!n) return 0;
    if (add_append(d, s, n) < 0) return -1;
    i = pc_split(d, off);
    if (i < 0) return -1;
    /* টানা টাইপ: আগের টুকরো যোগ-বাফারের শেষেই থামলে সেটাই বাড়ানো */
    if (i > 0 && d->pc[i - 1].src == 1 && d->pc[i - 1].off + d->pc[i - 1].len == aoff) {
        d->pc[i - 1].len += n;
        d->pc[i - 1].nl += count_nl_mem(s, n);
    } else {
        piece p;
        if (pc_reserve(d, 1) < 0) return -1;
        p.src = 1; p.off = aoff; p.len = n; p.nl = count_nl_mem(s, n);
        memmove(&d->pc[i + 1], &d->pc[i], (size_t)(d->npc - i) * sizeof(piece));
        d->pc[i] = p;
        d->npc++;
    }
    d->len += n;
    return 0;
}

static void doc_delete(doc *d, uint64_t off, uint64_t n)
{
    int a, b;
    if (off >= d->len || !n) return;
    if (off + n > d->len) n = d->len - off;
    a = pc_split(d, off);
    b = pc_split(d, off + n);
    if (a < 0 || b < 0 || b < a) return;
    memmove(&d->pc[a], &d->pc[b], (size_t)(d->npc - b) * sizeof(piece));
    d->npc -= b - a;
    d->len -= n;
}

/* ---------- খোঁজা: আগের/পরের '\n' ---------- */
/* off-এর আগে শেষ '\n'-এর অবস্থান; না থাকলে -1; অজানা (সূচি নেই, খুব দূরে) -2 */
static int64_t prev_nl(doc *d, uint64_t off)
{
    uint64_t in, seg, start, scanned = 0;
    int i;
    if (!off) return -1;
    i = pc_find(d, off - 1, &in);
    if (i >= d->npc) return -1;
    seg = in + 1;                                 /* টুকরো i-এর [0, seg) দেখা বাকি */
    start = off - seg;                            /* টুকরো i দলিলের কোথায় শুরু */
    for (;;) {
        piece *p = &d->pc[i];
        if (p->nl != 0) {
            if (p->src) {
                const char *b = d->add + p->off, *q = b + seg;
                while (q > b) { q--; if (*q == '\n') return (int64_t)(start + (uint64_t)(q - b)); }
            } else {
                uint64_t a = p->off, e = p->off + seg;   /* ফাইলের [a, e) পেছন থেকে */
                while (e > a) {
                    uint32_t blk = (uint32_t)((e - 1) / BLK), bn;
                    uint64_t bs = (uint64_t)blk * BLK, s0 = bs > a ? bs : a, k;
                    const char *b;
                    if (d->indexed && d->nlpre[blk + 1] == d->nlpre[blk]) { e = s0; continue; }   /* '\n' নেই */
                    b = file_block(d, blk, &bn);
                    if (!b) return -2;
                    for (k = e; k > s0; k--)
                        if (k - 1 - bs < bn && b[k - 1 - bs] == '\n') return (int64_t)(start + (k - 1 - p->off));
                    scanned += e - s0;
                    if (!d->indexed && scanned > 8u * 1024 * 1024) return -2;
                    e = s0;
                }
            }
        }
        if (--i < 0) return -1;
        seg = d->pc[i].len;
        start -= seg;
    }
}

static int is_cont(int c) { return c >= 0x80 && c < 0xC0; }

/* off-কে অক্ষরের শুরুতে (UTF-8-এর মাঝে নয়) */
static uint64_t char_align(doc *d, uint64_t off)
{
    int k;
    for (k = 0; k < 3 && off < d->len && is_cont(doc_byte(d, off)); k++) off++;
    return off;
}

/* যে পর্দা-সারিতে off — তার শুরু */
static uint64_t row_start(doc *d, uint64_t off)
{
    int64_t nl = prev_nl(d, off);
    uint64_t ls;
    if (nl == -2) ls = off > ROWMAX ? off - ROWMAX : 0;
    else ls = (uint64_t)(nl + 1);
    if (off - ls >= ROWMAX) {
        uint64_t rs = ls;
        while (off - rs >= ROWMAX) {
            uint64_t nx = char_align(d, rs + ROWMAX);
            if (nx > off) break;
            rs = nx;
        }
        return rs;
    }
    return ls;
}

/* সারি: [rs, *end) দেখার লেখা (\r\n বাদ), ফেরত পরের সারির শুরু; শেষ সারি হলে *last = 1 */
static uint64_t row_next(doc *d, uint64_t rs, uint64_t *end, int *last)
{
    static char buf[4096];
    uint64_t o = rs;
    *last = 0;
    while (o < d->len && o - rs < ROWMAX) {
        uint64_t n = doc_read(d, o, buf, sizeof(buf));
        char *q;
        if (o + n - rs > ROWMAX) n = rs + ROWMAX - o;
        q = (char *)memchr(buf, '\n', (size_t)n);
        if (q) {
            uint64_t nlp = o + (uint64_t)(q - buf);
            *end = nlp;
            if (nlp > rs && doc_byte(d, nlp - 1) == '\r') (*end)--;
            return nlp + 1;
        }
        o += n;
    }
    if (o >= d->len) { *end = d->len; *last = 1; return d->len; }
    *end = char_align(d, rs + ROWMAX);
    return *end;
}

/* ---------- লাইন নম্বর ---------- */
static int64_t nl_before(doc *d, uint64_t off)
{
    uint64_t a = 0;
    int64_t c = 0;
    int i;
    for (i = 0; i < d->npc && a < off; i++) {
        piece *p = &d->pc[i];
        if (a + p->len <= off) {
            if (p->nl < 0) return -1;
            c += p->nl;
        } else {
            int64_t x = piece_nl_range(d, p->src, p->off, off - a);
            if (x < 0) return -1;
            c += x;
        }
        a += p->len;
    }
    return c;
}

static int64_t total_lines(doc *d)
{
    int64_t c = 0;
    int i;
    for (i = 0; i < d->npc; i++) { if (d->pc[i].nl < 0) return -1; c += d->pc[i].nl; }
    return c + 1;
}

/* ---------- খোলা ---------- */
static void doc_free(doc *d)
{
    int i;
    cache_drop(d);
    if (d->fd >= 0) close(d->fd);
    free(d->pc); free(d->add); free(d->nlpre);
    for (i = 0; i < d->nus; i++) snap_free(&d->us[i]);
    for (i = 0; i < d->nrs; i++) snap_free(&d->rs[i]);
    free(d->us); free(d->rs);
    free(d);
}

static void set_title(doc *d)
{
    const char *b = d->path[0] ? strrchr(d->path, '/') : NULL;
    snprintf(d->title, sizeof(d->title), "%s", d->path[0] ? (b ? b + 1 : d->path) : "Untitled");
}

/* ফাইল খোলা (path না থাকলে খালি দলিল ওই নামে); err-এ কারণ */
static doc *doc_open(const char *path, char *err, size_t errn)
{
    doc *d = (doc *)calloc(1, sizeof(doc));
    struct stat st;
    char head[65536];
    ssize_t hn = 0;
    if (!d) return NULL;
    d->fd = -1;
    d->id = d->saved_id = 0;
    (void)next_doc_id;
    if (path) snprintf(d->path, sizeof(d->path), "%s", path);
    set_title(d);
    d->indexed = 1;
    if (!path || stat(path, &st) < 0) return d;           /* নতুন */
    if (S_ISDIR(st.st_mode)) { snprintf(err, errn, "%s is a folder", path); free(d); return NULL; }
    d->fd = open(path, O_RDONLY);
    if (d->fd < 0) { snprintf(err, errn, "Cannot open %s:\n%s", path, strerror(errno)); free(d); return NULL; }
    d->fsize = (uint64_t)st.st_size;
    hn = pread(d->fd, head, sizeof(head), 0);
    if (hn < 0) hn = 0;
    if (hn >= 3 && (unsigned char)head[0] == 0xEF && (unsigned char)head[1] == 0xBB && (unsigned char)head[2] == 0xBF) {
        d->bom = 1;
        d->fbase = 3;
    }
    {
        char *q = (char *)memchr(head, '\n', (size_t)hn);
        d->crlf = q && q > head && q[-1] == '\r';
    }
    d->readonly = access(path, W_OK) != 0;
    if (d->fsize - d->fbase < SMALL_MAX) {               /* ছোট: পুরোটা মেমোরিতে */
        uint64_t n = d->fsize - d->fbase;
        char *b = (char *)malloc((size_t)n + 1);
        if (!b) { snprintf(err, errn, "Not enough memory"); close(d->fd); free(d); return NULL; }
        if (pread(d->fd, b, (size_t)n, (off_t)d->fbase) != (ssize_t)n) {
            snprintf(err, errn, "Cannot read %s:\n%s", path, strerror(errno));
            free(b); close(d->fd); free(d); return NULL;
        }
        close(d->fd);
        d->fd = -1;
        d->add = b; d->alen = d->acap = n;
        if (n) {
            pc_reserve(d, 1);
            d->pc[0].src = 1; d->pc[0].off = 0; d->pc[0].len = n; d->pc[0].nl = count_nl_mem(b, n);
            d->npc = 1;
        }
        d->len = n;
        return d;
    }
    d->indexed = 0;                                      /* বড়: ফাইল থেকেই, সূচি পেছনে */
    pc_reserve(d, 1);
    d->pc[0].src = 0; d->pc[0].off = d->fbase; d->pc[0].len = d->fsize - d->fbase; d->pc[0].nl = -1;
    d->npc = 1;
    d->len = d->fsize - d->fbase;
    return d;
}

/* নিরাপদ Save: tmp-এ লিখে rename; progress(pct) মাঝে মাঝে ডাকা হয় */
static int doc_save(doc *d, const char *path, void (*progress)(int), char *err, size_t errn)
{
    char tmp[600];
    static char buf[1 << 20];
    uint64_t o = 0;
    int fd;
    snprintf(tmp, sizeof(tmp), "%s.rozsave~", path);
    fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { snprintf(err, errn, "Cannot write %s:\n%s", path, strerror(errno)); return -1; }
    if (d->bom && write(fd, "\xEF\xBB\xBF", 3) != 3) goto fail;
    while (o < d->len) {
        uint64_t n = doc_read(d, o, buf, sizeof(buf)), w = 0;
        while (w < n) {
            ssize_t r = write(fd, buf + w, (size_t)(n - w));
            if (r <= 0) goto fail;
            w += (uint64_t)r;
        }
        o += n;
        if (progress && d->len > (8u << 20)) progress((int)(o * 100 / d->len));
    }
    if (fsync(fd) < 0 && errno != EINVAL && errno != ENOSYS) goto fail;
    if (close(fd) < 0) { fd = -1; goto fail; }
    fd = -1;
    if (rename(tmp, path) < 0) {                          /* কিছু ফাইল সিস্টেমে আগে মুছতে হয় */
        if (unlink(path) < 0 && errno != ENOENT) goto fail;
        if (rename(tmp, path) < 0) goto fail;
    }
    sync();
    return 0;
fail:
    snprintf(err, errn, "Saving %s failed:\n%s", path, strerror(errno));
    if (fd >= 0) close(fd);
    unlink(tmp);
    return -1;
}

#ifndef NOTEPAD_TEST                            /* হোস্টে ইঞ্জিনের পরীক্ষা (fuzz) — UI ছাড়া */
/* ======================= UI ======================= */

static ui_ctx U;
static doc *tabs[MAXTAB];
static int ntab, act, tab_off;
static gfx_font *mono;
static int cw = 8, chh = 16;
static char status_msg[200];
static int show_status = 1;

enum {
    A_NEW = 1, A_OPEN, A_SAVE, A_SAVEAS, A_SAVEALL, A_CLOSE, A_QUIT,
    A_UNDO, A_REDO, A_CUT, A_COPY, A_PASTE, A_DEL, A_SELALL, A_TIME,
    A_STATUS, A_CRLF, A_LF, A_ABOUT
};
static const struct ui_menuitem file_items[] = {
    { "New tab", "Ctrl+N", A_NEW }, { "Open...", "Ctrl+O", A_OPEN }, { "-", NULL, 0 },
    { "Save", "Ctrl+S", A_SAVE }, { "Save as...", "F12", A_SAVEAS }, { "Save all", NULL, A_SAVEALL }, { "-", NULL, 0 },
    { "Close tab", "Ctrl+W", A_CLOSE }, { "Exit", "Ctrl+Q", A_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", A_UNDO }, { "Redo", "Ctrl+Y", A_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", A_CUT }, { "Copy", "Ctrl+C", A_COPY }, { "Paste", "Ctrl+V", A_PASTE },
    { "Delete", "Del", A_DEL }, { "-", NULL, 0 }, { "Select all", "Ctrl+A", A_SELALL }, { "Time/Date", "F5", A_TIME }
};
static struct ui_menuitem view_items[] = {
    { "[x] Status bar", NULL, A_STATUS }, { "-", NULL, 0 },
    { "Line ends: Windows (CRLF)", NULL, A_CRLF }, { "Line ends: Unix (LF)", NULL, A_LF }
};
static const struct ui_menuitem help_items[] = { { "About Notepad", "F1", A_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 9 }, { "Edit", edit_items, 10 }, { "View", view_items, 4 }, { "Help", help_items, 1 }
};

static doc *D(void) { return act >= 0 && act < ntab ? tabs[act] : NULL; }
static int dirty(doc *d) { return d->id != d->saved_id; }

static void add_tab(doc *d)
{
    if (ntab >= MAXTAB) { doc_free(d); snprintf(status_msg, sizeof(status_msg), "At most %d tabs", MAXTAB); return; }
    tabs[ntab] = d;
    act = ntab++;
}

static void open_path(const char *p)
{
    char err[700];
    doc *d;
    int i;
    for (i = 0; i < ntab; i++)
        if (tabs[i]->path[0] && !strcmp(tabs[i]->path, p)) { act = i; return; }   /* আগেই খোলা */
    d = doc_open(p, err, sizeof(err));
    if (!d) { ui_msgbox("Notepad", err, UI_MB_OK | UI_MB_ERROR); return; }
    /* একটাই খালি অপরিবর্তিত Untitled থাকলে সেটার জায়গায় */
    if (ntab == 1 && !tabs[0]->path[0] && !tabs[0]->len && !dirty(tabs[0])) { doc_free(tabs[0]); ntab = 0; }
    add_tab(d);
}

static void sel_range(doc *d, uint64_t *a, uint64_t *b)
{
    *a = d->cur < d->anc ? d->cur : d->anc;
    *b = d->cur < d->anc ? d->anc : d->cur;
}

static int has_sel(doc *d) { return d->cur != d->anc; }

static int check_ro(doc *d)
{
    if (!d->readonly) return 0;
    snprintf(status_msg, sizeof(status_msg), "This file is read-only - use File > Save as... to keep a copy");
    return 1;
}

static void del_sel(doc *d)
{
    uint64_t a, b;
    sel_range(d, &a, &b);
    doc_delete(d, a, b - a);
    d->cur = d->anc = a;
}

static void type_text(doc *d, const char *s, uint64_t n, int typing)
{
    if (check_ro(d)) return;
    undo_point(d, typing && !has_sel(d));
    if (has_sel(d)) del_sel(d);
    if (doc_insert(d, d->cur, s, n) < 0) { snprintf(status_msg, sizeof(status_msg), "Not enough memory"); return; }
    d->cur = d->anc = d->cur + n;
    d->want_col = -1;
}

/* সারির [rs, re)-তে off পর্যন্ত কয়টা কলাম (ট্যাব TABW) */
static int col_of(doc *d, uint64_t rs, uint64_t off)
{
    static char buf[ROWMAX];
    uint64_t n = off > rs ? doc_read(d, rs, buf, off - rs) : 0, i;
    int c = 0;
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        if (is_cont(ch)) continue;
        if (ch == '\t') c = (c / TABW + 1) * TABW;
        else c++;
    }
    return c;
}

/* সারিতে কলাম → অবস্থান */
static uint64_t off_at_col(doc *d, uint64_t rs, uint64_t re, int col)
{
    static char buf[ROWMAX];
    uint64_t n = re > rs ? doc_read(d, rs, buf, re - rs) : 0, i;
    int c = 0;
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        int nc;
        if (is_cont(ch)) continue;
        nc = ch == '\t' ? (c / TABW + 1) * TABW : c + 1;
        if (nc > col) return (col - c) * 2 >= nc - c ? (i + 1 < n ? rs + i + 1 : re) : rs + i;
        c = nc;
    }
    if (n > i) i = n;
    {
        uint64_t o = rs + n;
        while (o < re && is_cont(doc_byte(d, o))) o++;
        return o > re ? re : o;
    }
}

static uint64_t next_char(doc *d, uint64_t o)
{
    if (o >= d->len) return d->len;
    if (doc_byte(d, o) == '\r' && doc_byte(d, o + 1) == '\n') return o + 2;
    o++;
    while (o < d->len && is_cont(doc_byte(d, o))) o++;
    return o;
}

static uint64_t prev_char(doc *d, uint64_t o)
{
    if (!o) return 0;
    if (o >= 2 && doc_byte(d, o - 1) == '\n' && doc_byte(d, o - 2) == '\r') return o - 2;
    o--;
    while (o > 0 && is_cont(doc_byte(d, o))) o--;
    return o;
}

static int is_word(int c) { return c == '_' || (c >= '0' && c <= '9') || ((c | 32) >= 'a' && (c | 32) <= 'z') || c >= 0x80; }

static uint64_t word_left(doc *d, uint64_t o)
{
    int n = 0;
    while (o > 0 && !is_word(doc_byte(d, o - 1)) && n++ < 4096) o--;
    while (o > 0 && is_word(doc_byte(d, o - 1)) && n++ < 4096) o--;
    return o;
}

static uint64_t word_right(doc *d, uint64_t o)
{
    int n = 0;
    while (o < d->len && is_word(doc_byte(d, o)) && n++ < 4096) o++;
    while (o < d->len && !is_word(doc_byte(d, o)) && n++ < 4096) o++;
    return o;
}

/* সারি ওপরে/নিচে (cur থেকে k সারি), want_col ধরে */
static void move_rows(doc *d, int k)
{
    uint64_t rs = row_start(d, d->cur), re, nx;
    int last;
    if (d->want_col < 0) d->want_col = col_of(d, rs, d->cur);
    while (k > 0) {
        nx = row_next(d, rs, &re, &last);
        if (last) { d->cur = d->len; d->want_col = -1; return; }
        rs = nx;
        k--;
    }
    while (k < 0 && rs > 0) {
        rs = row_start(d, rs - 1);
        k++;
    }
    row_next(d, rs, &re, &last);
    d->cur = off_at_col(d, rs, re, d->want_col);
}

static void copy_sel(doc *d, int cut)
{
    uint64_t a, b;
    char *buf;
    if (!has_sel(d)) return;
    sel_range(d, &a, &b);
    if (b - a > 256u * 1024 * 1024) {
        snprintf(status_msg, sizeof(status_msg), "The selection is too big to copy (more than 256 MB)");
        return;
    }
    buf = (char *)malloc((size_t)(b - a) + 1);
    if (!buf) { snprintf(status_msg, sizeof(status_msg), "Not enough memory to copy"); return; }
    doc_read(d, a, buf, b - a);
    ui_clip_set(buf, (int)(b - a));
    free(buf);
    if (cut && !check_ro(d)) { undo_point(d, 0); del_sel(d); }
}

static void paste(doc *d)
{
    int n = 0, i, j = 0;
    char *t = ui_clip_get(&n), *o;
    if (!t || !n) { free(t); return; }
    o = (char *)malloc((size_t)n * 2 + 1);
    if (!o) { free(t); return; }
    for (i = 0; i < n; i++) {                    /* লাইনের শেষ এই দলিলের মতো করে */
        if (t[i] == '\r' && i + 1 < n && t[i + 1] == '\n') continue;
        if (t[i] == '\n' && d->crlf) o[j++] = '\r';
        o[j++] = t[i];
    }
    type_text(d, o, (uint64_t)j, 0);
    free(o);
    free(t);
}

static void select_word(doc *d)
{
    uint64_t a = d->cur, b = d->cur;
    int n = 0;
    while (a > 0 && is_word(doc_byte(d, a - 1)) && n++ < 4096) a--;
    while (b < d->len && is_word(doc_byte(d, b)) && n++ < 8192) b++;
    d->anc = a;
    d->cur = b;
}

/* ---------- Save / বন্ধ ---------- */
static void save_progress(int pct)
{
    gfx_surface *s = U.s;
    const struct ui_theme *t = ui_theme_get();
    int w = 360, h = 70, x = (U.w - w) / 2, y = (U.h - h) / 2;
    char m[64];
    ui_panel(s, x, y, w, h, t->face, 1);
    snprintf(m, sizeof(m), "Saving... %d%%", pct);
    ui_label(s, x + 16, y + 12, m, t->text);
    ui_progress(s, x + 16, y + 36, w - 32, 18, pct);
    gfx_present_rect(x, y, w, h);
}

static int save_doc(doc *d, int as)
{
    char path[512], err[700];
    if (!d->path[0] || as || d->readonly) {
        snprintf(path, sizeof(path), "%s", d->path[0] ? d->path : (getenv("HOME") ? getenv("HOME") : "/home"));
        if (!d->path[0]) strncat(path, "/", sizeof(path) - strlen(path) - 1);
        if (!ui_filedlg("Save as", path, sizeof(path), 1)) return -1;
    } else snprintf(path, sizeof(path), "%s", d->path);
    if (doc_save(d, path, save_progress, err, sizeof(err)) < 0) {
        ui_msgbox("Save", err, UI_MB_OK | UI_MB_ERROR);
        return -1;
    }
    snprintf(d->path, sizeof(d->path), "%s", path);
    set_title(d);
    d->saved_id = d->id;
    d->readonly = 0;
    d->group = 0;
    if (d->fd >= 0) {                            /* বড় ফাইল: নতুন ফাইল থেকে আবার (পুরোনো টুকরো আর নেই) */
        uint64_t cur = d->cur, top = d->top;
        int hc = d->hcol;
        doc *n = doc_open(path, err, sizeof(err));
        if (n) {
            n->cur = n->anc = cur > n->len ? n->len : cur;
            n->top = top > n->len ? 0 : top;
            n->hcol = hc;
            tabs[act] = n;
            doc_free(d);
            snprintf(status_msg, sizeof(status_msg), "Saved %s (undo history starts again for big files)", n->title);
            return 0;
        }
    }
    snprintf(status_msg, sizeof(status_msg), "Saved %s", d->title);
    return 0;
}

/* 1 = বন্ধ করা যায় */
static int ask_close(doc *d)
{
    char m[700];
    int r;
    if (!dirty(d)) return 1;
    snprintf(m, sizeof(m), "Save changes to %s?", d->title);
    r = ui_msgbox("Notepad", m, UI_MB_YESNOCANCEL | UI_MB_QUESTION);
    if (r == UI_CANCEL) return 0;
    if (r == UI_YES) return save_doc(d, 0) == 0;
    return 1;
}

static void close_tab(int i)
{
    if (i < 0 || i >= ntab) return;
    act = i;
    if (!ask_close(tabs[i])) return;
    doc_free(tabs[i]);
    memmove(&tabs[i], &tabs[i + 1], (size_t)(ntab - i - 1) * sizeof(doc *));
    ntab--;
    if (!ntab) { char e[8]; add_tab(doc_open(NULL, e, sizeof(e))); }
    if (act >= ntab) act = ntab - 1;
}

static void action(int a)
{
    doc *d = D();
    char e[700];
    if (!d) return;
    switch (a) {
    case A_NEW: { doc *n = doc_open(NULL, e, sizeof(e)); if (n) add_tab(n); break; }
    case A_OPEN: {
        char p[512];
        snprintf(p, sizeof(p), "%s", d->path[0] ? d->path : (getenv("HOME") ? getenv("HOME") : "/home"));
        if (ui_filedlg("Open", p, sizeof(p), 0)) open_path(p);
        break;
    }
    case A_SAVE: save_doc(d, 0); break;
    case A_SAVEAS: save_doc(d, 1); break;
    case A_SAVEALL: { int i, k = act; for (i = 0; i < ntab; i++) if (dirty(tabs[i])) { act = i; save_doc(tabs[i], 0); } act = k; break; }
    case A_CLOSE: close_tab(act); break;
    case A_QUIT: U.closing = 1; break;
    case A_UNDO: do_undo(d, 0); break;
    case A_REDO: do_undo(d, 1); break;
    case A_CUT: copy_sel(d, 1); break;
    case A_COPY: copy_sel(d, 0); break;
    case A_PASTE: paste(d); break;
    case A_DEL:
        if (!has_sel(d) && d->cur >= d->len) break;
        if (check_ro(d)) break;
        undo_point(d, 0);
        if (has_sel(d)) del_sel(d);
        else doc_delete(d, d->cur, next_char(d, d->cur) - d->cur);
        break;
    case A_SELALL: d->anc = 0; d->cur = d->len; break;
    case A_TIME: {
        char t[64];
        time_t now = time(NULL);
        struct tm tm;
        long off = 0;
        FILE *f = fopen("/etc/rozos.conf", "r");
        if (f) {
            char line[128];
            while (fgets(line, sizeof(line), f))
                if (!strncmp(line, "utc_offset=", 11)) {
                    const char *q = line + 11;
                    int sg = 1, hh = 0, mm = 0;
                    if (*q == '-') { sg = -1; q++; } else if (*q == '+') q++;
                    sscanf(q, "%d:%d", &hh, &mm);
                    off = sg * (hh * 3600L + mm * 60L);
                }
            fclose(f);
        }
        now += off;
        gmtime_r(&now, &tm);
        strftime(t, sizeof(t), "%H:%M %d-%m-%Y", &tm);
        type_text(d, t, strlen(t), 0);
        break;
    }
    case A_STATUS: show_status = !show_status; break;
    case A_CRLF: case A_LF: {
        /* নতুন Enter কেমন হবে আর Save-এ কেমন থাকবে — আগের লাইনগুলো বদলায় না (পরে: রূপান্তর) */
        d->crlf = a == A_CRLF;
        snprintf(status_msg, sizeof(status_msg), "New lines will end with %s", d->crlf ? "CRLF (Windows)" : "LF (Unix)");
        break;
    }
    case A_ABOUT:
        ui_msgbox("About Notepad", "Notepad for rozOS (phase 28d)\n\nTabs, undo/redo, and very big files:\n"
                  "a 2 GB file opens at once - only what you see is read.\n\nCtrl+N new tab, Ctrl+W close, Ctrl+Tab next tab.",
                  UI_MB_OK | UI_MB_INFO);
        break;
    }
}

/* ---------- একটা ফ্রেম ---------- */
#define MAXROWS 200
static uint64_t vis_rs[MAXROWS + 1], vis_re[MAXROWS + 1];
static int vis_last;                            /* শেষ সারিটাও দেখা যাচ্ছে */

static void frame(void)
{
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s = U.s;
    doc *d;
    int W = U.w, H = U.h, a, ty, ex, ey, ew, eh, rows, cols, i, nvis, k, shift, ctrl;
    char line[600];
    uint64_t pos;
    static int dragging;

    view_items[0].label = show_status ? "[x] Status bar" : "[ ] Status bar";
    a = ui_menubar(&U, 0, 0, W, menus, 4);
    if (a) action(a);
    d = D();
    gfx_fill_rect(s, 0, UI_MENUBAR_H, W, H - UI_MENUBAR_H, t->window_bg);

    /* ---- ট্যাব ---- */
    ty = UI_MENUBAR_H;
    ui_panel(s, 0, ty, W, TAB_H, t->face, 0);
    {
        int avail = W - 40, tw = ntab ? avail / ntab : avail;
        if (tw > 200) tw = 200;
        if (tw < 110) tw = 110;
        if (act * tw - tab_off > avail - tw) tab_off = act * tw - (avail - tw);
        if (act * tw < tab_off) tab_off = act * tw;
        if (tab_off < 0) tab_off = 0;
        gfx_set_clip(s, 0, ty, avail, TAB_H);
        for (i = 0; i < ntab; i++) {
            int x = 2 + i * tw - tab_off;
            char nm[100];
            if (x + tw < 0 || x > avail) continue;
            if (i == act) gfx_fill_rect(s, x, ty + 2, tw - 2, TAB_H - 2, t->window_bg);
            else if (ui_hover(&U, x, ty, tw - 2, TAB_H)) gfx_fill_rect(s, x, ty + 2, tw - 2, TAB_H - 2, t->face_hover);
            snprintf(nm, sizeof(nm), "%s%s", dirty(tabs[i]) ? "* " : "", tabs[i]->title);
            gfx_set_clip(s, x + 6, ty, tw - 32 > 0 ? tw - 32 : 1, TAB_H);
            gfx_text(s, NULL, x + 8, ty + 6, nm, i == act ? t->text : t->text_dim);
            gfx_set_clip(s, 0, ty, avail, TAB_H);
            ui_label(s, x + tw - 20, ty + 6, "x", ui_hover(&U, x + tw - 24, ty + 4, 18, 20) ? t->accent : t->text_dim);
            if (ui_clicked(&U, x + tw - 24, ty + 4, 18, 20)) { close_tab(i); U.pressed = 0; d = D(); break; }
            if (ui_clicked(&U, x, ty, tw - 26, TAB_H)) { act = i; d = D(); U.pressed = 0; }
            if (i != act) gfx_vline(s, x + tw - 2, ty + 6, TAB_H - 12, t->dark);
        }
        gfx_reset_clip(s);
        if (ui_do_button(&U, W - 36, ty + 2, 32, TAB_H - 4, "+")) action(A_NEW), d = D();
    }
    if (!d) return;

    /* ---- লেখার জায়গা ---- */
    ex = 0; ey = ty + TAB_H; ew = W - 16; eh = H - ey - (show_status ? STATUS_H : 0);
    rows = (eh - 8) / chh;
    if (rows < 1) rows = 1;
    if (rows > MAXROWS) rows = MAXROWS;
    cols = (ew - 12) / cw;
    if (cols < 1) cols = 1;
    shift = U.mods & GFX_MOD_SHIFT;
    ctrl = U.mods & GFX_MOD_CTRL;

    /* ---- কী ---- */
    k = U.key;
    if (k) {
        int moved = 1, keep_col = 0;
        uint64_t old = d->cur;
        status_msg[0] = 0;
        if (k == '\t' && ctrl) { act = (act + (shift ? ntab - 1 : 1)) % ntab; return; }
        switch (k) {
        case GFX_KEY_LEFT:
            if (has_sel(d) && !shift) { uint64_t x0, x1; sel_range(d, &x0, &x1); d->cur = x0; }
            else d->cur = ctrl ? word_left(d, d->cur) : prev_char(d, d->cur);
            break;
        case GFX_KEY_RIGHT:
            if (has_sel(d) && !shift) { uint64_t x0, x1; sel_range(d, &x0, &x1); d->cur = x1; }
            else d->cur = ctrl ? word_right(d, d->cur) : next_char(d, d->cur);
            break;
        case GFX_KEY_UP: move_rows(d, -1); keep_col = 1; break;
        case GFX_KEY_DOWN: move_rows(d, 1); keep_col = 1; break;
        case GFX_KEY_PAGE_UP: move_rows(d, -(rows - 1)); keep_col = 1; break;
        case GFX_KEY_PAGE_DOWN: move_rows(d, rows - 1); keep_col = 1; break;
        case GFX_KEY_HOME:
            if (ctrl) d->cur = 0;
            else d->cur = row_start(d, d->cur);
            break;
        case GFX_KEY_END:
            if (ctrl) d->cur = d->len;
            else { uint64_t re; int l; row_next(d, row_start(d, d->cur), &re, &l); d->cur = re; }
            break;
        default: moved = 0;
        }
        if (moved) {
            if (!shift) d->anc = d->cur;
            if (!keep_col) d->want_col = -1;
            d->group = 0;
            (void)old;
        } else if (k == '\n') {
            type_text(d, d->crlf ? "\r\n" : "\n", d->crlf ? 2 : 1, 0);   /* Enter = নতুন undo-ধাপ */
        } else if (k == '\b') {
            if (!check_ro(d)) {
                if (has_sel(d)) { undo_point(d, 0); del_sel(d); }
                else if (d->cur) { uint64_t p = ctrl ? word_left(d, d->cur) : prev_char(d, d->cur); undo_point(d, 1);
                                   doc_delete(d, p, d->cur - p); d->cur = d->anc = p; }
                d->want_col = -1;
            }
        } else if (k == GFX_KEY_DELETE) {
            action(A_DEL);
        } else if (k == '\t' || (k >= 32 && k < 127 && !ctrl)) {
            char c = (char)k;
            type_text(d, &c, 1, k != ' ' && k != '\t');   /* শব্দ ধরে undo (Windows-এর মতো) */
        } else if (k == 20) action(A_NEW);        /* Ctrl+T (Ctrl+N মেনুতে) */
    }

    /* ---- মাউস ---- */
    if (U.wheel && ui_hover(&U, ex, ey, ew, eh)) {
        int n = U.wheel * 3;
        while (n > 0) { uint64_t re; int l; uint64_t nx = row_next(d, d->top, &re, &l); if (l) break; d->top = nx; n--; }
        while (n < 0 && d->top > 0) { d->top = row_start(d, d->top - 1); n++; }
    }

    /* দেখা সারিগুলো */
    {
        uint64_t rs = d->top;
        int last = 0;
        if (d->top > d->len) d->top = rs = row_start(d, d->len);
        for (nvis = 0; nvis < rows; nvis++) {
            uint64_t re;
            vis_rs[nvis] = rs;
            rs = row_next(d, rs, &re, &last);
            vis_re[nvis] = re;
            if (last) { nvis++; break; }
        }
        vis_last = last;
    }

    if (U.pressed && ui_hover(&U, ex, ey, ew, eh)) {
        int r = (U.my - ey - 4) / chh, c = (U.mx - ex - 6 + cw / 2) / cw + d->hcol;
        if (r >= nvis) r = nvis - 1;
        if (r < 0) r = 0;
        d->cur = off_at_col(d, vis_rs[r], vis_re[r], c < 0 ? 0 : c);
        if (!shift) d->anc = d->cur;
        if (U.dclick) select_word(d);
        d->want_col = -1;
        d->group = 0;
        dragging = !U.dclick;
    }
    if (dragging) {
        if (!(U.buttons & 1)) dragging = 0;
        else if (U.my >= ey && U.my < ey + eh) {
            int r = (U.my - ey - 4) / chh, c = (U.mx - ex - 6 + cw / 2) / cw + d->hcol;
            if (r >= nvis) r = nvis - 1;
            if (r < 0) r = 0;
            d->cur = off_at_col(d, vis_rs[r], vis_re[r], c < 0 ? 0 : c);
        } else if (U.my < ey) move_rows(d, -1);
        else move_rows(d, 1);
    }
    if (U.rpressed && ui_hover(&U, ex, ey, ew, eh)) {
        struct ui_menuitem m[8];
        int n = 0, r;
        m[n].label = "Undo"; m[n].shortcut = "Ctrl+Z"; m[n++].id = d->nus ? A_UNDO : -1;
        m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
        m[n].label = "Cut"; m[n].shortcut = "Ctrl+X"; m[n++].id = has_sel(d) ? A_CUT : -1;
        m[n].label = "Copy"; m[n].shortcut = "Ctrl+C"; m[n++].id = has_sel(d) ? A_COPY : -1;
        m[n].label = "Paste"; m[n].shortcut = "Ctrl+V"; m[n++].id = A_PASTE;
        m[n].label = "Delete"; m[n].shortcut = "Del"; m[n++].id = has_sel(d) ? A_DEL : -1;
        m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
        m[n].label = "Select all"; m[n].shortcut = "Ctrl+A"; m[n++].id = A_SELALL;
        r = ui_popup_menu(m, n, U.mx, U.my);
        if (r > 0) action(r);
    }

    /* কার্সর দেখা জায়গায় রাখা (কী/মাউসে বদলালে) */
    if (k || U.pressed || dragging) {
        uint64_t crs = row_start(d, d->cur);
        int ccol;
        if (crs < d->top) d->top = crs;
        else {
            int inside = 0;
            for (i = 0; i < nvis; i++) if (vis_rs[i] == crs) inside = 1;
            if (!inside) {
                uint64_t t2 = crs;
                for (i = 0; i < rows - 1 && t2 > 0; i++) t2 = row_start(d, t2 - 1);
                d->top = t2;
            }
        }
        ccol = col_of(d, crs, d->cur);
        if (ccol < d->hcol) d->hcol = ccol > 4 ? ccol - 4 : 0;
        if (ccol >= d->hcol + cols) d->hcol = ccol - cols + 5;
        /* আবার সারি বানানো (top বদলাতে পারে) */
        {
            uint64_t rs = d->top;
            int last = 0;
            for (nvis = 0; nvis < rows; nvis++) {
                uint64_t re;
                vis_rs[nvis] = rs;
                rs = row_next(d, rs, &re, &last);
                vis_re[nvis] = re;
                if (last) { nvis++; break; }
            }
            vis_last = last;
        }
    }

    /* ---- আঁকা ---- */
    ui_sunken(s, ex, ey, ew, eh, t->field);
    gfx_set_clip(s, ex + 2, ey + 2, ew - 4, eh - 4);
    {
        uint64_t s0, s1;
        static char raw[ROWMAX];
        sel_range(d, &s0, &s1);
        for (i = 0; i < nvis; i++) {
            uint64_t rs = vis_rs[i], re = vis_re[i], n = re > rs ? doc_read(d, rs, raw, re - rs) : 0, j;
            int c = 0, y = ey + 4 + i * chh, o = 0, scol = -1, ecol = -1;
            /* বাছাইয়ের কলাম */
            if (s1 > s0 && s0 <= re && s1 > rs) {
                scol = s0 <= rs ? 0 : -2;
                ecol = -2;
            }
            for (j = 0; j < n && c < d->hcol + cols + 1; j++) {
                unsigned char ch = (unsigned char)raw[j];
                int nc;
                if (scol == -2 && rs + j == s0) scol = c;
                if (ecol == -2 && rs + j == s1) ecol = c;
                if (is_cont(ch)) { if (c - 1 >= d->hcol && o > 0 && o < (int)sizeof(line) - 2) line[o++] = (char)ch; continue; }
                nc = ch == '\t' ? (c / TABW + 1) * TABW : c + 1;
                while (c < nc) {
                    if (c >= d->hcol && c < d->hcol + cols && o < (int)sizeof(line) - 5)
                        line[o++] = ch == '\t' ? ' ' : (ch < 32 || ch == 127) ? '?' : (char)ch;
                    else if (c >= d->hcol && c < d->hcol + cols) {}
                    c++;
                    if (ch != '\t') break;
                }
            }
            line[o] = 0;
            if (scol == -2) scol = c;
            if (ecol == -2) ecol = s1 > re ? c + 1 : c;
            if (scol >= 0 && ecol > scol) {
                int x0 = scol - d->hcol, x1 = ecol - d->hcol;
                if (x0 < 0) x0 = 0;
                if (x1 > cols + 1) x1 = cols + 1;
                if (x1 > x0) gfx_fill_rect(s, ex + 6 + x0 * cw, y, (x1 - x0) * cw, chh, t->select);
            }
            if (line[0]) gfx_text(s, mono, ex + 6, y, line, t->field_text);
        }
        /* কার্সর */
        if (U.blink || k) {
            uint64_t crs = row_start(d, d->cur);
            for (i = 0; i < nvis; i++)
                if (vis_rs[i] == crs) {
                    int cc = col_of(d, crs, d->cur) - d->hcol;
                    if (cc >= 0 && cc <= cols) gfx_fill_rect(s, ex + 6 + cc * cw, ey + 4 + i * chh, 2, chh, t->accent);
                }
        }
    }
    gfx_reset_clip(s);
    /* খাড়া স্ক্রলবার: বাইট ধরে (০..১০০০০) */
    {
        int pos = d->len ? (int)(d->top * 10000 / d->len) : 0, page = d->len ? (int)((vis_rs[nvis - 1] - d->top + 1) * 10000 / d->len) : 10000;
        if (page < 1) page = 1;
        if (vis_last && d->top == 0) { pos = 0; page = 10000; }   /* পুরোটা পর্দায় */
        if (ui_do_vscroll(&U, ex + ew, ey, 16, eh, &pos, page >= 10000 ? 10000 : 10000 + page, page)) {
            uint64_t o = (uint64_t)pos * d->len / 10000;
            d->top = row_start(d, o > d->len ? d->len : o);
        }
    }

    /* ---- পেছনে লাইন গোনা ---- */
    U.tick_ms = 0;
    for (i = 0; i < ntab; i++)
        if (!tabs[i]->indexed) {
            index_step(tabs[i], i == act ? 40 : 10);
            if (!tabs[i]->indexed) U.tick_ms = 1;
        }

    /* ---- স্ট্যাটাস ---- */
    if (show_status) {
        char ln[48], tl[48], sz[32];
        int64_t L = nl_before(d, d->cur), T = total_lines(d);
        uint64_t rs = row_start(d, d->cur);
        pos = d->len;
        if (L >= 0) snprintf(ln, sizeof(ln), "Ln %lld, Col %d", (long long)L + 1, col_of(d, rs, d->cur) + 1);
        else snprintf(ln, sizeof(ln), "Ln ?, Col %d", col_of(d, rs, d->cur) + 1);
        if (T >= 0) snprintf(tl, sizeof(tl), "%lld lines", (long long)T);
        else snprintf(tl, sizeof(tl), "Counting lines %d%%", d->fsize ? (int)(d->idx_pos * 100 / d->fsize) : 0);
        if (pos < 1024) snprintf(sz, sizeof(sz), "%llu bytes", (unsigned long long)pos);
        else if (pos < 1024 * 1024) snprintf(sz, sizeof(sz), "%.1f KB", pos / 1024.0);
        else if (pos < 1024ULL * 1024 * 1024) snprintf(sz, sizeof(sz), "%.1f MB", pos / 1048576.0);
        else snprintf(sz, sizeof(sz), "%.2f GB", pos / 1073741824.0);
        if (status_msg[0]) snprintf(line, sizeof(line), "%s", status_msg);
        else if (has_sel(d)) {
            uint64_t x0, x1;
            sel_range(d, &x0, &x1);
            snprintf(line, sizeof(line), "%s  |  %llu selected  |  %s  |  %s  |  %s  |  %s%s", ln,
                     (unsigned long long)(x1 - x0), tl, sz, d->crlf ? "Windows (CRLF)" : "Unix (LF)",
                     d->bom ? "UTF-8 BOM" : "UTF-8", d->readonly ? "  |  read-only" : "");
        } else
            snprintf(line, sizeof(line), "%s  |  %s  |  %s  |  %s  |  %s%s", ln, tl, sz, d->crlf ? "Windows (CRLF)" : "Unix (LF)",
                     d->bom ? "UTF-8 BOM" : "UTF-8", d->readonly ? "  |  read-only" : "");
        ui_statusbar(s, 0, H - STATUS_H, W, STATUS_H, line);
    }
    {
        char tt[160];
        static char last[160];
        snprintf(tt, sizeof(tt), "%s%s - Notepad", dirty(d) ? "*" : "", d->title);
        if (strcmp(tt, last)) { gfx_set_title(tt); snprintf(last, sizeof(last), "%s", tt); }
    }
}

int main(int argc, char **argv)
{
    int i;
    char e[16];
    if (gfx_init_window("Notepad", 820, 560) < 0) {
        perror("notepad: no screen");
        return 1;
    }
    ui_init(&U);
    ui_ask_before_close(&U, 1);
    mono = gfx_font_mono();
    cw = gfx_font_width(mono);
    chh = gfx_font_height(mono) + 2;
    if (cw < 4) cw = 8;
    for (i = 1; i < argc; i++) {
        char p[512];
        if (argv[i][0] != '/') {
            char cwd[400];
            if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
            snprintf(p, sizeof(p), "%s/%s", strcmp(cwd, "/") ? cwd : "", argv[i]);
        } else snprintf(p, sizeof(p), "%s", argv[i]);
        open_path(p);
    }
    if (!ntab) add_tab(doc_open(NULL, e, sizeof(e)));
    act = argc > 1 ? 0 : act;
    while (ui_run(&U)) {
        frame();
        if (U.closing) {
            int ok = 1;
            for (i = 0; i < ntab && ok; i++) { act = i; ok = ask_close(tabs[i]); }
            if (ok) ui_quit(&U);
            U.closing = 0;
        }
    }
    for (i = 0; i < ntab; i++) doc_free(tabs[i]);
    gfx_quit();
    return 0;
}
#endif /* NOTEPAD_TEST */

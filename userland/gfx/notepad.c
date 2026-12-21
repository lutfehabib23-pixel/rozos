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
 * ২৮ঘ-২: Find/Replace (বড় ফাইলে পেছনে, Esc থামায়), Go to line, Word wrap, Zoom, Font,
 * UTF-16 পড়া-লেখা, লাইনের শেষ রূপান্তর, আগের ট্যাব ফেরা (সেভ না করা লেখাসহ), বাংলা টাইপ
 * (Ctrl+Space, অভ্র) ও যুক্তাক্ষর, Recent files। পছন্দ $HOME/.notepad.conf-এ,
 * ট্যাব $HOME/.cache/notepad/-এ। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <sys/stat.h>
#include <dirent.h>
#include <strings.h>
#ifndef NOTEPAD_TEST
#include <rozgfx.h>
#include <rozui.h>
#include <rozbn.h>
#include <rozglyph.h>                   /* ধাপ ৩৭: মসৃণ আইকন (ট্যাবের ×, গিয়ার) */
#else
long gfx_ticks_ms(void);
#endif

#define BLK        65536u               /* cache/index ব্লক */
#define CACHE_N    128                  /* ৮ MB */
#define ROWMAX     65536                /* এক পর্দা-সারিতে সর্বোচ্চ বাইট */
#define SMALL_MAX  (16u * 1024 * 1024)  /* এর ছোট ফাইল পুরোটা মেমোরিতে */
#define MAXTAB     32
#define TABW       8
#define TAB_H      38                   /* ধাপ ৩৭: Windows 11-এর মতো ট্যাবের সারি (ওপরে) */
#define MENUROW_H  34                   /* ধাপ ৩৭: File/Edit/View + ফরম্যাটের টুলবার এক সারিতে */
#define STATUS_H   28                   /* ধাপ ৩৭: ঘরে ভাগ করা স্ট্যাটাস বার */
#define PADX       14                   /* লেখার বাঁ দিকের ফাঁক */
#define PADY       8                    /* লেখার ওপরের ফাঁক */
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
    int enc;                    /* ২৮ঘ-২: 0 UTF-8, 1 UTF-16 LE, 2 UTF-16 BE (খোলা ও Save) */
    int eol_conv;               /* ২৮ঘ-২: বড় ফাইলে Save-এর সময় লাইনের শেষ বদল: 1 → LF, 2 → CRLF */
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

/* ---------- ঘর (কলাম): ট্যাব, UTF-8, বাংলা; Word wrap (২৮ঘ-২) ---------- */
static int wrap_cols;                             /* > 0 = Word wrap: এক সারিতে এত ঘর */
#ifndef NOTEPAD_TEST
static gfx_font *mono;                            /* লেখার ফন্ট (Zoom/Font বদলালে নতুন) */
static int cw = 8, chh = 16;
/* বাংলা (ASCII-র বাইরের) অক্ষর কত ঘর নেয় — Code-এর bn_cells-এর মতো: অংশের শুরু থেকে এই অক্ষর
 * পর্যন্ত shaping-এ কত চওড়া (যুক্তাক্ষর সরু, কার/রেফ ০ ঘর); ফল cache-এ */
static int bn_cells_buf(const char *b, int n, int i)
{
    static struct { unsigned key; short cells; short gen; } cache[1024];
    static int gen = 1, last_cw = -1;
    static const gfx_font *last_f;
    char tmp[600];
    int s = i, nx = i + 1, k, wa, wb, slot;
    unsigned h = 2166136261u;
    if (!mono || !gfx_font_is_ttf(mono)) return 1;
    if (cw != last_cw || mono != last_f) { last_cw = cw; last_f = mono; gen++; }
    while (s > 0 && (unsigned char)b[s - 1] >= 0x80 && i - s < 500) s--;
    while (nx < n && is_cont((unsigned char)b[nx])) nx++;
    if (nx - s >= (int)sizeof(tmp)) return 1;
    for (k = s; k < nx; k++) h = (h ^ (unsigned char)b[k]) * 16777619u;
    h = (h ^ (unsigned)(i - s)) * 16777619u;
    slot = (int)(h % 1024);
    if (cache[slot].gen == (short)gen && cache[slot].key == h) return cache[slot].cells;
    memcpy(tmp, b + s, (size_t)(i - s));
    tmp[i - s] = 0;
    wa = i > s ? gfx_text_width(mono, tmp) : 0;
    memcpy(tmp, b + s, (size_t)(nx - s));
    tmp[nx - s] = 0;
    wb = gfx_text_width(mono, tmp);
    cache[slot].key = h;
    cache[slot].gen = (short)gen;
    cache[slot].cells = (short)((wb + cw / 2) / cw - (wa + cw / 2) / cw);
    if (cache[slot].cells < 0) cache[slot].cells = 0;
    return cache[slot].cells;
}
#else
static int bn_cells_buf(const char *b, int n, int i) { (void)b; (void)n; (void)i; return 1; }
#endif

/* b[i]-এর অক্ষরের পরে কোন কলাম (c = আগের কলাম) */
static int cell_next(const char *b, int n, int i, int c)
{
    unsigned char ch = (unsigned char)b[i];
    if (ch == '\t') return (c / TABW + 1) * TABW;
    if (is_cont(ch)) return c;
    if (ch >= 0x80) return c + bn_cells_buf(b, n, i);
    return c + 1;
}

/* Word wrap: [rs, e) সারিটা wrap_cols ঘরে না আঁটলে কোথায় ভাঙবে (শেষ ফাঁকা জায়গার পরে, নইলে
 * যেখানে উপচায়); আঁটলে e */
static uint64_t wrap_break(doc *d, uint64_t rs, uint64_t e)
{
    static char buf[ROWMAX];
    uint64_t n, i, lastsp = 0;
    int c = 0;
    if (wrap_cols <= 0 || e <= rs) return e;
    n = doc_read(d, rs, buf, e - rs > ROWMAX ? ROWMAX : e - rs);
    for (i = 0; i < n; i++) {
        unsigned char ch = (unsigned char)buf[i];
        int nc;
        if (is_cont(ch)) continue;
        nc = cell_next(buf, (int)n, (int)i, c);
        if (nc > wrap_cols && i > 0) return rs + (lastsp ? lastsp : i);
        c = nc;
        if (ch == ' ' || ch == '\t') lastsp = i + 1;
    }
    return e;
}

static uint64_t row_next(doc *d, uint64_t rs, uint64_t *end, int *last);
static uint64_t row_start_nowrap(doc *d, uint64_t off);

/* যে পর্দা-সারিতে off — তার শুরু (Word wrap হলে লাইনের ভেতরের ভাঙা সারি ধরে) */
static uint64_t row_start(doc *d, uint64_t off)
{
    uint64_t rs = row_start_nowrap(d, off), e, nx;
    int last, guard = 0;
    if (wrap_cols <= 0) return rs;
    for (;;) {
        nx = row_next(d, rs, &e, &last);
        if (last || nx > off || nx <= rs || ++guard > 100000) return rs;
        rs = nx;
    }
}

/* লাইনের (বা ৬৪ KB টুকরোর) শুরু — wrap ছাড়া */
static uint64_t row_start_nowrap(doc *d, uint64_t off)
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
            uint64_t nlp = o + (uint64_t)(q - buf), b;
            *end = nlp;
            if (nlp > rs && doc_byte(d, nlp - 1) == '\r') (*end)--;
            b = wrap_break(d, rs, *end);                    /* ২৮ঘ-২: Word wrap */
            if (b < *end) { *end = b; return b; }
            return nlp + 1;
        }
        o += n;
    }
    if (o >= d->len) {
        uint64_t b = wrap_break(d, rs, d->len);
        if (b < d->len) { *end = b; return b; }
        *end = d->len; *last = 1; return d->len;
    }
    *end = char_align(d, rs + ROWMAX);
    {
        uint64_t b = wrap_break(d, rs, *end);
        if (b < *end) *end = b;
    }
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

/* ২৮ঘ-২ (Go to): ফাইলের [a, b)-তে k-তম (১ থেকে) '\n'-এর অবস্থান; না থাকলে -1 */
static int64_t file_kth_nl(doc *d, uint64_t a, uint64_t b, int64_t k)
{
    while (a < b) {
        uint32_t blk = (uint32_t)(a / BLK), bn;
        uint64_t bs = (uint64_t)blk * BLK, be = bs + BLK < b ? bs + BLK : b;
        const char *p;
        if (a == bs && be == bs + BLK && d->indexed) {          /* পুরো ব্লক: সূচি দেখে লাফ */
            int64_t c = (int64_t)(d->nlpre[blk + 1] - d->nlpre[blk]);
            if (c < k) { k -= c; a = be; continue; }
        }
        p = file_block(d, blk, &bn);
        if (!p) return -1;
        {
            uint64_t i;
            for (i = a - bs; i < be - bs && i < bn; i++)
                if (p[i] == '\n' && --k == 0) return (int64_t)(bs + i);
        }
        a = be;
    }
    return -1;
}

/* লাইন L (০ থেকে)-এর শুরু; লাইন গোনা শেষ না হলে -1; L বেশি হলে শেষ লাইনের শুরু */
static int64_t line_offset(doc *d, int64_t L)
{
    uint64_t a = 0;
    int64_t c = 0;
    int i;
    if (L <= 0) return 0;
    for (i = 0; i < d->npc; i++) {
        piece *p = &d->pc[i];
        if (p->nl < 0) return -1;
        if (c + p->nl >= L) {
            int64_t k = L - c, q = -1;
            if (p->src) {
                const char *b = d->add + p->off, *e = b + p->len, *x = b;
                while (x < e && (x = (const char *)memchr(x, '\n', (size_t)(e - x))) != NULL) {
                    if (--k == 0) { q = x - b; break; }
                    x++;
                }
            } else {
                int64_t f = file_kth_nl(d, p->off, p->off + p->len, k);
                if (f >= 0) q = f - (int64_t)p->off;
            }
            if (q < 0) return -1;
            return (int64_t)(a + (uint64_t)q + 1);
        }
        c += p->nl;
        a += p->len;
    }
    return (int64_t)row_start_nowrap(d, d->len);
}

/* ---------- UTF-16 (২৮ঘ-২) ---------- */
#define UTF16_MAX (64u * 1024 * 1024)     /* এর বড় UTF-16 ফাইল খোলা হয় না (পুরোটা UTF-8-এ বদলাতে হয়) */

/* UTF-16 (be = বড়-প্রান্ত) → UTF-8; ফেরত বাইট সংখ্যা */
static uint64_t utf16_to_utf8(const unsigned char *in, uint64_t n, int be, char *out)
{
    uint64_t i = 0, o = 0;
    while (i + 1 < n) {
        unsigned u = be ? (unsigned)(in[i] << 8 | in[i + 1]) : (unsigned)(in[i + 1] << 8 | in[i]);
        i += 2;
        if (u >= 0xD800 && u < 0xDC00 && i + 1 < n) {
            unsigned l = be ? (unsigned)(in[i] << 8 | in[i + 1]) : (unsigned)(in[i + 1] << 8 | in[i]);
            if (l >= 0xDC00 && l < 0xE000) { u = 0x10000 + ((u - 0xD800) << 10) + (l - 0xDC00); i += 2; }
            else u = 0xFFFD;
        } else if (u >= 0xD800 && u < 0xE000) u = 0xFFFD;
        if (u < 0x80) out[o++] = (char)u;
        else if (u < 0x800) { out[o++] = (char)(0xC0 | u >> 6); out[o++] = (char)(0x80 | (u & 63)); }
        else if (u < 0x10000) { out[o++] = (char)(0xE0 | u >> 12); out[o++] = (char)(0x80 | (u >> 6 & 63)); out[o++] = (char)(0x80 | (u & 63)); }
        else { out[o++] = (char)(0xF0 | u >> 18); out[o++] = (char)(0x80 | (u >> 12 & 63));
               out[o++] = (char)(0x80 | (u >> 6 & 63)); out[o++] = (char)(0x80 | (u & 63)); }
    }
    return o;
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
    /* ২৮ঘ-২: UTF-16 (BOM FF FE / FE FF) — পুরোটা UTF-8-এ বদলে মেমোরিতে; Save আবার UTF-16-এ */
    if (hn >= 2 && (((unsigned char)head[0] == 0xFF && (unsigned char)head[1] == 0xFE) ||
                    ((unsigned char)head[0] == 0xFE && (unsigned char)head[1] == 0xFF))) {
        int be = (unsigned char)head[0] == 0xFE;
        unsigned char *raw;
        char *b;
        uint64_t n = d->fsize - 2, o;
        if (d->fsize > UTF16_MAX) {
            snprintf(err, errn, "%s is a UTF-16 file bigger than 64 MB -\nonly smaller UTF-16 files can be opened", path);
            close(d->fd); free(d); return NULL;
        }
        raw = (unsigned char *)malloc((size_t)n + 1);
        b = (char *)malloc((size_t)n * 2 + 4);
        if (!raw || !b || pread(d->fd, raw, (size_t)n, 2) != (ssize_t)n) {
            snprintf(err, errn, "Cannot read %s", path);
            free(raw); free(b); close(d->fd); free(d); return NULL;
        }
        o = utf16_to_utf8(raw, n, be, b);
        free(raw);
        close(d->fd);
        d->fd = -1;
        d->enc = be ? 2 : 1;
        d->readonly = access(path, W_OK) != 0;
        d->add = b; d->alen = o; d->acap = n * 2 + 4;
        if (o) {
            pc_reserve(d, 1);
            d->pc[0].src = 1; d->pc[0].off = 0; d->pc[0].len = o; d->pc[0].nl = count_nl_mem(b, o);
            d->npc = 1;
        }
        d->len = o;
        {
            char *q = (char *)memchr(b, '\n', (size_t)(o < 65536 ? o : 65536));
            d->crlf = q && q > b && q[-1] == '\r';
        }
        return d;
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

/* ২৮ঘ-২: Save-এর সময় বদল — লাইনের শেষ (eol_conv) তারপর UTF-16 (enc)। টুকরোর সীমায় আধা '\r' বা
 * আধা UTF-8 অক্ষর পরের টুকরোর জন্য রেখে দেওয়া হয় (carry)। ফল conv_buf-এ। */
static char conv_buf[(1 << 20) * 4 + 64];
static char conv_carry[8];
static int conv_ncarry;
static uint64_t convert_out(doc *d, const char *in, uint64_t n, int final)
{
    static char work[(1 << 20) + 16], eol[(1 << 20) * 2 + 32];
    const char *src = work;
    uint64_t sn, i, o = 0;
    memcpy(work, conv_carry, (size_t)conv_ncarry);     /* আগের টুকরোর বাকি অংশ আগে */
    memcpy(work + conv_ncarry, in, (size_t)n);
    sn = n + (uint64_t)conv_ncarry;
    conv_ncarry = 0;
    if (d->eol_conv) {                                  /* CRLF → LF (1) বা সব → CRLF (2) */
        uint64_t e = 0;
        for (i = 0; i < sn; i++) {
            char c = work[i];
            if (c == '\r') {
                if (i + 1 < sn) { if (work[i + 1] == '\n') continue; eol[e++] = c; continue; }
                if (!final) { conv_carry[conv_ncarry++] = c; continue; }   /* পরের টুকরো '\n' দিয়ে শুরু হতে পারে */
                eol[e++] = c;
                continue;
            }
            if (c == '\n' && d->eol_conv == 2) eol[e++] = '\r';
            eol[e++] = c;
        }
        src = eol;
        sn = e;
    }
    if (!d->enc) { memcpy(conv_buf, src, (size_t)sn); return sn; }
    i = 0;                                              /* UTF-8 → UTF-16 */
    while (i < sn) {
        unsigned char c = (unsigned char)src[i];
        unsigned u;
        int len = c < 0xC0 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        if (i + (uint64_t)len > sn) {                   /* আধা অক্ষর: পরের টুকরোর সাথে */
            if (!final) { while (i < sn && conv_ncarry < 7) conv_carry[conv_ncarry++] = src[i++]; break; }
            len = 1;
        }
        if (len == 1) u = c < 0x80 ? c : 0xFFFD;
        else if (len == 2) u = (unsigned)(c & 31) << 6 | (src[i + 1] & 63);
        else if (len == 3) u = (unsigned)(c & 15) << 12 | (unsigned)(src[i + 1] & 63) << 6 | (src[i + 2] & 63);
        else u = (unsigned)(c & 7) << 18 | (unsigned)(src[i + 1] & 63) << 12 | (unsigned)(src[i + 2] & 63) << 6 | (src[i + 3] & 63);
        i += (uint64_t)len;
        if (u >= 0x10000) {
            unsigned hi = 0xD800 + ((u - 0x10000) >> 10), lo = 0xDC00 + ((u - 0x10000) & 0x3FF);
            if (d->enc == 1) { conv_buf[o++] = (char)(hi & 255); conv_buf[o++] = (char)(hi >> 8); conv_buf[o++] = (char)(lo & 255); conv_buf[o++] = (char)(lo >> 8); }
            else { conv_buf[o++] = (char)(hi >> 8); conv_buf[o++] = (char)(hi & 255); conv_buf[o++] = (char)(lo >> 8); conv_buf[o++] = (char)(lo & 255); }
        } else if (d->enc == 1) { conv_buf[o++] = (char)(u & 255); conv_buf[o++] = (char)(u >> 8); }
        else { conv_buf[o++] = (char)(u >> 8); conv_buf[o++] = (char)(u & 255); }
    }
    return o;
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
    conv_ncarry = 0;
    if (d->enc == 0 && d->bom && write(fd, "\xEF\xBB\xBF", 3) != 3) goto fail;
    if (d->enc && write(fd, d->enc == 1 ? "\xFF\xFE" : "\xFE\xFF", 2) != 2) goto fail;
    while (o < d->len) {
        uint64_t n = doc_read(d, o, buf, sizeof(buf)), w = 0;
        const char *out = buf;
        uint64_t on = n;
        if (d->eol_conv || d->enc) {                     /* ২৮ঘ-২: লাইনের শেষ / UTF-16-এ বদলে লেখা */
            on = convert_out(d, buf, n, o + n >= d->len);
            out = conv_buf;
        }
        while (w < on) {
            ssize_t r = write(fd, out + w, (size_t)(on - w));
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
static char status_msg[200];
static int show_status = 1;
/* ২৮ঘ-২ */
static int word_wrap, zoom = 100, font_px, remember_tabs = 1;
static int dark_page;                             /* ধাপ ৩১গ: 0 = Windows-এর মতো সাদা পাতা, কালো লেখা */
static char font_path[256];                      /* খালি = সিস্টেমের সমান-চওড়া ফন্ট */
#define NRECENT 8
static char recent[NRECENT][512];
static char recent_label[NRECENT][80];
static rozbn_comp bcomp;                         /* বাংলা টাইপের চলতি শব্দ */
static gfx_font *own_font;                       /* নিজে খোলা ফন্ট (ছাড়তে হয়) */

enum {
    A_NEW = 1, A_OPEN, A_SAVE, A_SAVEAS, A_SAVEALL, A_CLOSE, A_QUIT,
    A_UNDO, A_REDO, A_CUT, A_COPY, A_PASTE, A_DEL, A_SELALL, A_TIME,
    A_STATUS, A_CRLF, A_LF, A_ABOUT,
    /* ২৮ঘ-২ */
    A_FIND, A_FINDNEXT, A_FINDPREV, A_REPLACE, A_GOTO, A_WRAP, A_FONT, A_ZOOMIN, A_ZOOMOUT, A_ZOOM0,
    A_ENC8, A_ENC8BOM, A_ENC16LE, A_ENC16BE, A_REMEMBER, A_BANGLA, A_RECENTCLR, A_DARK,
    A_RECENT0 = 100,                              /* A_RECENT0 + i = Recent files-এর i */
    /* ধাপ ৩৭: ফরম্যাটের টুলবার — লেখা সাধারণ লেখাই থাকে, চিহ্ন Markdown-এর (Windows Notepad-এর মতো) */
    A_HEAD0 = 200,                                /* A_HEAD0 + n: n = 0 সাধারণ লেখা, 1..6 = # .. ###### */
    A_BULLET = 210, A_NUMLIST, A_UNLIST, A_BOLD, A_ITALIC, A_STRIKE, A_LINK,
    A_TABLE0 = 220,                               /* A_TABLE0 + n: n কলামের টেবিল (2..5) */
    A_SETTINGS = 230
};
static struct ui_menuitem file_items[9 + 2 + NRECENT + 1] = {
    { "New tab", "Ctrl+N", A_NEW }, { "Open...", "Ctrl+O", A_OPEN }, { "-", NULL, 0 },
    { "Save", "Ctrl+S", A_SAVE }, { "Save as...", "F12", A_SAVEAS }, { "Save all", NULL, A_SAVEALL }, { "-", NULL, 0 },
    { "Close tab", "Ctrl+W", A_CLOSE }, { "Exit", "Ctrl+Q", A_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Undo", "Ctrl+Z", A_UNDO }, { "Redo", "Ctrl+Y", A_REDO }, { "-", NULL, 0 },
    { "Cut", "Ctrl+X", A_CUT }, { "Copy", "Ctrl+C", A_COPY }, { "Paste", "Ctrl+V", A_PASTE },
    { "Delete", "Del", A_DEL }, { "-", NULL, 0 }, { "Select all", "Ctrl+A", A_SELALL }, { "Time/Date", "F5", A_TIME },
    { "-", NULL, 0 }, { "Find...", "Ctrl+F", A_FIND }, { "Find next", "F3", A_FINDNEXT },
    { "Find previous   Shift+F3", NULL, A_FINDPREV }, { "Replace...", "Ctrl+R", A_REPLACE }, { "Go to line...", "Ctrl+G", A_GOTO }
};
static struct ui_menuitem format_items[] = {
    { "[ ] Word wrap", NULL, A_WRAP }, { "Font...", NULL, A_FONT }, { "-", NULL, 0 },
    { "[ ] Bangla typing   Ctrl+Space", NULL, A_BANGLA }
};
static struct ui_menuitem view_items[] = {
    { "[x] Status bar", NULL, A_STATUS }, { "-", NULL, 0 },
    { "Line ends: Windows (CRLF)", NULL, A_CRLF }, { "Line ends: Unix (LF)", NULL, A_LF },
    { "-", NULL, 0 },
    { "Zoom in   Ctrl+=", NULL, A_ZOOMIN }, { "Zoom out   Ctrl+-", NULL, A_ZOOMOUT }, { "Restore zoom   Ctrl+0", NULL, A_ZOOM0 },
    { "-", NULL, 0 },
    { "Save as UTF-8", NULL, A_ENC8 }, { "Save as UTF-8 with BOM", NULL, A_ENC8BOM },
    { "Save as UTF-16 LE", NULL, A_ENC16LE }, { "Save as UTF-16 BE", NULL, A_ENC16BE },
    { "-", NULL, 0 }, { "[x] Remember open tabs", NULL, A_REMEMBER }, { "[ ] Dark page", NULL, A_DARK }
};
static const struct ui_menuitem help_items[] = { { "About Notepad", "F1", A_ABOUT } };
static struct ui_menu menus[] = {
    { "File", file_items, 9 }, { "Edit", edit_items, 16 }, { "Format", format_items, 4 }, { "View", view_items, 16 },
    { "Help", help_items, 1 }
};

static void add_recent(const char *p);             /* ২৮ঘ-২ */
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
    if (access(p, F_OK) == 0) add_recent(p);              /* ২৮ঘ-২ */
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
    for (i = 0; i < n; i++) c = cell_next(buf, (int)n, (int)i, c);   /* ২৮ঘ-২: বাংলার ঘর */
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
        nc = cell_next(buf, (int)n, (int)i, c);          /* ২৮ঘ-২: বাংলার ঘর */
        if (nc > col) {
            uint64_t nx = i + 1;
            while (nx < n && is_cont((unsigned char)buf[nx])) nx++;
            return (col - c) * 2 >= nc - c ? (nx < n ? rs + nx : re) : rs + i;
        }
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

static int ask_close(doc *d);

/* ======================= ২৮ঘ-২ ======================= */

/* ---------- পছন্দ: $HOME/.notepad.conf ---------- */
static const char *home_dir(void) { const char *h = getenv("HOME"); return h && h[0] ? h : "/home"; }

static void save_conf(void)
{
    char p[300];
    FILE *f;
    int i;
    snprintf(p, sizeof(p), "%s/.notepad.conf", home_dir());
    f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "# rozOS Notepad\nwrap=%d\nstatus=%d\nzoom=%d\nsize=%d\nremember=%d\nfont=%s\ndark=%d\n",
            word_wrap, show_status, zoom, font_px, remember_tabs, font_path, dark_page);
    for (i = 0; i < NRECENT; i++) if (recent[i][0]) fprintf(f, "recent=%s\n", recent[i]);
    fclose(f);
}

static void load_conf(void)
{
    char p[300], line[600];
    FILE *f;
    int nr = 0;
    snprintf(p, sizeof(p), "%s/.notepad.conf", home_dir());
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        char *v = strchr(line, '=');
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (!v) continue;
        *v++ = 0;
        if (!strcmp(line, "wrap")) word_wrap = atoi(v) != 0;
        else if (!strcmp(line, "status")) show_status = atoi(v) != 0;
        else if (!strcmp(line, "zoom")) zoom = atoi(v);
        else if (!strcmp(line, "size")) font_px = atoi(v);
        else if (!strcmp(line, "remember")) remember_tabs = atoi(v) != 0;
        else if (!strcmp(line, "dark")) dark_page = atoi(v) != 0;
        else if (!strcmp(line, "font")) snprintf(font_path, sizeof(font_path), "%s", v);
        else if (!strcmp(line, "recent") && nr < NRECENT && v[0]) snprintf(recent[nr++], sizeof(recent[0]), "%s", v);
    }
    fclose(f);
    if (zoom < 30 || zoom > 500) zoom = 100;
    if (font_px < 0 || font_px > 96) font_px = 0;
}

/* ---------- Recent files (File মেনুর নিচে) ---------- */
static void rebuild_file_menu(void)
{
    int n = 9, i, k = 0;
    for (i = 0; i < NRECENT; i++) {
        const char *b;
        if (!recent[i][0]) continue;
        if (!k) { file_items[n].label = "-"; file_items[n].shortcut = NULL; file_items[n++].id = 0; }
        b = strrchr(recent[i], '/');
        snprintf(recent_label[i], sizeof(recent_label[i]), "%d  %s", k + 1, b ? b + 1 : recent[i]);
        file_items[n].label = recent_label[i];
        file_items[n].shortcut = NULL;
        file_items[n++].id = A_RECENT0 + i;
        k++;
    }
    if (k) { file_items[n].label = "Clear recent list"; file_items[n].shortcut = NULL; file_items[n++].id = A_RECENTCLR; }
    menus[0].n = n;
}

static void add_recent(const char *p)
{
    int i, j;
    if (!p || !p[0] || !strncmp(p, "/tmp/", 5)) return;
    for (i = 0; i < NRECENT - 1 && strcmp(recent[i], p); i++) {}
    for (j = i; j > 0; j--) memcpy(recent[j], recent[j - 1], sizeof(recent[0]));
    snprintf(recent[0], sizeof(recent[0]), "%s", p);
    rebuild_file_menu();
    save_conf();
}

/* ---------- ফন্ট আর Zoom ---------- */
static int sys_mono_px(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[160];
    int px = 15;
    if (!f) return px;
    while (fgets(line, sizeof(line), f))
        if (!strncmp(line, "mono_font_size=", 15) && atoi(line + 15) > 4) px = atoi(line + 15);
    fclose(f);
    return px;
}

static void apply_font(void)
{
    int px = (font_px > 0 ? font_px : sys_mono_px()) * zoom / 100;
    gfx_font *f = NULL;
    if (px < 6) px = 6;
    if (px > 120) px = 120;
    if (gfx_have_freetype()) f = font_path[0] ? gfx_font_load_ttf(font_path, px, 1) : gfx_font_system(1, px);
    if (!f) {
        if (font_path[0]) snprintf(status_msg, sizeof(status_msg), "Cannot load the font %s", font_path);
        f = zoom == 100 && !font_path[0] ? gfx_font_mono() : NULL;
        if (!f) f = gfx_font_mono();
    }
    if (own_font && own_font != f) gfx_font_free(own_font);
    own_font = f != gfx_font_mono() ? f : NULL;
    mono = f;
    cw = gfx_font_width(mono);
    chh = gfx_font_height(mono) + 2;
    if (cw < 4) cw = 8;
}

static void set_zoom(int z)
{
    if (z < 30) z = 30;
    if (z > 500) z = 500;
    if (z == zoom && mono) return;
    zoom = z;
    apply_font();
    snprintf(status_msg, sizeof(status_msg), "Zoom %d%%", zoom);
    save_conf();
}

/* Format > Font: ফন্ট আর মাপ বাছাই (নিজের ছোট লুপে) */
static void font_dialog(void)
{
    static char names[40][64], paths[40][256];
    const char *items[41];
    static const int sizes_px[] = { 10, 11, 12, 13, 14, 15, 16, 18, 20, 22, 24, 28, 32, 40, 48 };
    char sz_txt[16][8];
    const char *sz_items[16];
    int nf = 1, sel = 0, top = 0, ssel = 5, stop = 0, i, done = 0, nsz = (int)(sizeof(sizes_px) / sizeof(sizes_px[0]));
    DIR *dir = opendir("/usr/share/fonts");
    gfx_font *pv = NULL;
    int pv_sel = -1, pv_px = -1;
    snprintf(names[0], sizeof(names[0]), "System monospace (Settings)");
    paths[0][0] = 0;
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir)) && nf < 40) {
            size_t n = strlen(e->d_name);
            if (n < 5 || (strcasecmp(e->d_name + n - 4, ".ttf") && strcasecmp(e->d_name + n - 4, ".otf"))) continue;
            snprintf(paths[nf], sizeof(paths[nf]), "/usr/share/fonts/%s", e->d_name);
            snprintf(names[nf], sizeof(names[nf]), "%.*s", (int)(n - 4), e->d_name);
            if (font_path[0] && !strcmp(paths[nf], font_path)) sel = nf;
            nf++;
        }
        closedir(dir);
    }
    for (i = 0; i < nf; i++) items[i] = names[i];
    {
        int cur = font_px > 0 ? font_px : sys_mono_px();
        for (i = 0; i < nsz; i++) {
            snprintf(sz_txt[i], sizeof(sz_txt[i]), "%d", sizes_px[i]);
            sz_items[i] = sz_txt[i];
            if (sizes_px[i] == cur) ssel = i;
        }
    }
    while (!done && ui_run(&U)) {
        const struct ui_theme *t = ui_theme_get();
        int w = 520, h = 380, x = (U.w - w) / 2, y = (U.h - h) / 2;
        if (x < 0) x = 0;
        if (y < 0) y = 0;
        ui_panel(U.s, x, y, w, h, t->window_bg, 1);
        gfx_fill_rect(U.s, x + 2, y + 2, w - 4, 24, t->title_a1);
        ui_label(U.s, x + 10, y + 6, "Font", t->text);
        ui_label(U.s, x + 12, y + 34, "Font:", t->text);
        ui_label(U.s, x + 340, y + 34, "Size:", t->text);
        ui_do_list(&U, x + 12, y + 54, 316, 190, items, nf, &sel, &top);
        ui_do_list(&U, x + 340, y + 54, 80, 190, sz_items, nsz, &ssel, &stop);
        if (sel != pv_sel || sizes_px[ssel] != pv_px) {
            if (pv) gfx_font_free(pv);
            pv = paths[sel][0] ? gfx_font_load_ttf(paths[sel], sizes_px[ssel], 1) : gfx_font_system(1, sizes_px[ssel]);
            pv_sel = sel;
            pv_px = sizes_px[ssel];
        }
        ui_sunken(U.s, x + 12, y + 254, w - 24, 76, t->field);
        gfx_set_clip(U.s, x + 14, y + 256, w - 28, 72);
        gfx_text(U.s, pv ? pv : mono, x + 20, y + 262, "The quick brown fox 0123 {}[]", t->field_text);
        gfx_text(U.s, pv ? pv : mono, x + 20, y + 262 + (pv ? gfx_font_height(pv) : 16) + 6, "আমার সোনার বাংলা", t->field_text);
        gfx_reset_clip(U.s);
        if (ui_do_button(&U, x + w - 200, y + h - 40, 88, 28, "OK") || U.key == '\n') {
            snprintf(font_path, sizeof(font_path), "%s", paths[sel]);
            font_px = sizes_px[ssel] == sys_mono_px() && !paths[sel][0] ? 0 : sizes_px[ssel];
            zoom = 100;
            apply_font();
            save_conf();
            done = 1;
        }
        if (ui_do_button(&U, x + w - 100, y + h - 40, 88, 28, "Cancel") || U.key == GFX_KEY_ESC || U.closing) {
            U.closing = 0;
            done = 1;
        }
    }
    if (pv) gfx_font_free(pv);
}

/* ---------- খোঁজা / বদল ---------- */
static int fb_open, fb_repl_on, fb_case, fb_focus;
static char fb_find[256], fb_repl[256];
static struct { int on, dir, all; doc *d; uint64_t pos, start, done; int wrapped, follow; long count, t0; } sr;
#define SR_CH (1u << 20)

static int fold(int c) { return !fb_case && c >= 'A' && c <= 'Z' ? c + 32 : c; }

static int match_at(const char *b, const char *nd, int nl)
{
    int i;
    for (i = 0; i < nl; i++) if (fold((unsigned char)b[i]) != fold((unsigned char)nd[i])) return 0;
    return 1;
}

/* buf-এ: dir > 0 — শুরু [0, lim) এর মধ্যে প্রথমটা; dir < 0 — শেষটা; না পেলে -1 */
static int64_t buf_find(const char *b, uint64_t n, const char *nd, int nl, int dir, uint64_t lim)
{
    uint64_t i, last;
    if ((uint64_t)nl > n) return -1;
    last = n - (uint64_t)nl;                        /* শেষ সম্ভাব্য শুরু */
    if (lim <= last) last = lim ? lim - 1 : 0;
    if (lim == 0) return -1;
    if (dir > 0) {
        int f0 = fold((unsigned char)nd[0]);
        for (i = 0; i <= last; i++) if (fold((unsigned char)b[i]) == f0 && match_at(b + i, nd, nl)) return (int64_t)i;
    } else {
        for (i = last + 1; i-- > 0;) if (match_at(b + i, nd, nl)) return (int64_t)i;
    }
    return -1;
}

static void find_begin(int dir, int all)
{
    doc *d = D();
    uint64_t a, b;
    if (!d) return;
    if (!fb_find[0]) { fb_open = 1; fb_focus = 1; return; }
    sel_range(d, &a, &b);
    memset(&sr, 0, sizeof(sr));
    sr.on = 1;
    sr.dir = dir;
    sr.all = all;
    sr.d = d;
    sr.t0 = gfx_ticks_ms();
    sr.pos = all ? 0 : dir > 0 ? b : a;
    sr.start = sr.pos;
    if (all) {
        if (check_ro(d)) { sr.on = 0; return; }
        undo_point(d, 0);
    }
}

/* ছোট দলিলে Replace all এক বারে: পুরো লেখা নতুন করে */
static int replace_all_small(doc *d)
{
    uint64_t n = d->len, i = 0, o = 0, cur = d->cur;
    int nl = (int)strlen(fb_find), rl = (int)strlen(fb_repl);
    char *in, *out;
    long cnt = 0;
    uint64_t cap;
    if (n > (64u << 20)) return -1;
    in = (char *)malloc((size_t)n + 1);
    if (!in) return -1;
    doc_read(d, 0, in, n);
    cap = rl > nl ? n + (n / (uint64_t)(nl ? nl : 1) + 1) * (uint64_t)(rl - nl) + 16 : n + 16;
    out = (char *)malloc((size_t)cap);
    if (!out) { free(in); return -1; }
    while (i < n) {
        if (i + (uint64_t)nl <= n && fold((unsigned char)in[i]) == fold((unsigned char)fb_find[0]) && match_at(in + i, fb_find, nl)) {
            if (i < d->cur) cur = cur + (uint64_t)rl - (uint64_t)nl;
            memcpy(out + o, fb_repl, (size_t)rl);
            o += (uint64_t)rl;
            i += (uint64_t)nl;
            cnt++;
        } else out[o++] = in[i++];
    }
    if (cnt) {
        doc_delete(d, 0, d->len);
        if (o && doc_insert(d, 0, out, o) < 0) snprintf(status_msg, sizeof(status_msg), "Not enough memory");
        d->cur = d->anc = cur > d->len ? d->len : cur;
    }
    free(in);
    free(out);
    snprintf(status_msg, sizeof(status_msg), "Replaced %ld %s", cnt, cnt == 1 ? "time" : "times");
    return 0;
}

/* পেছনে খোঁজার এক ধাপ (প্রতি ফ্রেমে ~৩০ ms) */
static void find_step(void)
{
    static char buf[SR_CH + 512];
    doc *d = sr.d;
    int nl = (int)strlen(fb_find), rl = (int)strlen(fb_repl);
    long t0 = gfx_ticks_ms();
    if (!sr.on) return;
    if (d != D()) { sr.on = 0; return; }                 /* ট্যাব বদলালে থামা */
    if (sr.all && d->len <= (64u << 20)) {               /* ছোট: এক বারে */
        sr.on = 0;
        if (replace_all_small(d) == 0) return;
        snprintf(status_msg, sizeof(status_msg), "Not enough memory to replace");
        return;
    }
    while (sr.on && gfx_ticks_ms() - t0 < 30) {
        int64_t m = -1;
        if (sr.dir > 0) {
            uint64_t want = SR_CH + (uint64_t)nl - 1, got;
            if (sr.pos + (uint64_t)nl > d->len) {
                if (!sr.all && !sr.wrapped && sr.start > 0) { sr.wrapped = 1; sr.pos = 0; continue; }
                sr.on = 0;
                break;
            }
            got = doc_read(d, sr.pos, buf, want);
            m = buf_find(buf, got, fb_find, nl, 1, SR_CH);
            if (m >= 0) {
                m += (int64_t)sr.pos;
                if (sr.wrapped && (uint64_t)m >= sr.start) { sr.on = 0; m = -1; break; }
            } else {
                sr.pos += SR_CH;
                sr.done += SR_CH;
                if (sr.wrapped && sr.pos >= sr.start) { sr.on = 0; break; }
            }
        } else {
            uint64_t lo = sr.pos > SR_CH ? sr.pos - SR_CH : 0, hi = sr.pos + (uint64_t)nl - 1, got;
            if (hi > d->len) hi = d->len;
            if (sr.pos == 0 || hi <= lo) {
                if (!sr.wrapped && sr.start < d->len) { sr.wrapped = 1; sr.pos = d->len; continue; }
                sr.on = 0;
                break;
            }
            got = doc_read(d, lo, buf, hi - lo);
            m = buf_find(buf, got, fb_find, nl, -1, sr.pos - lo);
            if (m >= 0) {
                m += (int64_t)lo;
                if (sr.wrapped && (uint64_t)m < sr.start) { sr.on = 0; m = -1; break; }
            } else {
                sr.done += sr.pos - lo;
                sr.pos = lo;
                if (lo == 0) {
                    if (!sr.wrapped && sr.start < d->len) { sr.wrapped = 1; sr.pos = d->len; }
                    else sr.on = 0;
                }
            }
        }
        if (m >= 0) {
            if (sr.all) {                                /* বড় ফাইলে Replace all — টুকরো ধরে */
                doc_delete(d, (uint64_t)m, (uint64_t)nl);
                if (rl) doc_insert(d, (uint64_t)m, fb_repl, (uint64_t)rl);
                sr.pos = (uint64_t)m + (uint64_t)rl;
                sr.count++;
                if (sr.count >= 50000) {
                    snprintf(status_msg, sizeof(status_msg), "Replaced %ld times - stopped (too many for a big file; run again)", sr.count);
                    sr.on = 0;
                    return;
                }
                continue;
            }
            d->anc = (uint64_t)m;
            d->cur = (uint64_t)m + (uint64_t)nl;
            d->want_col = -1;
            d->group = 0;
            sr.on = 0;
            sr.follow = 1;
            status_msg[0] = 0;
            return;
        }
    }
    if (!sr.on) {
        if (sr.all) snprintf(status_msg, sizeof(status_msg), "Replaced %ld %s", sr.count, sr.count == 1 ? "time" : "times");
        else snprintf(status_msg, sizeof(status_msg), "Cannot find \"%.60s\"", fb_find);
    }
}

static void replace_one(void)
{
    doc *d = D();
    uint64_t a, b;
    int nl = (int)strlen(fb_find);
    char tmp[256];
    if (!d || !fb_find[0]) { fb_open = fb_repl_on = 1; fb_focus = 1; return; }
    sel_range(d, &a, &b);
    if (b - a == (uint64_t)nl && doc_read(d, a, tmp, (uint64_t)nl) == (uint64_t)nl && match_at(tmp, fb_find, nl)) {
        type_text(d, fb_repl, strlen(fb_repl), 0);
        d->group = 0;
    }
    find_begin(1, 0);
}

/* ---------- Go to line ---------- */
static void goto_line(void)
{
    doc *d = D();
    char b[32], pr[80];
    int64_t T, L, o;
    if (!d) return;
    T = total_lines(d);
    if (T < 0) { snprintf(status_msg, sizeof(status_msg), "Still counting lines - try Go to again in a moment"); return; }
    snprintf(b, sizeof(b), "%lld", (long long)(nl_before(d, d->cur) + 1));
    snprintf(pr, sizeof(pr), "Line number (1 - %lld):", (long long)T);
    if (!ui_inputbox("Go to line", pr, b, sizeof(b))) return;
    L = atoll(b);
    if (L < 1) L = 1;
    if (L > T) L = T;
    o = line_offset(d, L - 1);
    if (o < 0) { snprintf(status_msg, sizeof(status_msg), "Still counting lines - try again in a moment"); return; }
    d->cur = d->anc = (uint64_t)o;
    d->want_col = -1;
    d->group = 0;
    sr.follow = 1;
}

/* ---------- লাইনের শেষ রূপান্তর ---------- */
static void mark_dirty(doc *d) { d->saved_id = ~0u; }

static void convert_eol(doc *d, int to_crlf)
{
    uint64_t n = d->len, i, o = 0, cur = d->cur;
    char *in, *out;
    if (check_ro(d)) return;
    if (n > (32u << 20)) {                              /* বড়: Save-এর সময় */
        d->eol_conv = to_crlf ? 2 : 1;
        mark_dirty(d);
        snprintf(status_msg, sizeof(status_msg), "All line ends become %s when you save", to_crlf ? "CRLF" : "LF");
        return;
    }
    in = (char *)malloc((size_t)n + 1);
    out = (char *)malloc((size_t)n * 2 + 2);
    if (!in || !out) { free(in); free(out); snprintf(status_msg, sizeof(status_msg), "Not enough memory"); return; }
    doc_read(d, 0, in, n);
    for (i = 0; i < n; i++) {
        if (i == d->cur) cur = o;
        if (in[i] == '\r' && i + 1 < n && in[i + 1] == '\n') continue;
        if (in[i] == '\n' && to_crlf) out[o++] = '\r';
        out[o++] = in[i];
    }
    if (d->cur >= n) cur = o;
    if (o != n || memcmp(in, out, (size_t)n)) {
        undo_point(d, 0);
        doc_delete(d, 0, d->len);
        if (o) doc_insert(d, 0, out, o);
        d->cur = d->anc = cur > d->len ? d->len : cur;
        snprintf(status_msg, sizeof(status_msg), "All line ends are now %s (Ctrl+Z undoes)", to_crlf ? "CRLF (Windows)" : "LF (Unix)");
    }
    free(in);
    free(out);
}

/* ---------- আগের ট্যাব ফেরা: $HOME/.cache/notepad/ ---------- */
static void cache_dir(char *p, size_t n)
{
    snprintf(p, n, "%s/.cache", home_dir());
    mkdir(p, 0755);
    snprintf(p, n, "%s/.cache/notepad", home_dir());
    mkdir(p, 0755);
}

static int doc_write_raw(doc *d, const char *path)
{
    static char buf[1 << 20];
    uint64_t o = 0;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    while (o < d->len) {
        uint64_t n = doc_read(d, o, buf, sizeof(buf)), w = 0;
        while (w < n) {
            ssize_t r = write(fd, buf + w, (size_t)(n - w));
            if (r <= 0) { close(fd); unlink(path); return -1; }
            w += (uint64_t)r;
        }
        o += n;
    }
    close(fd);
    return 0;
}

#define SESSION_BIG (256u << 20)                       /* এর বড় সেভ-না-করা লেখা ফেরা যায় না — জিজ্ঞেস করা হয় */

/* সব ট্যাব লিখে রাখা; 1 = ঠিক আছে (বেরোনো যায়) */
static int save_session(void)
{
    char dir[300], p[400], tp[400];
    FILE *f;
    int i;
    long stamp = (long)time(NULL);
    cache_dir(dir, sizeof(dir));
    snprintf(tp, sizeof(tp), "%s/session.tmp", dir);
    f = fopen(tp, "w");
    if (!f) return 0;
    fprintf(f, "rozos-notepad-session 1\nactive %d\n", act);
    for (i = 0; i < ntab; i++) {
        doc *d = tabs[i];
        char cf[400] = "-";
        if (!dirty(d) && !d->path[0]) continue;             /* খালি Untitled */
        if (dirty(d)) {
            if (d->len > SESSION_BIG) { act = i; if (!ask_close(d)) { fclose(f); unlink(tp); return 0; } if (!d->path[0]) continue; }
            else {
                snprintf(cf, sizeof(cf), "%s/tab-%ld-%d.txt", dir, stamp, i);
                if (doc_write_raw(d, cf) < 0) { act = i; if (!ask_close(d)) { fclose(f); unlink(tp); return 0; } snprintf(cf, sizeof(cf), "-"); }
            }
        }
        fprintf(f, "%d\t%d\t%d\t%d\t%llu\t%llu\t%s\t%s\n", strcmp(cf, "-") != 0, d->crlf, d->bom, d->enc,
                (unsigned long long)d->cur, (unsigned long long)d->top, cf, d->path[0] ? d->path : "-");
    }
    fclose(f);
    snprintf(p, sizeof(p), "%s/session.txt", dir);
    if (rename(tp, p) < 0) { unlink(p); rename(tp, p); }
    sync();
    return 1;
}

/* session.txt-এ নেই এমন পুরোনো tab-*.txt মোছা (সব ট্যাব বন্ধের পরে) */
static void clean_cache(void)
{
    char dir[300], p[400], line[1200];
    char *keep = NULL;
    size_t kn = 0;
    FILE *f;
    DIR *dd;
    struct dirent *e;
    snprintf(dir, sizeof(dir), "%s/.cache/notepad", home_dir());
    snprintf(p, sizeof(p), "%s/session.txt", dir);
    f = fopen(p, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            char *n = (char *)realloc(keep, kn + strlen(line) + 1);
            if (!n) break;
            keep = n;
            memcpy(keep + kn, line, strlen(line) + 1);
            kn += strlen(line);
        }
        fclose(f);
    }
    dd = opendir(dir);
    if (dd) {
        while ((e = readdir(dd)))
            if (!strncmp(e->d_name, "tab-", 4) && (!keep || !strstr(keep, e->d_name))) {
                snprintf(p, sizeof(p), "%s/%s", dir, e->d_name);
                unlink(p);
            }
        closedir(dd);
    }
    free(keep);
}

static void restore_session(void)
{
    char p[400], line[1200], e[700];
    FILE *f;
    int want_act = 0, first = ntab;
    snprintf(p, sizeof(p), "%s/.cache/notepad/session.txt", home_dir());
    f = fopen(p, "r");
    if (!f) return;
    if (!fgets(line, sizeof(line), f) || strncmp(line, "rozos-notepad-session", 21)) { fclose(f); return; }
    while (fgets(line, sizeof(line), f)) {
        char *fl[8];
        int k = 0, dirty_tab;
        char *q = line;
        doc *d;
        size_t n = strlen(line);
        if (n && line[n - 1] == '\n') line[--n] = 0;
        if (!strncmp(line, "active ", 7)) { want_act = atoi(line + 7); continue; }
        while (k < 8) { fl[k++] = q; q = strchr(q, '\t'); if (!q) break; *q++ = 0; }
        if (k < 8) continue;
        dirty_tab = atoi(fl[0]);
        if (dirty_tab) {
            d = doc_open(fl[6], e, sizeof(e));
            if (!d) continue;
            if (strcmp(fl[7], "-")) {
                struct stat st;
                snprintf(d->path, sizeof(d->path), "%s", fl[7]);
                d->readonly = stat(fl[7], &st) == 0 && access(fl[7], W_OK) != 0;
            } else d->path[0] = 0;
            set_title(d);
            d->crlf = atoi(fl[1]);
            d->bom = atoi(fl[2]);
            d->enc = atoi(fl[3]);
            mark_dirty(d);
        } else {
            if (!strcmp(fl[7], "-")) continue;
            d = doc_open(fl[7], e, sizeof(e));
            if (!d) continue;
        }
        d->cur = d->anc = strtoull(fl[4], NULL, 10);
        d->top = strtoull(fl[5], NULL, 10);
        if (d->cur > d->len) d->cur = d->anc = d->len;
        if (d->top > d->len) d->top = 0;
        d->top = row_start(d, d->top);
        add_tab(d);
    }
    fclose(f);
    if (ntab > first) act = first + (want_act < ntab - first ? want_act : 0);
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
    add_recent(path);                                    /* ২৮ঘ-২ */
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

/* ======================= ধাপ ৩৭: ফরম্যাটের টুলবার =======================
 * Windows 11-এর Notepad-এর মতো: লেখা সাধারণ লেখাই থাকে, বোতাম Markdown-এর চিহ্ন বসায় —
 * Heading = লাইনের শুরুতে "# ", তালিকা = "- " / "1. ", Bold = **…**, Italic = *…*,
 * Strikethrough = ~~…~~, Link = [লেখা](ঠিকানা), Table = | … | সারি। আবার চাপলে চিহ্ন সরে (টগল)। */

/* লাইনের শুরুর চিহ্ন: kind 0 নেই, 1 heading (level 1..6), 2 "- " তালিকা, 3 "1. " তালিকা; ফেরত চিহ্নের বাইট */
static int line_prefix_len(doc *d, uint64_t ls, int *kind, int *level)
{
    char b[16];
    uint64_t n = ls < d->len ? d->len - ls : 0;
    int i = 0;
    *kind = 0;
    *level = 0;
    if (n > sizeof(b)) n = sizeof(b);
    if (!n) return 0;
    doc_read(d, ls, b, n);
    while (i < (int)n && i < 6 && b[i] == '#') i++;
    if (i > 0 && i < (int)n && b[i] == ' ') { *kind = 1; *level = i; return i + 1; }
    if (n >= 2 && (b[0] == '-' || b[0] == '*' || b[0] == '+') && b[1] == ' ') { *kind = 2; return 2; }
    for (i = 0; i < (int)n && i < 4 && b[i] >= '0' && b[i] <= '9'; i++) {}
    if (i > 0 && i + 1 < (int)n && b[i] == '.' && b[i + 1] == ' ') { *kind = 3; return i + 2; }
    return 0;
}

/* at-এ oldn বাইটের চিহ্ন newn বাইটে বদলালে অবস্থান p কোথায় যায় */
static void adj_pos(uint64_t *p, uint64_t at, uint64_t oldn, uint64_t newn)
{
    if (*p >= at + oldn) *p = *p - oldn + newn;
    else if (*p >= at) *p = at + newn;
}

/* কার্সরের লাইনের heading (0 = সাধারণ লেখা) — টুলবারে দেখাতে */
static int cur_heading(doc *d)
{
    int kind, lev;
    line_prefix_len(d, row_start_nowrap(d, d->cur), &kind, &lev);
    return kind == 1 ? lev : 0;
}

/* বাছাই করা প্রতিটা লাইনে (বা কার্সরের লাইনে) চিহ্ন: what 0 heading(level), 1 "- ", 2 "1. ", 3 তালিকা সরানো */
static void line_format(doc *d, int what, int level)
{
    uint64_t a, b, ls, re, nx;
    int ow = wrap_cols, kind, lev, last, n = 0, num = 1, multi;
    if (check_ro(d)) return;
    sel_range(d, &a, &b);
    if (b > a && doc_byte(d, b - 1) == '\n') b--;        /* পরের লাইনের শুরুতে শেষ = সেই লাইন বাদ */
    wrap_cols = 0;
    ls = row_start_nowrap(d, a);
    row_next(d, ls, &re, &last);
    multi = b > re;
    line_prefix_len(d, ls, &kind, &lev);
    /* টগল: প্রথম লাইনে আগে থেকেই একই চিহ্ন থাকলে সরানো */
    if (what == 0 && kind == 1 && lev == level) level = 0;
    if ((what == 1 && kind == 2) || (what == 2 && kind == 3)) what = 3;
    undo_point(d, 0);
    for (;;) {
        char pre[16];
        int plen = line_prefix_len(d, ls, &kind, &lev);
        uint64_t nl;
        row_next(d, ls, &re, &last);
        pre[0] = 0;
        if (what == 0) {
            if (level > 0) { memset(pre, '#', (size_t)level); pre[level] = ' '; pre[level + 1] = 0; }
        } else if (what == 3) {
            if (kind != 2 && kind != 3) plen = 0;          /* heading থাকলে থাক */
        } else if (multi && re == ls) {
            plen = -1;                                     /* কয়েক লাইনের তালিকায় খালি লাইন বাদ */
        } else if (what == 1) strcpy(pre, "- ");
        else snprintf(pre, sizeof(pre), "%d. ", num++);
        if (plen >= 0) {
            nl = strlen(pre);
            if (plen) doc_delete(d, ls, (uint64_t)plen);
            if (nl && doc_insert(d, ls, pre, nl) < 0) { snprintf(status_msg, sizeof(status_msg), "Not enough memory"); break; }
            adj_pos(&d->cur, ls, (uint64_t)plen, nl);
            adj_pos(&d->anc, ls, (uint64_t)plen, nl);
            adj_pos(&b, ls, (uint64_t)plen, nl);
        }
        nx = row_next(d, ls, &re, &last);
        if (last || nx > b || nx <= ls || ++n > 20000) break;
        ls = nx;
    }
    wrap_cols = ow;
    d->want_col = -1;
    d->group = 0;
    sr.follow = 1;
}

/* বাছাইয়ের দুই পাশে চিহ্ন (** * ~~); আগে থেকেই থাকলে সরানো; বাছাই না থাকলে চিহ্নের মাঝে কার্সর */
static void wrap_sel(doc *d, const char *m)
{
    uint64_t a, b, n = strlen(m);
    char t1[8], t2[8];
    if (check_ro(d)) return;
    sel_range(d, &a, &b);
    undo_point(d, 0);
    if (a >= n && b + n <= d->len) {
        doc_read(d, a - n, t1, n);
        doc_read(d, b, t2, n);
        if (!memcmp(t1, m, (size_t)n) && !memcmp(t2, m, (size_t)n)) {
            doc_delete(d, b, n);
            doc_delete(d, a - n, n);
            d->anc = a - n;
            d->cur = b - n;
            goto done;
        }
    }
    if (doc_insert(d, b, m, n) < 0 || doc_insert(d, a, m, n) < 0) { snprintf(status_msg, sizeof(status_msg), "Not enough memory"); return; }
    d->anc = a + n;
    d->cur = b + n;
done:
    d->want_col = -1;
    d->group = 0;
    sr.follow = 1;
}

static void insert_link(doc *d)
{
    static char url[400] = "https://";
    char txt[400], out[900];
    uint64_t a, b;
    if (check_ro(d)) return;
    if (!ui_inputbox("Insert link", "Link address:", url, sizeof(url)) || !url[0]) return;
    sel_range(d, &a, &b);
    txt[0] = 0;
    if (b > a && b - a < sizeof(txt)) {
        doc_read(d, a, txt, b - a);
        txt[b - a] = 0;
        if (strchr(txt, '\n') || strlen(txt) != b - a) txt[0] = 0;
    }
    snprintf(out, sizeof(out), "[%s](%s)", txt[0] ? txt : url, url);
    type_text(d, out, strlen(out), 0);
    sr.follow = 1;
}

static void insert_table(doc *d, int cols)
{
    char out[1200];
    const char *nl = d->crlf ? "\r\n" : "\n";
    int i, r;
    size_t o = 0;
    uint64_t a, b;
    if (check_ro(d)) return;
    sel_range(d, &a, &b);
    if (a != row_start_nowrap(d, a)) o += (size_t)snprintf(out + o, sizeof(out) - o, "%s", nl);
    for (r = 0; r < 4; r++) {                             /* মাথা, দাগ, দুটো খালি সারি */
        o += (size_t)snprintf(out + o, sizeof(out) - o, "|");
        for (i = 0; i < cols; i++)
            o += (size_t)snprintf(out + o, sizeof(out) - o, r == 0 ? " Column %d |" : r == 1 ? " --- |" : "     |", i + 1);
        o += (size_t)snprintf(out + o, sizeof(out) - o, "%s", nl);
    }
    type_text(d, out, o, 0);
    sr.follow = 1;
}

/* অক্ষর গোনা (UTF-8-এর শুরুর বাইট); খুব বড় হলে -1 */
static int64_t char_count(doc *d, uint64_t a, uint64_t b)
{
    static char buf[65536];
    int64_t c = 0;
    if (b - a > 4u * 1024 * 1024) return -1;
    while (a < b) {
        uint64_t n = b - a > sizeof(buf) ? sizeof(buf) : b - a, i;
        doc_read(d, a, buf, n);
        for (i = 0; i < n; i++) if (!is_cont((unsigned char)buf[i])) c++;
        a += n;
    }
    return c;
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
    case A_STATUS: show_status = !show_status; save_conf(); break;
    case A_CRLF: case A_LF: {
        /* নতুন Enter কেমন হবে আর Save-এ কেমন থাকবে; ২৮ঘ-২: চাইলে আগের লাইনগুলোও বদলানো */
        d->crlf = a == A_CRLF;
        snprintf(status_msg, sizeof(status_msg), "New lines will end with %s", d->crlf ? "CRLF (Windows)" : "LF (Unix)");
        if (d->len && !d->readonly &&
            ui_msgbox("Line ends", d->crlf ? "Change all the existing line ends to Windows (CRLF) too?"
                                           : "Change all the existing line ends to Unix (LF) too?",
                      UI_MB_YESNO | UI_MB_QUESTION) == UI_YES)
            convert_eol(d, d->crlf);
        break;
    }
    case A_ABOUT:
        ui_msgbox("About Notepad", "Notepad for rozOS (phase 28d)\n\nTabs, undo/redo, and very big files:\n"
                  "a 2 GB file opens at once - only what you see is read.\n\nCtrl+N new tab, Ctrl+W close, Ctrl+Tab next tab.\n"
                  "Ctrl+F find, F3 / Shift+F3 next / previous, Ctrl+R replace, Ctrl+G go to line.\n"
                  "Ctrl+= / Ctrl+- / Ctrl+0 (or Ctrl+wheel) zoom, View > Word wrap, Font.\n"
                  "Toolbar: heading, lists, Ctrl+B bold, italic, strikethrough, Ctrl+K link, table\n"
                  "(Markdown marks in plain text, like Windows 11 Notepad).\n"
                  "Ctrl+Space: Bangla typing (Avro phonetic).\n"
                  "Open tabs - even unsaved ones - come back next time (View > Remember open tabs).",
                  UI_MB_OK | UI_MB_INFO);
        break;
    /* ২৮ঘ-২ */
    case A_FIND: fb_open = 1; fb_repl_on = 0; fb_focus = 1; break;
    case A_REPLACE: fb_open = 1; fb_repl_on = 1; fb_focus = 1; break;
    case A_FINDNEXT: find_begin(U.mods & GFX_MOD_SHIFT ? -1 : 1, 0); break;
    case A_FINDPREV: find_begin(-1, 0); break;
    case A_GOTO: goto_line(); break;
    case A_WRAP: word_wrap = !word_wrap; d->hcol = 0; d->top = row_start(d, d->top); sr.follow = 1; save_conf(); break;
    case A_FONT: font_dialog(); break;
    case A_ZOOMIN: set_zoom(zoom + 10); break;
    case A_ZOOMOUT: set_zoom(zoom - 10); break;
    case A_ZOOM0: set_zoom(100); break;
    case A_ENC8: case A_ENC8BOM: case A_ENC16LE: case A_ENC16BE:
        d->enc = a == A_ENC16LE ? 1 : a == A_ENC16BE ? 2 : 0;
        d->bom = a == A_ENC8BOM;
        mark_dirty(d);
        snprintf(status_msg, sizeof(status_msg), "Will be saved as %s", a == A_ENC8 ? "UTF-8" : a == A_ENC8BOM ? "UTF-8 with BOM" :
                 a == A_ENC16LE ? "UTF-16 LE" : "UTF-16 BE");
        break;
    case A_REMEMBER: remember_tabs = !remember_tabs; save_conf(); break;
    case A_DARK: dark_page = !dark_page; save_conf(); break;                        /* ৩১গ */
    case A_BANGLA:
        rozbn_reset(&bcomp);
        snprintf(status_msg, sizeof(status_msg), rozbn_toggle() ? "Bangla typing (Avro phonetic) - Ctrl+Space for English"
                                                                : "English typing - Ctrl+Space for Bangla");
        break;
    case A_RECENTCLR: memset(recent, 0, sizeof(recent)); rebuild_file_menu(); save_conf(); break;
    /* ধাপ ৩৭: ফরম্যাটের টুলবার */
    case A_BULLET: line_format(d, 1, 0); break;
    case A_NUMLIST: line_format(d, 2, 0); break;
    case A_UNLIST: line_format(d, 3, 0); break;
    case A_BOLD: wrap_sel(d, "**"); break;
    case A_ITALIC: wrap_sel(d, "*"); break;
    case A_STRIKE: wrap_sel(d, "~~"); break;
    case A_LINK: insert_link(d); break;
    default:
        if (a >= A_HEAD0 && a <= A_HEAD0 + 6) line_format(d, 0, a - A_HEAD0);
        else if (a >= A_TABLE0 + 2 && a <= A_TABLE0 + 5) insert_table(d, a - A_TABLE0);
        else if (a >= A_RECENT0 && a < A_RECENT0 + NRECENT && recent[a - A_RECENT0][0]) {
            char p[512];
            snprintf(p, sizeof(p), "%s", recent[a - A_RECENT0]);
            if (access(p, F_OK) != 0) {
                char m[600];
                snprintf(m, sizeof(m), "%s is not there any more.", p);
                ui_msgbox("Notepad", m, UI_MB_OK | UI_MB_WARN);
            } else open_path(p);
        }
        break;
    }
}

static const char *enc_name(doc *d)
{
    return d->enc == 1 ? "UTF-16 LE" : d->enc == 2 ? "UTF-16 BE" : d->bom ? "UTF-8 BOM" : "UTF-8";
}

/* ---------- ধাপ ৩৭: Windows 11 Notepad-ধাঁচের চেহারা (ট্যাব ওপরে, মেনু+টুলবার এক সারিতে, ঘরওয়ালা স্ট্যাটাস) ----------
 * রং সবই চালু থিম থেকে (classic / modern / light) — নিজের কোনো নির্দিষ্ট রং নেই, পাতার রং আগের মতোই। */
static uint32_t c_strip(const struct ui_theme *t) { return ug_mix(t->window_bg, t->dark, 30); }   /* ট্যাবের পেছনের ফিতা */
static uint32_t c_line(const struct ui_theme *t) { return ug_mix(t->window_bg, t->dark, 45); }    /* সরু ভাগের রেখা */

/* টুলবারের সমতল বোতাম: মাউস ওপরে বা চালু থাকলে গোল কোণের হালকা পটভূমি; ক্লিকে 1 */
static int tb_button(int x, int y, int w, int h, int on)
{
    const struct ui_theme *t = ui_theme_get();
    int hov = ui_hover(&U, x, y, w, h);
    if (on || hov) ug_fill_rrect(U.s, x, y, w, h, 4, on ? t->face_down : t->face_hover);
    if (ui_clicked(&U, x, y, w, h)) { U.pressed = 0; return 1; }
    return 0;
}

static void chev_down(gfx_surface *s, int cx, int cy, uint32_t c)
{
    gfx_line(s, cx - 4, cy - 2, cx, cy + 2, c);
    gfx_line(s, cx, cy + 2, cx + 4, cy - 2, c);
}

/* টুলবারের ছোট আঁকা আইকন (১৬×১৬ বাক্সে) */
static void tool_icon(gfx_surface *s, int kind, int x, int y, uint32_t c)
{
    int i;
    switch (kind) {
    case 'L':                                        /* তালিকা: বিন্দু আর দাগ */
        for (i = 0; i < 3; i++) {
            ug_fill_circle(s, (float)x + 2.5f, (float)(y + 3 + i * 5) + 0.5f, 1.6f, c);
            gfx_hline(s, x + 6, y + 3 + i * 5, 10, c);
        }
        break;
    case 'B':                                        /* Bold: মোটা B */
        gfx_text(s, NULL, x + 3, y, "B", c);
        gfx_text(s, NULL, x + 4, y, "B", c);
        break;
    case 'I':                                        /* Italic: হেলানো I */
        gfx_line(s, x + 10, y + 2, x + 6, y + 14, c);
        gfx_line(s, x + 11, y + 2, x + 7, y + 14, c);
        gfx_hline(s, x + 7, y + 2, 7, c);
        gfx_hline(s, x + 3, y + 14, 7, c);
        break;
    case 'S':                                        /* Strikethrough */
        gfx_text(s, NULL, x + 4, y, "S", c);
        gfx_hline(s, x + 1, y + 8, 14, c);
        break;
    case 'K':                                        /* Link: দুটো জোড়া আংটা */
        gfx_round_rect(s, x, y + 5, 9, 7, 3, c);
        gfx_round_rect(s, x + 7, y + 5, 9, 7, 3, c);
        break;
    case 'T':                                        /* Table */
        gfx_round_rect(s, x + 1, y + 2, 14, 12, 2, c);
        gfx_hline(s, x + 1, y + 6, 14, c);
        gfx_hline(s, x + 1, y + 10, 14, c);
        gfx_vline(s, x + 6, y + 2, 12, c);
        gfx_vline(s, x + 10, y + 2, 12, c);
        break;
    }
}

/* মেনু-সারির একটা শিরোনাম (File/Edit/View): সমতল, মাউসে গোল পটভূমি; ক্লিকে নিচে Windows 11-ধাঁচের মেনু */
static int menu_title(int x, int y, const char *title, int *w_out)
{
    const struct ui_theme *t = ui_theme_get();
    int w = gfx_text_width(NULL, title) + 22, h = MENUROW_H - 8, clicked;
    clicked = tb_button(x, y + 4, w, h, 0);
    gfx_text(U.s, NULL, x + 11, y + (MENUROW_H - 16) / 2, title, t->text);
    *w_out = w;
    return clicked;
}

/* View মেনু = আগের Format + View + Help একসাথে (ছবির মতো শুধু File, Edit, View) */
static int view_menu_popup(int x, int y)
{
    static struct ui_menuitem all[4 + 1 + 16 + 1 + 1];
    int n = 0, i;
    for (i = 0; i < 4; i++) all[n++] = format_items[i];
    all[n].label = "-"; all[n].shortcut = NULL; all[n++].id = 0;
    for (i = 0; i < 16; i++) all[n++] = view_items[i];
    all[n].label = "-"; all[n].shortcut = NULL; all[n++].id = 0;
    all[n++] = help_items[0];
    return ui_popup_menu(all, n, x, y);
}

/* ডানের গিয়ার: পছন্দগুলো এক জায়গায় */
static int settings_popup(int x, int y)
{
    struct ui_menuitem m[10];
    int n = 0;
    m[n++] = format_items[0];                         /* Word wrap */
    m[n++] = format_items[3];                         /* Bangla typing */
    m[n++] = view_items[15];                          /* Dark page */
    m[n++] = view_items[0];                           /* Status bar */
    m[n++] = view_items[14];                          /* Remember open tabs */
    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
    m[n++] = format_items[1];                         /* Font... */
    m[n].label = "-"; m[n].shortcut = NULL; m[n++].id = 0;
    m[n++] = help_items[0];                           /* About */
    return ui_popup_menu(m, n, x, y);
}

/* স্ট্যাটাস বারের একটা ঘর: লেখা বাঁ দিকে, ডানে সরু দাগ; ক্লিক করা যায় (1) */
static int status_cell(int x, int y, int w, int h, const char *txt, int clickable, int sep)
{
    const struct ui_theme *t = ui_theme_get();
    gfx_surface *s = U.s;
    int clicked = 0;
    if (w <= 0) return 0;
    if (clickable && ui_hover(&U, x + 2, y + 3, w - 4, h - 6)) ug_fill_rrect(s, x + 2, y + 3, w - 4, h - 6, 4, t->face_hover);
    if (clickable && ui_clicked(&U, x, y, w, h)) { U.pressed = 0; clicked = 1; }
    gfx_set_clip(s, x, y, w - 8 > 0 ? w - 8 : 1, h);
    gfx_text(s, NULL, x + 12, y + (h - 16) / 2, txt, t->text);
    gfx_reset_clip(s);
    if (sep) gfx_vline(s, x + w - 1, y + 6, h - 12, c_line(t));
    return clicked;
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
    int W = U.w, H = U.h, a, ex, ey, ew, eh, rows, cols, i, nvis, k, shift, ctrl, fbh;
    char line[600];
    uint64_t pos;
    static int dragging;

    view_items[0].label = show_status ? "[x] Status bar" : "[ ] Status bar";
    view_items[14].label = remember_tabs ? "[x] Remember open tabs" : "[ ] Remember open tabs";   /* ২৮ঘ-২ */
    view_items[15].label = dark_page ? "[x] Dark page" : "[ ] Dark page";                    /* ৩১গ */
    format_items[0].label = word_wrap ? "[x] Word wrap" : "[ ] Word wrap";
    format_items[3].label = rozbn_mode() ? "[x] Bangla typing   Ctrl+Space" : "[ ] Bangla typing   Ctrl+Space";
    /* ধাপ ৩৭: মেনু-ফিতা নেই (নিজের সমতল মেনু-সারি) — তাই মেনুর শর্টকাট এখানে নিজে দেখা */
    a = 0;
    if (U.key) {
        int m, j;
        for (m = 0; m < 5 && U.key; m++)
            for (j = 0; j < menus[m].n; j++)
                if (menus[m].items[j].shortcut && ui_shortcut_key(menus[m].items[j].shortcut) == U.key) {
                    a = menus[m].items[j].id;
                    U.key = 0;
                    break;
                }
        if (U.key == 2) { a = A_BOLD; U.key = 0; }                 /* Ctrl+B */
        else if (U.key == 11) { a = A_LINK; U.key = 0; }           /* Ctrl+K */
        else if (U.key == GFX_KEY_F10) {                           /* F10 = File মেনু */
            U.key = 0;
            a = ui_popup_menu(file_items, menus[0].n, 4, TAB_H + MENUROW_H - 2);
        }
    }
    if (a > 0) action(a);
    d = D();
    gfx_fill_rect(s, 0, 0, W, H, t->window_bg);

    /* ---- ট্যাবের সারি (সবার ওপরে, Windows 11-এর মতো) ---- */
    gfx_fill_rect(s, 0, 0, W, TAB_H, c_strip(t));
    ui_draw_icon(s, 12, (TAB_H - 16) / 2 + 2, 16, "notepad", 'e');
    {
        int x0 = 40, avail = W - x0 - 48 - UI_CAPTION_W, tw = ntab ? avail / ntab : avail, plus_x, ttop = 6, th = TAB_H - 6;   /* ৩৮ঞ: ডানে — □ ✕ */
        if (tw > 240) tw = 240;
        if (tw < 120) tw = 120;
        if (avail < tw) avail = tw;
        if (act * tw - tab_off > avail - tw) tab_off = act * tw - (avail - tw);
        if (act * tw < tab_off) tab_off = act * tw;
        if (tab_off > ntab * tw - avail) tab_off = ntab * tw - avail;
        if (tab_off < 0) tab_off = 0;
        gfx_set_clip(s, x0, 0, avail, TAB_H);
        for (i = 0; i < ntab; i++) {
            int x = x0 + i * tw - tab_off, hov, cx = x + tw - 32, cy = ttop + (th - 24) / 2, chov, closing = 0;
            char nm[100];
            if (x + tw < x0 || x > x0 + avail) continue;
            hov = ui_hover(&U, x, ttop, tw, th);
            chov = ui_hover(&U, cx, cy, 24, 24);
            if (i == act) gfx_fill_round_rect(s, x, ttop, tw, th + 10, 8, t->window_bg);   /* নিচের গোল কোণ মেনু-সারিতে ঢাকা পড়ে */
            else if (hov) gfx_fill_round_rect(s, x + 2, ttop + 2, tw - 4, th - 6, 6, ug_mix(c_strip(t), t->window_bg, 55));
            snprintf(nm, sizeof(nm), "%s", tabs[i]->title);
            gfx_set_clip(s, x + 10 > x0 ? x + 10 : x0, 0, tw - 46 > 1 ? tw - 46 : 1, TAB_H);
            gfx_text(s, NULL, x + 14, ttop + (th - 16) / 2, nm, i == act ? t->text : t->text_dim);
            gfx_set_clip(s, x0, 0, avail, TAB_H);
            /* ডানে: মাউস থাকলে বা চালু ট্যাবে ×; সেভ না করা লেখা থাকলে (মাউস না থাকলে) গোল বিন্দু — Windows-এর মতো */
            if (chov) ug_fill_rrect(s, cx, cy, 24, 24, 4, t->face_hover);
            if (dirty(tabs[i]) && !chov) ug_fill_circle(s, (float)cx + 12.0f, (float)cy + 12.0f, 3.5f, i == act ? t->text : t->text_dim);
            else if (i == act || hov) ug_glyph(s, UG_CLOSE, cx + 5, cy + 5, 14, i == act || chov ? t->text : t->text_dim);
            if (ui_clicked(&U, cx, cy, 24, 24)) {
                gfx_reset_clip(s);               /* "Save changes?" ডায়ালগ ট্যাবের সারিতে কাটা না পড়ে */
                close_tab(i); U.pressed = 0; d = D(); closing = 1;
            }
            else if (ui_clicked(&U, x, ttop, tw - 34, th)) { act = i; d = D(); U.pressed = 0; }
            if (closing) break;
            /* ট্যাবের মাঝের সরু দাগ (চালু ট্যাবের পাশে নয়) */
            if (i != act && i + 1 != act && i + 1 < ntab) gfx_vline(s, x + tw - 1, ttop + 9, th - 18, c_line(t));
        }
        gfx_reset_clip(s);
        /* + (নতুন ট্যাব) — শেষ ট্যাবের ঠিক পরে */
        plus_x = x0 + ntab * tw - tab_off + 6;
        if (plus_x > W - 42 - UI_CAPTION_W) plus_x = W - 42 - UI_CAPTION_W;
        if (tb_button(plus_x, ttop + 4, 34, th - 10, 0)) { action(A_NEW); d = D(); }
        {
            int px = plus_x + 17, py = ttop + 4 + (th - 10) / 2;
            gfx_hline(s, px - 6, py, 13, t->text);
            gfx_vline(s, px, py - 6, 13, t->text);
        }
        /* ধাপ ৩৮ঞ: ট্যাব জানালার শিরোনাম-ফিতাতেই (Windows 11) — ফাঁকা জায়গা টানলে সরে, ডাবল-ক্লিকে বড়; ডানে — □ ✕ */
        ui_caption(&U, plus_x + 40, W - UI_CAPTION_W - plus_x - 40, 0, TAB_H);
    }
    if (!d) return;

    /* ---- মেনু + ফরম্যাটের টুলবার (এক সারিতে) ---- */
    {
        int y = TAB_H, x = 6, w, hl = cur_heading(d), bx, tbw, gy = y + 4, gh = MENUROW_H - 8;
        char hlab[8];
        gfx_fill_rect(s, 0, y, W, MENUROW_H, t->window_bg);
        gfx_hline(s, 0, y + MENUROW_H - 1, W, c_line(t));
        a = 0;
        if (menu_title(x, y, "File", &w)) a = ui_popup_menu(file_items, menus[0].n, x, y + MENUROW_H - 2);
        x += w + 2;
        if (menu_title(x, y, "Edit", &w)) a = ui_popup_menu(edit_items, menus[1].n, x, y + MENUROW_H - 2);
        x += w + 2;
        if (menu_title(x, y, "View", &w)) a = view_menu_popup(x, y + MENUROW_H - 2);
        x += w + 2;
        if (a > 0) { action(a); d = D(); if (!d) return; }

        /* মাঝখানে টুলবার: H1 ▾ | ☰ ▾ | B I S 🔗 | ▦ ▾ | অ */
        tbw = 64 + 14 + 44 + 14 + 4 * 34 + 14 + 44 + 14 + 34;
        bx = (W - tbw) / 2;
        if (bx < x + 16) bx = x + 16;
        a = 0;
        if (bx + tbw < W - 48) {
            uint32_t ic = t->text;
            if (hl) snprintf(hlab, sizeof(hlab), "H%d", hl);
            else strcpy(hlab, "Body");
            /* Heading */
            if (tb_button(bx, gy, 64, gh, 0)) {
                static const struct ui_menuitem hm[] = {
                    { "Heading 1", NULL, A_HEAD0 + 1 }, { "Heading 2", NULL, A_HEAD0 + 2 }, { "Heading 3", NULL, A_HEAD0 + 3 },
                    { "Heading 4", NULL, A_HEAD0 + 4 }, { "Heading 5", NULL, A_HEAD0 + 5 }, { "Heading 6", NULL, A_HEAD0 + 6 },
                    { "-", NULL, 0 }, { "Body text", NULL, A_HEAD0 }
                };
                a = ui_popup_menu(hm, 8, bx, y + MENUROW_H - 2);
            }
            gfx_text(s, NULL, bx + 8, y + (MENUROW_H - 16) / 2, hlab, ic);
            chev_down(s, bx + 64 - 12, y + MENUROW_H / 2, ic);
            bx += 64 + 14;
            /* তালিকা */
            if (tb_button(bx, gy, 44, gh, 0)) {
                static const struct ui_menuitem lm[] = {
                    { "Bulleted list", NULL, A_BULLET }, { "Numbered list", NULL, A_NUMLIST }, { "-", NULL, 0 }, { "Remove list", NULL, A_UNLIST }
                };
                if (U.mx < bx + 26) a = A_BULLET;
                else a = ui_popup_menu(lm, 4, bx, y + MENUROW_H - 2);
            }
            tool_icon(s, 'L', bx + 6, y + (MENUROW_H - 16) / 2, ic);
            chev_down(s, bx + 44 - 10, y + MENUROW_H / 2, ic);
            bx += 44 + 14;
            /* Bold, Italic, Strikethrough, Link */
            if (tb_button(bx, gy, 34, gh, 0)) a = A_BOLD;
            tool_icon(s, 'B', bx + 9, y + (MENUROW_H - 16) / 2, ic);
            bx += 34;
            if (tb_button(bx, gy, 34, gh, 0)) a = A_ITALIC;
            tool_icon(s, 'I', bx + 9, y + (MENUROW_H - 16) / 2, ic);
            bx += 34;
            if (tb_button(bx, gy, 34, gh, 0)) a = A_STRIKE;
            tool_icon(s, 'S', bx + 9, y + (MENUROW_H - 16) / 2, ic);
            bx += 34;
            if (tb_button(bx, gy, 34, gh, 0)) a = A_LINK;
            tool_icon(s, 'K', bx + 9, y + (MENUROW_H - 16) / 2, ic);
            bx += 34 + 14;
            /* Table */
            if (tb_button(bx, gy, 44, gh, 0)) {
                static const struct ui_menuitem tm[] = {
                    { "Table: 2 columns", NULL, A_TABLE0 + 2 }, { "Table: 3 columns", NULL, A_TABLE0 + 3 },
                    { "Table: 4 columns", NULL, A_TABLE0 + 4 }, { "Table: 5 columns", NULL, A_TABLE0 + 5 }
                };
                if (U.mx < bx + 26) a = A_TABLE0 + 3;
                else a = ui_popup_menu(tm, 4, bx, y + MENUROW_H - 2);
            }
            tool_icon(s, 'T', bx + 6, y + (MENUROW_H - 16) / 2, ic);
            chev_down(s, bx + 44 - 10, y + MENUROW_H / 2, ic);
            bx += 44 + 14;
            /* বাংলা/ইংরেজি টাইপ (ছবির বানান-দেখার বোতামের জায়গায়) — চালু থাকলে চাপা দেখায় */
            if (tb_button(bx, gy, 34, gh, rozbn_mode())) a = A_BANGLA;
            gfx_text(s, NULL, bx + 34 / 2 - gfx_text_width(NULL, rozbn_mode() ? "অ" : "A") / 2, y + (MENUROW_H - 16) / 2,
                     rozbn_mode() ? "অ" : "A", ic);
        }
        /* ডানে গিয়ার: পছন্দ */
        if (tb_button(W - 42, gy, 34, gh, 0)) a = settings_popup(W - 42, y + MENUROW_H - 2);
        ug_glyph(s, UG_SETTINGS, W - 42 + 8, y + (MENUROW_H - 18) / 2, 18, t->text);
        if (a > 0) { action(a); d = D(); if (!d) return; }
    }


    /* ---- লেখার জায়গা ---- */
    fbh = fb_open ? (fb_repl_on ? 62 : 32) : 0;         /* ২৮ঘ-২: খোঁজার ফিতা */
    ex = 0; ey = TAB_H + MENUROW_H; ew = W - 16; eh = H - ey - (show_status ? STATUS_H : 0) - fbh;
    rows = (eh - PADY - 4) / chh;
    if (rows < 1) rows = 1;
    if (rows > MAXROWS) rows = MAXROWS;
    cols = (ew - PADX - 6) / cw;
    if (cols < 1) cols = 1;
    wrap_cols = word_wrap ? cols : 0;                    /* ২৮ঘ-২ */
    if (word_wrap) d->hcol = 0;
    shift = U.mods & GFX_MOD_SHIFT;
    ctrl = U.mods & GFX_MOD_CTRL;

    /* ---- ২৮ঘ-২: খোঁজা/বদলের ফিতা (কী নেওয়ার আগে — লেখার ঘরে ফোকাস থাকলে কী সেখানে যায়) ---- */
    if (fb_open) {
        int by = ey + eh, bx = 8, tw = W - 440;
        if (tw > 320) tw = 320;
        if (tw < 120) tw = 120;
        gfx_fill_rect(s, 0, by, W, fbh, t->window_bg);          /* ধাপ ৩৭: সমতল খোঁজার ফিতা */
        gfx_hline(s, 0, by, W, c_line(t));
        ui_label(s, bx, by + 8, "Find", t->text);
        if (fb_focus) { ui_focus_next(&U); fb_focus = 0; }
        if (ui_do_textbox(&U, bx + 64, by + 4, tw, fb_find, sizeof(fb_find)) == 2) find_begin(shift ? -1 : 1, 0);
        if (ui_do_button(&U, bx + 72 + tw, by + 4, 64, 24, "Next")) find_begin(1, 0);
        if (ui_do_button(&U, bx + 140 + tw, by + 4, 80, 24, "Previous")) find_begin(-1, 0);
        ui_do_check(&U, bx + 228 + tw, by + 8, "Match case", &fb_case);
        if (ui_do_button(&U, W - 30, by + 4, 24, 24, "x")) { fb_open = 0; sr.on = 0; }
        if (fb_repl_on) {
            ui_label(s, bx, by + 38, "Replace", t->text);
            ui_do_textbox(&U, bx + 64, by + 34, tw, fb_repl, sizeof(fb_repl));
            if (ui_do_button(&U, bx + 72 + tw, by + 34, 64, 24, "Replace")) replace_one();
            if (ui_do_button(&U, bx + 140 + tw, by + 34, 96, 24, "Replace all")) find_begin(1, 1);
        } else if (ui_do_button(&U, bx + 228 + tw + 110, by + 4, 72, 24, "Replace...")) fb_repl_on = 1;
        d = D();
        if (!d) return;
    }

    /* ---- কী ---- */
    k = U.key;
    if (k && sr.on) {                                    /* খোঁজা চলছে: শুধু Esc */
        if (k == GFX_KEY_ESC) { sr.on = 0; snprintf(status_msg, sizeof(status_msg), "Stopped"); }
        k = 0;
    }
    if (k && rozbn_is_toggle_key(k, U.mods)) {           /* ২৮ঘ-২: Ctrl+Space = বাংলা/ইংরেজি */
        action(A_BANGLA);
        k = 0;
    }
    if (k && ctrl && !shift && (k == '=' || k == '+')) { set_zoom(zoom + 10); k = 0; }
    else if (k && ctrl && k == '-') { set_zoom(zoom - 10); k = 0; }
    else if (k && ctrl && k == '0') { set_zoom(100); k = 0; }
    else if (k == GFX_KEY_ESC) { if (fb_open) { fb_open = 0; } k = 0; }
    else if (k == GFX_KEY_F3) { find_begin(shift ? -1 : 1, 0); k = 0; }
    if (k && rozbn_mode() && !ctrl && !(U.mods & GFX_MOD_ALT) && k >= 32 && k < 127) {   /* ২৮ঘ-২: অভ্র — শব্দটা আবার বাংলা করে বসানো */
        int del = 0, had = bcomp.rlen > 0;
        char ins[256];
        if (rozbn_key(&bcomp, k, &del, ins, sizeof(ins))) {
            status_msg[0] = 0;
            if (!check_ro(d)) {
                size_t il = strlen(ins);
                undo_point(d, 1);
                if (!had && has_sel(d)) del_sel(d);
                if ((uint64_t)del > d->cur) del = (int)d->cur;
                if (del) { doc_delete(d, d->cur - (uint64_t)del, (uint64_t)del); d->cur -= (uint64_t)del; }
                if (il && doc_insert(d, d->cur, ins, il) == 0) d->cur += il;
                d->anc = d->cur;
                d->want_col = -1;
            }
            k = 0;
            sr.follow = 1;
        }
    } else if (k) rozbn_reset(&bcomp);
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
        } else if (k == '\t' || (k >= 32 && k < 127 && !ctrl && !(U.mods & GFX_MOD_ALT))) {
            char c = (char)k;
            type_text(d, &c, 1, k != ' ' && k != '\t');   /* শব্দ ধরে undo (Windows-এর মতো) */
        } else if (k == 20) action(A_NEW);        /* Ctrl+T (Ctrl+N মেনুতে) */
    }

    /* ---- মাউস ---- */
    if (U.wheel && (U.mods & GFX_MOD_CTRL) && ui_hover(&U, ex, ey, ew, eh)) {   /* ২৮ঘ-২: Ctrl+চাকা = Zoom */
        set_zoom(zoom + (U.wheel < 0 ? 10 : -10));
        U.wheel = 0;
    }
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
        int r = (U.my - ey - PADY) / chh, c = (U.mx - ex - PADX + cw / 2) / cw + d->hcol;
        rozbn_reset(&bcomp);                             /* ২৮ঘ-২: ক্লিকে বাংলা শব্দ শেষ */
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
            int r = (U.my - ey - PADY) / chh, c = (U.mx - ex - PADX + cw / 2) / cw + d->hcol;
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

    /* কার্সর দেখা জায়গায় রাখা (কী/মাউসে বদলালে; ২৮ঘ-২: খোঁজা/Go to/বাংলা) */
    if (k || U.pressed || dragging || sr.follow) {
        sr.follow = 0;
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
        if (word_wrap) d->hcol = 0;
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
    /* ধাপ ৩১গ: পাতার রং — ডিফল্ট Windows-এর মতো সাদা/কালো; View > Dark page = আগের থিমের রং */
    uint32_t pg_bg = dark_page ? t->field : GFX_RGB(255, 255, 255), pg_fg = dark_page ? t->field_text : GFX_RGB(0, 0, 0);
    uint32_t pg_sel = dark_page ? t->select : GFX_RGB(173, 214, 255), pg_dim = dark_page ? t->text_dim : GFX_RGB(150, 150, 150);
    uint32_t pg_cur = dark_page ? t->accent : GFX_RGB(0, 0, 0);
    gfx_fill_rect(s, ex, ey, ew, eh, pg_bg);                 /* ধাপ ৩৭: ফ্রেম ছাড়া সমতল পাতা (Windows 11-এর মতো) */
    gfx_set_clip(s, ex, ey, ew, eh);
    {
        uint64_t s0, s1;
        static char raw[ROWMAX];
        sel_range(d, &s0, &s1);
        for (i = 0; i < nvis; i++) {
            uint64_t rs = vis_rs[i], re = vis_re[i], n = re > rs ? doc_read(d, rs, raw, re - rs) : 0, j;
            int c = 0, y = ey + PADY + i * chh, scol = -1, ecol = -1, seg = -1, seg_col = 0, seg_kind = 0;
            /* বাছাইয়ের কলাম — আগে দাগ, তারপর লেখা */
            if (s1 > s0 && s0 <= re && s1 > rs) {
                scol = s0 <= rs ? 0 : col_of(d, rs, s0);
                ecol = s1 >= re ? col_of(d, rs, re) + (s1 > re ? 1 : 0) : col_of(d, rs, s1);
                {
                    int x0 = scol - d->hcol, x1 = ecol - d->hcol;
                    if (x0 < 0) x0 = 0;
                    if (x1 > cols + 1) x1 = cols + 1;
                    if (x1 > x0) gfx_fill_rect(s, ex + PADX + x0 * cw, y, (x1 - x0) * cw, chh, pg_sel);
                }
            }
            /* ২৮ঘ-২: লেখা টুকরো ধরে আঁকা — ASCII একসাথে, বাংলা (ASCII-র বাইরের) অংশ পুরোটা একবারে
             * (যুক্তাক্ষর ঠিক থাকে), যার যার কলামে; ঘরের মাপ cell_next থেকে (কার্সরের সাথে মেলে) */
            for (j = 0; j <= n; j++) {
                unsigned char ch = j < n ? (unsigned char)raw[j] : 0;
                int kind, nc;
                if (j < n && is_cont(ch)) continue;
                kind = j >= n ? 3 : ch >= 0x80 ? 1 : (ch == '\t' || ch < 32 || ch == 127) ? 2 : 0;
                if (c > d->hcol + cols + 1) kind = 3;          /* দেখার বাইরে: আগের টুকরো এঁকে থামা */
                if (seg >= 0 && (kind != seg_kind || kind == 2)) {         /* আগের টুকরো আঁকা */
                    int from = seg, cl = seg_col, len = (int)j - seg;
                    if (seg_kind == 0 && cl < d->hcol) { int sk = d->hcol - cl; if (sk > len) sk = len; from += sk; len -= sk; cl += sk; }
                    if (seg_kind == 0 && len > cols + 2) len = cols + 2;
                    if (len > (int)sizeof(line) - 1) len = (int)sizeof(line) - 1;
                    if (len > 0) {
                        memcpy(line, raw + from, (size_t)len);
                        line[len] = 0;
                        gfx_text(s, mono, ex + PADX + (cl - d->hcol) * cw, y, line, pg_fg);
                    }
                    seg = -1;
                }
                if (kind == 3 || c > d->hcol + cols + 1) break;
                nc = cell_next(raw, (int)n, (int)j, c);
                if (kind == 2) {
                    if (ch != '\t' && c >= d->hcol) gfx_text(s, mono, ex + PADX + (c - d->hcol) * cw, y, "?", pg_dim);
                } else if (seg < 0) { seg = (int)j; seg_col = c; seg_kind = kind; }
                c = nc;
            }
        }
        /* কার্সর */
        if (U.blink || k) {
            uint64_t crs = row_start(d, d->cur);
            for (i = 0; i < nvis; i++)
                if (vis_rs[i] == crs) {
                    int cc = col_of(d, crs, d->cur) - d->hcol;
                    if (cc >= 0 && cc <= cols) gfx_fill_rect(s, ex + PADX + cc * cw, ey + PADY + i * chh, 2, chh, pg_cur);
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
    if (sr.on) {                                         /* ২৮ঘ-২: পেছনে খোঁজা */
        find_step();
        if (sr.on) U.tick_ms = 1;
        else ui_redraw(&U);
    }

    /* ---- স্ট্যাটাস (ধাপ ৩৭: Windows 11-এর মতো ঘরে ভাগ — Ln/Col | অক্ষর | ধরন | Zoom | লাইনের শেষ | এনকোডিং) ---- */
    if (show_status) {
        char ln[48], tl[48], sz[32], chars[96], kind[64], zm[16], eol[48];
        int64_t L = nl_before(d, d->cur), T = total_lines(d), C;
        uint64_t rs = row_start_nowrap(d, d->cur);       /* ২৮ঘ-২: Col = লাইনের (wrap-এর সারির নয়) */
        int ow = wrap_cols, sy = H - STATUS_H, w1, w2, w3 = 250, w4 = 70, w5 = 160, w6 = 130, x;
        static const doc *cc_d;
        static uint64_t cc_len, cc_id;
        static int cc_npc;
        static int64_t cc_val;
        const char *tt = d->title, *dot = strrchr(tt, '.');
        wrap_cols = 0;
        pos = d->len;
        if (L >= 0) snprintf(ln, sizeof(ln), "Ln %lld, Col %d", (long long)L + 1, col_of(d, rs, d->cur) + 1);
        else snprintf(ln, sizeof(ln), "Ln ?, Col %d", col_of(d, rs, d->cur) + 1);
        wrap_cols = ow;
        if (T >= 0) snprintf(tl, sizeof(tl), "%lld lines", (long long)T);
        else snprintf(tl, sizeof(tl), "Counting lines %d%%", d->fsize ? (int)(d->idx_pos * 100 / d->fsize) : 0);
        if (pos < 1024) snprintf(sz, sizeof(sz), "%llu bytes", (unsigned long long)pos);
        else if (pos < 1024 * 1024) snprintf(sz, sizeof(sz), "%.1f KB", pos / 1024.0);
        else if (pos < 1024ULL * 1024 * 1024) snprintf(sz, sizeof(sz), "%.1f MB", pos / 1048576.0);
        else snprintf(sz, sizeof(sz), "%.2f GB", pos / 1073741824.0);
        /* মোট অক্ষর (লেখা বদলালে আবার গোনা; ৪ MB-র বড় হলে আকার আর লাইন দেখানো) */
        if (cc_d != d || cc_len != d->len || cc_id != d->id || cc_npc != d->npc) {
            cc_d = d; cc_len = d->len; cc_id = d->id; cc_npc = d->npc;
            cc_val = char_count(d, 0, d->len);
        }
        C = cc_val;
        if (sr.on) {                                     /* ২৮ঘ-২ */
            uint64_t tot = d->len ? d->len : 1;
            snprintf(chars, sizeof(chars), "%s... %d%%  (Esc stops)", sr.all ? "Replacing" : "Searching",
                     (int)((sr.all ? sr.pos : sr.done) * 100 / tot > 100 ? 100 : (sr.all ? sr.pos : sr.done) * 100 / tot));
        } else if (status_msg[0]) snprintf(chars, sizeof(chars), "%s", status_msg);
        else if (has_sel(d)) {
            uint64_t x0, x1;
            int64_t S;
            sel_range(d, &x0, &x1);
            S = char_count(d, x0, x1);
            if (S >= 0 && C >= 0) snprintf(chars, sizeof(chars), "%lld of %lld characters", (long long)S, (long long)C);
            else snprintf(chars, sizeof(chars), "%llu bytes selected", (unsigned long long)(x1 - x0));
        } else if (C >= 0) snprintf(chars, sizeof(chars), "%lld character%s", (long long)C, C == 1 ? "" : "s");
        else snprintf(chars, sizeof(chars), "%s, %s", sz, tl);
        snprintf(kind, sizeof(kind), "%s%s%s", dot && !strcasecmp(dot, ".md") ? "Markdown" : "Plain text",
                 rozbn_mode() ? "  -  Bangla" : "", d->readonly ? "  -  read-only" : "");
        snprintf(zm, sizeof(zm), "%d%%", zoom);
        snprintf(eol, sizeof(eol), "%s%s", d->crlf ? "Windows (CRLF)" : "Unix (LF)",
                 d->eol_conv ? (d->eol_conv == 2 ? " -> CRLF" : " -> LF") : "");
        w1 = gfx_text_width(NULL, ln) + 28;
        if (w1 < 110) w1 = 110;
        w2 = W - w1 - w3 - w4 - w5 - w6;
        if (w2 < 200) { w3 -= 200 - w2; if (w3 < 0) w3 = 0; w2 = W - w1 - w3 - w4 - w5 - w6; }
        if (sr.on || status_msg[0]) {                    /* বার্তা লম্বা হলে ধরনের ঘরও নেয় */
            w2 += w3;
            w3 = 0;
        }
        gfx_fill_rect(s, 0, sy, W, STATUS_H, t->window_bg);
        gfx_hline(s, 0, sy, W, c_line(t));
        x = 0;
        if (status_cell(x, sy, w1, STATUS_H, ln, 1, 1)) action(A_GOTO);
        x += w1;
        status_cell(x, sy, w2, STATUS_H, chars, 0, w3 > 0);
        x += w2;
        if (w3 > 0) status_cell(x, sy, w3, STATUS_H, kind, 0, 1);
        x += w3;
        if (status_cell(x, sy, w4, STATUS_H, zm, 1, 1)) action(A_ZOOM0);
        x += w4;
        if (status_cell(x, sy, w5, STATUS_H, eol, 1, 1)) {
            static const struct ui_menuitem em[] = { { "Windows (CRLF)", NULL, A_CRLF }, { "Unix (LF)", NULL, A_LF } };
            int r = ui_popup_menu(em, 2, x, sy - 2 * UG_MENU_ROW - 2 * UG_MENU_PAD);
            if (r > 0) action(r);
        }
        x += w5;
        if (status_cell(x, sy, w6, STATUS_H, enc_name(d), 1, 0)) {
            static const struct ui_menuitem nm[] = {
                { "UTF-8", NULL, A_ENC8 }, { "UTF-8 with BOM", NULL, A_ENC8BOM }, { "UTF-16 LE", NULL, A_ENC16LE }, { "UTF-16 BE", NULL, A_ENC16BE }
            };
            int r = ui_popup_menu(nm, 4, x, sy - 4 * UG_MENU_ROW - 2 * UG_MENU_PAD);
            if (r > 0) action(r);
        }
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
    gfx_custom_title(1);                         /* ধাপ ৩৮ঞ: শিরোনাম-ফিতায় ট্যাব */
    ui_tab_navigation(&U, 0);                  /* ধাপ ৩৪চ: Tab = লেখায়, উইজেট বদল নয় */
    ui_ask_before_close(&U, 1);
    mono = gfx_font_mono();
    cw = gfx_font_width(mono);
    chh = gfx_font_height(mono) + 2;
    if (cw < 4) cw = 8;
    load_conf();                                         /* ২৮ঘ-২: পছন্দ, ফন্ট, Recent, আগের ট্যাব */
    if (zoom != 100 || font_px || font_path[0]) apply_font();
    rebuild_file_menu();
    if (remember_tabs) restore_session();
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
    if (argc > 1) {                                      /* কমান্ডে দেওয়া প্রথম ফাইলটাই সামনে */
        char p[512];
        int j;
        if (argv[1][0] != '/') {
            char cwd[400];
            if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "/");
            snprintf(p, sizeof(p), "%s/%s", strcmp(cwd, "/") ? cwd : "", argv[1]);
        } else snprintf(p, sizeof(p), "%s", argv[1]);
        for (j = 0; j < ntab; j++) if (!strcmp(tabs[j]->path, p)) act = j;
    }
    while (ui_run(&U)) {
        if (U.drop) {                                     /* ধাপ ৩৩ঞ: টেনে আনা ফাইল — প্রতিটা নতুন ট্যাবে */
            char **dl = NULL;
            int dn = ui_drop_files(&dl), di;
            struct stat dst;
            for (di = 0; di < dn; di++)
                if (stat(dl[di], &dst) == 0 && S_ISREG(dst.st_mode)) open_path(dl[di]);
            ui_drop_free(dl, dn);
        }
        frame();
        if (U.closing) {
            int ok = 1;
            if (remember_tabs) ok = save_session();       /* ২৮ঘ-২: জিজ্ঞেস না করে সব ট্যাব রেখে বেরোনো */
            else
                for (i = 0; i < ntab && ok; i++) { act = i; ok = ask_close(tabs[i]); }
            if (ok) ui_quit(&U);
            U.closing = 0;
        }
    }
    for (i = 0; i < ntab; i++) doc_free(tabs[i]);
    if (remember_tabs) clean_cache();
    if (own_font) gfx_font_free(own_font);
    gfx_quit();
    return 0;
}
#endif /* NOTEPAD_TEST */

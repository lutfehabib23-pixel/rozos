/* rozOS — librozgfx: ছবি লেখা — JPEG এনকোডার আর বহু-পাতার PDF (ধাপ ৩১খ)
 *
 * JPEG: baseline (SOF0), YCbCr — quality < 90 হলে 4:2:0 (16×16 MCU, ছোট ফাইল), ≥ 90 হলে 4:4:4
 *   (সরু রঙিন রেখা — কমিক, লেখা — পরিষ্কার থাকে),
 *   ITU T.81 Annex K-এর luma/chroma quant আর Huffman টেবিল, quality 1-100 (IJG-র মতো মাপ)।
 *   প্রথম রূপ rozComic 1.0-র (ইউজারের) এনকোডার — এখানে chroma subsampling আর আলাদা টেবিল।
 * PDF: 1.4, প্রতি পাতায় একটা ছবি XObject — DCTDecode (JPEG) বা FlateDecode (lossless, PNG-এর
 *   একই deflate: rozgfx_zlib_compress)। লিখতে লিখতে যায় (পাতা যত খুশি), শেষে Pages + xref। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <errno.h>
#include "rozgfx.h"

int rozgfx_zlib_compress(const unsigned char *data, size_t n, unsigned char **out, size_t *outlen);   /* rozgfx.c */

/* ====================================================================== */
/*  JPEG                                                                   */
/* ====================================================================== */
struct jbuf { unsigned char *d; size_t n, cap; unsigned acc; int cnt; int err; };

static void jb_byte(struct jbuf *b, int c)
{
    if (b->n >= b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 65536;
        unsigned char *p = (unsigned char *)realloc(b->d, nc);
        if (!p) { b->err = 1; return; }
        b->d = p;
        b->cap = nc;
    }
    b->d[b->n++] = (unsigned char)c;
}

static void jb_w16(struct jbuf *b, int v) { jb_byte(b, (v >> 8) & 255); jb_byte(b, v & 255); }

static void jb_bits(struct jbuf *b, unsigned code, int len)
{
    if (len <= 0) return;
    b->acc = (b->acc << len) | (code & ((1u << len) - 1u));
    b->cnt += len;
    while (b->cnt >= 8) {
        int c = (int)((b->acc >> (b->cnt - 8)) & 0xFF);
        jb_byte(b, c);
        if (c == 0xFF) jb_byte(b, 0);              /* byte stuffing */
        b->cnt -= 8;
    }
    b->acc &= (1u << b->cnt) - 1u;
}

static const unsigned char ZZ[64] = {
    0, 1, 8, 16, 9, 2, 3, 10, 17, 24, 32, 25, 18, 11, 4, 5, 12, 19, 26, 33, 40, 48, 41, 34, 27, 20,
    13, 6, 7, 14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59,
    52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const unsigned char QY[64] = {
    16, 11, 10, 16, 24, 40, 51, 61, 12, 12, 14, 19, 26, 58, 60, 55, 14, 13, 16, 24, 40, 57, 69, 56,
    14, 17, 22, 29, 51, 87, 80, 62, 18, 22, 37, 56, 68, 109, 103, 77, 24, 35, 55, 64, 81, 104, 113, 92,
    49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 };
static const unsigned char QC[64] = {
    17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99, 24, 26, 56, 99, 99, 99, 99, 99,
    47, 66, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
    99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 };
/* Huffman: [0] খালি, [1..16] = কোন দৈর্ঘ্যে কয়টা */
static const unsigned char DCY_N[17] = { 0, 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const unsigned char DCC_N[17] = { 0, 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const unsigned char DC_V[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const unsigned char ACY_N[17] = { 0, 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const unsigned char ACY_V[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07,
    0x22, 0x71, 0x14, 0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0,
    0x24, 0x33, 0x62, 0x72, 0x82, 0x09, 0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28,
    0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49,
    0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69,
    0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
    0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5,
    0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2,
    0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa };
static const unsigned char ACC_N[17] = { 0, 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const unsigned char ACC_V[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71,
    0x13, 0x22, 0x32, 0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0,
    0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16, 0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26,
    0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48,
    0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
    0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87,
    0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5,
    0xa6, 0xa7, 0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3,
    0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda,
    0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8,
    0xf9, 0xfa };

struct jhuff { unsigned short code[256]; unsigned char len[256]; };
struct jenc {
    float cosk[8][8];
    float qy[64], qc[64];               /* স্বাভাবিক ক্রমে (DCT-এর পরে ভাগ) */
    unsigned char qy8[64], qc8[64];
    struct jhuff dcy, acy, dcc, acc;
};

static void build_ht(const unsigned char *nr, const unsigned char *vals, struct jhuff *h)
{
    int c = 0, k = 0, l, i;
    memset(h, 0, sizeof(*h));
    for (l = 1; l <= 16; l++) {
        for (i = 0; i < nr[l]; i++) {
            h->code[vals[k]] = (unsigned short)c;
            h->len[vals[k]] = (unsigned char)l;
            k++;
            c++;
        }
        c <<= 1;
    }
}

static void jenc_init(struct jenc *e, int quality)
{
    int i, u, x, sc;
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    sc = quality < 50 ? 5000 / quality : 200 - quality * 2;
    for (i = 0; i < 64; i++) {
        int a = (QY[i] * sc + 50) / 100, b = (QC[i] * sc + 50) / 100;
        if (a < 1) a = 1;
        if (a > 255) a = 255;
        if (b < 1) b = 1;
        if (b > 255) b = 255;
        e->qy8[i] = (unsigned char)a;
        e->qc8[i] = (unsigned char)b;
        e->qy[i] = (float)a;
        e->qc[i] = (float)b;
    }
    for (u = 0; u < 8; u++)
        for (x = 0; x < 8; x++)
            e->cosk[u][x] = (float)(0.5 * (u ? 1.0 : 0.70710678118654752) * cos((2 * x + 1) * u * 3.14159265358979323846 / 16.0));
    build_ht(DCY_N, DC_V, &e->dcy);
    build_ht(ACY_N, ACY_V, &e->acy);
    build_ht(DCC_N, DC_V, &e->dcc);
    build_ht(ACC_N, ACC_V, &e->acc);
}

static int bitcat(int v)
{
    int a = v < 0 ? -v : v, c = 0;
    while (a) { c++; a >>= 1; }
    return c;
}

/* একটা 8×8 ব্লক: DCT → quant → zigzag → Huffman। DC-র আগের মান ফেরত */
static int jenc_block(struct jbuf *b, const struct jenc *e, const float *blk, const float *q,
                      const struct jhuff *dc, const struct jhuff *ac, int prev)
{
    float tmp[64];
    int qv[64], i, u, v, x, y, k, run, diff, cat;
    for (y = 0; y < 8; y++)
        for (u = 0; u < 8; u++) {
            float sm = 0;
            for (x = 0; x < 8; x++) sm += e->cosk[u][x] * blk[y * 8 + x];
            tmp[y * 8 + u] = sm;
        }
    for (u = 0; u < 8; u++)
        for (v = 0; v < 8; v++) {
            float sm = 0, f;
            for (y = 0; y < 8; y++) sm += e->cosk[v][y] * tmp[y * 8 + u];
            i = v * 8 + u;
            f = sm / q[i];
            qv[i] = (int)(f < 0 ? f - 0.5f : f + 0.5f);
        }
    diff = qv[0] - prev;
    cat = bitcat(diff);
    jb_bits(b, dc->code[cat], dc->len[cat]);
    if (cat) jb_bits(b, (unsigned)(diff < 0 ? diff - 1 : diff), cat);
    run = 0;
    for (k = 1; k < 64; k++) {
        int val = qv[ZZ[k]];
        if (val == 0) { run++; continue; }
        while (run >= 16) { jb_bits(b, ac->code[0xF0], ac->len[0xF0]); run -= 16; }
        cat = bitcat(val);
        if (cat > 10) { cat = 10; val = val < 0 ? -1023 : 1023; }      /* baseline-এর সীমা */
        jb_bits(b, ac->code[(run << 4) | cat], ac->len[(run << 4) | cat]);
        jb_bits(b, (unsigned)(val < 0 ? val - 1 : val), cat);
        run = 0;
    }
    if (run > 0) jb_bits(b, ac->code[0x00], ac->len[0x00]);
    return qv[0];
}

static void put_dht(struct jbuf *b, int cls_id, const unsigned char *nr, const unsigned char *vals, int nv)
{
    int i;
    jb_w16(b, 0xFFC4);
    jb_w16(b, 2 + 1 + 16 + nv);
    jb_byte(b, cls_id);
    for (i = 1; i <= 16; i++) jb_byte(b, nr[i]);
    for (i = 0; i < nv; i++) jb_byte(b, vals[i]);
}

int gfx_encode_jpg(const gfx_surface *s, int quality, unsigned char **out, size_t *len)
{
    static const char jfif[14] = { 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1, 0, 1, 0, 0 };
    struct jenc *e;
    struct jbuf b;
    int W, H, i, bx, by, x, y, pdc[3] = { 0, 0, 0 }, sub = quality < 90, M;
    *out = NULL;
    *len = 0;
    if (!s || s->w <= 0 || s->h <= 0 || s->w > 65535 || s->h > 65535) { errno = EINVAL; return -1; }
    W = s->w;
    H = s->h;
    e = (struct jenc *)malloc(sizeof(*e));
    if (!e) { errno = ENOMEM; return -1; }
    jenc_init(e, quality);
    memset(&b, 0, sizeof(b));

    jb_w16(&b, 0xFFD8);                                   /* SOI */
    jb_w16(&b, 0xFFE0); jb_w16(&b, 16);                   /* APP0 JFIF */
    for (i = 0; i < 14; i++) jb_byte(&b, jfif[i]);
    jb_w16(&b, 0xFFDB); jb_w16(&b, 2 + 2 * 65);           /* DQT: দুটো টেবিল */
    jb_byte(&b, 0);
    for (i = 0; i < 64; i++) jb_byte(&b, e->qy8[ZZ[i]]);
    jb_byte(&b, 1);
    for (i = 0; i < 64; i++) jb_byte(&b, e->qc8[ZZ[i]]);
    jb_w16(&b, 0xFFC0); jb_w16(&b, 17); jb_byte(&b, 8);  /* SOF0 */
    jb_w16(&b, H); jb_w16(&b, W); jb_byte(&b, 3);
    jb_byte(&b, 1); jb_byte(&b, sub ? 0x22 : 0x11); jb_byte(&b, 0);    /* Y 2×2 (4:2:0) বা 1×1 */
    jb_byte(&b, 2); jb_byte(&b, 0x11); jb_byte(&b, 1);    /* Cb */
    jb_byte(&b, 3); jb_byte(&b, 0x11); jb_byte(&b, 1);    /* Cr */
    put_dht(&b, 0x00, DCY_N, DC_V, 12);
    put_dht(&b, 0x10, ACY_N, ACY_V, 162);
    put_dht(&b, 0x01, DCC_N, DC_V, 12);
    put_dht(&b, 0x11, ACC_N, ACC_V, 162);
    jb_w16(&b, 0xFFDA); jb_w16(&b, 12); jb_byte(&b, 3);   /* SOS */
    jb_byte(&b, 1); jb_byte(&b, 0x00);
    jb_byte(&b, 2); jb_byte(&b, 0x11);
    jb_byte(&b, 3); jb_byte(&b, 0x11);
    jb_byte(&b, 0); jb_byte(&b, 63); jb_byte(&b, 0);

    M = sub ? 16 : 8;
    for (by = 0; by < H && !b.err; by += M)
        for (bx = 0; bx < W; bx += M) {
            float Y[4][64], cb[64], cr[64];
            int k;
            float wgt = sub ? 0.25f : 1.0f;
            memset(cb, 0, sizeof(cb));
            memset(cr, 0, sizeof(cr));
            for (y = 0; y < M; y++) {
                int sy = by + y < H ? by + y : H - 1;
                const uint32_t *row = s->px + (size_t)sy * (size_t)s->stride;
                for (x = 0; x < M; x++) {
                    int sx = bx + x < W ? bx + x : W - 1;
                    uint32_t p = row[sx];
                    float r = (float)GFX_R(p), g = (float)GFX_G(p), bl = (float)GFX_B(p);
                    int blk = (y >> 3) * 2 + (x >> 3), ci = sub ? (y >> 1) * 8 + (x >> 1) : y * 8 + x;
                    Y[blk][(y & 7) * 8 + (x & 7)] = 0.299f * r + 0.587f * g + 0.114f * bl - 128.0f;
                    cb[ci] += wgt * (-0.168736f * r - 0.331264f * g + 0.5f * bl);
                    cr[ci] += wgt * (0.5f * r - 0.418688f * g - 0.081312f * bl);
                }
            }
            for (k = 0; k < (sub ? 4 : 1); k++) pdc[0] = jenc_block(&b, e, Y[k], e->qy, &e->dcy, &e->acy, pdc[0]);
            pdc[1] = jenc_block(&b, e, cb, e->qc, &e->dcc, &e->acc, pdc[1]);
            pdc[2] = jenc_block(&b, e, cr, e->qc, &e->dcc, &e->acc, pdc[2]);
        }
    if (b.cnt > 0) jb_bits(&b, 0x7F, 8 - b.cnt);          /* শেষ বাইট 1 দিয়ে ভরা */
    jb_w16(&b, 0xFFD9);                                   /* EOI */
    free(e);
    if (b.err) { free(b.d); errno = ENOMEM; return -1; }
    *out = b.d;
    *len = b.n;
    return 0;
}

int gfx_save_jpg(const gfx_surface *s, const char *path, int quality)
{
    unsigned char *d;
    size_t n;
    FILE *f;
    int ok;
    if (gfx_encode_jpg(s, quality, &d, &n) < 0) return -1;
    f = fopen(path, "wb");
    if (!f) { free(d); return -1; }
    ok = fwrite(d, 1, n, f) == n;
    if (fclose(f) != 0) ok = 0;
    free(d);
    return ok ? 0 : -1;
}

/* ====================================================================== */
/*  PDF                                                                    */
/* ====================================================================== */
struct gfx_pdf {
    FILE *f;
    long *off;                 /* বস্তুর অবস্থান (নম্বর → অফসেট); 0 = এখনো লেখা হয়নি */
    int noff, cap;
    int *kids, nkids, kcap;
    char *title;
    int err;
};

static int pdf_obj(gfx_pdf *p, int num)          /* এখন থেকে বস্তু num */
{
    if (num >= p->cap) {
        int nc = num * 2 + 16;
        long *no = (long *)realloc(p->off, sizeof(long) * (size_t)nc);
        if (!no) { p->err = 1; return -1; }
        memset(no + p->cap, 0, sizeof(long) * (size_t)(nc - p->cap));
        p->off = no;
        p->cap = nc;
    }
    p->off[num] = ftell(p->f);
    if (num >= p->noff) p->noff = num + 1;
    fprintf(p->f, "%d 0 obj\n", num);
    return 0;
}

gfx_pdf *gfx_pdf_open(const char *path, const char *title)
{
    gfx_pdf *p = (gfx_pdf *)calloc(1, sizeof(*p));
    if (!p) return NULL;
    p->f = fopen(path, "wb");
    if (!p->f) { free(p); return NULL; }
    if (title && *title) {
        p->title = (char *)malloc(strlen(title) + 1);
        if (p->title) strcpy(p->title, title);
    }
    p->noff = 4;                                     /* 1 Catalog, 2 Pages, 3 Info — শেষে */
    fprintf(p->f, "%%PDF-1.4\n%%\xE2\xE3\xCF\xD3\n");
    return p;
}

int gfx_pdf_add_page(gfx_pdf *p, const gfx_surface *s, double w_pt, double h_pt, int quality)
{
    int page, cont, img, x, y;
    unsigned char *data = NULL;
    size_t n = 0;
    char cs[160];
    if (!p || p->err || !s || s->w <= 0 || s->h <= 0) return -1;
    if (w_pt <= 0) w_pt = s->w * 0.75;
    if (h_pt <= 0) h_pt = s->h * 0.75;
    if (quality > 0) {
        if (gfx_encode_jpg(s, quality, &data, &n) < 0) { p->err = 1; return -1; }
    } else {
        unsigned char *raw = (unsigned char *)malloc((size_t)s->w * (size_t)s->h * 3);
        unsigned char *q = raw;
        if (!raw) { p->err = 1; return -1; }
        for (y = 0; y < s->h; y++) {
            const uint32_t *row = s->px + (size_t)y * (size_t)s->stride;
            for (x = 0; x < s->w; x++) {
                *q++ = (unsigned char)GFX_R(row[x]);
                *q++ = (unsigned char)GFX_G(row[x]);
                *q++ = (unsigned char)GFX_B(row[x]);
            }
        }
        if (rozgfx_zlib_compress(raw, (size_t)s->w * (size_t)s->h * 3, &data, &n) < 0) { free(raw); p->err = 1; return -1; }
        free(raw);
    }
    page = p->noff;
    cont = page + 1;
    img = page + 2;
    p->noff = img + 1;
    if (p->nkids == p->kcap) {
        int nc = p->kcap ? p->kcap * 2 : 16;
        int *nk = (int *)realloc(p->kids, sizeof(int) * (size_t)nc);
        if (!nk) { free(data); p->err = 1; return -1; }
        p->kids = nk;
        p->kcap = nc;
    }
    p->kids[p->nkids++] = page;
    pdf_obj(p, page);
    fprintf(p->f, "<</Type/Page/Parent 2 0 R/MediaBox[0 0 %.2f %.2f]/Resources<</XObject<</Im0 %d 0 R>>>>/Contents %d 0 R>>\nendobj\n",
            w_pt, h_pt, img, cont);
    snprintf(cs, sizeof(cs), "q %.2f 0 0 %.2f 0 0 cm /Im0 Do Q\n", w_pt, h_pt);
    pdf_obj(p, cont);
    fprintf(p->f, "<</Length %d>>\nstream\n%sendstream\nendobj\n", (int)strlen(cs), cs);
    pdf_obj(p, img);
    fprintf(p->f, "<</Type/XObject/Subtype/Image/Width %d/Height %d/ColorSpace/DeviceRGB/BitsPerComponent 8/Filter/%s/Length %lu>>\nstream\n",
            s->w, s->h, quality > 0 ? "DCTDecode" : "FlateDecode", (unsigned long)n);
    if (fwrite(data, 1, n, p->f) != n) p->err = 1;
    fprintf(p->f, "\nendstream\nendobj\n");
    free(data);
    return p->err ? -1 : 0;
}

/* PDF স্ট্রিং: ASCII হলে (...) , নইলে UTF-16BE <FEFF...> */
static void pdf_text(FILE *f, const char *s)
{
    const unsigned char *u = (const unsigned char *)s;
    int ascii = 1;
    for (; *u; u++) if (*u >= 0x80) { ascii = 0; break; }
    if (ascii) {
        fputc('(', f);
        for (; *s; s++) { if (*s == '(' || *s == ')' || *s == '\\') fputc('\\', f); fputc(*s, f); }
        fputc(')', f);
        return;
    }
    fprintf(f, "<FEFF");
    u = (const unsigned char *)s;
    while (*u) {
        unsigned cp = *u++;
        if (cp >= 0xF0 && u[0] && u[1] && u[2]) { cp = ((cp & 7) << 18) | ((u[0] & 63u) << 12) | ((u[1] & 63u) << 6) | (u[2] & 63u); u += 3; }
        else if (cp >= 0xE0 && u[0] && u[1]) { cp = ((cp & 15) << 12) | ((u[0] & 63u) << 6) | (u[1] & 63u); u += 2; }
        else if (cp >= 0xC0 && u[0]) { cp = ((cp & 31) << 6) | (u[0] & 63u); u += 1; }
        if (cp >= 0x10000) {
            cp -= 0x10000;
            fprintf(f, "%04X%04X", 0xD800 + (cp >> 10), 0xDC00 + (cp & 0x3FF));
        } else fprintf(f, "%04X", cp);
    }
    fprintf(f, ">");
}

int gfx_pdf_close(gfx_pdf *p)
{
    long xref;
    int i, ok;
    if (!p) return -1;
    pdf_obj(p, 1);
    fprintf(p->f, "<</Type/Catalog/Pages 2 0 R>>\nendobj\n");
    pdf_obj(p, 2);
    fprintf(p->f, "<</Type/Pages/Count %d/Kids[", p->nkids);
    for (i = 0; i < p->nkids; i++) fprintf(p->f, "%d 0 R ", p->kids[i]);
    fprintf(p->f, "]>>\nendobj\n");
    pdf_obj(p, 3);
    fprintf(p->f, "<</Producer(rozOS librozgfx)");
    if (p->title) { fprintf(p->f, "/Title"); pdf_text(p->f, p->title); }
    fprintf(p->f, ">>\nendobj\n");
    xref = ftell(p->f);
    fprintf(p->f, "xref\n0 %d\n0000000000 65535 f \n", p->noff);
    for (i = 1; i < p->noff; i++) {
        if (i < p->cap && p->off[i]) fprintf(p->f, "%010ld 00000 n \n", p->off[i]);
        else fprintf(p->f, "0000000000 65535 f \n");
    }
    fprintf(p->f, "trailer\n<</Size %d/Root 1 0 R/Info 3 0 R>>\nstartxref\n%ld\n%%%%EOF\n", p->noff, xref);
    ok = !p->err && p->nkids > 0;
    if (fclose(p->f) != 0) ok = 0;
    free(p->off);
    free(p->kids);
    free(p->title);
    free(p);
    return ok ? 0 : -1;
}

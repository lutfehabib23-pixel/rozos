/* rozOS — USB ক্যামেরা (ধাপ ৪২ছ): USB Video Class (UVC 1.0 – 1.5)
 *
 * এখানে শুধু হিসাব: descriptor পড়া আর payload জুড়ে ছবি (frame) বানানো। হার্ডওয়্যার ছোঁয় না, তাই হোস্টে আলাদা
 * করে পরীক্ষা করা যায়। যন্ত্রের দিক আর /dev/video0 xhci.c-তে (uv_*)।
 *
 * ক্যামেরা = VideoControl interface (0E/01) + VideoStreaming interface (0E/02)। দ্বিতীয়টায় ধরন (MJPEG, YUY2...),
 * প্রতি ধরনে মাপ, প্রতি মাপে গতি। প্রতি USB packet-এর শুরুতে ছোট header: FID (ছবি বদলালে উল্টায়), EOF, ERR। */
#ifndef ROZOS_UVC_H
#define ROZOS_UVC_H

#include <stdint.h>
#include <stddef.h>

#define UVC_MJPG 1
#define UVC_YUY2 2
#define UVC_MODES 64
#define UVC_IVS   8
#define UVC_ALTS  24
#define UVC_MAXDIM 4096

struct uvc_mode {
    uint8_t fmt, frame, type, niv;               /* bFormatIndex, bFrameIndex, UVC_*, কয়টা গতি */
    uint16_t w, h;
    uint32_t def, iv[UVC_IVS];                   /* ছবির ফাঁক, ১০০ ns-এ (৩৩৩৩৩৩ = ৩০ fps) */
};
struct uvc_alt {
    uint8_t alt, addr, bulk, ivl, burst;
    uint16_t mps_raw;
    uint32_t bytes;                              /* এক সময়-টুকরোয় কত বাইট */
};
struct uvc_cfg {
    uint8_t cif, sif;                            /* VideoControl, VideoStreaming interface */
    uint16_t bcd;                                /* bcdUVC */
    int nmodes, nalts;
    struct uvc_mode mode[UVC_MODES];
    struct uvc_alt alt[UVC_ALTS];
};

static inline uint32_t uvc_g16(const uint8_t *p) { return p[0] | ((uint32_t)p[1] << 8); }
static inline uint32_t uvc_g32(const uint8_t *p) { return uvc_g16(p) | (uvc_g16(p + 2) << 16); }

/* একটা frame descriptor (uncompressed ৫ বা MJPEG ৭; ভেতরটা এক) */
static inline void uvc_add_mode(struct uvc_cfg *c, const uint8_t *p, int fmt, int type)
{
    struct uvc_mode *m;
    uint32_t w, h, n, i;
    if (c->nmodes >= UVC_MODES || p[0] < 26) return;
    w = uvc_g16(p + 5); h = uvc_g16(p + 7);
    if (!w || !h || w > UVC_MAXDIM || h > UVC_MAXDIM || (type == UVC_YUY2 && (w & 1))) return;
    m = &c->mode[c->nmodes];
    m->fmt = (uint8_t)fmt; m->frame = p[3]; m->type = (uint8_t)type; m->niv = 0;
    m->w = (uint16_t)w; m->h = (uint16_t)h;
    m->def = uvc_g32(p + 21);
    n = p[25];
    if (n) {                                     /* আলাদা আলাদা গতি */
        for (i = 0; i < n && 26 + i * 4 + 4 <= p[0] && m->niv < UVC_IVS; i++) {
            uint32_t v = uvc_g32(p + 26 + i * 4);
            if (v) m->iv[m->niv++] = v;
        }
    } else if (p[0] >= 38) {                     /* সীমা (min, max, step): চেনা গতিগুলো থেকে */
        static const uint8_t fps[] = { 60, 50, 30, 25, 20, 15, 10, 5 };
        uint32_t lo = uvc_g32(p + 26), hi = uvc_g32(p + 30);
        for (i = 0; i < sizeof(fps) && m->niv < UVC_IVS; i++)
            if (10000000u / fps[i] >= lo && 10000000u / fps[i] <= hi) m->iv[m->niv++] = 10000000u / fps[i];
    }
    if (!m->niv) m->iv[m->niv++] = m->def ? m->def : 333333;
    if (!m->def) m->def = m->iv[0];
    c->nmodes++;
}

/* configuration descriptor থেকে; ব্যবহারযোগ্য ক্যামেরা পেলে ১ */
static inline int uvc_parse(const uint8_t *cfg, int total, int speed, struct uvc_cfg *c)
{
    static const uint8_t yuy2[16] = { 'Y', 'U', 'Y', '2', 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71 };
    int off, i, in_vc = 0, in_vs = 0, sif = -1, cif = -1, type = 0, fmt = 0, alt = 0, q;
    for (i = 0; i < (int)sizeof(*c); i++) ((uint8_t *)c)[i] = 0;
    for (off = 0; off + 2 <= total && cfg[off] >= 2 && off + cfg[off] <= total; off += cfg[off]) {
        const uint8_t *p = cfg + off;
        if (p[1] == 4 && p[0] >= 9) {
            in_vc = p[5] == 14 && p[6] == 1 && (cif < 0 || cif == p[2]);
            if (in_vc) cif = p[2];
            in_vs = p[5] == 14 && p[6] == 2 && (sif < 0 || sif == p[2] || !c->nmodes || !c->nalts);
            if (in_vs && sif != p[2]) { sif = p[2]; c->nmodes = c->nalts = 0; type = 0; }   /* আগেরটায় কাজের কিছু ছিল না */
            alt = p[3];
        } else if (in_vc && p[1] == 0x24 && p[0] >= 5 && p[2] == 1) c->bcd = (uint16_t)uvc_g16(p + 3);
        else if (in_vs && p[1] == 0x24 && p[0] >= 4) {
            if (p[2] == 6) { type = UVC_MJPG; fmt = p[3]; }
            else if (p[2] == 4) {                /* uncompressed: GUID */
                type = p[0] >= 21 ? UVC_YUY2 : 0;
                for (i = 0; type && i < 16; i++) if (p[5 + i] != yuy2[i]) type = 0;
                fmt = p[3];
            } else if ((p[2] == 5 && type == UVC_YUY2) || (p[2] == 7 && type == UVC_MJPG)) uvc_add_mode(c, p, fmt, type);
            else if (p[2] >= 8 && p[2] != 13) type = 0;      /* অন্য ধরন (H.264, DV...); ১৩ = রঙের তথ্য */
        } else if (in_vs && p[1] == 5 && p[0] >= 7 && (p[2] & 0x80) && c->nalts < UVC_ALTS &&
                   ((p[3] & 3) == 2 || ((p[3] & 3) == 1 && alt))) {
            struct uvc_alt *a = &c->alt[c->nalts];
            uint32_t mps = uvc_g16(p + 4);
            a->alt = (uint8_t)alt; a->addr = p[2]; a->bulk = (p[3] & 3) == 2; a->ivl = p[6];
            a->mps_raw = (uint16_t)mps; a->burst = 0;
            a->bytes = (mps & 0x7FF) * (speed == 3 && !a->bulk ? ((mps >> 11) & 3) + 1 : 1);
            if (speed >= 4) {
                int mult = 0;
                q = off + p[0];
                if (q + 6 <= total && cfg[q] >= 6 && cfg[q + 1] == 0x30) { a->burst = cfg[q + 2]; mult = cfg[q + 3] & 3; }
                if (!a->bulk && (a->burst || mult)) continue;   /* USB 3-এর জোড়া packet: এখনো নয় (১০২৪ পর্যন্ত alt যথেষ্ট) */
            }
            if (a->bytes) c->nalts++;
        }
    }
    if (cif < 0 || sif < 0 || !c->nmodes || !c->nalts) return 0;
    c->cif = (uint8_t)cif; c->sif = (uint8_t)sif;
    return 1;
}

/* payload চাওয়া অনুযায়ী alt: যথেষ্ট বড়গুলোর মধ্যে সবচেয়ে ছোট, না থাকলে সবচেয়ে বড় */
static inline const struct uvc_alt *uvc_pick_alt(const struct uvc_cfg *c, uint32_t need)
{
    const struct uvc_alt *best = NULL, *big = NULL;
    int i;
    for (i = 0; i < c->nalts; i++) {
        const struct uvc_alt *a = &c->alt[i];
        if (a->bulk) return a;
        if (!big || a->bytes > big->bytes) big = a;
        if (need && a->bytes >= need && (!best || a->bytes < best->bytes)) best = a;
    }
    return best ? best : big;
}

/* ---------- payload → ছবি ---------- */
struct uvc_asm {
    uint8_t *buf;
    uint32_t cap, len, want;                     /* want: YUY2-এর পুরো মাপ */
    int type, fid, bad, eof;
    uint64_t good, dropped;
    void (*done)(struct uvc_asm *a);             /* পুরো ছবি (buf, len); পরেরটার জন্য buf বদলাতে পারে */
};

static inline void uvc_finish(struct uvc_asm *a)
{
    if (a->len) {
        int ok = !a->bad && (a->type == UVC_MJPG ? a->len > 128 && a->buf[0] == 0xFF && a->buf[1] == 0xD8 : a->len >= a->want);
        if (ok) { a->good++; a->done(a); }
        else a->dropped++;
    }
    a->len = 0;
    a->bad = 0;
}

static inline void uvc_more(struct uvc_asm *a, const uint8_t *p, uint32_t n)
{
    if (n > a->cap - a->len) { n = a->cap - a->len; if (a->type == UVC_MJPG) a->bad = 1; }
    if (n) __builtin_memcpy(a->buf + a->len, p, n);
    a->len += n;
}

/* একটা payload-এর শুরু (header-সহ)। iso-তে এক packet = এক payload */
static inline void uvc_begin(struct uvc_asm *a, const uint8_t *p, uint32_t n)
{
    a->eof = 0;
    if (!n) return;
    if (n < 2 || p[0] < 2 || p[0] > n) { a->bad = 1; return; }
    if (a->fid >= 0 && (p[1] & 1) != a->fid) uvc_finish(a);   /* EOF ছাড়াই নতুন ছবি */
    a->fid = p[1] & 1;
    if (p[1] & 0x40) a->bad = 1;                 /* ERR */
    a->eof = (p[1] & 2) != 0;
    uvc_more(a, p + p[0], n - p[0]);
}

static inline void uvc_end(struct uvc_asm *a)
{
    if (a->eof) uvc_finish(a);
    a->eof = 0;
}

#endif

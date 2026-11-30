/* rozOS — JPEG থেকে ১/৮ মাপের ছবি, শুধু DC দিয়ে (ধাপ ২৮চ-২, librozthumb-এর জন্য)
 *
 * JPEG-এর প্রতিটা ৮×৮ ব্লকের DC সহগ = সেই ব্লকের গড় রং। থাম্বনেইলের জন্য এটুকুই যথেষ্ট —
 * IDCT, upsampling, পূর্ণ রং-রূপান্তর লাগে না; AC সহগ শুধু Huffman পড়ে পেরিয়ে যাওয়া হয়।
 * ফল: (প্রস্থ/৮) × (উচ্চতা/৮) RGB। শুধু baseline/extended Huffman (SOF0/SOF1), ৮-বিট,
 * ১ বা ৩ উপাদান, যেকোনো sampling, restart marker; progressive (SOF2) হলে 0 ফেরত — তখন
 * পুরো decoder (stb)। rozgfx ছাড়া — হোস্টেও পরীক্ষা করা যায়। */

#include <stdlib.h>
#include <string.h>
#include "rozjpegdc.h"

struct huff {
    unsigned char look_len[512];      /* ৯ বিটের দ্রুত টেবিল: কোডের দৈর্ঘ্য (0 = ধীর পথ) */
    unsigned char look_val[512];
    int maxcode[18], valptr[17], mincode[17];
    unsigned char vals[256];
};

struct jd {
    const unsigned char *p, *end;
    unsigned long bits;
    int nbits, marker_hit;
};

static int fill(struct jd *j)
{
    while (j->nbits <= 24) {
        unsigned c = 0;
        if (!j->marker_hit && j->p < j->end) {
            c = *j->p++;
            if (c == 0xFF) {
                unsigned c2 = j->p < j->end ? *j->p : 0;
                if (c2 == 0x00) j->p++;
                else { j->marker_hit = 1; j->p--; c = 0; }
            }
        }
        j->bits |= (unsigned long)c << (24 - j->nbits);
        j->nbits += 8;
    }
    return 0;
}

static int getbits(struct jd *j, int n)
{
    int v;
    if (!n) return 0;
    if (j->nbits < n) fill(j);
    v = (int)((j->bits >> (32 - n)) & ((1UL << n) - 1));
    j->bits = (j->bits << n) & 0xFFFFFFFFUL;
    j->nbits -= n;
    return v;
}

static int decode(struct jd *j, const struct huff *h)
{
    int code, l, idx;
    if (j->nbits < 16) fill(j);
    idx = (int)((j->bits >> 23) & 511);
    if (h->look_len[idx]) {
        l = h->look_len[idx];
        j->bits = (j->bits << l) & 0xFFFFFFFFUL;
        j->nbits -= l;
        return h->look_val[idx];
    }
    code = 0;
    for (l = 1; l <= 16; l++) {
        code = (code << 1) | getbits(j, 1);
        if (h->maxcode[l] >= 0 && code <= h->maxcode[l]) {
            int k = h->valptr[l] + code - h->mincode[l];
            return k >= 0 && k < 256 ? h->vals[k] : 0;
        }
    }
    return -1;
}

static int extend(int v, int s) { return s && v < (1 << (s - 1)) ? v - (1 << s) + 1 : v; }

static int build(struct huff *h, const unsigned char *counts, const unsigned char *vals, int nv)
{
    int l, i, k = 0, code = 0;
    memset(h, 0, sizeof(*h));
    if (nv > 256) return -1;
    memcpy(h->vals, vals, (size_t)nv);
    for (l = 1; l <= 16; l++) {
        h->valptr[l] = k;
        h->mincode[l] = code;
        h->maxcode[l] = counts[l - 1] ? code + counts[l - 1] - 1 : -1;
        for (i = 0; i < counts[l - 1]; i++, k++, code++) {
            if (l <= 9) {
                int s = (code << (9 - l)), e = s + (1 << (9 - l)), q;
                for (q = s; q < e && q < 512; q++) { h->look_len[q] = (unsigned char)l; h->look_val[q] = vals[k]; }
            }
        }
        code <<= 1;
    }
    h->maxcode[17] = 0x7FFFFFFF;
    return 0;
}

int rozjpeg_dc(const unsigned char *b, long n, int *ow, int *oh, unsigned char **out)
{
    struct huff hdc[4], hac[4];
    unsigned short q[4][64];
    int W = 0, H = 0, nc = 0, ci, hs[4] = { 0 }, vs[4] = { 0 }, tq[4] = { 0 }, td[4] = { 0 }, ta[4] = { 0 };
    int hmax = 1, vmax = 1, ri = 0, have_sos = 0, cid[4] = { 0 };
    long p = 2;
    short *plane[4] = { 0 };
    int pw[4] = { 0 }, ph[4] = { 0 };
    struct jd j;
    int mx, my, mcux, mcuy, i, ok = 0;
    unsigned char *rgb = NULL;

    *out = NULL;
    if (n < 4 || b[0] != 0xFF || b[1] != 0xD8) return 0;
    memset(q, 0, sizeof(q));
    memset(hdc, 0, sizeof(hdc));
    memset(hac, 0, sizeof(hac));
    while (p + 4 <= n && !have_sos) {
        int m;
        long len;
        if (b[p] != 0xFF) return 0;
        m = b[p + 1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { p += 2; continue; }
        len = (long)(b[p + 2] << 8 | b[p + 3]);
        if (len < 2 || p + 2 + len > n) return 0;
        {
            const unsigned char *s = b + p + 4;
            long sl = len - 2;
            if (m == 0xC0 || m == 0xC1) {                       /* SOF0/1 */
                if (sl < 6 || s[0] != 8) return 0;
                H = s[1] << 8 | s[2];
                W = s[3] << 8 | s[4];
                nc = s[5];
                if (nc != 1 && nc != 3) return 0;
                if (sl < 6 + nc * 3 || W < 1 || H < 1) return 0;
                for (ci = 0; ci < nc; ci++) {
                    cid[ci] = s[6 + ci * 3];
                    hs[ci] = s[7 + ci * 3] >> 4;
                    vs[ci] = s[7 + ci * 3] & 15;
                    tq[ci] = s[8 + ci * 3] & 3;
                    if (hs[ci] < 1 || hs[ci] > 4 || vs[ci] < 1 || vs[ci] > 4) return 0;
                    if (hs[ci] > hmax) hmax = hs[ci];
                    if (vs[ci] > vmax) vmax = vs[ci];
                }
            } else if (m >= 0xC2 && m <= 0xCF && m != 0xC4 && m != 0xC8 && m != 0xCC) {
                return 0;                                       /* progressive/lossless/arithmetic */
            } else if (m == 0xDB) {                             /* DQT */
                long o = 0;
                while (o < sl) {
                    int pq = s[o] >> 4, t = s[o] & 3, k;
                    o++;
                    for (k = 0; k < 64 && o < sl; k++) {
                        q[t][k] = pq ? (unsigned short)(s[o] << 8 | s[o + 1]) : s[o];
                        o += pq ? 2 : 1;
                    }
                }
            } else if (m == 0xC4) {                             /* DHT */
                long o = 0;
                while (o + 17 <= sl) {
                    int tc = s[o] >> 4, th = s[o] & 3, tot = 0, k;
                    for (k = 0; k < 16; k++) tot += s[o + 1 + k];
                    if (o + 17 + tot > sl) return 0;
                    if (build(tc ? &hac[th] : &hdc[th], s + o + 1, s + o + 17, tot) < 0) return 0;
                    o += 17 + tot;
                }
            } else if (m == 0xDD) {                             /* DRI */
                if (sl >= 2) ri = s[0] << 8 | s[1];
            } else if (m == 0xDA) {                             /* SOS */
                int ns = s[0], k;
                if (ns != nc) return 0;                         /* non-interleaved: পুরো decoder */
                for (k = 0; k < ns; k++) {
                    int id = s[1 + k * 2], c2;
                    for (c2 = 0; c2 < nc; c2++)
                        if (cid[c2] == id) { td[c2] = s[2 + k * 2] >> 4 & 3; ta[c2] = s[2 + k * 2] & 3; }
                }
                have_sos = 1;
            } else if (m == 0xD9) return 0;
        }
        p += 2 + len;
    }
    if (!have_sos || !W || !nc) return 0;
    mcux = (W + 8 * hmax - 1) / (8 * hmax);
    mcuy = (H + 8 * vmax - 1) / (8 * vmax);
    for (ci = 0; ci < nc; ci++) {
        pw[ci] = mcux * hs[ci];
        ph[ci] = mcuy * vs[ci];
        plane[ci] = (short *)malloc((size_t)pw[ci] * ph[ci] * sizeof(short));
        if (!plane[ci]) goto done;
    }
    j.p = b + p;
    j.end = b + n;
    j.bits = 0;
    j.nbits = 0;
    j.marker_hit = 0;
    {
        int pred[4] = { 0 }, cnt = 0;
        for (my = 0; my < mcuy; my++)
            for (mx = 0; mx < mcux; mx++) {
                if (ri && cnt == ri) {                         /* restart: বিট ফেলে marker পেরোনো */
                    j.bits = 0; j.nbits = 0; j.marker_hit = 0;
                    while (j.p + 1 < j.end && !(j.p[0] == 0xFF && j.p[1] >= 0xD0 && j.p[1] <= 0xD7)) j.p++;
                    if (j.p + 1 < j.end) j.p += 2;
                    memset(pred, 0, sizeof(pred));
                    cnt = 0;
                }
                cnt++;
                for (ci = 0; ci < nc; ci++) {
                    int by, bx;
                    for (by = 0; by < vs[ci]; by++)
                        for (bx = 0; bx < hs[ci]; bx++) {
                            int s = decode(&j, &hdc[td[ci]]), k = 1;
                            if (s < 0 || s > 15) goto done;
                            pred[ci] += extend(getbits(&j, s), s);
                            plane[ci][(size_t)(my * vs[ci] + by) * pw[ci] + mx * hs[ci] + bx] =
                                (short)(pred[ci] * q[tq[ci]][0]);
                            while (k < 64) {                   /* AC — শুধু পেরিয়ে যাওয়া */
                                int rs = decode(&j, &hac[ta[ci]]), r, sz;
                                if (rs < 0) goto done;
                                r = rs >> 4;
                                sz = rs & 15;
                                if (!sz) { if (r == 15) { k += 16; continue; } break; }
                                k += r;
                                getbits(&j, sz);
                                k++;
                            }
                        }
                }
            }
    }
    /* রং: প্রতিটা আউটপুট পিক্সেল = ছবির এক ৮×৮ এলাকা (পূর্ণ মাপের হিসাবে) */
    *ow = (W + 7) / 8;
    *oh = (H + 7) / 8;
    rgb = (unsigned char *)malloc((size_t)*ow * *oh * 3);
    if (!rgb) goto done;
    for (i = 0; i < *ow * *oh; i++) {
        int x = i % *ow, y = i / *ow, v[3], c;
        for (c = 0; c < nc; c++) {
            int sx = x * hs[c] / hmax, sy = y * vs[c] / vmax;
            if (sx >= pw[c]) sx = pw[c] - 1;
            if (sy >= ph[c]) sy = ph[c] - 1;
            v[c] = plane[c][(size_t)sy * pw[c] + sx] / 8 + 128;       /* DC/8 = গড় */
        }
        if (nc == 1) {
            int g = v[0] < 0 ? 0 : v[0] > 255 ? 255 : v[0];
            rgb[i * 3] = rgb[i * 3 + 1] = rgb[i * 3 + 2] = (unsigned char)g;
        } else {
            int Y = v[0], cb = v[1] - 128, cr = v[2] - 128;
            int r = Y + ((91881 * cr) >> 16), g = Y - ((22554 * cb + 46802 * cr) >> 16), bb = Y + ((116130 * cb) >> 16);
            rgb[i * 3] = (unsigned char)(r < 0 ? 0 : r > 255 ? 255 : r);
            rgb[i * 3 + 1] = (unsigned char)(g < 0 ? 0 : g > 255 ? 255 : g);
            rgb[i * 3 + 2] = (unsigned char)(bb < 0 ? 0 : bb > 255 ? 255 : bb);
        }
    }
    *out = rgb;
    ok = 1;
done:
    for (ci = 0; ci < 4; ci++) free(plane[ci]);
    if (!ok) free(rgb);
    return ok;
}

/* EXIF: orientation (IFD0 0x0112) আর ভেতরের ছোট JPEG (IFD1 0x0201/0x0202) */
static unsigned rd16(const unsigned char *p, int le) { return le ? (unsigned)(p[0] | p[1] << 8) : (unsigned)(p[0] << 8 | p[1]); }
static unsigned long rd32(const unsigned char *p, int le)
{
    return le ? (unsigned long)p[0] | (unsigned long)p[1] << 8 | (unsigned long)p[2] << 16 | (unsigned long)p[3] << 24
              : (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | (unsigned long)p[3];
}

int rozjpeg_exif(const unsigned char *b, long n, int *orient, const unsigned char **thumb, long *thumb_len)
{
    long p = 2;
    *orient = 1;
    *thumb = NULL;
    *thumb_len = 0;
    if (n < 4 || b[0] != 0xFF || b[1] != 0xD8) return 0;
    while (p + 4 <= n) {
        int m;
        long len;
        if (b[p] != 0xFF) return 0;
        m = b[p + 1];
        if (m == 0xFF) { p++; continue; }
        if (m == 0xD8 || m == 0x01 || (m >= 0xD0 && m <= 0xD7)) { p += 2; continue; }
        if (m == 0xDA || m == 0xD9) return 0;
        len = (long)(b[p + 2] << 8 | b[p + 3]);
        if (len < 2) return 0;
        if (m == 0xE1 && len >= 16 && p + 10 <= n && !memcmp(b + p + 4, "Exif\0\0", 6)) {
            const unsigned char *t = b + p + 10;
            long tl = len - 8, ifd0, ifd1, next;
            unsigned cnt, i;
            unsigned long off = 0, ln = 0;
            int le;
            if (p + 10 + tl > n) tl = n - (p + 10);
            if (tl < 8) return 0;
            le = t[0] == 'I';
            ifd0 = (long)rd32(t + 4, le);
            if (ifd0 < 8 || ifd0 + 2 > tl) return 0;
            cnt = rd16(t + ifd0, le);
            for (i = 0; i < cnt; i++) {
                const unsigned char *e = t + ifd0 + 2 + (long)i * 12;
                if (e + 12 > t + tl) break;
                if (rd16(e, le) == 0x0112) { int o = (int)rd16(e + 8, le); if (o >= 1 && o <= 8) *orient = o; }
            }
            next = ifd0 + 2 + (long)cnt * 12;
            if (next + 4 > tl) return 1;
            ifd1 = (long)rd32(t + next, le);
            if (ifd1 < 8 || ifd1 + 2 > tl) return 1;
            cnt = rd16(t + ifd1, le);
            for (i = 0; i < cnt; i++) {
                const unsigned char *e = t + ifd1 + 2 + (long)i * 12;
                unsigned tag;
                if (e + 12 > t + tl) break;
                tag = rd16(e, le);
                if (tag == 0x0201) off = rd32(e + 8, le);
                else if (tag == 0x0202) ln = rd32(e + 8, le);
            }
            if (off && ln && (long)(off + ln) <= tl) { *thumb = t + off; *thumb_len = (long)ln; }
            return 1;
        }
        p += 2 + len;
    }
    return 0;
}

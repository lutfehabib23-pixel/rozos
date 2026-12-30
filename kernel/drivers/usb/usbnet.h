/* rozOS — USB নেটওয়ার্ক (ধাপ ৪১ষ): ফোনের "USB tethering" (RNDIS) আর CDC ECM; ধাপ ৪২ঠ: CDC NCM
 *
 * এখানে শুধু হিসাব — descriptor চেনা, RNDIS বার্তা বানানো আর খোলা; হার্ডওয়্যার ছোঁয় না, তাই হোস্টে
 * আলাদা করে পরীক্ষা করা যায়। যন্ত্রের দিকটা xhci.c-তে (un_*), lwIP-এর দিকটা
 * net/wltap.c-তে (usb0)। RNDIS: Microsoft-এর প্রকাশিত নিয়ম; ক্রম Linux-এর rndis_host-এর মতো।
 *
 * RNDIS-এর নিয়ন্ত্রণ চলে EP0-তে (SEND_ENCAPSULATED_COMMAND / GET_ENCAPSULATED_RESPONSE), ডেটা দুটো
 * bulk pipe-এ, প্রতিটা ফ্রেমের আগে ৪৪ বাইটের header। ECM-এ ফ্রেম যেমন তেমন, এক transfer-এ একটা।
 * NCM (Pixel আর নতুন অনেক ফোন): এক transfer = এক NTB: শুরুতে NTH16, তাতে NDP16-এর জায়গা, NDP16-এ ফ্রেমগুলোর
 * (কোথায়, কত বড়) তালিকা। ১৬-বিট NTB সব যন্ত্রকে মানতেই হয়, তাই ৩২-বিটেরটা নেই। */
#ifndef ROZOS_USBNET_H
#define ROZOS_USBNET_H

#include <stdint.h>
#include <stddef.h>

#define UN_RNDIS   1
#define UN_ECM     2
#define UN_NCM     3                             /* ধাপ ৪২ঠ */
#define UN_FRAME   1514u                         /* CRC ছাড়া */
#define RNDIS_HDR  44u
#define RNDIS_INIT      0x00000002u
#define RNDIS_QUERY     0x00000004u
#define RNDIS_SET       0x00000005u
#define RNDIS_KEEPALIVE 0x00000008u
#define RNDIS_DONE      0x80000000u              /* উত্তর = বার্তা | এটা */
#define OID_PACKET_FILTER 0x0001010Eu
#define OID_PERM_MAC      0x01010101u
#define RNDIS_FILTER      0x2Du                  /* directed, all multicast, broadcast, promiscuous (Linux-ও এটাই) */

struct usbnet_cfg {
    int proto;                                   /* UN_RNDIS / UN_ECM / UN_NCM, ০ = নেই */
    uint8_t cif, dif, dalt;                      /* control interface; data interface আর তার যে alt-এ bulk আছে */
    uint8_t cls, sub, prot;
    uint8_t mac_str;                             /* ECM, NCM: MAC লেখা string-এর নম্বর */
    uint8_t ncm_caps;                            /* ধাপ ৪২ঠ: bmNetworkCapabilities */
};

static inline uint32_t un_get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static inline void un_put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* configuration descriptor-এ RNDIS বা ECM (ncm = 1: NCM) আছে কিনা। ফেরত 1 = আছে (*c ভরা) */
static inline int usbnet_parse1(const uint8_t *cfg, int total, struct usbnet_cfg *c, int ncm)
{
    int off, cur = 0, uni = -1, first = -1;      /* cur: এখনকার descriptor আমাদের control interface-এর */
    int dif = -1, alt = 0, in = 0, out = 0;
    struct usbnet_cfg r = { 0 };
    for (off = 0; off + 2 <= total && cfg[off] >= 2 && off + cfg[off] <= total; off += cfg[off]) {
        const uint8_t *p = cfg + off;
        if (p[1] == 4 && p[0] >= 9) {
            cur = 0;
            if (r.proto || p[3] != 0) continue;
            if (ncm) {
                if (p[5] != 2 || p[6] != 13 || p[7] != 0) continue;
                r.proto = UN_NCM;
            } else if ((p[5] == 0xE0 && p[6] == 1 && p[7] == 3) || (p[5] == 0xEF && p[6] == 4 && p[7] == 1) ||
                (p[5] == 2 && p[6] == 2 && p[7] == 0xFF)) r.proto = UN_RNDIS;
            else if (p[5] == 2 && p[6] == 6 && p[7] == 0) r.proto = UN_ECM;
            else continue;
            r.cif = p[2]; r.cls = p[5]; r.sub = p[6]; r.prot = p[7];
            cur = 1;
        } else if (cur && p[1] == 0x24 && p[0] >= 5 && p[2] == 6) uni = p[4];          /* Union: slave = data */
        else if (cur && p[1] == 0x24 && p[0] >= 4 && p[2] == 15) r.mac_str = p[3];     /* Ethernet: iMACAddress */
        else if (cur && p[1] == 0x24 && p[0] >= 6 && p[2] == 0x1A) r.ncm_caps = p[5];  /* NCM functional */
    }
    if (!r.proto) return 0;
    for (off = 0; off + 2 <= total && cfg[off] >= 2 && off + cfg[off] <= total; off += cfg[off]) {
        const uint8_t *p = cfg + off;
        if (p[1] == 4 && p[0] >= 9) {
            if (uni < 0 && first < 0 && p[5] == 0x0A && p[2] != r.cif) first = p[2];
            dif = p[2] == (uni >= 0 ? uni : first) && p[2] != r.cif ? p[2] : -1;
            alt = p[3]; in = out = 0;
        } else if (p[1] == 5 && p[0] >= 7 && dif >= 0 && (p[3] & 3) == 2) {
            if (p[2] & 0x80) in = 1; else out = 1;
            if (in && out) { r.dif = (uint8_t)dif; r.dalt = (uint8_t)alt; *c = r; return 1; }
        }
    }
    return 0;
}

/* আগের দুটো আগে — যে যন্ত্র আগে চলত তার কিছু বদলায় না; কোনোটা না থাকলে NCM (ধাপ ৪২ঠ) */
static inline int usbnet_parse(const uint8_t *cfg, int total, struct usbnet_cfg *c)
{
    return usbnet_parse1(cfg, total, c, 0) || usbnet_parse1(cfg, total, c, 1);
}

/* RNDIS বার্তা বানানো; ফেরত মাপ */
static inline int rndis_init_msg(uint8_t *b, uint32_t id, uint32_t max_xfer)
{
    un_put32(b, RNDIS_INIT); un_put32(b + 4, 24); un_put32(b + 8, id);
    un_put32(b + 12, 1); un_put32(b + 16, 0); un_put32(b + 20, max_xfer);
    return 24;
}
/* QUERY বা SET: n বাইট মান (QUERY-তে শূন্য — উত্তরের মাপের জায়গা, Linux-এর মতো) */
static inline int rndis_oid_msg(uint8_t *b, uint32_t type, uint32_t id, uint32_t oid, const uint8_t *val, uint32_t n)
{
    uint32_t i;
    un_put32(b, type); un_put32(b + 4, 28 + n); un_put32(b + 8, id); un_put32(b + 12, oid);
    un_put32(b + 16, n); un_put32(b + 20, 20); un_put32(b + 24, 0);
    for (i = 0; i < n; i++) b[28 + i] = val ? val[i] : 0;
    return (int)(28 + n);
}
/* QUERY-র উত্তরে মান কোথায়: b থেকে দূরত্ব, না থাকলে -1 (len = b-তে কত বাইট) */
static inline int rndis_query_value(const uint8_t *b, uint32_t len, uint32_t want)
{
    uint32_t n, o;
    if (len < 24) return -1;
    n = un_get32(b + 16);
    o = un_get32(b + 20);
    if (n != want || len < 8 + want || o > len - 8 - want) return -1;
    return (int)(8 + o);
}

static inline void rndis_put_header(uint8_t *b, uint32_t frame_len)
{
    uint32_t i;
    for (i = 0; i < RNDIS_HDR; i++) b[i] = 0;
    un_put32(b, 1); un_put32(b + 4, RNDIS_HDR + frame_len); un_put32(b + 8, 36); un_put32(b + 12, frame_len);
}

/* bulk IN-এর একটা transfer (এক বা কয়েকটা RNDIS packet) থেকে *off-এর পরের ফ্রেম। ফেরত মাপ (*frame ভরা),
 * ০ = আর নেই, -1 = ভাঙা (বাকিটা বাদ) */
static inline int rndis_next(const uint8_t *b, uint32_t len, uint32_t *off, const uint8_t **frame)
{
    uint32_t o = *off, left, ml, d, n;
    if (o >= len || len - o < RNDIS_HDR) return 0;           /* শেষের ছোট ভরাট (padding) */
    b += o;
    left = len - o;
    ml = un_get32(b + 4);
    d = un_get32(b + 8);
    n = un_get32(b + 12);
    if (un_get32(b) != 1) return un_get32(b) == 0 ? 0 : -1;  /* শূন্য দিয়ে ভরাট */
    if (ml < RNDIS_HDR || ml > left || d > ml - 8 || n > ml - 8 - d) return -1;
    *off = o + ml;
    *frame = b + 8 + d;
    return n ? (int)n : -1;
}

/* ================= ধাপ ৪২ঠ: CDC NCM (USB-IF NCM 1.0; ক্রম Linux-এর cdc_ncm-এর মতো) ================= */
#define NCM_NTH16      0x484D434Eu               /* "NCMH" */
#define NCM_NDP16      0x304D434Eu               /* "NCM0" */
#define NCM_NDP16_CRC  0x314D434Eu               /* "NCM1": প্রতি ফ্রেমের শেষে ৪ বাইট CRC */

static inline uint32_t un_get16(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8); }
static inline void un_put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

/* পাঠানোর সাজানো: NTB-তে NDP আর ফ্রেম কোথায় বসবে (যন্ত্রের NTB parameters থেকে, একবার) */
struct ncm_tx { uint32_t ndp, data; };

/* p = GET_NTB_PARAMETERS-এর ২৮ বাইট। ভুল মান হলে ৪ (নিয়মের সবচেয়ে ছোট)। data + ফ্রেম + ১ সবসময় ২০৪৮-এর ভেতরে */
static inline void ncm_tx_layout(const uint8_t *p, struct ncm_tx *t)
{
    uint32_t div = un_get16(p + 20), rem = un_get16(p + 22), al = un_get16(p + 24);
    if (al < 4 || al > 128 || (al & (al - 1))) al = 4;
    if (div < 4 || div > 256 || (div & (div - 1))) { div = 4; rem = 0; }
    if (rem >= div) rem = 0;
    rem = (rem - 14) & (div - 1);                /* নিয়মটা ১৪ বাইট Ethernet header-এর পরের জায়গার জন্য */
    t->ndp = (12 + al - 1) & ~(al - 1);
    t->data = t->ndp + 16;
    t->data += (rem - t->data) & (div - 1);
}
/* b + t->data-তে n বাইটের ফ্রেম আছে; তার আগেরটা ভরা। ফেরত: NTB-র মাপ */
static inline uint32_t ncm_put_header(uint8_t *b, const struct ncm_tx *t, uint32_t n, uint32_t seq)
{
    uint32_t i;
    for (i = 0; i < t->data; i++) b[i] = 0;
    un_put32(b, NCM_NTH16); un_put16(b + 4, 12); un_put16(b + 6, seq);
    un_put16(b + 8, t->data + n); un_put16(b + 10, t->ndp);
    b += t->ndp;
    un_put32(b, NCM_NDP16); un_put16(b + 4, 16);              /* একটা ফ্রেম + শেষের শূন্য ঘর */
    un_put16(b + 8, t->data); un_put16(b + 10, n);
    return t->data + n;
}

/* আসা NTB থেকে একে একে ফ্রেম। শুরুতে *it = {0} */
struct ncm_it { uint32_t ndp, end, at, crc; int ndps; };
/* ফেরত ফ্রেমের মাপ (*frame ভরা), ০ = শেষ, -1 = ভাঙা (বাকিটা বাদ) */
static inline int ncm_next(const uint8_t *b, uint32_t len, struct ncm_it *it, const uint8_t **frame)
{
    for (;;) {
        uint32_t o, n;
        if (!it->at) {                           /* পরের NDP */
            if (!it->ndps) {
                if (len < 12 || un_get32(b) != NCM_NTH16 || un_get16(b + 4) != 12 || un_get16(b + 8) > len) return -1;
                it->ndp = un_get16(b + 10);
            }
            if (!it->ndp) return it->ndps ? 0 : -1;
            o = it->ndp;
            if (++it->ndps > 32 || (o & 3) || o < 12 || o > len || len - o < 16) return -1;       /* ৩২: ঘুরপাকের সীমা */
            n = un_get16(b + o + 4);
            if ((un_get32(b + o) != NCM_NDP16 && un_get32(b + o) != NCM_NDP16_CRC) || n < 16 || n > len - o) return -1;
            it->crc = un_get32(b + o) == NCM_NDP16_CRC ? 4 : 0;
            it->end = o + n;
            it->at = o + 8;
            it->ndp = un_get16(b + o + 6);
        }
        if (it->at + 4 > it->end) { it->at = 0; continue; }
        o = un_get16(b + it->at);
        n = un_get16(b + it->at + 2);
        it->at += 4;
        if (!o || !n) { it->at = 0; continue; }  /* তালিকার শেষ */
        if (o < 12 || o > len || n > len - o || n < 14 + it->crc) return -1;
        *frame = b + o;
        return (int)(n - it->crc);
    }
}
#endif

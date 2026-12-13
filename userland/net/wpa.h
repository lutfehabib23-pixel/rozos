/* rozOS — WPA2-Personal-এর গণিত (ধাপ ৩৬গ): SHA-1, HMAC-SHA1, PBKDF2, 802.11 PRF, AES-128, AES key unwrap
 * (RFC 3394), CCMP (AES-CCM, 802.11i)
 *
 * শুধু header (rozwifid.c #include করে), বাইরের লাইব্রেরি ছাড়া — নিজে লেখা, মানদণ্ডের (FIPS 180, FIPS 197,
 * RFC 2104/2898/3394/3610, IEEE 802.11-2016 §12.5.3, §12.7) বিবরণ থেকে। host-এ পরীক্ষা: FIPS-197-এর
 * AES ভেক্টর, RFC 3394 4.1, 802.11 Annex J-এর PBKDF2 ("password"/"IEEE") আর CCMP-র ভেক্টর। */
#ifndef ROZOS_WPA_H
#define ROZOS_WPA_H
#include <stdint.h>
#include <string.h>

/* ---------- SHA-1 ---------- */
struct sha1 { uint32_t h[5]; uint64_t n; uint8_t b[64]; int bl; };

#define SHA_ROL(x, c) (((x) << (c)) | ((x) >> (32 - (c))))
static void sha1_block(struct sha1 *s, const uint8_t *p)
{
    uint32_t w[80], a = s->h[0], b = s->h[1], c = s->h[2], d = s->h[3], e = s->h[4], t;
    int i;
    for (i = 0; i < 16; i++) w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
    for (; i < 80; i++) w[i] = SHA_ROL(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    for (i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20) { f = (b & c) | (~b & d); k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d; k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else { f = b ^ c ^ d; k = 0xCA62C1D6; }
        t = SHA_ROL(a, 5) + f + e + k + w[i];
        e = d; d = c; c = SHA_ROL(b, 30); b = a; a = t;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d; s->h[4] += e;
}

static void sha1_init(struct sha1 *s)
{
    s->h[0] = 0x67452301; s->h[1] = 0xEFCDAB89; s->h[2] = 0x98BADCFE; s->h[3] = 0x10325476; s->h[4] = 0xC3D2E1F0;
    s->n = 0; s->bl = 0;
}

static void sha1_add(struct sha1 *s, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    s->n += len;
    while (len) {
        size_t k = 64 - (size_t)s->bl;
        if (k > len) k = len;
        memcpy(s->b + s->bl, p, k);
        s->bl += (int)k; p += k; len -= k;
        if (s->bl == 64) { sha1_block(s, s->b); s->bl = 0; }
    }
}

static void sha1_done(struct sha1 *s, uint8_t out[20])
{
    uint64_t bits = s->n * 8;
    uint8_t z = 0x80;
    int i;
    sha1_add(s, &z, 1);
    z = 0;
    while (s->bl != 56) sha1_add(s, &z, 1);
    for (i = 7; i >= 0; i--) { z = (uint8_t)(bits >> (i * 8)); sha1_add(s, &z, 1); }
    for (i = 0; i < 20; i++) out[i] = (uint8_t)(s->h[i / 4] >> (24 - 8 * (i % 4)));
}

/* HMAC-SHA1, কয়েক টুকরো বার্তা (vec/lens, n টা) */
static void hmac_sha1_v(const uint8_t *key, size_t klen, int n, const uint8_t *const *vec, const size_t *lens, uint8_t out[20])
{
    uint8_t k[64], pad[64], ih[20];
    struct sha1 s;
    int i;
    memset(k, 0, sizeof k);
    if (klen > 64) { sha1_init(&s); sha1_add(&s, key, klen); sha1_done(&s, k); }
    else memcpy(k, key, klen);
    for (i = 0; i < 64; i++) pad[i] = k[i] ^ 0x36;
    sha1_init(&s);
    sha1_add(&s, pad, 64);
    for (i = 0; i < n; i++) sha1_add(&s, vec[i], lens[i]);
    sha1_done(&s, ih);
    for (i = 0; i < 64; i++) pad[i] = k[i] ^ 0x5c;
    sha1_init(&s);
    sha1_add(&s, pad, 64);
    sha1_add(&s, ih, 20);
    sha1_done(&s, out);
}

static void hmac_sha1(const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen, uint8_t out[20])
{
    hmac_sha1_v(key, klen, 1, &msg, &mlen, out);
}

/* PSK = PBKDF2-HMAC-SHA1(পাসওয়ার্ড, SSID, 4096, 32) (802.11 J.4) */
static void wpa_pmk(const char *pass, const uint8_t *ssid, size_t slen, uint8_t pmk[32])
{
    size_t plen = strlen(pass);
    int blk, i, j;
    for (blk = 1; blk <= 2; blk++) {
        uint8_t salt[36], u[20], t[20];
        size_t sl = slen > 32 ? 32 : slen;
        memcpy(salt, ssid, sl);
        salt[sl] = 0; salt[sl + 1] = 0; salt[sl + 2] = 0; salt[sl + 3] = (uint8_t)blk;
        hmac_sha1((const uint8_t *)pass, plen, salt, sl + 4, u);
        memcpy(t, u, 20);
        for (i = 1; i < 4096; i++) {
            hmac_sha1((const uint8_t *)pass, plen, u, 20, u);
            for (j = 0; j < 20; j++) t[j] ^= u[j];
        }
        memcpy(pmk + (blk - 1) * 20, t, blk == 1 ? 20 : 12);
    }
}

/* 802.11 PRF-n (HMAC-SHA1): PRF(K, label, data) → out (len বাইট) */
static void wpa_prf(const uint8_t *key, size_t klen, const char *label, const uint8_t *data, size_t dlen, uint8_t *out, size_t len)
{
    uint8_t zero = 0, ctr, h[20];
    const uint8_t *v[4];
    size_t l[4], pos = 0;
    v[0] = (const uint8_t *)label; l[0] = strlen(label);
    v[1] = &zero; l[1] = 1;
    v[2] = data; l[2] = dlen;
    v[3] = &ctr; l[3] = 1;
    for (ctr = 0; pos < len; ctr++) {
        size_t k = len - pos < 20 ? len - pos : 20;
        hmac_sha1_v(key, klen, 4, v, l, h);
        memcpy(out + pos, h, k);
        pos += k;
    }
}

/* PTK (KCK 16 | KEK 16 | TK 16) = PRF-384(PMK, "Pairwise key expansion", min(AA,SPA)||max||min(nonce)||max) */
static void wpa_ptk(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t an[32], const uint8_t sn[32], uint8_t ptk[48])
{
    uint8_t d[6 + 6 + 32 + 32];
    int a1 = memcmp(aa, spa, 6) < 0, n1 = memcmp(an, sn, 32) < 0;
    memcpy(d, a1 ? aa : spa, 6);
    memcpy(d + 6, a1 ? spa : aa, 6);
    memcpy(d + 12, n1 ? an : sn, 32);
    memcpy(d + 44, n1 ? sn : an, 32);
    wpa_prf(pmk, 32, "Pairwise key expansion", d, sizeof d, ptk, 48);
}

/* ---------- AES-128 (FIPS-197) ---------- */
static const uint8_t aes_sbox[256] = {
    0x63,0x7c,0x77,0x7b,0xf2,0x6b,0x6f,0xc5,0x30,0x01,0x67,0x2b,0xfe,0xd7,0xab,0x76,0xca,0x82,0xc9,0x7d,0xfa,0x59,0x47,0xf0,
    0xad,0xd4,0xa2,0xaf,0x9c,0xa4,0x72,0xc0,0xb7,0xfd,0x93,0x26,0x36,0x3f,0xf7,0xcc,0x34,0xa5,0xe5,0xf1,0x71,0xd8,0x31,0x15,
    0x04,0xc7,0x23,0xc3,0x18,0x96,0x05,0x9a,0x07,0x12,0x80,0xe2,0xeb,0x27,0xb2,0x75,0x09,0x83,0x2c,0x1a,0x1b,0x6e,0x5a,0xa0,
    0x52,0x3b,0xd6,0xb3,0x29,0xe3,0x2f,0x84,0x53,0xd1,0x00,0xed,0x20,0xfc,0xb1,0x5b,0x6a,0xcb,0xbe,0x39,0x4a,0x4c,0x58,0xcf,
    0xd0,0xef,0xaa,0xfb,0x43,0x4d,0x33,0x85,0x45,0xf9,0x02,0x7f,0x50,0x3c,0x9f,0xa8,0x51,0xa3,0x40,0x8f,0x92,0x9d,0x38,0xf5,
    0xbc,0xb6,0xda,0x21,0x10,0xff,0xf3,0xd2,0xcd,0x0c,0x13,0xec,0x5f,0x97,0x44,0x17,0xc4,0xa7,0x7e,0x3d,0x64,0x5d,0x19,0x73,
    0x60,0x81,0x4f,0xdc,0x22,0x2a,0x90,0x88,0x46,0xee,0xb8,0x14,0xde,0x5e,0x0b,0xdb,0xe0,0x32,0x3a,0x0a,0x49,0x06,0x24,0x5c,
    0xc2,0xd3,0xac,0x62,0x91,0x95,0xe4,0x79,0xe7,0xc8,0x37,0x6d,0x8d,0xd5,0x4e,0xa9,0x6c,0x56,0xf4,0xea,0x65,0x7a,0xae,0x08,
    0xba,0x78,0x25,0x2e,0x1c,0xa6,0xb4,0xc6,0xe8,0xdd,0x74,0x1f,0x4b,0xbd,0x8b,0x8a,0x70,0x3e,0xb5,0x66,0x48,0x03,0xf6,0x0e,
    0x61,0x35,0x57,0xb9,0x86,0xc1,0x1d,0x9e,0xe1,0xf8,0x98,0x11,0x69,0xd9,0x8e,0x94,0x9b,0x1e,0x87,0xe9,0xce,0x55,0x28,0xdf,
    0x8c,0xa1,0x89,0x0d,0xbf,0xe6,0x42,0x68,0x41,0x99,0x2d,0x0f,0xb0,0x54,0xbb,0x16 };

struct aes128 { uint8_t rk[176]; };

static uint8_t aes_xt(uint8_t x) { return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0)); }
static uint8_t aes_mul(uint8_t a, uint8_t b)
{
    uint8_t r = 0;
    while (b) { if (b & 1) r ^= a; a = aes_xt(a); b >>= 1; }
    return r;
}

static void aes128_init(struct aes128 *k, const uint8_t key[16])
{
    uint8_t rc = 1;
    int i;
    memcpy(k->rk, key, 16);
    for (i = 16; i < 176; i += 4) {
        uint8_t t[4];
        memcpy(t, k->rk + i - 4, 4);
        if (i % 16 == 0) {
            uint8_t u = t[0];
            t[0] = (uint8_t)(aes_sbox[t[1]] ^ rc); t[1] = aes_sbox[t[2]]; t[2] = aes_sbox[t[3]]; t[3] = aes_sbox[u];
            rc = aes_xt(rc);
        }
        k->rk[i] = k->rk[i - 16] ^ t[0]; k->rk[i + 1] = k->rk[i - 15] ^ t[1];
        k->rk[i + 2] = k->rk[i - 14] ^ t[2]; k->rk[i + 3] = k->rk[i - 13] ^ t[3];
    }
}

static void aes128_enc(const struct aes128 *k, const uint8_t in[16], uint8_t out[16])
{
    uint8_t s[16], t[16];
    int r, i, c;
    for (i = 0; i < 16; i++) s[i] = in[i] ^ k->rk[i];
    for (r = 1; r <= 10; r++) {
        for (i = 0; i < 16; i++) t[i] = aes_sbox[s[(i + 4 * (i % 4)) % 16]];   /* SubBytes + ShiftRows */
        if (r < 10)
            for (c = 0; c < 4; c++) {
                uint8_t *q = t + 4 * c, a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
                q[0] = (uint8_t)(aes_xt(a0) ^ aes_xt(a1) ^ a1 ^ a2 ^ a3);
                q[1] = (uint8_t)(a0 ^ aes_xt(a1) ^ aes_xt(a2) ^ a2 ^ a3);
                q[2] = (uint8_t)(a0 ^ a1 ^ aes_xt(a2) ^ aes_xt(a3) ^ a3);
                q[3] = (uint8_t)(aes_xt(a0) ^ a0 ^ a1 ^ a2 ^ aes_xt(a3));
            }
        for (i = 0; i < 16; i++) s[i] = t[i] ^ k->rk[16 * r + i];
    }
    memcpy(out, s, 16);
}

static void aes128_dec(const struct aes128 *k, const uint8_t in[16], uint8_t out[16])
{
    static uint8_t inv[256];
    static int have;
    uint8_t s[16], t[16];
    int r, i, c;
    if (!have) { for (i = 0; i < 256; i++) inv[aes_sbox[i]] = (uint8_t)i; have = 1; }
    for (i = 0; i < 16; i++) s[i] = in[i] ^ k->rk[160 + i];
    for (r = 9; r >= 0; r--) {
        for (i = 0; i < 16; i++) t[(i + 4 * (i % 4)) % 16] = inv[s[i]];        /* InvShiftRows + InvSubBytes */
        for (i = 0; i < 16; i++) t[i] ^= k->rk[16 * r + i];
        if (r > 0)
            for (c = 0; c < 4; c++) {
                uint8_t *q = t + 4 * c, a0 = q[0], a1 = q[1], a2 = q[2], a3 = q[3];
                q[0] = (uint8_t)(aes_mul(a0, 14) ^ aes_mul(a1, 11) ^ aes_mul(a2, 13) ^ aes_mul(a3, 9));
                q[1] = (uint8_t)(aes_mul(a0, 9) ^ aes_mul(a1, 14) ^ aes_mul(a2, 11) ^ aes_mul(a3, 13));
                q[2] = (uint8_t)(aes_mul(a0, 13) ^ aes_mul(a1, 9) ^ aes_mul(a2, 14) ^ aes_mul(a3, 11));
                q[3] = (uint8_t)(aes_mul(a0, 11) ^ aes_mul(a1, 13) ^ aes_mul(a2, 9) ^ aes_mul(a3, 14));
            }
        memcpy(s, t, 16);
    }
    memcpy(out, s, 16);
}

/* AES key unwrap (RFC 3394): in = (n+1)×8 বাইট → out n×8; IV মিললে 0 */
static int aes_unwrap(const uint8_t kek[16], const uint8_t *in, size_t inlen, uint8_t *out)
{
    struct aes128 k;
    uint8_t a[8], b[16];
    size_t n = inlen / 8 - 1, i;
    int j;
    if (inlen < 24 || inlen % 8) return -1;
    aes128_init(&k, kek);
    memcpy(a, in, 8);
    memcpy(out, in + 8, n * 8);
    for (j = 5; j >= 0; j--)
        for (i = n; i >= 1; i--) {
            uint64_t t = (uint64_t)n * (uint64_t)j + i;
            int q;
            memcpy(b, a, 8);
            for (q = 0; q < 8; q++) b[7 - q] ^= (uint8_t)(t >> (8 * q));
            memcpy(b + 8, out + (i - 1) * 8, 8);
            aes128_dec(&k, b, b);
            memcpy(a, b, 8);
            memcpy(out + (i - 1) * 8, b + 8, 8);
        }
    for (j = 0; j < 8; j++) if (a[j] != 0xA6) return -1;
    return 0;
}

/* ---------- AES-CCM, M = 8, L = 2 (CCMP আর পাসওয়ার্ড সিল দুটোতেই) ---------- */
/* encrypt = 1: data-কে জায়গায় গোপন করে mic লেখে; 0: জায়গায় খুলে mic মেলায় (মিললে 0) */
static int aes_ccm(const uint8_t key[16], const uint8_t nonce[13], const uint8_t *aad, size_t alen,
                   uint8_t *data, size_t dlen, uint8_t mic[8], int encrypt)
{
    struct aes128 k;
    uint8_t x[16], blk[16], a[16], s[16];
    size_t i, off;
    unsigned ctr;
    int d = 0;
    aes128_init(&k, key);
    /* CTR — খোলার সময় আগে খুলে তারপর MAC */
    a[0] = 0x01;
    memcpy(a + 1, nonce, 13);
    if (!encrypt) {
        for (off = 0, ctr = 1; off < dlen; off += 16, ctr++) {
            a[14] = (uint8_t)(ctr >> 8); a[15] = (uint8_t)ctr;
            aes128_enc(&k, a, s);
            for (i = 0; i < 16 && off + i < dlen; i++) data[off + i] ^= s[i];
        }
    }
    /* CBC-MAC: B0, তারপর AAD (২ বাইট দৈর্ঘ্য সহ), তারপর লেখা */
    blk[0] = 0x59;
    memcpy(blk + 1, nonce, 13);
    blk[14] = (uint8_t)(dlen >> 8); blk[15] = (uint8_t)dlen;
    aes128_enc(&k, blk, x);
    memset(blk, 0, 16);
    blk[0] = (uint8_t)(alen >> 8); blk[1] = (uint8_t)alen;
    for (i = 0, off = 2; i < alen; i++) {
        blk[off++] = aad[i];
        if (off == 16) { int q; for (q = 0; q < 16; q++) x[q] ^= blk[q]; aes128_enc(&k, x, x); memset(blk, 0, 16); off = 0; }
    }
    if (off) { int q; for (q = 0; q < 16; q++) x[q] ^= blk[q]; aes128_enc(&k, x, x); }
    for (off = 0; off < dlen; off += 16) {
        int q;
        for (q = 0; q < 16 && off + (size_t)q < dlen; q++) x[q] ^= data[off + (size_t)q];
        aes128_enc(&k, x, x);
    }
    a[14] = 0; a[15] = 0;
    aes128_enc(&k, a, s);
    if (encrypt) {
        for (i = 0; i < 8; i++) mic[i] = x[i] ^ s[i];
        for (off = 0, ctr = 1; off < dlen; off += 16, ctr++) {
            a[14] = (uint8_t)(ctr >> 8); a[15] = (uint8_t)ctr;
            aes128_enc(&k, a, s);
            for (i = 0; i < 16 && off + i < dlen; i++) data[off + i] ^= s[i];
        }
        return 0;
    }
    for (i = 0; i < 8; i++) d |= mic[i] ^ x[i] ^ s[i];
    return d ? -1 : 0;
}

/* CCMP-র nonce আর AAD (802.11-2016 12.5.3.3.3–4) — hdr = 802.11 হেডার (hlen বাইট: 24, 26 QoS, 30 / 32 চার ঠিকানা) */
static size_t ccmp_aad_nonce(const uint8_t *hdr, size_t hlen, const uint8_t pn[6], uint8_t aad[32], uint8_t nonce[13])
{
    size_t n = 0;
    int qos = (hdr[0] & 0x8c) == 0x88, a4 = (hdr[1] & 3) == 3, i;
    aad[n++] = hdr[0] & (qos || (hdr[0] & 0x0c) == 0x08 ? 0x8f : 0xff);   /* data-র subtype bit 4-6 মোছা */
    aad[n++] = (uint8_t)((hdr[1] & ~0x38) | 0x40);                        /* retry, pwrmgt, moredata মোছা; protected */
    if (qos) aad[1] &= 0x7f;                                                /* HT: QoS data-য় order বিট মোছা */
    memcpy(aad + n, hdr + 4, 18); n += 18;                                 /* A1 A2 A3 */
    aad[n++] = hdr[22] & 0x0f;                                              /* SC: শুধু fragment নম্বর */
    aad[n++] = 0;
    if (a4) { memcpy(aad + n, hdr + 24, 6); n += 6; }
    if (qos) { aad[n++] = hdr[a4 ? 30 : 24] & 0x0f; aad[n++] = 0; }
    nonce[0] = qos ? (hdr[a4 ? 30 : 24] & 0x0f) : 0;
    memcpy(nonce + 1, hdr + 10, 6);                                          /* A2 */
    for (i = 0; i < 6; i++) nonce[7 + i] = pn[5 - i];                       /* PN5..PN0 */
    (void)hlen;
    return n;
}
#endif

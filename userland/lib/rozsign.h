/* rozOS — rozsign: আপডেট আর প্যাকেজ তালিকার Ed25519 স্বাক্ষর যাচাই (ধাপ ৩৯খ)
 *
 * কে ব্যবহার করে: rozpkg (index.txt + index.txt.sig), rozupdate (latest.txt + latest.txt.sig), systest।
 * স্বাক্ষর বানায় WSL-এ tools/rozos-sign.sh (openssl, গোপন চাবি ~/.rozos-keys/rozos-sign.key — কখনো রিপোতে নয়)।
 *
 * .sig ফাইল: এক লাইন "ed25519 <১২৮ hex>" — পুরো তালিকা-ফাইলের বাইটের ওপর স্বাক্ষর (RFC 8032, pure Ed25519)।
 * তালিকায় প্রতিটা ISO/প্যাকেজের sha256 আছে, তাই তালিকায় স্বাক্ষর = সব ফাইলে স্বাক্ষর।
 *
 * প্রকাশ্য চাবি: keys/rozos-sign.pub (এখনকার) আর keys/rozos-sign-next.pub (অতিরিক্ত — চাবি হারালে বা বদলালে)
 * বিল্ডের সময় build/gen/rozos_keys.h হয়ে প্রোগ্রামের ভেতরে বসে (Makefile, make keygen)। যেকোনো একটায় মিললেই বৈধ।
 *
 * নিয়ম (ব্যবহারকারীর সিদ্ধান্ত, ৩৯খ): rozOS-এর নিজের রিপো (ROZSIGN_OFFICIAL) — স্বাক্ষর না থাকলে বা না মিললে বাতিল;
 * অন্য রিপো বা USB ফোল্ডার — শুধু সতর্কবার্তা।
 *
 * যাচাইয়ের গণিত TweetNaCl-এর (public domain) ধাঁচে: GF(2^255-19) ১৬×১৬-বিট limb, extended coordinates।
 * শুধু যাচাই (প্রকাশ্য তথ্য) — তাই constant-time হওয়ার দরকার নেই। SHA-512 BearSSL-এর। */
#ifndef ROZSIGN_H
#define ROZSIGN_H

#include <stdint.h>
#include <string.h>
#include <stddef.h>
#ifdef ROZOS_HAVE_BEARSSL
#include <bearssl_hash.h>
#endif

/* rozOS-এর নিজের রিপো — এই উপসর্গের URL-এ স্বাক্ষর বাধ্যতামূলক (বড়-ছোট হাতের অক্ষর এক ধরা) */
#ifndef ROZSIGN_OFFICIAL   /* পরীক্ষায় শুধু বাইরে থেকে বদলানো যায় (-D); আসল বিল্ডে এটাই */
#define ROZSIGN_OFFICIAL "https://github.com/lutfehabib23-pixel/rozos-packages/"
#endif

#ifndef ROZSIGN_NO_KEYS
static const char *const rozsign_keys[] = {
#include "rozos_keys.h"
    0
};
#endif

typedef int64_t rzs_gf[16];

static const rzs_gf rzs_0 = { 0 }, rzs_1 = { 1 },
    rzs_D  = { 0x78a3, 0x1359, 0x4dca, 0x75eb, 0xd8ab, 0x4141, 0x0a4d, 0x0070,
               0xe898, 0x7779, 0x4079, 0x8cc7, 0xfe73, 0x2b6f, 0x6cee, 0x5203 },
    rzs_D2 = { 0xf159, 0x26b2, 0x9b94, 0xebd6, 0xb156, 0x8283, 0x149a, 0x00e0,
               0xd130, 0xeef3, 0x80f2, 0x198e, 0xfce7, 0x56df, 0xd9dc, 0x2406 },
    rzs_X  = { 0xd51a, 0x8f25, 0x2d60, 0xc956, 0xa7b2, 0x9525, 0xc760, 0x692c,
               0xdc5c, 0xfdd6, 0xe231, 0xc0a4, 0x53fe, 0xcd6e, 0x36d3, 0x2169 },
    rzs_Y  = { 0x6658, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666,
               0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666, 0x6666 },
    rzs_I  = { 0xa0b0, 0x4a0e, 0x1b27, 0xc4ee, 0xe478, 0xad2f, 0x1806, 0x2f43,
               0xd7a7, 0x3dfb, 0x0099, 0x2b4d, 0xdf0b, 0x4fc1, 0x2480, 0x2b83 };

/* গ্রুপের ক্রম L = 2^252 + 27742317777372353535851937790883648493 (little-endian) */
static const int64_t rzs_L[32] = {
    0xed, 0xd3, 0xf5, 0x5c, 0x1a, 0x63, 0x12, 0x58, 0xd6, 0x9c, 0xf7, 0xa2, 0xde, 0xf9, 0xde, 0x14,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x10 };

static void rzs_set(rzs_gf r, const rzs_gf a) { int i; for (i = 0; i < 16; i++) r[i] = a[i]; }

static void rzs_car(rzs_gf o)
{
    int i;
    int64_t c;
    for (i = 0; i < 16; i++) {
        o[i] += 65536;
        c = o[i] >> 16;
        if (i < 15) o[i + 1] += c - 1;
        else o[0] += 38 * (c - 1);
        o[i] -= c * 65536;
    }
}

static void rzs_sel(rzs_gf p, rzs_gf q, int b)
{
    int64_t t, c = ~((int64_t)b - 1);
    int i;
    for (i = 0; i < 16; i++) { t = c & (p[i] ^ q[i]); p[i] ^= t; q[i] ^= t; }
}

static void rzs_pack25519(uint8_t *o, const rzs_gf n)
{
    int i, j, b;
    rzs_gf m, t;
    rzs_set(t, n);
    rzs_car(t); rzs_car(t); rzs_car(t);
    for (j = 0; j < 2; j++) {
        m[0] = t[0] - 0xffed;
        for (i = 1; i < 15; i++) {
            m[i] = t[i] - 0xffff - ((m[i - 1] >> 16) & 1);
            m[i - 1] &= 0xffff;
        }
        m[15] = t[15] - 0x7fff - ((m[14] >> 16) & 1);
        b = (int)((m[15] >> 16) & 1);
        m[14] &= 0xffff;
        rzs_sel(t, m, 1 - b);
    }
    for (i = 0; i < 16; i++) { o[2 * i] = (uint8_t)(t[i] & 0xff); o[2 * i + 1] = (uint8_t)(t[i] >> 8); }
}

static int rzs_neq(const rzs_gf a, const rzs_gf b)
{
    uint8_t c[32], d[32];
    rzs_pack25519(c, a);
    rzs_pack25519(d, b);
    return memcmp(c, d, 32) != 0;
}

static int rzs_par(const rzs_gf a)
{
    uint8_t d[32];
    rzs_pack25519(d, a);
    return d[0] & 1;
}

static void rzs_unpack25519(rzs_gf o, const uint8_t *n)
{
    int i;
    for (i = 0; i < 16; i++) o[i] = n[2 * i] + ((int64_t)n[2 * i + 1] << 8);
    o[15] &= 0x7fff;
}

static void rzs_A(rzs_gf o, const rzs_gf a, const rzs_gf b) { int i; for (i = 0; i < 16; i++) o[i] = a[i] + b[i]; }
static void rzs_Z(rzs_gf o, const rzs_gf a, const rzs_gf b) { int i; for (i = 0; i < 16; i++) o[i] = a[i] - b[i]; }

static void rzs_M(rzs_gf o, const rzs_gf a, const rzs_gf b)
{
    int64_t t[31];
    int i, j;
    for (i = 0; i < 31; i++) t[i] = 0;
    for (i = 0; i < 16; i++) for (j = 0; j < 16; j++) t[i + j] += a[i] * b[j];
    for (i = 0; i < 15; i++) t[i] += 38 * t[i + 16];
    for (i = 0; i < 16; i++) o[i] = t[i];
    rzs_car(o);
    rzs_car(o);
}

static void rzs_S(rzs_gf o, const rzs_gf a) { rzs_M(o, a, a); }

static void rzs_inv(rzs_gf o, const rzs_gf i)
{
    rzs_gf c;
    int a;
    rzs_set(c, i);
    for (a = 253; a >= 0; a--) { rzs_S(c, c); if (a != 2 && a != 4) rzs_M(c, c, i); }
    rzs_set(o, c);
}

static void rzs_pow2523(rzs_gf o, const rzs_gf i)
{
    rzs_gf c;
    int a;
    rzs_set(c, i);
    for (a = 250; a >= 0; a--) { rzs_S(c, c); if (a != 1) rzs_M(c, c, i); }
    rzs_set(o, c);
}

static void rzs_add(rzs_gf p[4], rzs_gf q[4])
{
    rzs_gf a, b, c, d, t, e, f, g, h;
    rzs_Z(a, p[1], p[0]); rzs_Z(t, q[1], q[0]); rzs_M(a, a, t);
    rzs_A(b, p[0], p[1]); rzs_A(t, q[0], q[1]); rzs_M(b, b, t);
    rzs_M(c, p[3], q[3]); rzs_M(c, c, rzs_D2);
    rzs_M(d, p[2], q[2]); rzs_A(d, d, d);
    rzs_Z(e, b, a); rzs_Z(f, d, c); rzs_A(g, d, c); rzs_A(h, b, a);
    rzs_M(p[0], e, f); rzs_M(p[1], h, g); rzs_M(p[2], g, f); rzs_M(p[3], e, h);
}

static void rzs_cswap(rzs_gf p[4], rzs_gf q[4], int b)
{
    int i;
    for (i = 0; i < 4; i++) rzs_sel(p[i], q[i], b);
}

static void rzs_pack(uint8_t *r, rzs_gf p[4])
{
    rzs_gf tx, ty, zi;
    rzs_inv(zi, p[2]);
    rzs_M(tx, p[0], zi);
    rzs_M(ty, p[1], zi);
    rzs_pack25519(r, ty);
    r[31] ^= (uint8_t)(rzs_par(tx) << 7);
}

static void rzs_scalarmult(rzs_gf p[4], rzs_gf q[4], const uint8_t *s)
{
    int i;
    rzs_set(p[0], rzs_0); rzs_set(p[1], rzs_1); rzs_set(p[2], rzs_1); rzs_set(p[3], rzs_0);
    for (i = 255; i >= 0; --i) {
        int b = (s[i / 8] >> (i & 7)) & 1;
        rzs_cswap(p, q, b);
        rzs_add(q, p);
        rzs_add(p, p);
        rzs_cswap(p, q, b);
    }
}

static void rzs_scalarbase(rzs_gf p[4], const uint8_t *s)
{
    rzs_gf q[4];
    rzs_set(q[0], rzs_X); rzs_set(q[1], rzs_Y); rzs_set(q[2], rzs_1);
    rzs_M(q[3], rzs_X, rzs_Y);
    rzs_scalarmult(p, q, s);
}

static void rzs_modL(uint8_t *r, int64_t x[64])
{
    int64_t carry;
    int i, j;
    for (i = 63; i >= 32; --i) {
        carry = 0;
        for (j = i - 32; j < i - 12; ++j) {
            x[j] += carry - 16 * x[i] * rzs_L[j - (i - 32)];
            carry = (x[j] + 128) >> 8;
            x[j] -= carry * 256;
        }
        x[j] += carry;
        x[i] = 0;
    }
    carry = 0;
    for (j = 0; j < 32; j++) {
        x[j] += carry - (x[31] >> 4) * rzs_L[j];
        carry = x[j] >> 8;
        x[j] &= 255;
    }
    for (j = 0; j < 32; j++) x[j] -= carry * rzs_L[j];
    for (i = 0; i < 32; i++) {
        x[i + 1] += x[i] >> 8;
        r[i] = (uint8_t)(x[i] & 255);
    }
}

static void rzs_reduce(uint8_t *r)   /* r[64] → r[0..31] = r mod L */
{
    int64_t x[64];
    int i;
    for (i = 0; i < 64; i++) x[i] = (int64_t)r[i];
    for (i = 0; i < 64; i++) r[i] = 0;
    rzs_modL(r, x);
}

/* -A (প্রকাশ্য চাবির বিন্দু, উল্টো চিহ্নে) — চাবি বক্ররেখায় না থাকলে -1 */
static int rzs_unpackneg(rzs_gf r[4], const uint8_t p[32])
{
    rzs_gf t, chk, num, den, den2, den4, den6;
    rzs_set(r[2], rzs_1);
    rzs_unpack25519(r[1], p);
    rzs_S(num, r[1]);
    rzs_M(den, num, rzs_D);
    rzs_Z(num, num, r[2]);
    rzs_A(den, r[2], den);
    rzs_S(den2, den);
    rzs_S(den4, den2);
    rzs_M(den6, den4, den2);
    rzs_M(t, den6, num);
    rzs_M(t, t, den);
    rzs_pow2523(t, t);
    rzs_M(t, t, num);
    rzs_M(t, t, den);
    rzs_M(t, t, den);
    rzs_M(r[0], t, den);
    rzs_S(chk, r[0]);
    rzs_M(chk, chk, den);
    if (rzs_neq(chk, num)) rzs_M(r[0], r[0], rzs_I);
    rzs_S(chk, r[0]);
    rzs_M(chk, chk, den);
    if (rzs_neq(chk, num)) return -1;
    if (rzs_par(r[0]) == (p[31] >> 7)) rzs_Z(r[0], rzs_0, r[0]);
    rzs_M(r[3], r[0], r[1]);
    return 0;
}

/* S < L? (RFC 8032 ৫.১.৭: না হলে বাতিল — একই বার্তায় দ্বিতীয় বৈধ স্বাক্ষর বানানো ঠেকায়) */
static int rzs_s_canonical(const uint8_t s[32])
{
    int i;
    for (i = 31; i >= 0; i--) {
        if (s[i] < rzs_L[i]) return 1;
        if (s[i] > rzs_L[i]) return 0;
    }
    return 0;   /* S == L */
}

/* Ed25519 যাচাই: 0 = বৈধ, -1 = নয় */
static int rozsign_ed25519_verify(const uint8_t sig[64], const void *msg, size_t len, const uint8_t pk[32])
{
#ifdef ROZOS_HAVE_BEARSSL
    br_sha512_context h;
    uint8_t hram[64], t[32];
    rzs_gf p[4], q[4];
    if (!rzs_s_canonical(sig + 32)) return -1;
    if (rzs_unpackneg(q, pk) != 0) return -1;
    br_sha512_init(&h);
    br_sha512_update(&h, sig, 32);
    br_sha512_update(&h, pk, 32);
    br_sha512_update(&h, msg, len);
    br_sha512_out(&h, hram);
    rzs_reduce(hram);
    rzs_scalarmult(p, q, hram);
    rzs_scalarbase(q, sig + 32);
    rzs_add(p, q);
    rzs_pack(t, p);
    return memcmp(t, sig, 32) == 0 ? 0 : -1;
#else
    (void)sig; (void)msg; (void)len; (void)pk;
    return -1;   /* SHA-512 নেই (BearSSL ছাড়া বিল্ড) */
#endif
}

static int rzs_unhex(const char *s, uint8_t *out, int n)
{
    int i;
    for (i = 0; i < 2 * n; i++) {
        int c = s[i], v;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v = c - 'A' + 10;
        else return -1;
        if (i & 1) out[i / 2] |= (uint8_t)v; else out[i / 2] = (uint8_t)(v << 4);
    }
    return 0;
}

/* .sig-এর লেখা থেকে ৬৪ বাইট: "ed25519 <128 hex>" (আগে-পরে ফাঁকা/নতুন লাইন চলে) */
static int rozsign_parse_sig(const char *txt, size_t len, uint8_t sig[64])
{
    char b[200];
    const char *p;
    size_t n = len < sizeof(b) - 1 ? len : sizeof(b) - 1;
    memcpy(b, txt, n);
    b[n] = 0;
    p = b;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    if (strncmp(p, "ed25519", 7)) return -1;
    p += 7;
    while (*p == ' ' || *p == '\t') p++;
    if (rzs_unhex(p, sig, 64) != 0) return -1;
    p += 128;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return *p ? -1 : 0;
}

#ifndef ROZSIGN_NO_KEYS
/* বিল্ডে বসানো চাবিগুলোর সংখ্যা */
static int rozsign_nkeys(void)
{
    int n = 0;
    while (rozsign_keys[n]) n++;
    return n;
}

/* data-র স্বাক্ষর (sigtxt = .sig ফাইলের লেখা) বিল্ডে বসানো কোনো চাবিতে মেলে? 0 = হ্যাঁ (*which = 0 এখনকার, 1 অতিরিক্ত),
 * -1 = .sig-এর গঠন ভুল, -2 = কোনো চাবিতে মেলে না */
static int rozsign_check(const void *data, size_t len, const char *sigtxt, size_t siglen, int *which)
{
    uint8_t sig[64], pk[32];
    int i;
    if (rozsign_parse_sig(sigtxt, siglen, sig) != 0) return -1;
    for (i = 0; rozsign_keys[i]; i++) {
        if (strlen(rozsign_keys[i]) != 64 || rzs_unhex(rozsign_keys[i], pk, 32) != 0) continue;
        if (rozsign_ed25519_verify(sig, data, len, pk) == 0) {
            if (which) *which = i;
            return 0;
        }
    }
    return -2;
}
#endif

/* url rozOS-এর নিজের রিপোর? (বড়-ছোট হাতের অক্ষর এক) */
static int rozsign_official(const char *url)
{
    const char *o = ROZSIGN_OFFICIAL;
    for (; *o; o++, url++) {
        char a = *o, b = *url;
        if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
        if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
        if (a != b) return 0;
    }
    return 1;
}

#endif

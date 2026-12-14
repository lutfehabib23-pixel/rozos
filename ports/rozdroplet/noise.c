/* rozDroplet — Noise_XX_25519_ChaChaPoly_SHA256 (noise.h দেখুন) */
#include <string.h>
#include <sys/random.h>
#include <bearssl.h>
#include "noise.h"

/* ---------------- প্রিমিটিভ ---------------- */
void dl_wipe(void *p, size_t n)
{
    volatile uint8_t *v = (volatile uint8_t *)p;
    while (n--) *v++ = 0;
}

int dl_random(void *buf, size_t len)
{
    uint8_t *b = (uint8_t *)buf;
    while (len > 0) {
        ssize_t r = getrandom(b, len, 0);
        if (r <= 0) return -1;
        b += r;
        len -= (size_t)r;
    }
    return 0;
}

void dl_sha256(const void *data, size_t len, uint8_t out[32])
{
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, data, len);
    br_sha256_out(&c, out);
}

int dl_x25519(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32])
{
    uint8_t g[32], z = 0;
    int i;
    memcpy(g, pub, 32);
    if (!br_ec_c25519_i31.mul(g, 32, priv, 32, BR_EC_curve25519)) return -1;   /* priv-এর clamp BearSSL নিজে করে */
    for (i = 0; i < 32; i++) z |= g[i];
    memcpy(out, g, 32);
    dl_wipe(g, sizeof(g));
    return z ? 0 : -1;                       /* ছোট-ক্রমের বিন্দু: ভাগ করা গোপন শূন্য — প্রত্যাখ্যান */
}

void dl_x25519_pub(uint8_t pub[32], const uint8_t priv[32])
{
    static const uint8_t base[32] = { 9 };
    uint8_t g[32];
    memcpy(g, base, 32);
    br_ec_c25519_i31.mul(g, 32, priv, 32, BR_EC_curve25519);
    memcpy(pub, g, 32);
}

static void hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *d1, size_t l1,
                        const uint8_t *d2, size_t l2, uint8_t out[32])
{
    br_hmac_key_context kc;
    br_hmac_context c;
    br_hmac_key_init(&kc, &br_sha256_vtable, key, klen);
    br_hmac_init(&c, &kc, 0);
    if (l1) br_hmac_update(&c, d1, l1);
    if (l2) br_hmac_update(&c, d2, l2);
    br_hmac_out(&c, out);
}

/* Noise HKDF (দুই আউটপুট) */
static void hkdf2(const uint8_t ck[32], const uint8_t *ikm, size_t ilen, uint8_t o1[32], uint8_t o2[32])
{
    uint8_t tk[32], one = 1, two[33];
    hmac_sha256(ck, 32, ikm, ilen, NULL, 0, tk);
    hmac_sha256(tk, 32, &one, 1, NULL, 0, o1);
    memcpy(two, o1, 32);
    two[32] = 2;
    hmac_sha256(tk, 32, two, 33, NULL, 0, o2);
    dl_wipe(tk, sizeof(tk));
    dl_wipe(two, sizeof(two));
}

/* ---------------- CipherState ---------------- */
static void nonce12(uint64_t n, uint8_t iv[12])
{
    int i;
    memset(iv, 0, 4);                        /* ৩২ বিট শূন্য + ৬৪ বিট little-endian (ChaChaPoly) */
    for (i = 0; i < 8; i++) iv[4 + i] = (uint8_t)(n >> (8 * i));
}

int noise_encrypt(noise_cipher *c, const uint8_t *ad, size_t adlen, const uint8_t *plain, size_t plen,
                  uint8_t *out, size_t outcap)
{
    uint8_t iv[12];
    if (!c->has_key) {
        if (plen > outcap) return -1;
        memmove(out, plain, plen);
        return (int)plen;
    }
    if (plen + NOISE_TAGLEN > outcap || plen + NOISE_TAGLEN > NOISE_MAXMSG || c->n == UINT64_MAX) return -1;
    nonce12(c->n, iv);
    memmove(out, plain, plen);
    br_poly1305_ctmul_run(c->k, iv, out, plen, ad, adlen, out + plen, br_chacha20_ct_run, 1);
    c->n++;
    return (int)(plen + NOISE_TAGLEN);
}

int noise_decrypt(noise_cipher *c, const uint8_t *ad, size_t adlen, const uint8_t *ct, size_t clen,
                  uint8_t *out, size_t outcap)
{
    uint8_t iv[12], tag[16], diff = 0;
    size_t plen, i;
    if (!c->has_key) {
        if (clen > outcap) return -1;
        memmove(out, ct, clen);
        return (int)clen;
    }
    if (clen < NOISE_TAGLEN || clen - NOISE_TAGLEN > outcap || c->n == UINT64_MAX) return -1;
    plen = clen - NOISE_TAGLEN;
    nonce12(c->n, iv);
    memmove(out, ct, plen);
    br_poly1305_ctmul_run(c->k, iv, out, plen, ad, adlen, tag, br_chacha20_ct_run, 0);
    for (i = 0; i < 16; i++) diff |= (uint8_t)(tag[i] ^ ct[plen + i]);
    if (diff) {                              /* জাল — যা খোলা হয়েছিল মুছে ফেলা */
        dl_wipe(out, plen);
        return -1;
    }
    c->n++;
    return (int)plen;
}

/* ---------------- SymmetricState ---------------- */
static void mix_hash(noise_hs *hs, const uint8_t *d, size_t n)
{
    br_sha256_context c;
    br_sha256_init(&c);
    br_sha256_update(&c, hs->h, 32);
    br_sha256_update(&c, d, n);
    br_sha256_out(&c, hs->h);
}

static void mix_key(noise_hs *hs, const uint8_t *ikm, size_t n)
{
    uint8_t k[32];
    hkdf2(hs->ck, ikm, n, hs->ck, k);
    memcpy(hs->cs.k, k, 32);
    hs->cs.has_key = 1;
    hs->cs.n = 0;
    dl_wipe(k, sizeof(k));
}

static int encrypt_and_hash(noise_hs *hs, const uint8_t *p, size_t plen, uint8_t *out, size_t cap)
{
    int n = noise_encrypt(&hs->cs, hs->h, 32, p, plen, out, cap);
    if (n >= 0) mix_hash(hs, out, (size_t)n);
    return n;
}

static int decrypt_and_hash(noise_hs *hs, const uint8_t *c, size_t clen, uint8_t *out, size_t cap)
{
    uint8_t hprev[32];
    int n;
    memcpy(hprev, hs->h, 32);                /* ciphertext-ই hash-এ যায় (খোলার আগে মনে রাখা) */
    mix_hash(hs, c, clen);
    {
        uint8_t hnew[32];
        memcpy(hnew, hs->h, 32);
        memcpy(hs->h, hprev, 32);
        n = noise_decrypt(&hs->cs, hs->h, 32, c, clen, out, cap);
        memcpy(hs->h, hnew, 32);
    }
    return n;
}

static int dh_mix(noise_hs *hs, const uint8_t priv[32], const uint8_t pub[32])
{
    uint8_t z[32];
    if (dl_x25519(z, priv, pub) < 0) return -1;
    mix_key(hs, z, 32);
    dl_wipe(z, sizeof(z));
    return 0;
}

/* ---------------- HandshakeState (XX) ---------------- */
void noise_hs_init(noise_hs *hs, int initiator, const uint8_t s_priv[32], const uint8_t *prologue, size_t plen)
{
    memset(hs, 0, sizeof(*hs));
    hs->initiator = initiator;
    memcpy(hs->h, NOISE_PROTOCOL_NAME, 32);  /* নাম ঠিক ৩২ বাইট = HASHLEN, তাই প্যাড/হ্যাশ নয় */
    memcpy(hs->ck, hs->h, 32);
    mix_hash(hs, prologue, plen);
    memcpy(hs->s_priv, s_priv, 32);
    dl_x25519_pub(hs->s_pub, s_priv);
}

int noise_hs_done(const noise_hs *hs) { return hs->step >= 3; }

static int gen_e(noise_hs *hs)
{
    if (dl_random(hs->e_priv, 32) < 0) return -1;
    dl_x25519_pub(hs->e_pub, hs->e_priv);
    return 0;
}

int noise_hs_write(noise_hs *hs, const uint8_t *payload, size_t plen, uint8_t *out, size_t outcap)
{
    size_t o = 0;
    int n;
    int mine = hs->initiator ? (hs->step == 0 || hs->step == 2) : hs->step == 1;
    if (!mine || hs->step > 2) return -1;
    if (hs->step == 0) {                     /* -> e */
        if (outcap < 32 || gen_e(hs) < 0) return -1;
        memcpy(out, hs->e_pub, 32);
        mix_hash(hs, hs->e_pub, 32);
        o = 32;
    } else if (hs->step == 1) {              /* <- e, ee, s, es */
        if (outcap < 32 + 48 || gen_e(hs) < 0) return -1;
        memcpy(out, hs->e_pub, 32);
        mix_hash(hs, hs->e_pub, 32);
        o = 32;
        if (dh_mix(hs, hs->e_priv, hs->re) < 0) return -1;                 /* ee */
        n = encrypt_and_hash(hs, hs->s_pub, 32, out + o, outcap - o);       /* s */
        if (n < 0) return -1;
        o += (size_t)n;
        if (dh_mix(hs, hs->s_priv, hs->re) < 0) return -1;                 /* es (responder: s, re) */
    } else {                                 /* -> s, se */
        n = encrypt_and_hash(hs, hs->s_pub, 32, out, outcap);
        if (n < 0) return -1;
        o = (size_t)n;
        if (dh_mix(hs, hs->s_priv, hs->re) < 0) return -1;                 /* se (initiator: s, re) */
    }
    n = encrypt_and_hash(hs, payload, plen, out + o, outcap - o);
    if (n < 0) return -1;
    hs->step++;
    return (int)(o + (size_t)n);
}

int noise_hs_read(noise_hs *hs, const uint8_t *msg, size_t mlen, uint8_t *payload, size_t pcap)
{
    size_t o = 0;
    int n;
    int theirs = hs->initiator ? hs->step == 1 : (hs->step == 0 || hs->step == 2);
    if (!theirs || hs->step > 2 || mlen > NOISE_MAXMSG) return -1;
    if (hs->step == 0) {                     /* -> e */
        if (mlen < 32) return -1;
        memcpy(hs->re, msg, 32);
        hs->have_re = 1;
        mix_hash(hs, hs->re, 32);
        o = 32;
    } else if (hs->step == 1) {              /* <- e, ee, s, es */
        if (mlen < 32 + 48) return -1;
        memcpy(hs->re, msg, 32);
        hs->have_re = 1;
        mix_hash(hs, hs->re, 32);
        o = 32;
        if (dh_mix(hs, hs->e_priv, hs->re) < 0) return -1;                 /* ee */
        n = decrypt_and_hash(hs, msg + o, 48, hs->rs, 32);                  /* s */
        if (n != 32) return -1;
        hs->have_rs = 1;
        o += 48;
        if (dh_mix(hs, hs->e_priv, hs->rs) < 0) return -1;                 /* es (initiator: e, rs) */
    } else {                                 /* -> s, se */
        if (mlen < 48) return -1;
        n = decrypt_and_hash(hs, msg, 48, hs->rs, 32);
        if (n != 32) return -1;
        hs->have_rs = 1;
        o = 48;
        if (dh_mix(hs, hs->e_priv, hs->rs) < 0) return -1;                 /* se (responder: e, rs) */
    }
    n = decrypt_and_hash(hs, msg + o, mlen - o, payload, pcap);
    if (n < 0) return -1;
    hs->step++;
    return n;
}

void noise_hs_split(noise_hs *hs, noise_cipher *send, noise_cipher *recv)
{
    uint8_t k1[32], k2[32];
    hkdf2(hs->ck, NULL, 0, k1, k2);
    memset(send, 0, sizeof(*send));
    memset(recv, 0, sizeof(*recv));
    memcpy(hs->initiator ? send->k : recv->k, k1, 32);
    memcpy(hs->initiator ? recv->k : send->k, k2, 32);
    send->has_key = recv->has_key = 1;
    dl_wipe(k1, sizeof(k1));
    dl_wipe(k2, sizeof(k2));
}

void noise_hs_clear(noise_hs *hs)
{
    dl_wipe(hs, sizeof(*hs));
}

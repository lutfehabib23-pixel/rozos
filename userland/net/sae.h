/* rozOS — WPA3-Personal-এর গণিত (ধাপ ৩৭ন): SAE (Dragonfly, hunting-and-pecking, group 19 = NIST P-256),
 * HMAC-SHA256, 802.11-এর KDF-SHA256, AES-128-CMAC আর BIP (protected management frame-এর MIC)
 *
 * শুধু header (rozwifid.c #include করে)। বড় সংখ্যা আর elliptic curve-এর হিসাব Mbed TLS-এর (librozhttp-এ আগে
 * থেকেই আছে — HTTPS-এর জন্য); বাকিটা IEEE 802.11-2020 §12.4 (SAE), §12.7.1.7.2 (KDF), §12.5.4 (BIP) থেকে।
 * host-এ পরীক্ষা: IEEE 802.11-2020 Annex J.10-এর SAE ভেক্টর (hostapd-ও এটাই মেলায়) — commit, KCK, PMK, PMKID।
 * সতর্কতা: PWE খোঁজা সময়-সমান (constant-time) নয় — সবসময় ৪০ বার ঘোরে, কিন্তু bignum-এর হিসাব সময়-সমান নয়। */
#ifndef ROZOS_SAE_H
#define ROZOS_SAE_H
#include <stdint.h>
#include <string.h>
#include <sys/random.h>
#ifndef MBEDTLS_ALLOW_PRIVATE_ACCESS
#define MBEDTLS_ALLOW_PRIVATE_ACCESS              /* Mbed TLS 3: বিন্দুর X/Y আর group-এর P/N/B সরাসরি পড়তে */
#endif
#include "mbedtls/ecp.h"
#include "mbedtls/bignum.h"
#include "mbedtls/md.h"
#include "mbedtls/cipher.h"
#include "mbedtls/cmac.h"

struct sae {
    mbedtls_ecp_group grp;
    mbedtls_ecp_point pwe, elem, peer_elem;
    mbedtls_mpi rand, scalar, peer_scalar;
    uint8_t kck[32], pmk[32], pmkid[16];
    uint16_t send_confirm;
    int ready;                                   /* PWE আছে */
};

static int sae_rng(void *ctx, unsigned char *out, size_t len)
{
    (void)ctx;
    return getrandom(out, len, 0) == (ssize_t)len ? 0 : -1;
}

static void hmac_sha256_v(const uint8_t *key, size_t klen, int n, const uint8_t *const *v, const size_t *l, uint8_t out[32])
{
    mbedtls_md_context_t m;
    int i;
    mbedtls_md_init(&m);
    mbedtls_md_setup(&m, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    mbedtls_md_hmac_starts(&m, key, klen);
    for (i = 0; i < n; i++) mbedtls_md_hmac_update(&m, v[i], l[i]);
    mbedtls_md_hmac_finish(&m, out);
    mbedtls_md_free(&m);
}

static void hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen, uint8_t out[32])
{
    hmac_sha256_v(key, klen, 1, &msg, &mlen, out);
}

/* 802.11 KDF-Hash-Length (SHA-256): HMAC(K, i (LE16) || label || context || bits (LE16)), i = 1, 2 … */
static void kdf_sha256(const uint8_t *key, size_t klen, const char *label, const uint8_t *ctx, size_t clen,
                       uint8_t *out, size_t bits)
{
    uint8_t ib[2], lb[2] = { (uint8_t)bits, (uint8_t)(bits >> 8) }, h[32];
    size_t done = 0, want = (bits + 7) / 8;
    unsigned i;
    for (i = 1; done < want; i++) {
        const uint8_t *v[4] = { ib, (const uint8_t *)label, ctx, lb };
        size_t l[4] = { 2, strlen(label), clen, 2 };
        ib[0] = (uint8_t)i; ib[1] = (uint8_t)(i >> 8);
        hmac_sha256_v(key, klen, 4, v, l, h);
        memcpy(out + done, h, want - done < 32 ? want - done : 32);
        done += 32;
    }
}

/* AES-128-CMAC (RFC 4493) — WPA3-র EAPOL-Key MIC (AKM 8) আর BIP */
static int aes_cmac(const uint8_t key[16], const uint8_t *msg, size_t len, uint8_t out[16])
{
    return mbedtls_cipher_cmac(mbedtls_cipher_info_from_type(MBEDTLS_CIPHER_AES_128_ECB), key, 128, msg, len, out);
}

static void sae_free(struct sae *s)
{
    mbedtls_ecp_group_free(&s->grp);
    mbedtls_ecp_point_free(&s->pwe); mbedtls_ecp_point_free(&s->elem); mbedtls_ecp_point_free(&s->peer_elem);
    mbedtls_mpi_free(&s->rand); mbedtls_mpi_free(&s->scalar); mbedtls_mpi_free(&s->peer_scalar);
    memset(s, 0, sizeof *s);
}

static int sae_init(struct sae *s)
{
    memset(s, 0, sizeof *s);
    mbedtls_ecp_group_init(&s->grp);
    mbedtls_ecp_point_init(&s->pwe); mbedtls_ecp_point_init(&s->elem); mbedtls_ecp_point_init(&s->peer_elem);
    mbedtls_mpi_init(&s->rand); mbedtls_mpi_init(&s->scalar); mbedtls_mpi_init(&s->peer_scalar);
    return mbedtls_ecp_group_load(&s->grp, MBEDTLS_ECP_DP_SECP256R1);
}

/* y² = x³ − 3x + b (mod p) */
static int sae_y2(const mbedtls_ecp_group *g, const mbedtls_mpi *x, mbedtls_mpi *y2)
{
    mbedtls_mpi t;
    int r = 0;
    mbedtls_mpi_init(&t);
    r |= mbedtls_mpi_mul_mpi(&t, x, x);          r |= mbedtls_mpi_mod_mpi(&t, &t, &g->P);
    r |= mbedtls_mpi_mul_mpi(&t, &t, x);         r |= mbedtls_mpi_mod_mpi(&t, &t, &g->P);
    r |= mbedtls_mpi_copy(y2, x);                r |= mbedtls_mpi_mul_int(y2, y2, 3);
    r |= mbedtls_mpi_sub_mpi(&t, &t, y2);        r |= mbedtls_mpi_add_mpi(&t, &t, &g->B);
    r |= mbedtls_mpi_mod_mpi(y2, &t, &g->P);
    mbedtls_mpi_free(&t);
    return r;
}

/* hunting-and-pecking (§12.4.4.2.2): PWE খোঁজা। own/peer = দুই পক্ষের MAC */
static int sae_pwe(struct sae *s, const uint8_t own[6], const uint8_t peer[6], const char *pw, size_t pwlen)
{
    uint8_t key[12], pb[32], seed[32], val[32], save[32], cnt, buf[128];
    mbedtls_mpi x, y2, e, y, found_x, ex;                     /* ex = ঘাত (exp_mod-এ ফল আর ঘাত একই চলক হলে ভুল ফল) */
    int found = 0, r = 0;
    if (pwlen > sizeof buf - 1) return -1;
    if (memcmp(own, peer, 6) > 0) { memcpy(key, own, 6); memcpy(key + 6, peer, 6); }
    else { memcpy(key, peer, 6); memcpy(key + 6, own, 6); }
    mbedtls_mpi_init(&x); mbedtls_mpi_init(&y2); mbedtls_mpi_init(&e); mbedtls_mpi_init(&y); mbedtls_mpi_init(&found_x);
    mbedtls_mpi_init(&ex);
    mbedtls_mpi_write_binary(&s->grp.P, pb, 32);
    memcpy(buf, pw, pwlen);
    for (cnt = 1; cnt <= 40 || !found; cnt++) {
        if (cnt == 0) { r = -1; break; }                       /* ২৫৫ বারেও না পেলে (হওয়ার কথা নয়) */
        buf[pwlen] = cnt;
        hmac_sha256(key, 12, buf, pwlen + 1, seed);
        kdf_sha256(seed, 32, "SAE Hunting and Pecking", pb, 32, val, 256);
        mbedtls_mpi_read_binary(&x, val, 32);
        if (mbedtls_mpi_cmp_mpi(&x, &s->grp.P) >= 0) continue;
        r |= sae_y2(&s->grp, &x, &y2);
        /* Legendre: y2^((p-1)/2) = 1 হলে quadratic residue */
        r |= mbedtls_mpi_sub_int(&ex, &s->grp.P, 1); r |= mbedtls_mpi_shift_r(&ex, 1);
        r |= mbedtls_mpi_exp_mod(&e, &y2, &ex, &s->grp.P, NULL);
        if (mbedtls_mpi_cmp_int(&e, 1) == 0 && !found) { found = 1; r |= mbedtls_mpi_copy(&found_x, &x); memcpy(save, seed, 32); }
    }
    if (r || !found) goto out;
    /* y = y2^((p+1)/4) (P-256-এ p ≡ 3 mod 4); LSB(y) = LSB(pwd-seed) না হলে p − y */
    r |= sae_y2(&s->grp, &found_x, &y2);
    r |= mbedtls_mpi_add_int(&ex, &s->grp.P, 1); r |= mbedtls_mpi_shift_r(&ex, 2);
    r |= mbedtls_mpi_exp_mod(&y, &y2, &ex, &s->grp.P, NULL);
    if ((int)mbedtls_mpi_get_bit(&y, 0) != (save[31] & 1)) r |= mbedtls_mpi_sub_mpi(&y, &s->grp.P, &y);
    r |= mbedtls_mpi_copy(&s->pwe.X, &found_x);
    r |= mbedtls_mpi_copy(&s->pwe.Y, &y);
    r |= mbedtls_mpi_lset(&s->pwe.Z, 1);
    if (!r) s->ready = 1;
out:
    mbedtls_mpi_free(&x); mbedtls_mpi_free(&y2); mbedtls_mpi_free(&e); mbedtls_mpi_free(&y); mbedtls_mpi_free(&found_x);
    mbedtls_mpi_free(&ex);
    memset(seed, 0, sizeof seed); memset(save, 0, sizeof save); memset(buf, 0, sizeof buf);
    return r || !found ? -1 : 0;
}

/* commit: group (LE16 = 19) || scalar (32) || element x || y (64) = ৯৮ বাইট।
 * rand/mask NULL = এলোমেলো (পরীক্ষায় ভেক্টরের মান) */
static int sae_commit(struct sae *s, const uint8_t *rand32, const uint8_t *mask32, uint8_t out[98])
{
    mbedtls_mpi mask;
    int r = 0;
    if (!s->ready) return -1;
    mbedtls_mpi_init(&mask);
    for (;;) {
        if (rand32) r |= mbedtls_mpi_read_binary(&s->rand, rand32, 32);
        else r |= mbedtls_mpi_random(&s->rand, 2, &s->grp.N, sae_rng, NULL);
        if (mask32) r |= mbedtls_mpi_read_binary(&mask, mask32, 32);
        else r |= mbedtls_mpi_random(&mask, 2, &s->grp.N, sae_rng, NULL);
        r |= mbedtls_mpi_add_mpi(&s->scalar, &s->rand, &mask);
        r |= mbedtls_mpi_mod_mpi(&s->scalar, &s->scalar, &s->grp.N);
        if (r || mbedtls_mpi_cmp_int(&s->scalar, 1) > 0 || rand32) break;   /* scalar > 1 হতে হবে */
    }
    /* element = −(mask • PWE) */
    r |= mbedtls_ecp_mul(&s->grp, &s->elem, &mask, &s->pwe, sae_rng, NULL);
    r |= mbedtls_mpi_sub_mpi(&s->elem.Y, &s->grp.P, &s->elem.Y);
    mbedtls_mpi_free(&mask);
    if (r) return -1;
    out[0] = 19; out[1] = 0;
    mbedtls_mpi_write_binary(&s->scalar, out + 2, 32);
    mbedtls_mpi_write_binary(&s->elem.X, out + 34, 32);
    mbedtls_mpi_write_binary(&s->elem.Y, out + 66, 32);
    s->send_confirm = 0;
    return 0;
}

/* অন্য পক্ষের commit (group, scalar, element — body-র group-এর পরের অংশ নয়, পুরোটা) → K, KCK, PMK, PMKID।
 * ফেরত 0 = ঠিক, −1 = ভুল/অবৈধ (scalar সীমার বাইরে, element curve-এ নেই, নিজের commit ফেরত এসেছে …) */
static int sae_process_commit(struct sae *s, const uint8_t *b, size_t len)
{
    mbedtls_ecp_point t, k;
    mbedtls_mpi one, sum;
    uint8_t kx[32], zero[32], keyseed[32], val[32], keys[64];
    int r = 0;
    if (!s->ready || len < 98 || b[0] != 19 || b[1] != 0) return -1;
    mbedtls_ecp_point_init(&t); mbedtls_ecp_point_init(&k); mbedtls_mpi_init(&one); mbedtls_mpi_init(&sum);
    r |= mbedtls_mpi_read_binary(&s->peer_scalar, b + 2, 32);
    r |= mbedtls_mpi_read_binary(&s->peer_elem.X, b + 34, 32);
    r |= mbedtls_mpi_read_binary(&s->peer_elem.Y, b + 66, 32);
    r |= mbedtls_mpi_lset(&s->peer_elem.Z, 1);
    if (r || mbedtls_mpi_cmp_int(&s->peer_scalar, 1) <= 0 || mbedtls_mpi_cmp_mpi(&s->peer_scalar, &s->grp.N) >= 0 ||
        mbedtls_ecp_check_pubkey(&s->grp, &s->peer_elem) != 0) { r = -1; goto out; }
    if (mbedtls_mpi_cmp_mpi(&s->peer_scalar, &s->scalar) == 0 && mbedtls_ecp_point_cmp(&s->peer_elem, &s->elem) == 0) {
        r = -1;                                                   /* নিজের commit ফেরত (reflection) */
        goto out;
    }
    /* K = rand • (peer-scalar • PWE + PEER-ELEMENT) */
    r |= mbedtls_mpi_lset(&one, 1);
    r |= mbedtls_ecp_muladd(&s->grp, &t, &s->peer_scalar, &s->pwe, &one, &s->peer_elem);
    if (!r) r |= mbedtls_ecp_mul(&s->grp, &k, &s->rand, &t, sae_rng, NULL);
    if (r || mbedtls_ecp_is_zero(&k)) { r = -1; goto out; }
    mbedtls_mpi_write_binary(&k.X, kx, 32);
    memset(zero, 0, sizeof zero);
    hmac_sha256(zero, 32, kx, 32, keyseed);                      /* keyseed = H(<0>32, k) */
    r |= mbedtls_mpi_add_mpi(&sum, &s->scalar, &s->peer_scalar);
    r |= mbedtls_mpi_mod_mpi(&sum, &sum, &s->grp.N);
    r |= mbedtls_mpi_write_binary(&sum, val, 32);
    kdf_sha256(keyseed, 32, "SAE KCK and PMK", val, 32, keys, 512);
    memcpy(s->kck, keys, 32);
    memcpy(s->pmk, keys + 32, 32);
    memcpy(s->pmkid, val, 16);
out:
    memset(kx, 0, sizeof kx); memset(keyseed, 0, sizeof keyseed); memset(keys, 0, sizeof keys);
    mbedtls_ecp_point_free(&t); mbedtls_ecp_point_free(&k); mbedtls_mpi_free(&one); mbedtls_mpi_free(&sum);
    return r ? -1 : 0;
}

/* CN(KCK, send-confirm, scalar1, element1, scalar2, element2) */
static void sae_cn(const struct sae *s, uint16_t sc, const mbedtls_mpi *s1, const mbedtls_ecp_point *e1,
                   const mbedtls_mpi *s2, const mbedtls_ecp_point *e2, uint8_t out[32])
{
    uint8_t scb[2] = { (uint8_t)sc, (uint8_t)(sc >> 8) }, a[32], ex[64], b2[32], ex2[64];
    const uint8_t *v[5] = { scb, a, ex, b2, ex2 };
    size_t l[5] = { 2, 32, 64, 32, 64 };
    mbedtls_mpi_write_binary(s1, a, 32);
    mbedtls_mpi_write_binary(&e1->X, ex, 32); mbedtls_mpi_write_binary(&e1->Y, ex + 32, 32);
    mbedtls_mpi_write_binary(s2, b2, 32);
    mbedtls_mpi_write_binary(&e2->X, ex2, 32); mbedtls_mpi_write_binary(&e2->Y, ex2 + 32, 32);
    hmac_sha256_v(s->kck, 32, 5, v, l, out);
}

/* আমাদের confirm: send-confirm (LE16) || confirm (32) */
static void sae_confirm(struct sae *s, uint8_t out[34])
{
    if (s->send_confirm < 0xffff) s->send_confirm++;
    out[0] = (uint8_t)s->send_confirm; out[1] = (uint8_t)(s->send_confirm >> 8);
    sae_cn(s, s->send_confirm, &s->scalar, &s->elem, &s->peer_scalar, &s->peer_elem, out + 2);
}

/* অন্য পক্ষের confirm যাচাই: 0 = ঠিক */
static int sae_check_confirm(struct sae *s, const uint8_t *b, size_t len)
{
    uint8_t want[32];
    int i, d = 0;
    if (len < 34) return -1;
    sae_cn(s, (uint16_t)(b[0] | b[1] << 8), &s->peer_scalar, &s->peer_elem, &s->scalar, &s->elem, want);
    for (i = 0; i < 32; i++) d |= want[i] ^ b[2 + i];
    return d ? -1 : 0;
}

/* WPA3-র PTK (AKM 8): KDF-SHA256(PMK, "Pairwise key expansion", min(AA,SPA)||max||min(nonce)||max, 384) */
static void sae_ptk(const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6], const uint8_t an[32],
                    const uint8_t sn[32], uint8_t ptk[48])
{
    uint8_t d[76];
    int c = memcmp(aa, spa, 6) < 0;
    memcpy(d, c ? aa : spa, 6); memcpy(d + 6, c ? spa : aa, 6);
    c = memcmp(an, sn, 32) < 0;
    memcpy(d + 12, c ? an : sn, 32); memcpy(d + 44, c ? sn : an, 32);
    kdf_sha256(pmk, 32, "Pairwise key expansion", d, 76, ptk, 384);
    memset(d, 0, sizeof d);
}

/* BIP-CMAC-128 (§12.5.4): broadcast deauth/disassoc-এর MMIE যাচাই। f = পুরো ফ্রেম (হেডার ২৪ + body, শেষে MMIE ১৮);
 * ফেরত 0 = MIC ঠিক (ipn-এ ফ্রেমের IPN) */
static int bip_check(const uint8_t igtk[16], const uint8_t *f, int len, uint64_t *ipn)
{
    uint8_t buf[600], mic[16];
    int bl = len - 24, i, d = 0;
    const uint8_t *mm = f + len - 18;
    if (len < 24 + 18 || bl + 20 > (int)sizeof buf || mm[0] != 76 || mm[1] != 16) return -1;
    buf[0] = f[0]; buf[1] = (uint8_t)(f[1] & ~0x38);              /* retry, pwrmgt, moredata মোছা */
    memcpy(buf + 2, f + 4, 18);                                   /* A1 A2 A3 */
    memcpy(buf + 20, f + 24, (size_t)bl);
    memset(buf + 20 + bl - 8, 0, 8);                              /* MMIE-র MIC শূন্য করে */
    if (aes_cmac(igtk, buf, (size_t)(20 + bl), mic) != 0) return -1;
    for (i = 0; i < 8; i++) d |= mic[i] ^ mm[10 + i];
    *ipn = 0;
    for (i = 5; i >= 0; i--) *ipn = *ipn << 8 | mm[4 + i];
    return d ? -1 : 0;
}

#endif

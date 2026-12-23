/* rozOS — WPA2-Enterprise-এর EAP peer (ধাপ ৩৮র): PEAPv0 + EAP-MSCHAPv2 (প্রচলিত) আর EAP-TTLS + PAP
 *
 * শুধু header (rozwifid.c #include করে, ROZOS_HAVE_MBEDTLS-এ)। TLS Mbed TLS-এর (librozhttp-এ আগেই আছে)।
 * নিয়ম: RFC 3748 (EAP), RFC 5216 (EAP-TLS টুকরো/চাবি), draft-josefsson-pppext-eap-tls-eap-10 আর [MS-PEAP] (PEAPv0),
 * RFC 5281 (TTLS), RFC 2759 (MS-CHAPv2), RFC 2548/3079 নয় (MPPE লাগে না — চাবি TLS থেকে)।
 *
 * ব্যবহার: eap_setup() একবার (cfg), তারপর AP-র প্রতিটা EAP প্যাকেট eap_rx()-এ; উত্তর out-এ (0 বাইট = কিছু পাঠানো নয়)।
 *   ফেরত 0 = চলছে, 1 = EAP-Success (msk[64] তৈরি — PMK = msk[0..31]), −1 = ব্যর্থ (why-তে কারণ)।
 * সার্ভার কোন পদ্ধতি চায় সেটা মেনে চলে (PEAP বা TTLS); cfg.method দিয়ে একটা বাধ্য করা যায়।
 * সার্টিফিকেট: ca = "none" (যাচাই নয় — লগে সতর্কতা), "system" (/etc/ssl/certs.pem), বা PEM ফাইলের পথ;
 * domain দিলে (আর ca থাকলে) সার্ভারের নাম (CN/SAN) মিলতে হবে।
 * সতর্কতা: MS-CHAPv2-এর DES/MD4 পুরোনো; TLS সুড়ঙ্গ আর সার্টিফিকেট যাচাই-ই আসল সুরক্ষা। */
#ifndef ROZOS_EAP_H
#define ROZOS_EAP_H
#include <stdint.h>
#include <string.h>
#include <stdio.h>
#ifndef MBEDTLS_ALLOW_PRIVATE_ACCESS
#define MBEDTLS_ALLOW_PRIVATE_ACCESS
#endif
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/des.h"
#include "mbedtls/sha1.h"
#include "mbedtls/error.h"
#include "psa/crypto.h"

#define EAP_TLS_FRAG   1000                  /* একটা EAP-এ TLS-এর সর্বোচ্চ বাইট (EAPOL-এ ঢোকে) */
#define EAP_TLS_BUF    20000                 /* সার্ভারের সার্টিফিকেট-শৃঙ্খল ইত্যাদি */
#ifndef EAP_CA_FILE
#define EAP_CA_FILE    "/etc/ssl/certs.pem"
#endif

struct eap_cfg {
    char identity[128], password[128], anon[128], ca[160], domain[128];
    int method;                              /* 0 = সার্ভার যা চায় (PEAP/TTLS), 25 = শুধু PEAP, 21 = শুধু TTLS (ভেতরে PAP) */
};

struct eap {
    struct eap_cfg c;
    int method;                              /* চলছে: 25 PEAP, 21 TTLS */
    int tls_on, hs_done, p2_done, ok_auth, failed;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    mbedtls_x509_crt ca;
    uint8_t in[EAP_TLS_BUF], out[EAP_TLS_BUF];
    int in_len, in_pos, in_total, out_len, out_pos;
    uint8_t master[48], crand[32], srand[32];
    mbedtls_tls_prf_types prf;
    int have_keys;
    uint8_t auth_chal[16], peer_chal[16], nt_resp[24];
    uint8_t msk[64];
    char why[120];
    void (*log)(const char *fmt, ...);
};

/* ---------- MD4 (RFC 1320) — MS-CHAPv2-র NtPasswordHash ---------- */
#define EAP_ROL(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
static void eap_md4(const uint8_t *msg, size_t len, uint8_t out[16])
{
    uint32_t h[4] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476 };
    uint8_t blk[64];
    size_t i, nb = (len + 8) / 64 + 1;
    for (i = 0; i < nb; i++) {
        uint32_t x[16], a = h[0], b = h[1], c = h[2], d = h[3];
        size_t k, off = i * 64;
        int j;
        for (k = 0; k < 64; k++) {
            size_t p = off + k;
            blk[k] = p < len ? msg[p] : p == len ? 0x80 : 0;
        }
        if (i == nb - 1) {
            uint64_t bits = (uint64_t)len * 8;
            for (k = 0; k < 8; k++) blk[56 + k] = (uint8_t)(bits >> (8 * k));
        }
        for (j = 0; j < 16; j++) x[j] = (uint32_t)blk[4 * j] | (uint32_t)blk[4 * j + 1] << 8 | (uint32_t)blk[4 * j + 2] << 16 | (uint32_t)blk[4 * j + 3] << 24;
#define F1(x, y, z) (((x) & (y)) | (~(x) & (z)))
#define G1(x, y, z) (((x) & (y)) | ((x) & (z)) | ((y) & (z)))
#define H1(x, y, z) ((x) ^ (y) ^ (z))
        { static const int s1[4] = { 3, 7, 11, 19 }; for (j = 0; j < 16; j++) { uint32_t t = a + F1(b, c, d) + x[j]; t = EAP_ROL(t, s1[j % 4]); a = d; d = c; c = b; b = t; } }
        { static const int s2[4] = { 3, 5, 9, 13 }, o2[16] = { 0, 4, 8, 12, 1, 5, 9, 13, 2, 6, 10, 14, 3, 7, 11, 15 };
          for (j = 0; j < 16; j++) { uint32_t t = a + G1(b, c, d) + x[o2[j]] + 0x5a827999; t = EAP_ROL(t, s2[j % 4]); a = d; d = c; c = b; b = t; } }
        { static const int s3[4] = { 3, 9, 11, 15 }, o3[16] = { 0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15 };
          for (j = 0; j < 16; j++) { uint32_t t = a + H1(b, c, d) + x[o3[j]] + 0x6ed9eba1; t = EAP_ROL(t, s3[j % 4]); a = d; d = c; c = b; b = t; } }
#undef F1
#undef G1
#undef H1
        h[0] += a; h[1] += b; h[2] += c; h[3] += d;
    }
    for (i = 0; i < 4; i++) { out[4 * i] = (uint8_t)h[i]; out[4 * i + 1] = (uint8_t)(h[i] >> 8); out[4 * i + 2] = (uint8_t)(h[i] >> 16); out[4 * i + 3] = (uint8_t)(h[i] >> 24); }
    memset(blk, 0, sizeof blk);
}

/* ---------- MS-CHAPv2 (RFC 2759) ---------- */
static void eap_sha1(int n, const uint8_t *const *v, const size_t *l, uint8_t out[20])
{
    mbedtls_sha1_context s;
    int i;
    mbedtls_sha1_init(&s);
    mbedtls_sha1_starts(&s);
    for (i = 0; i < n; i++) mbedtls_sha1_update(&s, v[i], l[i]);
    mbedtls_sha1_finish(&s, out);
    mbedtls_sha1_free(&s);
}

static const char *eap_user_only(const char *u)          /* "DOMAIN\user" → "user" (challenge hash-এ) */
{
    const char *b = strrchr(u, '\\');
    return b ? b + 1 : u;
}

static void mschap_challenge_hash(const uint8_t peer[16], const uint8_t auth[16], const char *user, uint8_t out[8])
{
    uint8_t h[20];
    const uint8_t *v[3] = { peer, auth, (const uint8_t *)eap_user_only(user) };
    size_t l[3] = { 16, 16, strlen(eap_user_only(user)) };
    eap_sha1(3, v, l, h);
    memcpy(out, h, 8);
}

static int mschap_nt_hash(const char *pw, uint8_t out[16])        /* MD4(UTF-16LE(password)) — ASCII/UTF-8-এর BMP */
{
    uint8_t u[512];
    size_t n = 0;
    const unsigned char *p = (const unsigned char *)pw;
    while (*p && n + 2 <= sizeof u) {
        uint32_t c = *p++;
        if (c >= 0xC0 && c < 0xE0 && (*p & 0xC0) == 0x80) { c = (c & 0x1F) << 6 | (*p++ & 0x3F); }
        else if (c >= 0xE0 && c < 0xF0 && (p[0] & 0xC0) == 0x80 && (p[1] & 0xC0) == 0x80) { c = (c & 0x0F) << 12 | (uint32_t)(p[0] & 0x3F) << 6 | (p[1] & 0x3F); p += 2; }
        u[n++] = (uint8_t)c; u[n++] = (uint8_t)(c >> 8);
    }
    if (*p) return -1;
    eap_md4(u, n, out);
    memset(u, 0, sizeof u);
    return 0;
}

static void mschap_des(const uint8_t key7[7], const uint8_t in[8], uint8_t out[8])
{
    uint8_t k[8];
    mbedtls_des_context d;
    int i;
    k[0] = key7[0];
    k[1] = (uint8_t)(key7[0] << 7 | key7[1] >> 1);
    k[2] = (uint8_t)(key7[1] << 6 | key7[2] >> 2);
    k[3] = (uint8_t)(key7[2] << 5 | key7[3] >> 3);
    k[4] = (uint8_t)(key7[3] << 4 | key7[4] >> 4);
    k[5] = (uint8_t)(key7[4] << 3 | key7[5] >> 5);
    k[6] = (uint8_t)(key7[5] << 2 | key7[6] >> 6);
    k[7] = (uint8_t)(key7[6] << 1);
    for (i = 0; i < 8; i++) k[i] &= 0xFE;                 /* parity বিট DES উপেক্ষা করে */
    mbedtls_des_init(&d);
    mbedtls_des_setkey_enc(&d, k);
    mbedtls_des_crypt_ecb(&d, in, out);
    mbedtls_des_free(&d);
    memset(k, 0, sizeof k);
}

/* NT-Response (২৪ বাইট) */
static int mschap_nt_response(const uint8_t auth[16], const uint8_t peer[16], const char *user, const char *pw, uint8_t out[24])
{
    uint8_t ch[8], z[21];
    memset(z, 0, sizeof z);
    if (mschap_nt_hash(pw, z) < 0) return -1;
    mschap_challenge_hash(peer, auth, user, ch);
    mschap_des(z, ch, out);
    mschap_des(z + 7, ch, out + 8);
    mschap_des(z + 14, ch, out + 16);
    memset(z, 0, sizeof z);
    return 0;
}

/* সার্ভারের "S=<৪০ hex>" — আমাদের পাসওয়ার্ড জানে কিনা (পারস্পরিক যাচাই) */
static void mschap_auth_response(const char *pw, const uint8_t nt[24], const uint8_t peer[16], const uint8_t auth[16],
                                 const char *user, char out[43])
{
    static const uint8_t m1[39] = "Magic server to client signing constant";
    static const uint8_t m2[41] = "Pad to make it do more than one iteration";
    uint8_t ph[16], phh[16], d[20], ch[8];
    int i;
    mschap_nt_hash(pw, ph);
    eap_md4(ph, 16, phh);
    { const uint8_t *v[3] = { phh, nt, m1 }; size_t l[3] = { 16, 24, 39 }; eap_sha1(3, v, l, d); }
    mschap_challenge_hash(peer, auth, user, ch);
    { const uint8_t *v[3] = { d, ch, m2 }; size_t l[3] = { 20, 8, 41 }; eap_sha1(3, v, l, d); }
    out[0] = 'S'; out[1] = '=';
    for (i = 0; i < 20; i++) snprintf(out + 2 + 2 * i, 3, "%02X", d[i]);
    memset(ph, 0, sizeof ph); memset(phh, 0, sizeof phh);
}

/* ---------- TLS (Mbed TLS, স্মৃতির ভেতরে) ---------- */
static int eap_rng(void *ctx, unsigned char *out, size_t len)
{
    (void)ctx;
    return getrandom(out, len, 0) == (ssize_t)len ? 0 : -1;
}

static int eap_bio_send(void *ctx, const unsigned char *b, size_t n)
{
    struct eap *e = (struct eap *)ctx;
    if (e->out_len + (int)n > EAP_TLS_BUF) return MBEDTLS_ERR_SSL_ALLOC_FAILED;
    memcpy(e->out + e->out_len, b, n);
    e->out_len += (int)n;
    return (int)n;
}

static int eap_bio_recv(void *ctx, unsigned char *b, size_t n)
{
    struct eap *e = (struct eap *)ctx;
    int have = e->in_len - e->in_pos;
    if (have <= 0) return MBEDTLS_ERR_SSL_WANT_READ;
    if ((int)n > have) n = (size_t)have;
    memcpy(b, e->in + e->in_pos, n);
    e->in_pos += (int)n;
    return (int)n;
}

static void eap_keys_cb(void *p, mbedtls_ssl_key_export_type type, const unsigned char *secret, size_t slen,
                        const unsigned char cr[32], const unsigned char sr[32], mbedtls_tls_prf_types prf)
{
    struct eap *e = (struct eap *)p;
    if (type != MBEDTLS_SSL_KEY_EXPORT_TLS12_MASTER_SECRET || slen != 48) return;
    memcpy(e->master, secret, 48);
    memcpy(e->crand, cr, 32);
    memcpy(e->srand, sr, 32);
    e->prf = prf;
    e->have_keys = 1;
}

static void eap_tls_free(struct eap *e)
{
    if (!e->tls_on) return;
    mbedtls_ssl_free(&e->ssl);
    mbedtls_ssl_config_free(&e->conf);
    mbedtls_x509_crt_free(&e->ca);
    e->tls_on = 0;
}

static int eap_tls_start(struct eap *e)
{
    int r;
    eap_tls_free(e);
    if (psa_crypto_init() != PSA_SUCCESS) { snprintf(e->why, sizeof e->why, "crypto init failed"); return -1; }
    mbedtls_ssl_init(&e->ssl);
    mbedtls_ssl_config_init(&e->conf);
    mbedtls_x509_crt_init(&e->ca);
    e->tls_on = 1;
    e->in_len = e->in_pos = e->in_total = e->out_len = e->out_pos = 0;
    e->hs_done = e->p2_done = e->ok_auth = e->have_keys = 0;
    r = mbedtls_ssl_config_defaults(&e->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
    if (r) { snprintf(e->why, sizeof e->why, "TLS config -0x%04x", (unsigned)-r); return -1; }
    /* PEAP/TTLS-এর চাবি TLS 1.2-র নিয়মে (1.3-এ আলাদা আর অনেক সার্ভারে নেই) */
    mbedtls_ssl_conf_min_tls_version(&e->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&e->conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_rng(&e->conf, eap_rng, NULL);
    if (!e->c.ca[0] || !strcmp(e->c.ca, "none")) {
        mbedtls_ssl_conf_authmode(&e->conf, MBEDTLS_SSL_VERIFY_NONE);
        if (e->log) e->log("EAP: the server's certificate is NOT checked (ca=none) - only use this on a network you trust");
    } else {
        const char *path = !strcmp(e->c.ca, "system") ? EAP_CA_FILE : e->c.ca;
        r = mbedtls_x509_crt_parse_file(&e->ca, path);
        if (r < 0 || !e->ca.raw.len) { snprintf(e->why, sizeof e->why, "cannot read the CA certificate %s", path); return -1; }
        mbedtls_ssl_conf_ca_chain(&e->conf, &e->ca, NULL);
        mbedtls_ssl_conf_authmode(&e->conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    }
    r = mbedtls_ssl_setup(&e->ssl, &e->conf);
    if (r) { snprintf(e->why, sizeof e->why, "TLS setup -0x%04x", (unsigned)-r); return -1; }
    if (e->c.domain[0] && e->c.ca[0] && strcmp(e->c.ca, "none")) mbedtls_ssl_set_hostname(&e->ssl, e->c.domain);
    else mbedtls_ssl_set_hostname(&e->ssl, NULL);
    mbedtls_ssl_set_bio(&e->ssl, e, eap_bio_send, eap_bio_recv, NULL);
    mbedtls_ssl_set_export_keys_cb(&e->ssl, eap_keys_cb, e);
    return 0;
}

static void eap_setup(struct eap *e, const struct eap_cfg *c, void (*log)(const char *, ...))
{
    eap_tls_free(e);
    memset(e, 0, sizeof *e);
    e->c = *c;
    e->log = log;
}

static void eap_free(struct eap *e)
{
    eap_tls_free(e);
    memset(e, 0, sizeof *e);
}

/* ---------- উত্তর বানানো ---------- */
static int eap_hdr(uint8_t *o, int code, int id, int len) { o[0] = (uint8_t)code; o[1] = (uint8_t)id; o[2] = (uint8_t)(len >> 8); o[3] = (uint8_t)len; return 4; }

/* TLS-এর পরের টুকরো (বা খালি ACK) — EAP-Response/method */
static int eap_tls_out(struct eap *e, int id, uint8_t *out)
{
    int left = e->out_len - e->out_pos, n = left > EAP_TLS_FRAG ? EAP_TLS_FRAG : left, k = 6;
    uint8_t fl = 0;                                        /* PEAPv0 / TTLS v0: version বিট 0 */
    out[4] = (uint8_t)e->method;
    if (left > EAP_TLS_FRAG && e->out_pos == 0) {           /* প্রথম টুকরো: L (মোট মাপ) */
        fl |= 0x80;
        out[6] = (uint8_t)(e->out_len >> 24); out[7] = (uint8_t)(e->out_len >> 16); out[8] = (uint8_t)(e->out_len >> 8); out[9] = (uint8_t)e->out_len;
        k = 10;
    }
    if (left > n) fl |= 0x40;                              /* M: আরও আছে */
    out[5] = fl;
    if (n > 0) memcpy(out + k, e->out + e->out_pos, (size_t)n);
    e->out_pos += n;
    if (e->out_pos >= e->out_len) e->out_pos = e->out_len = 0;
    k += n;
    eap_hdr(out, 2, id, k);
    return k;
}

/* সুড়ঙ্গের ভেতরে পাঠানো */
static int eap_tunnel_write(struct eap *e, const uint8_t *b, int n)
{
    int r;
    while (n > 0) {
        r = mbedtls_ssl_write(&e->ssl, b, (size_t)n);
        if (r < 0) { snprintf(e->why, sizeof e->why, "TLS write -0x%04x", (unsigned)-r); return -1; }
        b += r; n -= r;
    }
    return 0;
}

/* ---------- TTLS: AVP (RFC 5281) ---------- */
static int ttls_avp(uint8_t *o, uint32_t code, const uint8_t *v, int vl)
{
    int l = 8 + vl, pad = (4 - (l & 3)) & 3, i;
    o[0] = (uint8_t)(code >> 24); o[1] = (uint8_t)(code >> 16); o[2] = (uint8_t)(code >> 8); o[3] = (uint8_t)code;
    o[4] = 0x40;                                           /* M (mandatory) */
    o[5] = (uint8_t)(l >> 16); o[6] = (uint8_t)(l >> 8); o[7] = (uint8_t)l;
    memcpy(o + 8, v, (size_t)vl);
    for (i = 0; i < pad; i++) o[l + i] = 0;
    return l + pad;
}

static int ttls_phase2(struct eap *e)
{
    uint8_t b[600], pw[260];
    int n = 0, pl = (int)strlen(e->c.password), padded = (pl + 15) / 16 * 16;
    if (!padded) padded = 16;
    if (padded > 256) { snprintf(e->why, sizeof e->why, "password too long"); return -1; }
    n += ttls_avp(b + n, 1, (const uint8_t *)e->c.identity, (int)strlen(e->c.identity));   /* User-Name */
    memset(pw, 0, sizeof pw);
    memcpy(pw, e->c.password, (size_t)pl);
    n += ttls_avp(b + n, 2, pw, padded);                                                    /* User-Password (PAP) */
    memset(pw, 0, sizeof pw);
    if (e->log) e->log("EAP-TTLS: tunnel up - sending the username and password inside (PAP)");
    e->p2_done = 1;
    n = eap_tunnel_write(e, b, n);
    memset(b, 0, sizeof b);
    return n;
}

/* ---------- PEAPv0-র ভেতরের EAP ---------- */
static int peap_inner(struct eap *e, int outer_id, const uint8_t *p, int n)
{
    uint8_t in[1200], r[300];
    int code, id, type, len, rl = 0, full = 0;
    if (n <= 0) return 0;
    if (n > (int)sizeof in - 4) return -1;
    /* PEAPv0: ভেতরের EAP-এ সাধারণত মাথা (code/id/len) থাকে না — শুধু Extensions (TLV)-এ পুরো */
    if (n >= 5 && (p[0] == 1 || p[0] == 3 || p[0] == 4) && (p[2] << 8 | p[3]) == n) { memcpy(in, p, (size_t)n); full = 1; }
    else { eap_hdr(in, 1, outer_id, n + 4); memcpy(in + 4, p, (size_t)n); n += 4; }
    code = in[0]; id = in[1]; len = in[2] << 8 | in[3];
    if (len > n) len = n;
    if (code == 3) { e->ok_auth = 1; return 0; }                   /* ভেতরের Success (কিছু সার্ভার) */
    if (code == 4) { snprintf(e->why, sizeof e->why, "the server refused the login (inner EAP failure)"); e->failed = 1; return -1; }
    if (code != 1 || len < 5) return 0;
    type = in[4];
    if (type == 1) {                                              /* Identity */
        int il = (int)strlen(e->c.identity);
        r[0] = 1; memcpy(r + 1, e->c.identity, (size_t)il); rl = 1 + il;
        if (e->log) e->log("PEAP: tunnel up - sending the username inside");
    } else if (type == 26 && len >= 6) {                          /* EAP-MSCHAPv2 */
        int op = in[5];
        if (op == 1 && len >= 5 + 5 + 16 && in[9] == 16) {        /* Challenge: op id ms-len(2) value-size(1)=16 challenge name */
            int msid = in[6], ul = (int)strlen(e->c.identity);
            memcpy(e->auth_chal, in + 10, 16);
            eap_rng(NULL, e->peer_chal, 16);
            if (mschap_nt_response(e->auth_chal, e->peer_chal, e->c.identity, e->c.password, e->nt_resp) < 0) {
                snprintf(e->why, sizeof e->why, "the password has characters MS-CHAPv2 cannot use"); return -1;
            }
            r[0] = 26; r[1] = 2; r[2] = (uint8_t)msid;
            r[3] = (uint8_t)((54 + ul) >> 8); r[4] = (uint8_t)(54 + ul);
            r[5] = 49;
            memcpy(r + 6, e->peer_chal, 16);
            memset(r + 22, 0, 8);
            memcpy(r + 30, e->nt_resp, 24);
            r[54] = 0;
            memcpy(r + 55, e->c.identity, (size_t)ul);
            rl = 55 + ul;
            if (e->log) e->log("MS-CHAPv2: answering the challenge");
        } else if (op == 3) {                                     /* Success: "S=<40 hex> M=..." */
            char want[43], got[43];
            int ml = len - 9;
            mschap_auth_response(e->c.password, e->nt_resp, e->peer_chal, e->auth_chal, e->c.identity, want);
            if (ml < 42) { snprintf(e->why, sizeof e->why, "MS-CHAPv2: short success message"); return -1; }
            memcpy(got, in + 9, 42); got[42] = 0;
            if (strncmp(got, want, 42)) {
                snprintf(e->why, sizeof e->why, "the server does not know our password (MS-CHAPv2 check failed) - a fake access point?");
                e->failed = 1;
                return -1;
            }
            r[0] = 26; r[1] = 3; rl = 2;
            e->ok_auth = 1;
            if (e->log) e->log("MS-CHAPv2: the server proved it knows the password - login accepted");
        } else if (op == 4) {                                     /* Failure: "E=691 R=0 ..." */
            char m[100];
            int ml = len - 9 < 99 ? len - 9 : 99;
            if (ml < 0) ml = 0;
            memcpy(m, in + 9, (size_t)ml); m[ml] = 0;
            snprintf(e->why, sizeof e->why, strstr(m, "E=691") ? "wrong username or password" :
                     strstr(m, "E=648") ? "the password has expired" : "the server refused the login (%.60s)", m);
            e->failed = 1;
            return -1;
        } else return 0;
    } else if (type == 33) {                                      /* Extensions: Result TLV */
        int i = 5, result = 0, binding = 0;
        while (i + 4 <= len) {
            int tt = (in[i] << 8 | in[i + 1]) & 0x3FFF, tl = in[i + 2] << 8 | in[i + 3];
            if (tt == 3 && tl >= 2 && i + 6 <= len) result = in[i + 4] << 8 | in[i + 5];
            if (tt == 12) binding = 1;
            i += 4 + tl;
        }
        if (binding && e->log) e->log("PEAP: the server sent crypto binding - not used here (it may refuse)");
        {
            uint8_t t[11];
            int ok = result == 1 && e->ok_auth;
            eap_hdr(t, 2, id, 11);
            t[4] = 33; t[5] = 0x80; t[6] = 0x03; t[7] = 0; t[8] = 2; t[9] = 0; t[10] = (uint8_t)(ok ? 1 : 2);
            if (eap_tunnel_write(e, t, 11) < 0) return -1;
            if (!ok) { snprintf(e->why, sizeof e->why, result == 2 ? "the server refused the login" : "login not finished"); e->failed = 1; return -1; }
            e->p2_done = 1;
            return 0;
        }
    } else {                                                      /* অন্য ভেতরের পদ্ধতি — Nak, MSCHAPv2 চাই */
        r[0] = 3; r[1] = 26; rl = 2;
        if (e->log) e->log("PEAP: the server wants inner method %d - asking for MS-CHAPv2", type);
    }
    (void)full;
    return rl ? eap_tunnel_write(e, r, rl) : 0;                  /* PEAPv0: উত্তরেও মাথা ছাড়া */
}

/* TLS আগানো (handshake বা সুড়ঙ্গের তথ্য) — আসা সব রেকর্ড খেয়ে */
static int eap_tls_step(struct eap *e, int outer_id)
{
    int r;
    if (!e->hs_done) {
        r = mbedtls_ssl_handshake(&e->ssl);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) return 0;
        if (r) {
            char m[80];
            if (r == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
                uint32_t f = mbedtls_ssl_get_verify_result(&e->ssl);
                snprintf(e->why, sizeof e->why, "the server's certificate is not trusted%s%s",
                         (f & MBEDTLS_X509_BADCERT_CN_MISMATCH) ? " (name does not match the domain)" : "",
                         (f & MBEDTLS_X509_BADCERT_EXPIRED) ? " (expired)" : "");
            } else {
                mbedtls_strerror(r, m, sizeof m);
                snprintf(e->why, sizeof e->why, "TLS: %.80s (-0x%04x)", m, (unsigned)-r);
            }
            return -1;
        }
        e->hs_done = 1;
        if (e->log) {
            const mbedtls_x509_crt *pc = mbedtls_ssl_get_peer_cert(&e->ssl);
            char sub[160] = "?";
            if (pc) mbedtls_x509_dn_gets(sub, sizeof sub, &pc->subject);
            e->log("EAP-%s: TLS up (%s) - server %s", e->method == 25 ? "PEAP" : "TTLS", mbedtls_ssl_get_ciphersuite(&e->ssl), sub);
        }
        if (e->method == 21) return ttls_phase2(e);
    }
    for (;;) {                                                    /* সুড়ঙ্গের ভেতরের তথ্য */
        uint8_t p[1200];
        r = mbedtls_ssl_read(&e->ssl, p, sizeof p);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE || r == 0) return 0;
        if (r < 0) { snprintf(e->why, sizeof e->why, "TLS read -0x%04x", (unsigned)-r); return -1; }
        if (e->method == 25) { if (peap_inner(e, outer_id, p, r) < 0) return -1; }
        /* TTLS + PAP: সার্ভার সুড়ঙ্গে কিছু পাঠালে (সাধারণত পাঠায় না) উপেক্ষা */
    }
}

static void eap_derive_msk(struct eap *e)
{
    uint8_t rnd[64];
    memcpy(rnd, e->crand, 32);
    memcpy(rnd + 32, e->srand, 32);
    mbedtls_ssl_tls_prf(e->prf, e->master, 48, e->method == 21 ? "ttls keying material" : "client EAP encryption",
                        rnd, 64, e->msk, 64);
}

/* AP-র একটা EAP প্যাকেট। out-এ উত্তর (*outlen = 0 হলে কিছু নয়) */
static int eap_rx(struct eap *e, const uint8_t *p, int n, uint8_t *out, int *outlen)
{
    int code, id, len, type;
    *outlen = 0;
    if (n < 4) return 0;
    code = p[0]; id = p[1]; len = p[2] << 8 | p[3];
    if (len < 4 || len > n) return 0;
    if (code == 3) {                                              /* Success */
        if (!e->have_keys || !(e->p2_done || e->ok_auth)) { snprintf(e->why, sizeof e->why, "EAP success too early - not accepted"); return -1; }
        eap_derive_msk(e);
        if (e->log) e->log("EAP: success - keys from the TLS tunnel");
        return 1;
    }
    if (code == 4) {                                              /* Failure */
        if (!e->why[0]) snprintf(e->why, sizeof e->why, e->hs_done ? "wrong username or password (the server said no)" :
                                                                       "the server refused us before the login");
        return -1;
    }
    if (code != 1 || len < 5) return 0;
    type = p[4];
    if (type == 1) {                                              /* Identity — বাইরে anonymous (থাকলে) */
        const char *idn = e->c.anon[0] ? e->c.anon : e->c.identity;
        int il = (int)strlen(idn);
        eap_hdr(out, 2, id, 5 + il);
        out[4] = 1;
        memcpy(out + 5, idn, (size_t)il);
        *outlen = 5 + il;
        if (e->log) e->log("EAP: identity \"%s\"", idn);
        return 0;
    }
    if (type == 2) { eap_hdr(out, 2, id, 5); out[4] = 2; *outlen = 5; return 0; }   /* Notification */
    if ((type == 25 || type == 21) && (!e->c.method || e->c.method == type) && len >= 6) {
        int fl = p[5], k = 6, dl;
        if (fl & 0x20) {                                          /* Start */
            e->method = type;
            if (e->log) e->log("EAP-%s: starting TLS", type == 25 ? "PEAP" : "TTLS");
            if (eap_tls_start(e) < 0) return -1;
            if (eap_tls_step(e, id) < 0) return -1;
            *outlen = eap_tls_out(e, id, out);
            return 0;
        }
        if (!e->tls_on || type != e->method) return 0;
        if (fl & 0x80) {                                          /* L: মোট মাপ */
            if (len < 10) return 0;
            e->in_total = p[6] << 24 | p[7] << 16 | p[8] << 8 | p[9];
            k = 10;
        }
        dl = len - k;
        if (dl == 0 && e->out_len > 0) { *outlen = eap_tls_out(e, id, out); return 0; }   /* আমাদের টুকরোর ACK */
        if (e->in_pos >= e->in_len) e->in_len = e->in_pos = 0;   /* আগেরটা খাওয়া শেষ — নতুন করে */
        if (e->in_len + dl > EAP_TLS_BUF) { snprintf(e->why, sizeof e->why, "the server sent too much TLS data"); return -1; }
        memcpy(e->in + e->in_len, p + k, (size_t)dl);
        e->in_len += dl;
        if (fl & 0x40) {                                          /* M: আরও আসছে — খালি ACK */
            eap_hdr(out, 2, id, 6); out[4] = (uint8_t)type; out[5] = 0; *outlen = 6;
            return 0;
        }
        if (eap_tls_step(e, id) < 0) return -1;
        *outlen = eap_tls_out(e, id, out);                        /* কিছু না থাকলে খালি ACK */
        return 0;
    }
    /* অন্য পদ্ধতি চাইছে — Legacy Nak: আমরা PEAP (বা বাধ্য করা পদ্ধতি) চাই */
    eap_hdr(out, 2, id, 6);
    out[4] = 3;
    out[5] = (uint8_t)(e->c.method ? e->c.method : 25);
    *outlen = 6;
    if (e->log) e->log("EAP: the server offered method %d - asking for %s", type, out[5] == 25 ? "PEAP" : "TTLS");
    return 0;
}

#endif

/* rozDroplet — Noise Protocol (rev 34) — শুধু Noise_XX_25519_ChaChaPoly_SHA256
 *
 * মান-নাম অনুযায়ী হুবহু (ফোন বা অন্য ভাষার Noise লাইব্রেরির সাথে মেলে); প্রিমিটিভ BearSSL থেকে:
 * X25519 (br_ec_c25519_i31), ChaCha20-Poly1305 (br_poly1305_ctmul_run, RFC 8439), SHA-256, HMAC।
 *
 * XX:  -> e
 *      <- e, ee, s, es
 *      -> s, se
 * তারপর split(): দুই দিকে আলাদা চাবি (initiator→responder = c1)। */
#ifndef ROZDL_NOISE_H
#define ROZDL_NOISE_H
#include <stddef.h>
#include <stdint.h>

#define NOISE_DHLEN 32
#define NOISE_HASHLEN 32
#define NOISE_TAGLEN 16
#define NOISE_MAXMSG 65535
#define NOISE_PROTOCOL_NAME "Noise_XX_25519_ChaChaPoly_SHA256"

typedef struct {
    uint8_t k[32];
    int has_key;
    uint64_t n;
} noise_cipher;

typedef struct {
    int initiator;
    int step;                       /* পরের বার্তা: 0, 1, 2; 3 = শেষ */
    uint8_t ck[NOISE_HASHLEN], h[NOISE_HASHLEN];
    noise_cipher cs;
    uint8_t s_priv[32], s_pub[32];  /* নিজের স্থায়ী চাবি */
    uint8_t e_priv[32], e_pub[32];  /* এই সংযোগের অস্থায়ী চাবি */
    uint8_t rs[32], re[32];         /* অপর পক্ষের */
    int have_rs, have_re;
} noise_hs;

/* ---- ছোট প্রিমিটিভ (বাকি কোডও ব্যবহার করে) ---- */
void dl_sha256(const void *data, size_t len, uint8_t out[32]);
int  dl_x25519(uint8_t out[32], const uint8_t priv[32], const uint8_t pub[32]);   /* 0 = ঠিক, -1 = শূন্য ফল */
void dl_x25519_pub(uint8_t pub[32], const uint8_t priv[32]);
int  dl_random(void *buf, size_t len);                                            /* getrandom */
void dl_wipe(void *p, size_t n);

/* ---- handshake ---- */
/* prologue: দুই পক্ষে একই হতে হবে ("rozDroplet/1") */
void noise_hs_init(noise_hs *hs, int initiator, const uint8_t s_priv[32], const uint8_t *prologue, size_t plen);
/* পরের handshake বার্তা লেখা (payload গোপন থাকে ২য়/৩য় বার্তায়); ফেরত = বার্তার মাপ, -1 = ভুল */
int  noise_hs_write(noise_hs *hs, const uint8_t *payload, size_t plen, uint8_t *out, size_t outcap);
/* অপরের handshake বার্তা পড়া; ফেরত = payload-এর মাপ, -1 = ভুল/জাল */
int  noise_hs_read(noise_hs *hs, const uint8_t *msg, size_t mlen, uint8_t *payload, size_t pcap);
int  noise_hs_done(const noise_hs *hs);
/* শেষে দুই দিকের cipher (send, recv) */
void noise_hs_split(noise_hs *hs, noise_cipher *send, noise_cipher *recv);
void noise_hs_clear(noise_hs *hs);

/* ---- পরিবহন ---- */
/* ফেরত = ciphertext মাপ (plain + 16), -1 = ভুল */
int noise_encrypt(noise_cipher *c, const uint8_t *ad, size_t adlen, const uint8_t *plain, size_t plen,
                  uint8_t *out, size_t outcap);
/* ফেরত = plaintext মাপ, -1 = জাল/ভুল */
int noise_decrypt(noise_cipher *c, const uint8_t *ad, size_t adlen, const uint8_t *ct, size_t clen,
                  uint8_t *out, size_t outcap);
#endif

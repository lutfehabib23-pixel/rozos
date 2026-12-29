/* rozOS — rozhttp: http/https ক্লায়েন্ট (rozhttp.h দেখুন)
 *
 * TLS: BearSSL-এর "full" client প্রোফাইল (TLS 1.0-1.2, ECDHE/RSA, AES-GCM/CBC,
 * ChaCha20-Poly1305)। বিশ্বস্ত CA-গুলো /etc/ssl/certs.pem (PEM) থেকে প্রথম https
 * সংযোগে একবার পড়া হয়। সার্টিফিকেটের মেয়াদ যাচাইয়ে time() — rozOS-এর ঘড়ি।
 * TLS-এর র‍্যান্ডম আসে /dev/urandom থেকে (কার্নেলের ChaCha20 CSPRNG)।
 *
 * ধাপ ২৯গ: Mbed TLS 3.6 থাকলে (ROZOS_HAVE_MBEDTLS) সেটাই — TLS 1.3 আর 1.2; BearSSL-এর পথ
 * (`make TLS=bearssl`) অপরিবর্তিত। rozhttp_request: যেকোনো method, শরীর, বাড়তি হেডার,
 * cookie jar (cookies.txt), gzip/deflate উত্তর খোলা (zlib); rozhttp_get আগের মতোই। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <ctype.h>
#include <errno.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <sys/time.h>
#include <time.h>
#include <fcntl.h>
#include <stdarg.h>
#include "rozhttp.h"

/* ধাপ ২৯গ: কোন TLS — Mbed TLS থাকলে সেটা (BearSSL-এর ফ্ল্যাগও থাকতে পারে, rozlock-এর জন্য) */
#if defined(ROZOS_HAVE_MBEDTLS)
#define ROZHTTP_MBED 1
#define ROZHTTP_BEAR 0
#elif defined(ROZOS_HAVE_BEARSSL)
#define ROZHTTP_MBED 0
#define ROZHTTP_BEAR 1
#else
#define ROZHTTP_MBED 0
#define ROZHTTP_BEAR 0
#endif

#if ROZHTTP_BEAR
#include <bearssl.h>
#endif
#if ROZHTTP_MBED
#include <mbedtls/ssl.h>
#include <mbedtls/entropy.h>
#include <mbedtls/ctr_drbg.h>
#include <mbedtls/x509_crt.h>
#include <mbedtls/error.h>
#include <mbedtls/version.h>
#include <psa/crypto.h>
#endif
#ifdef ROZOS_HAVE_ZLIB
#include <zlib.h>
#endif

#define CA_FILE    "/etc/ssl/certs.pem"
#define HDR_MAX    (32 * 1024)
/* ধাপ ১৯ছ বাগ-ফিক্স: হেডারের সাথে শরীরের যতটা আগেই এসেছে (HDR_MAX পর্যন্ত) সব শরীরের বাফারে
 * আঁটতে হবে — আগে বাফার ১৬ KiB ছিল, rozOS-এ এক read()-এ ২২ KiB এলে উপচে পাশের সংযোগ-তথ্য
 * (fd, tls) নষ্ট করত (বড় http ডাউনলোডে segfault বা আটকে যাওয়া) */
#define BODY_BUF   (HDR_MAX + 16384)

/* ---------- সংযোগ (সাধারণ TCP বা TLS) ---------- */

struct conn {
    int fd;
    int tls;
#if ROZHTTP_MBED
    mbedtls_ssl_context ssl;             /* ধাপ ২৯গ */
    int ssl_ready;
#endif
#if ROZHTTP_BEAR
    br_ssl_client_context sc;
    br_x509_minimal_context xc;
    br_sslio_context ioc;
    unsigned char iobuf[BR_SSL_BUFSIZE_BIDI];
#endif
};

#if ROZHTTP_BEAR

/* ---------- বিশ্বস্ত CA (trust anchor) ---------- */

static br_x509_trust_anchor *anchors;
static size_t n_anchors, cap_anchors;
static int anchors_loaded;

struct bytes {
    unsigned char *p;
    size_t len, cap;
};

static void bytes_append(void *ctx, const void *data, size_t len)
{
    struct bytes *b = (struct bytes *)ctx;
    if (b->len + len > b->cap) {
        size_t nc = (b->len + len) * 2 + 256;
        unsigned char *np = (unsigned char *)realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->len, data, len);
    b->len += len;
}

static unsigned char *dup_bytes(const unsigned char *p, size_t n)
{
    unsigned char *d = (unsigned char *)malloc(n ? n : 1);
    if (d) memcpy(d, p, n);
    return d;
}

/* একটা DER সার্টিফিকেট থেকে trust anchor (DN + পাবলিক কী) */
static void add_anchor(const unsigned char *der, size_t len)
{
    br_x509_decoder_context dc;
    struct bytes dn = { NULL, 0, 0 };
    br_x509_pkey *pk;
    br_x509_trust_anchor *ta;

    br_x509_decoder_init(&dc, bytes_append, &dn);
    br_x509_decoder_push(&dc, der, len);
    pk = br_x509_decoder_get_pkey(&dc);
    if (!pk || !dn.p) {
        free(dn.p);
        return;
    }
    if (n_anchors == cap_anchors) {
        size_t nc = cap_anchors ? cap_anchors * 2 : 64;
        br_x509_trust_anchor *na = (br_x509_trust_anchor *)realloc(anchors, nc * sizeof(*na));
        if (!na) { free(dn.p); return; }
        anchors = na;
        cap_anchors = nc;
    }
    ta = &anchors[n_anchors];
    memset(ta, 0, sizeof(*ta));
    ta->dn.data = dn.p;
    ta->dn.len = dn.len;
    ta->flags = br_x509_decoder_isCA(&dc) ? BR_X509_TA_CA : 0;
    ta->pkey.key_type = pk->key_type;
    if (pk->key_type == BR_KEYTYPE_RSA) {
        ta->pkey.key.rsa.n = dup_bytes(pk->key.rsa.n, pk->key.rsa.nlen);
        ta->pkey.key.rsa.nlen = pk->key.rsa.nlen;
        ta->pkey.key.rsa.e = dup_bytes(pk->key.rsa.e, pk->key.rsa.elen);
        ta->pkey.key.rsa.elen = pk->key.rsa.elen;
    } else if (pk->key_type == BR_KEYTYPE_EC) {
        ta->pkey.key.ec.curve = pk->key.ec.curve;
        ta->pkey.key.ec.q = dup_bytes(pk->key.ec.q, pk->key.ec.qlen);
        ta->pkey.key.ec.qlen = pk->key.ec.qlen;
    } else {
        free(dn.p);
        return;
    }
    n_anchors++;
}

static void load_anchors(void)
{
    FILE *f;
    br_pem_decoder_context pc;
    struct bytes der = { NULL, 0, 0 };
    unsigned char buf[4096];
    size_t n;
    int in_cert = 0;

    if (anchors_loaded) return;
    anchors_loaded = 1;
    f = fopen(CA_FILE, "r");
    if (!f) return;
    br_pem_decoder_init(&pc);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        unsigned char *p = buf;
        while (n > 0) {
            size_t used = br_pem_decoder_push(&pc, p, n);
            p += used;
            n -= used;
            switch (br_pem_decoder_event(&pc)) {
            case BR_PEM_BEGIN_OBJ:
                in_cert = !strcmp(br_pem_decoder_name(&pc), "CERTIFICATE") ||
                          !strcmp(br_pem_decoder_name(&pc), "X509 CERTIFICATE");
                der.len = 0;
                br_pem_decoder_setdest(&pc, in_cert ? bytes_append : NULL, in_cert ? &der : NULL);
                break;
            case BR_PEM_END_OBJ:
                if (in_cert && der.len) add_anchor(der.p, der.len);
                in_cert = 0;
                break;
            case BR_PEM_ERROR:
                in_cert = 0;
                br_pem_decoder_init(&pc);
                break;
            default:
                break;
            }
        }
    }
    free(der.p);
    fclose(f);
}

int rozhttp_trust_anchor_count(void)
{
    load_anchors();
    return (int)n_anchors;
}

int rozhttp_tls_available(void) { return 1; }

static const char *tls_error_name(int e)
{
    switch (e) {
    case BR_ERR_X509_EXPIRED:         return "certificate expired or not yet valid (is the clock right? try `date`)";
    case BR_ERR_X509_NOT_TRUSTED:     return "certificate not signed by a trusted CA (/etc/ssl/certs.pem)";
    case BR_ERR_X509_BAD_SERVER_NAME: return "certificate is for a different host name";
    case BR_ERR_BAD_VERSION:          return "server does not speak TLS 1.0-1.2";
    case BR_ERR_BAD_CIPHER_SUITE:     return "no common cipher suite";
    case BR_ERR_IO:                   return "connection closed during the handshake";
    case BR_ERR_X509_UNSUPPORTED:     return "unsupported certificate";
    case BR_ERR_X509_LIMIT_EXCEEDED:  return "certificate chain too long";
    }
    return NULL;
}

static int sock_read_cb(void *ctx, unsigned char *buf, size_t len)
{
    ssize_t n = read(*(int *)ctx, buf, len);
    return n > 0 ? (int)n : -1;
}

static int sock_write_cb(void *ctx, const unsigned char *buf, size_t len)
{
    ssize_t n = write(*(int *)ctx, buf, len);
    return n > 0 ? (int)n : -1;
}

#elif ROZHTTP_MBED

/* ---------- ধাপ ২৯গ: Mbed TLS 3.6 (TLS 1.3 + 1.2) ----------
 * এক কনফিগ সব সংযোগের জন্য: বিশ্বস্ত CA /etc/ssl/certs.pem (প্রথম https-এ একবার পড়া),
 * এলোমেলো সংখ্যা CTR-DRBG ← entropy ← getrandom() (ports/mbedtls/rozos-entropy.c)। */
static mbedtls_entropy_context m_ent;
static mbedtls_ctr_drbg_context m_drbg;
static mbedtls_x509_crt m_ca;
static mbedtls_ssl_config m_conf;
static int m_state;                  /* 0 = এখনো নয়, 1 = তৈরি, -1 = ব্যর্থ */
static int m_ncert;
static char m_err[160];

static int tls_global_init(void)
{
    const mbedtls_x509_crt *c;
    int r;
    if (m_state) return m_state > 0 ? 0 : -1;
    m_state = -1;
    if (psa_crypto_init() != PSA_SUCCESS) { snprintf(m_err, sizeof(m_err), "PSA crypto init failed"); return -1; }
    mbedtls_entropy_init(&m_ent);
    mbedtls_ctr_drbg_init(&m_drbg);
    mbedtls_x509_crt_init(&m_ca);
    mbedtls_ssl_config_init(&m_conf);
    r = mbedtls_ctr_drbg_seed(&m_drbg, mbedtls_entropy_func, &m_ent, (const unsigned char *)"rozhttp", 7);
    if (r) { snprintf(m_err, sizeof(m_err), "random generator: -0x%04x", (unsigned)-r); return -1; }
    r = mbedtls_x509_crt_parse_file(&m_ca, CA_FILE);   /* > 0 = কয়েকটা পড়া যায়নি — বাকিগুলো চলে */
    for (c = &m_ca; c && c->raw.len; c = c->next) m_ncert++;
    if (m_ncert == 0) {
        snprintf(m_err, sizeof(m_err), "no trusted certificates in %s (-0x%04x)", CA_FILE, r < 0 ? (unsigned)-r : 0u);
        return -1;
    }
    r = mbedtls_ssl_config_defaults(&m_conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM,
                                    MBEDTLS_SSL_PRESET_DEFAULT);
    if (r) { snprintf(m_err, sizeof(m_err), "TLS config: -0x%04x", (unsigned)-r); return -1; }
    mbedtls_ssl_conf_authmode(&m_conf, MBEDTLS_SSL_VERIFY_REQUIRED);
    mbedtls_ssl_conf_ca_chain(&m_conf, &m_ca, NULL);
    mbedtls_ssl_conf_rng(&m_conf, mbedtls_ctr_drbg_random, &m_drbg);
    mbedtls_ssl_conf_min_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_2);
    mbedtls_ssl_conf_max_tls_version(&m_conf, MBEDTLS_SSL_VERSION_TLS1_3);
    m_state = 1;
    return 0;
}

int rozhttp_trust_anchor_count(void)
{
    tls_global_init();
    return m_ncert;
}

int rozhttp_tls_available(void) { return 1; }

const char *rozhttp_tls_library(void) { return "Mbed TLS " MBEDTLS_VERSION_STRING " (TLS 1.3, 1.2)"; }

/* send/recv: সাধারণ সকেট — SO_RCVTIMEO (৩০ s) পেরোলে ত্রুটি */
static int m_send(void *ctx, const unsigned char *buf, size_t len)
{
    ssize_t n = write(*(int *)ctx, buf, len);
    return n >= 0 ? (int)n : -0x004E;            /* MBEDTLS_ERR_NET_SEND_FAILED */
}

static int m_recv(void *ctx, unsigned char *buf, size_t len)
{
    ssize_t n = read(*(int *)ctx, buf, len);
    if (n >= 0) return (int)n;                   /* 0 = সংযোগ বন্ধ */
    return errno == ECONNRESET ? -0x0050 : -0x004C;   /* CONN_RESET / RECV_FAILED */
}

static void m_strerror(int r, char *out, size_t size)
{
    char e[120];
    mbedtls_strerror(r, e, sizeof(e));
    snprintf(out, size, "%s (-0x%04x)", e, (unsigned)-r);
}

#else

int rozhttp_trust_anchor_count(void) { return 0; }
int rozhttp_tls_available(void) { return 0; }

#endif /* ROZHTTP_BEAR / ROZHTTP_MBED */

#if ROZHTTP_BEAR
const char *rozhttp_tls_library(void) { return "BearSSL 0.6 (TLS 1.2)"; }
#elif !ROZHTTP_MBED
const char *rozhttp_tls_library(void) { return "none"; }
#endif

static int conn_write(struct conn *c, const void *buf, size_t len)
{
#if ROZHTTP_MBED
    if (c->tls) {
        const unsigned char *p = (const unsigned char *)buf;
        while (len > 0) {
            int n = mbedtls_ssl_write(&c->ssl, p, len);
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
            if (n <= 0) return -1;
            p += n;
            len -= (size_t)n;
        }
        return 0;
    }
#endif
#if ROZHTTP_BEAR
    if (c->tls) {
        if (br_sslio_write_all(&c->ioc, buf, len) < 0) return -1;
        return br_sslio_flush(&c->ioc);
    }
#endif
    {
        const char *p = (const char *)buf;
        while (len > 0) {
            ssize_t n = write(c->fd, p, len);
            if (n <= 0) return -1;
            p += n;
            len -= (size_t)n;
        }
        return 0;
    }
}

/* > 0 বাইট, 0 = শেষ, < 0 = ত্রুটি */
static long conn_read(struct conn *c, void *buf, size_t len, char *err, size_t errlen)
{
#if ROZHTTP_MBED
    if (c->tls) {
        for (;;) {
            int n = mbedtls_ssl_read(&c->ssl, (unsigned char *)buf, len);
            if (n > 0) return n;
            if (n == 0 || n == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY) return 0;
            /* TLS 1.3: হাতমেলানোর পরে সার্ভারের session ticket — পড়া চালিয়ে যাওয়া */
            if (n == MBEDTLS_ERR_SSL_WANT_READ || n == MBEDTLS_ERR_SSL_WANT_WRITE ||
                n == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET)
                continue;
            if (n == -0x0050) return 0;          /* reset: close_notify ছাড়া বন্ধ — শেষ হিসেবে */
            {
                char e[200];
                m_strerror(n, e, sizeof(e));
                snprintf(err, errlen, "TLS error: %s", e);
            }
            return -1;
        }
    }
#endif
#if ROZHTTP_BEAR
    if (c->tls) {
        int n = br_sslio_read(&c->ioc, buf, len);
        if (n > 0) return n;
        {
            int e = br_ssl_engine_last_error(&c->sc.eng);
            /* close_notify ছাড়া সংযোগ বন্ধও অনেক সার্ভার করে — শেষ হিসেবে ধরা */
            if (e == BR_ERR_OK || e == BR_ERR_IO) return 0;
            snprintf(err, errlen, "TLS error %d: %s", e, tls_error_name(e) ? tls_error_name(e) : "see bearssl_ssl.h");
            return -1;
        }
    }
#endif
    {
        ssize_t n = read(c->fd, buf, len);
        if (n < 0) snprintf(err, errlen, "%s", strerror(errno));
        return n;
    }
}

static void conn_close(struct conn *c)
{
#if ROZHTTP_MBED
    if (c->ssl_ready) {
        if (c->tls) mbedtls_ssl_close_notify(&c->ssl);
        mbedtls_ssl_free(&c->ssl);
    }
#endif
#if ROZHTTP_BEAR
    if (c->tls) br_sslio_close(&c->ioc);
#endif
    if (c->fd >= 0) close(c->fd);
    free(c);
}

/* ---------- URL ---------- */

struct url {
    int https;
    char host[256];
    int port;
    char path[ROZHTTP_URL_MAX];
};

static int parse_url(const char *s, struct url *u, char *err, size_t errlen)
{
    const char *p, *hs;
    size_t hl;
    memset(u, 0, sizeof(*u));
    if (!strncmp(s, "https://", 8)) { u->https = 1; s += 8; u->port = 443; }
    else if (!strncmp(s, "http://", 7)) { s += 7; u->port = 80; }
    else { snprintf(err, errlen, "URL must start with http:// or https://"); return -1; }
    hs = s;
    if (*s == '[') {                             /* ধাপ ৩৭থ: IPv6 ঠিকানা — http://[2001:db8::1]:8080/ */
        const char *rb = strchr(s, ']');
        if (!rb) { snprintf(err, errlen, "bad IPv6 address in URL (missing ])"); return -1; }
        hs = s + 1;
        hl = (size_t)(rb - hs);
        p = rb + 1;
    } else {
        p = s + strcspn(s, ":/?#");
        hl = (size_t)(p - hs);
    }
    if (hl == 0 || hl >= sizeof(u->host)) { snprintf(err, errlen, "bad host name in URL"); return -1; }
    memcpy(u->host, hs, hl);
    u->host[hl] = '\0';
    if (*p == ':') {
        u->port = atoi(p + 1);
        p += 1 + strspn(p + 1, "0123456789");
    }
    if (*p == '/' || *p == '?') snprintf(u->path, sizeof(u->path), "%s%s", *p == '?' ? "/" : "", p);
    else strcpy(u->path, "/");
    u->path[strcspn(u->path, "#")] = '\0';
    return 0;
}

/* ধাপ ৩১ক: খোলা TCP সংযোগে TLS শুরু (open_conn আর STARTTLS দুটোই) — ব্যর্থ হলে c বন্ধ করে -1 */
static int conn_start_tls(struct conn *c, const char *host, int verbose, char *err, size_t errlen)
{
#if ROZHTTP_BEAR
    load_anchors();
    if (n_anchors == 0) {
        snprintf(err, errlen, "no trusted certificates in %s", CA_FILE);
        conn_close(c);
        return -1;
    }
    c->tls = 1;
    br_ssl_client_init_full(&c->sc, &c->xc, anchors, n_anchors);
    br_ssl_engine_set_buffer(&c->sc.eng, c->iobuf, sizeof(c->iobuf), 1);
    if (!br_ssl_client_reset(&c->sc, host, 0)) {
        snprintf(err, errlen, "TLS setup failed (error %d)", br_ssl_engine_last_error(&c->sc.eng));
        conn_close(c);
        return -1;
    }
    br_sslio_init(&c->ioc, &c->sc.eng, sock_read_cb, &c->fd, sock_write_cb, &c->fd);
#elif ROZHTTP_MBED
    int hr;
    if (tls_global_init() < 0) {
        snprintf(err, errlen, "%s", m_err);
        conn_close(c);
        return -1;
    }
    mbedtls_ssl_init(&c->ssl);
    c->ssl_ready = 1;
    if ((hr = mbedtls_ssl_setup(&c->ssl, &m_conf)) != 0 || (hr = mbedtls_ssl_set_hostname(&c->ssl, host)) != 0) {
        m_strerror(hr, err, errlen);
        conn_close(c);
        return -1;
    }
    mbedtls_ssl_set_bio(&c->ssl, &c->fd, m_send, m_recv, NULL);
    while ((hr = mbedtls_ssl_handshake(&c->ssl)) != 0) {
        char e[200];
        if (hr == MBEDTLS_ERR_SSL_WANT_READ || hr == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
        if (hr == MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            uint32_t fl = mbedtls_ssl_get_verify_result(&c->ssl);
            if (fl & MBEDTLS_X509_BADCERT_EXPIRED || fl & MBEDTLS_X509_BADCERT_FUTURE)
                snprintf(e, sizeof(e), "certificate expired or not yet valid (is the clock right? try `date`)");
            else if (fl & MBEDTLS_X509_BADCERT_CN_MISMATCH)
                snprintf(e, sizeof(e), "certificate is for a different host name");
            else if (fl & MBEDTLS_X509_BADCERT_NOT_TRUSTED)
                snprintf(e, sizeof(e), "certificate not signed by a trusted CA (%s)", CA_FILE);
            else
                mbedtls_x509_crt_verify_info(e, sizeof(e), "", fl);
        } else {
            m_strerror(hr, e, sizeof(e));
        }
        snprintf(err, errlen, "TLS handshake with %s failed: %s", host, e);
        conn_close(c);
        return -1;
    }
    c->tls = 1;
    if (verbose) fprintf(stderr, "%s, %s\n", mbedtls_ssl_get_version(&c->ssl), mbedtls_ssl_get_ciphersuite(&c->ssl));
#else
    snprintf(err, errlen, "https needs BearSSL (rebuild after ./toolchain/get-bearssl.sh)");
    conn_close(c);
    return -1;
#endif
    return 0;
}

static struct conn *open_conn(const struct url *u, const struct rozhttp_opts *o, char *err, size_t errlen)
{
    struct addrinfo hints, *ai;
    struct conn *c;
    char port[16];
    int r;

    memset(&hints, 0, sizeof(hints));
    /* ধাপ ৩৭থ: AF_UNSPEC — আগের মতো আগে IPv4; নামের শুধু IPv6 থাকলে বা [IPv6] ঠিকানায় IPv6। আগে: AF_INET */
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(port, sizeof(port), "%d", u->port);
    if ((r = getaddrinfo(u->host, port, &hints, &ai)) != 0) {
        snprintf(err, errlen, "%s: %s", u->host, gai_strerror(r));
        return NULL;
    }
    c = (struct conn *)calloc(1, sizeof(*c));
    if (!c) { freeaddrinfo(ai); snprintf(err, errlen, "out of memory"); return NULL; }
    c->fd = socket(ai->ai_family, SOCK_STREAM, 0);   /* ধাপ ৩৭থ: আগে socket(AF_INET, …) */
    if (o->verbose) {
        char ab[64];
        if (getnameinfo(ai->ai_addr, ai->ai_addrlen, ab, sizeof(ab), NULL, 0, NI_NUMERICHOST) != 0) strcpy(ab, "?");
        fprintf(stderr, "connecting to %s (%s) port %d%s ...\n", u->host, ab, u->port, u->https ? " (TLS)" : "");
    }
    if (c->fd < 0 || connect(c->fd, ai->ai_addr, ai->ai_addrlen) < 0) {
        snprintf(err, errlen, "connect to %s:%d: %s", u->host, u->port, strerror(errno));
        freeaddrinfo(ai);
        conn_close(c);
        return NULL;
    }
    freeaddrinfo(ai);
    {
        struct timeval tv;
        tv.tv_sec = 30;
        tv.tv_usec = 0;
        setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }
    if (u->https && conn_start_tls(c, u->host, o->verbose, err, errlen) < 0) return NULL;
    return c;
}

/* ---------- একটা অনুরোধ ---------- */

static void emit(int fd, const void *p, size_t n)
{
    const char *s = (const char *)p;
    while (fd >= 0 && n > 0) {
        ssize_t w = write(fd, s, n);
        if (w <= 0) return;
        s += w;
        n -= (size_t)w;
    }
}

/* ধাপ ২৫ক: অগ্রগতিতে গতি আর বাকি সময় — শরীরের প্রথম বাইট থেকে মাপা */
static long long progress_t0_ms;
static long long now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long long)tv.tv_sec * 1000 + tv.tv_usec / 1000;
}

static void body(const struct rozhttp_opts *o, int out_fd, struct rozhttp_result *r, const void *p, size_t n)
{
    if (!n) return;
    if (r->bytes == 0) progress_t0_ms = now_ms();
    emit(out_fd, p, n);
    if (o->on_data) o->on_data(o->on_data_ctx, p, n);
    r->bytes += (long)n;
    if (o->progress && (r->bytes >> 16) != ((r->bytes - (long)n) >> 16)) {
        long long ms = now_ms() - progress_t0_ms;
        long kbs = ms > 0 ? (long)((long long)r->bytes * 1000 / 1024 / ms) : 0;
        if (r->content_length > 0) {
            long left = kbs > 0 ? (r->content_length - r->bytes) / 1024 / kbs : -1;
            fprintf(stderr, "\r  %ld / %ld KiB  %ld%%  %ld KiB/s", r->bytes / 1024, r->content_length / 1024,
                    (long)((long long)r->bytes * 100 / r->content_length), kbs);
            if (left >= 0) fprintf(stderr, "  %ld:%02ld left ", left / 60, left % 60);
        } else {
            fprintf(stderr, "\r  %ld KiB  %ld KiB/s ", r->bytes / 1024, kbs);
        }
    }
}

/* হেডারে name-এর মান (case না দেখে); না থাকলে NULL — out-এ কপি */
static const char *header_value(const char *hdr, const char *name, char *out, size_t size)
{
    size_t nl = strlen(name);
    const char *p = strstr(hdr, "\r\n");
    while (p && p[2]) {
        p += 2;
        if (!strncasecmp(p, name, nl) && p[nl] == ':') {
            const char *v = p + nl + 1, *e;
            size_t len;
            while (*v == ' ' || *v == '\t') v++;
            e = strstr(v, "\r\n");
            len = e ? (size_t)(e - v) : strlen(v);
            if (len >= size) len = size - 1;
            memcpy(out, v, len);
            out[len] = '\0';
            return out;
        }
        p = strstr(p, "\r\n");
    }
    return NULL;
}

/* ---------- ধাপ ২৯গ: cookie jar ---------- */

static char *xstrdup(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (p) { memcpy(p, s, n); p[n] = '\0'; }
    return p;
}

static void str_lower(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

void rozhttp_jar_init(struct rozhttp_jar *jar) { memset(jar, 0, sizeof(*jar)); }

static void cookie_free(struct rozhttp_cookie *c)
{
    free(c->name); free(c->value); free(c->domain); free(c->path);
}

void rozhttp_jar_free(struct rozhttp_jar *jar)
{
    int i;
    for (i = 0; i < jar->n; i++) cookie_free(&jar->c[i]);
    free(jar->c);
    memset(jar, 0, sizeof(*jar));
}

static void jar_remove(struct rozhttp_jar *jar, int i)
{
    cookie_free(&jar->c[i]);
    jar->c[i] = jar->c[--jar->n];
}

/* বছর/মাস/দিন → ১৯৭০ থেকে দিন (proleptic Gregorian) */
static long long days_from_civil(long long y, int m, int d)
{
    long long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

/* "Wed, 21 Oct 2015 07:28:00 GMT" / "Wed, 21-Oct-15 07:28:00 GMT" / "Wed Oct 21 07:28:00 2015" → UNIX; ভুল হলে 0 */
static long long parse_http_date(const char *s)
{
    static const char *mon[12] = { "jan", "feb", "mar", "apr", "may", "jun", "jul", "aug", "sep", "oct", "nov", "dec" };
    int day = -1, month = -1, hh = -1, mm = 0, ss = 0, i;
    long long year = -1;
    while (*s) {
        char tok[32];
        size_t n = 0;
        while (*s && strchr(" ,-\t", *s)) s++;
        while (*s && !strchr(" ,-\t", *s) && n < sizeof(tok) - 1) tok[n++] = *s++;
        tok[n] = '\0';
        if (!n) break;
        if (strchr(tok, ':')) { sscanf(tok, "%d:%d:%d", &hh, &mm, &ss); continue; }
        if (isdigit((unsigned char)tok[0])) {
            long v = atol(tok);
            if (n <= 2 && day < 0) day = (int)v;
            else year = v;
            continue;
        }
        if (n >= 3) {
            char l[4];
            for (i = 0; i < 3; i++) l[i] = (char)tolower((unsigned char)tok[i]);
            l[3] = 0;
            for (i = 0; i < 12; i++) if (!strcmp(l, mon[i])) month = i + 1;
        }
    }
    if (year >= 0 && year < 70) year += 2000;
    else if (year >= 70 && year < 100) year += 1900;
    if (day < 1 || month < 1 || year < 1601 || hh < 0) return 0;
    return days_from_civil(year, month, day) * 86400 + hh * 3600 + mm * 60 + ss;
}

static int domain_match(const char *host, const struct rozhttp_cookie *c)
{
    size_t hl = strlen(host), dl = strlen(c->domain);
    if (!strcasecmp(host, c->domain)) return 1;
    if (c->host_only || hl <= dl) return 0;
    return host[hl - dl - 1] == '.' && !strcasecmp(host + hl - dl, c->domain);
}

static int path_match(const char *path, const char *cp)
{
    size_t n = strlen(cp);
    if (strncmp(path, cp, n)) return 0;
    return cp[n - 1] == '/' || path[n] == '\0' || path[n] == '/' || path[n] == '?';
}

static int jar_set_parts(struct rozhttp_jar *jar, const char *host, const char *reqpath, int https, const char *sc)
{
    struct rozhttp_cookie c;
    const char *p = sc, *semi, *eq;
    long long now = (long long)time(NULL), maxage = 0, exp = 0;
    int have_maxage = 0, i;
    char dom[256] = "", path[1024] = "";
    (void)https;
    memset(&c, 0, sizeof(c));
    while (*p == ' ') p++;
    semi = p + strcspn(p, ";");
    eq = memchr(p, '=', (size_t)(semi - p));
    if (!eq || eq == p) return -1;
    {
        const char *ne = eq, *vs = eq + 1, *ve = semi;
        while (ne > p && ne[-1] == ' ') ne--;
        while (vs < ve && *vs == ' ') vs++;
        while (ve > vs && ve[-1] == ' ') ve--;
        if (ve - vs >= 2 && *vs == '"' && ve[-1] == '"') { vs++; ve--; }
        c.name = xstrdup(p, (size_t)(ne - p));
        c.value = xstrdup(vs, (size_t)(ve - vs));
    }
    p = semi;
    while (*p == ';') {
        char key[32], val[1024];
        size_t kl = 0, vl = 0;
        p++;
        while (*p == ' ') p++;
        while (*p && *p != '=' && *p != ';' && kl < sizeof(key) - 1) key[kl++] = *p++;
        while (kl && key[kl - 1] == ' ') kl--;
        key[kl] = '\0';
        if (*p == '=') {
            p++;
            while (*p == ' ') p++;
            while (*p && *p != ';' && vl < sizeof(val) - 1) val[vl++] = *p++;
            while (vl && val[vl - 1] == ' ') vl--;
        }
        val[vl] = '\0';
        while (*p && *p != ';') p++;
        if (!strcasecmp(key, "domain")) snprintf(dom, sizeof(dom), "%s", val[0] == '.' ? val + 1 : val);
        else if (!strcasecmp(key, "path") && val[0] == '/') snprintf(path, sizeof(path), "%s", val);
        else if (!strcasecmp(key, "expires")) exp = parse_http_date(val);
        else if (!strcasecmp(key, "max-age")) { maxage = atoll(val); have_maxage = 1; }
        else if (!strcasecmp(key, "secure")) c.secure = 1;
    }
    if (dom[0]) {
        str_lower(dom);
        c.domain = xstrdup(dom, strlen(dom));
        c.host_only = 0;
        if (!c.domain || !domain_match(host, &c)) { cookie_free(&c); return -1; }   /* অন্য ডোমেইনের জন্য নয় */
    } else {
        c.domain = xstrdup(host, strlen(host));
        if (c.domain) str_lower(c.domain);
        c.host_only = 1;
    }
    if (!path[0]) {                                   /* ডিফল্ট: অনুরোধের পথের ফোল্ডার */
        size_t n = strcspn(reqpath, "?");
        const char *last;
        snprintf(path, sizeof(path), "%.*s", (int)n, reqpath);
        last = strrchr(path, '/');
        if (!last || last == path) strcpy(path, "/");
        else path[last - path] = '\0';
    }
    c.path = xstrdup(path, strlen(path));
    if (have_maxage) c.expires = maxage > 0 ? now + maxage : 1;
    else c.expires = exp;
    if (!c.name || !c.value || !c.domain || !c.path) { cookie_free(&c); return -1; }
    for (i = 0; i < jar->n; i++) {
        struct rozhttp_cookie *o = &jar->c[i];
        if (!strcmp(o->name, c.name) && !strcmp(o->domain, c.domain) && !strcmp(o->path, c.path)) {
            jar_remove(jar, i);
            break;
        }
    }
    if (c.expires && c.expires <= now) { cookie_free(&c); return 0; }   /* মুছে ফেলার নির্দেশ */
    if (jar->n >= 1000) { cookie_free(&c); return -1; }
    if (jar->n == jar->cap) {
        int nc = jar->cap ? jar->cap * 2 : 16;
        struct rozhttp_cookie *nb = (struct rozhttp_cookie *)realloc(jar->c, (size_t)nc * sizeof(*nb));
        if (!nb) { cookie_free(&c); return -1; }
        jar->c = nb;
        jar->cap = nc;
    }
    jar->c[jar->n++] = c;
    return 0;
}

struct url;
static int parse_url(const char *s, struct url *u, char *err, size_t errlen);

/* "a=1; b=2" — পাঠানোর মতো cookie (না থাকলে 0) */
static size_t jar_header(const struct rozhttp_jar *jar, const char *host, const char *path, int https,
                         char *out, size_t size)
{
    long long now = (long long)time(NULL);
    size_t len = 0;
    int i;
    out[0] = '\0';
    for (i = 0; jar && i < jar->n; i++) {
        const struct rozhttp_cookie *c = &jar->c[i];
        int w;
        if ((c->expires && c->expires <= now) || (c->secure && !https)) continue;
        if (!domain_match(host, c) || !path_match(path, c->path)) continue;
        w = snprintf(out + len, size - len, "%s%s=%s", len ? "; " : "", c->name, c->value);
        if (w < 0 || (size_t)w >= size - len) break;
        len += (size_t)w;
    }
    return len;
}

int rozhttp_jar_load(struct rozhttp_jar *jar, const char *path)
{
    FILE *f = fopen(path, "r");
    char line[4096];
    int n = 0;
    if (!f) return errno == ENOENT ? 0 : -1;
    while (fgets(line, sizeof(line), f)) {
        char *fld[7], *p = line;
        int k;
        struct rozhttp_cookie c;
        line[strcspn(line, "\r\n")] = '\0';
        if (!strncmp(p, "#HttpOnly_", 10)) p += 10;
        else if (p[0] == '#' || !p[0]) continue;
        for (k = 0; k < 7; k++) {
            fld[k] = p;
            p = strchr(p, '\t');
            if (!p) { k++; break; }
            *p++ = '\0';
        }
        if (k < 6) continue;
        if (k == 6) fld[6] = (char *)"";
        memset(&c, 0, sizeof(c));
        c.domain = xstrdup(fld[0][0] == '.' ? fld[0] + 1 : fld[0], strlen(fld[0][0] == '.' ? fld[0] + 1 : fld[0]));
        c.host_only = strcmp(fld[1], "TRUE") != 0;
        c.path = xstrdup(fld[2], strlen(fld[2]));
        c.secure = !strcmp(fld[3], "TRUE");
        c.expires = atoll(fld[4]);
        c.name = xstrdup(fld[5], strlen(fld[5]));
        c.value = xstrdup(fld[6], strlen(fld[6]));
        if (!c.domain || !c.path || !c.name || !c.value) { cookie_free(&c); continue; }
        str_lower(c.domain);
        if (jar->n == jar->cap) {
            int nc = jar->cap ? jar->cap * 2 : 16;
            struct rozhttp_cookie *nb = (struct rozhttp_cookie *)realloc(jar->c, (size_t)nc * sizeof(*nb));
            if (!nb) { cookie_free(&c); break; }
            jar->c = nb;
            jar->cap = nc;
        }
        jar->c[jar->n++] = c;
        n++;
    }
    fclose(f);
    return n;
}

int rozhttp_jar_save(const struct rozhttp_jar *jar, const char *path)
{
    FILE *f = fopen(path, "w");
    long long now = (long long)time(NULL);
    int i, bad;
    if (!f) return -1;
    fprintf(f, "# Netscape HTTP Cookie File\n# written by rozOS rozhttp - same format as curl/wget\n\n");
    for (i = 0; i < jar->n; i++) {
        const struct rozhttp_cookie *c = &jar->c[i];
        if (c->expires && c->expires <= now) continue;
        fprintf(f, "%s%s\t%s\t%s\t%s\t%lld\t%s\t%s\n", c->host_only ? "" : ".", c->domain,
                c->host_only ? "FALSE" : "TRUE", c->path, c->secure ? "TRUE" : "FALSE", c->expires, c->name, c->value);
    }
    bad = ferror(f);
    if (fclose(f) != 0) bad = 1;
    return bad ? -1 : 0;
}

/* ---------- ধাপ ২৯গ: gzip/deflate উত্তর খোলা (zlib) ---------- */
struct decoder {
    int on, done, err, raw_tried, any_out;
#ifdef ROZOS_HAVE_ZLIB
    z_stream z;
    unsigned char *out;
#endif
};

static void wire(const struct rozhttp_opts *o, int out_fd, struct rozhttp_result *r, struct decoder *d,
                 const void *p, size_t n)
{
    if (!d->on) { body(o, out_fd, r, p, n); return; }
#ifdef ROZOS_HAVE_ZLIB
    if (d->done || d->err || !n) return;
    d->z.next_in = (Bytef *)(uintptr_t)p;
    d->z.avail_in = (uInt)n;
    for (;;) {
        int zr;
        size_t got;
        d->z.next_out = d->out;
        d->z.avail_out = 65536;
        zr = inflate(&d->z, Z_NO_FLUSH);
        got = 65536 - d->z.avail_out;
        if (got) { d->any_out = 1; body(o, out_fd, r, d->out, got); }
        if (zr == Z_STREAM_END) { d->done = 1; return; }
        if (zr == Z_DATA_ERROR && !d->any_out && !d->raw_tried) {
            /* কিছু সার্ভার "deflate"-এ zlib মোড়ক ছাড়া কাঁচা deflate পাঠায় — আবার চেষ্টা */
            d->raw_tried = 1;
            inflateEnd(&d->z);
            memset(&d->z, 0, sizeof(d->z));
            if (inflateInit2(&d->z, -15) != Z_OK) { d->err = 1; return; }
            d->z.next_in = (Bytef *)(uintptr_t)p;
            d->z.avail_in = (uInt)n;
            continue;
        }
        if (zr != Z_OK && zr != Z_BUF_ERROR) { d->err = 1; return; }
        if (d->z.avail_in == 0 && d->z.avail_out != 0) return;
        if (zr == Z_BUF_ERROR && got == 0) return;
    }
#else
    (void)o; (void)out_fd; (void)r; (void)p; (void)n;
#endif
}

/* ---------- একটা অনুরোধ ---------- */

/* একটা অনুরোধ; ফেরত: 0 = শেষ, 1 = redirect (next_url-এ), -1 = ত্রুটি */
static int one_request(const struct url *u, const struct rozhttp_req *q, const char *method, int out_fd,
                       const struct rozhttp_opts *o, struct rozhttp_result *r, char *next_url)
{
    struct conn *c;
    char *hdr = (char *)malloc(HDR_MAX + 1), *buf = (char *)malloc(BODY_BUF), val[ROZHTTP_URL_MAX];
    char *rq = NULL;
    size_t hl = 0;
    long n, left = -1, blen = 0;
    int chunked = 0, ret = -1, bfd = -1, no_body = o->no_body || !strcmp(method, "HEAD");
    char *hend = NULL;
    struct decoder dec;

    memset(&dec, 0, sizeof(dec));
    if (!hdr || !buf) { snprintf(r->error, sizeof(r->error), "out of memory"); goto out_free; }
    if (q && !q->body && q->body_file) {
        bfd = open(q->body_file, O_RDONLY);
        if (bfd < 0) { snprintf(r->error, sizeof(r->error), "%s: %s", q->body_file, strerror(errno)); goto out_free; }
        blen = (long)lseek(bfd, 0, SEEK_END);
        lseek(bfd, 0, SEEK_SET);
    } else if (q && q->body) {
        blen = (long)q->body_len;
    }
    c = open_conn(u, o, r->error, sizeof(r->error));
    if (!c) goto out_free;
    r->tls = u->https;
    r->tls_version[0] = '\0';
#if ROZHTTP_MBED
    if (c->tls) snprintf(r->tls_version, sizeof(r->tls_version), "%s", mbedtls_ssl_get_version(&c->ssl));
#elif ROZHTTP_BEAR
    if (c->tls) snprintf(r->tls_version, sizeof(r->tls_version), "TLSv1.%d",
                         (br_ssl_engine_get_version(&c->sc.eng) & 0xFF) - 1);
#endif
    {
        size_t cap = strlen(u->path) + strlen(u->host) + 10240 + (q && q->headers ? strlen(q->headers) * 2 : 0);
        size_t len;
        rq = (char *)malloc(cap);
        if (!rq) { snprintf(r->error, sizeof(r->error), "out of memory"); goto out; }
        int v6 = strchr(u->host, ':') != NULL;   /* ধাপ ৩৭থ: IPv6 ঠিকানা Host-এ [ ] -এর ভেতরে */
        if ((u->https && u->port == 443) || (!u->https && u->port == 80)) {
            len = (size_t)snprintf(rq, cap, "%s %s HTTP/1.1\r\nHost: %s%s%s\r\n", method, u->path, v6 ? "[" : "",
                                   u->host, v6 ? "]" : "");
        } else {
            len = (size_t)snprintf(rq, cap, "%s %s HTTP/1.1\r\nHost: %s%s%s:%d\r\n", method, u->path, v6 ? "[" : "",
                                   u->host, v6 ? "]" : "", u->port);
        }
        len += (size_t)snprintf(rq + len, cap - len, "User-Agent: rozOS-rozhttp/1.0\r\nAccept: */*\r\n");
#ifdef ROZOS_HAVE_ZLIB
        if (q && q->compressed) len += (size_t)snprintf(rq + len, cap - len, "Accept-Encoding: gzip, deflate\r\n");
#endif
        if (q && q->jar) {
            char ck[8192];
            if (jar_header(q->jar, u->host, u->path, u->https, ck, sizeof(ck)))
                len += (size_t)snprintf(rq + len, cap - len, "Cookie: %s\r\n", ck);
        }
        if (q && (q->body || q->body_file)) {
            len += (size_t)snprintf(rq + len, cap - len, "Content-Type: %s\r\nContent-Length: %ld\r\n",
                                    q->content_type ? q->content_type : "application/x-www-form-urlencoded", blen);
        }
        if (q && q->headers) {                   /* প্রতিটা লাইন \r\n দিয়ে শেষ (\n দিলেও) */
            const char *h = q->headers;
            while (*h) {
                size_t l = strcspn(h, "\r\n");
                if (l) len += (size_t)snprintf(rq + len, cap - len, "%.*s\r\n", (int)l, h);
                h += l;
                while (*h == '\r' || *h == '\n') h++;
            }
        }
        len += (size_t)snprintf(rq + len, cap - len, "Connection: close\r\n\r\n");
        if (o->verbose && q && (q->body || q->body_file || strcmp(method, "GET")))
            fprintf(stderr, "%s %s (%ld bytes body)\n", method, u->path, blen);
        if (conn_write(c, rq, len) < 0) {
#if ROZHTTP_BEAR
            if (c->tls) {
                int e = br_ssl_engine_last_error(&c->sc.eng);
                snprintf(r->error, sizeof(r->error), "TLS handshake with %s failed: error %d (%s)", u->host, e,
                         tls_error_name(e) ? tls_error_name(e) : "see bearssl_ssl.h");
            } else
#endif
            snprintf(r->error, sizeof(r->error), "sending the request failed");
            goto out;
        }
        if (q && q->body && blen > 0 && conn_write(c, q->body, (size_t)blen) < 0) {
            snprintf(r->error, sizeof(r->error), "sending the body failed");
            goto out;
        }
        if (bfd >= 0) {                          /* ফাইল থেকে শরীর, টুকরো টুকরো */
            ssize_t k;
            while ((k = read(bfd, buf, 16384)) > 0) {
                if (conn_write(c, buf, (size_t)k) < 0) {
                    snprintf(r->error, sizeof(r->error), "sending the body failed");
                    goto out;
                }
            }
        }
    }

    /* হেডার: খালি লাইন (\r\n\r\n) পর্যন্ত */
    while (!(hend = (hl >= 4 ? strstr(hdr, "\r\n\r\n") : NULL))) {
        if (hl >= HDR_MAX) { snprintf(r->error, sizeof(r->error), "response headers too long"); goto out; }
        n = conn_read(c, hdr + hl, HDR_MAX - hl, r->error, sizeof(r->error));
        if (n < 0) goto out;
        if (n == 0) { snprintf(r->error, sizeof(r->error), "connection closed before the headers ended"); goto out; }
        hl += (size_t)n;
        hdr[hl] = '\0';
    }
    *hend = '\0';
    if (sscanf(hdr, "HTTP/%*d.%*d %d", &r->status) != 1) {
        snprintf(r->error, sizeof(r->error), "not an HTTP response");
        goto out;
    }
    emit(o->header_fd, hdr, strlen(hdr));
    emit(o->header_fd, "\r\n\r\n", 4);

    /* ধাপ ২৯গ: cookie — প্রতিটা Set-Cookie লাইন */
    if (q && q->jar) {
        const char *p = strstr(hdr, "\r\n");
        while (p && p[2]) {
            p += 2;
            if (!strncasecmp(p, "Set-Cookie:", 11)) {
                const char *e = strstr(p, "\r\n");
                size_t l = e ? (size_t)(e - p - 11) : strlen(p + 11);
                char *sc = xstrdup(p + 11, l);
                if (sc) { jar_set_parts(q->jar, u->host, u->path, u->https, sc); free(sc); }
            }
            p = strstr(p, "\r\n");
        }
    }

    r->content_length = -1;
    if (header_value(hdr, "Content-Length", val, sizeof(val))) {
        r->content_length = atol(val);
        left = r->content_length;
    }
    if (header_value(hdr, "Transfer-Encoding", val, sizeof(val)) && strstr(val, "chunked")) {
        chunked = 1;
        left = -1;
    }
    r->content_encoding[0] = '\0';
    r->decoded = 0;
    if (header_value(hdr, "Content-Encoding", val, sizeof(val))) {
        snprintf(r->content_encoding, sizeof(r->content_encoding), "%s", val);
#ifdef ROZOS_HAVE_ZLIB
        if (q && q->compressed && (strstr(val, "gzip") || strstr(val, "deflate"))) {
            dec.out = (unsigned char *)malloc(65536);
            if (dec.out && inflateInit2(&dec.z, 15 + 32) == Z_OK) {   /* gzip বা zlib — নিজে চেনে */
                dec.on = 1;
                r->decoded = 1;
                r->content_length = -1;          /* খোলা মাপ আগে জানা নেই (অগ্রগতিতে % নয়) */
            }
        }
#endif
    }
    if (!o->no_follow && r->status >= 300 && r->status < 400 && r->status != 304 &&
        header_value(hdr, "Location", val, sizeof(val))) {
        if (strlen(val) >= sizeof(val) - 1) {    /* ধাপ ৩৩ঠ: কেটে যাওয়া ঠিকানায় যাওয়া নয় */
            snprintf(r->error, sizeof(r->error), "redirect address too long (over %d characters)", (int)sizeof(val) - 1);
            goto out;
        }
        /* পরম, "//host/..." বা "/path" */
        if (!strncmp(val, "http://", 7) || !strncmp(val, "https://", 8)) {
            snprintf(next_url, ROZHTTP_URL_MAX, "%s", val);
        } else if (val[0] == '/' && val[1] == '/') {
            snprintf(next_url, ROZHTTP_URL_MAX, "%s:%s", u->https ? "https" : "http", val);
        } else {
            int v6 = strchr(u->host, ':') != NULL;   /* ধাপ ৩৭থ */
            char base[ROZHTTP_URL_MAX];
            size_t bl = 0;
            /* ধাপ ৪১জ: "page2" বা "?q" — এখনকার পথের সাপেক্ষে (আগে সাইটের গোড়া "/page2" ধরা হতো) */
            if (val[0] != '/') {
                const char *pp = u->path[0] ? u->path : "/";
                size_t ql = strcspn(pp, "?#");
                if (val[0] == '?') {
                    bl = ql;                     /* একই পথ, নতুন query */
                } else {
                    bl = ql;
                    while (bl > 0 && pp[bl - 1] != '/') bl--;   /* শেষ '/' পর্যন্ত */
                }
                if (bl >= sizeof(base)) bl = sizeof(base) - 1;
                memcpy(base, pp, bl);
            }
            base[bl] = '\0';
            if (val[0] != '/' && base[0] != '/') {              /* পথ খালি হলে গোড়া */
                memmove(base + 1, base, bl + 1 < sizeof(base) - 1 ? bl + 1 : sizeof(base) - 2);
                base[0] = '/';
            }
            snprintf(next_url, ROZHTTP_URL_MAX, "%s://%s%s%s:%d%s%s", u->https ? "https" : "http", v6 ? "[" : "",
                     u->host, v6 ? "]" : "", u->port, base, val);
        }
        ret = 1;
        goto out;
    }
    if (no_body) { ret = 0; goto out; }

    /* শরীর: হেডারের পরে আগেই যা এসে গেছে, তারপর বাকিটা */
    {
        char *rest = hend + 4;
        size_t have = hl - (size_t)(rest - hdr);
        memmove(buf, rest, have);
        if (!chunked) {
            for (;;) {
                if (left >= 0 && (long)have > left) have = (size_t)left;
                wire(o, out_fd, r, &dec, buf, have);
                if (left >= 0 && (left -= (long)have) <= 0) break;
                n = conn_read(c, buf, 16384, r->error, sizeof(r->error));
                if (n < 0) goto out;
                if (n == 0) {
                    if (left > 0) { snprintf(r->error, sizeof(r->error), "connection closed early (%ld bytes missing)", left); goto out; }
                    break;
                }
                have = (size_t)n;
            }
        } else {
            /* chunked: "<হেক্স আকার>\r\n<ডেটা>\r\n" ... "0\r\n\r\n" */
            size_t pos = 0;
            for (;;) {
                char *eol;
                unsigned long csize;
                while (!(eol = memchr(buf + pos, '\n', have - pos))) {
                    memmove(buf, buf + pos, have - pos);
                    have -= pos;
                    pos = 0;
                    if (have >= BODY_BUF - 384) { snprintf(r->error, sizeof(r->error), "bad chunk header"); goto out; }
                    n = conn_read(c, buf + have, BODY_BUF - have, r->error, sizeof(r->error));
                    if (n <= 0) { if (n == 0) snprintf(r->error, sizeof(r->error), "connection closed inside a chunk"); goto out; }
                    have += (size_t)n;
                }
                csize = strtoul(buf + pos, NULL, 16);
                pos = (size_t)(eol - buf) + 1;
                if (csize == 0) break;
                while (csize > 0) {
                    size_t take;
                    if (pos >= have) {
                        n = conn_read(c, buf, 16384, r->error, sizeof(r->error));
                        if (n <= 0) { if (n == 0) snprintf(r->error, sizeof(r->error), "connection closed inside a chunk"); goto out; }
                        have = (size_t)n;
                        pos = 0;
                    }
                    take = have - pos < csize ? have - pos : csize;
                    wire(o, out_fd, r, &dec, buf + pos, take);
                    pos += take;
                    csize -= take;
                }
                /* ডেটার পরের \r\n — পরের লুপের লাইন-খোঁজায় খালি লাইন হিসেবে পার হয় */
                while (pos < have && (buf[pos] == '\r' || buf[pos] == '\n')) pos++;
            }
        }
    }
    if (dec.on && dec.err) {
        snprintf(r->error, sizeof(r->error), "bad %s data from the server", r->content_encoding);
        goto out;
    }
    ret = 0;
out:
    conn_close(c);
out_free:
#ifdef ROZOS_HAVE_ZLIB
    if (dec.on) inflateEnd(&dec.z);
    free(dec.out);
#endif
    if (bfd >= 0) close(bfd);
    free(rq);
    free(hdr);
    free(buf);
    return ret;
}

int rozhttp_jar_set(struct rozhttp_jar *jar, const char *url, const char *set_cookie)
{
    struct url u;
    char e[64];
    if (parse_url(url, &u, e, sizeof(e)) < 0) return -1;
    return jar_set_parts(jar, u.host, u.path, u.https, set_cookie);
}

/* ধাপ ৪১জ: অন্য সাইটে redirect — ব্যবহারকারীর দেওয়া গোপন হেডার (Authorization, Proxy-Authorization, Cookie) বাদ।
 * আগে সেগুলোও নতুন সাইটে যেত (টোকেন ফাঁস)। ফেরত malloc করা নতুন তালিকা (বা NULL) */
static char *strip_secret_headers(const char *h)
{
    static const char *secret[] = { "authorization:", "proxy-authorization:", "cookie:" };
    char *out = (char *)malloc(strlen(h) + 1);
    size_t o = 0;
    if (!out) return NULL;
    while (*h) {
        size_t len = strcspn(h, "\n"), i, k;
        int drop = 0;
        const char *line = h;
        while (*line == ' ' || *line == '\t') line++;
        for (k = 0; k < sizeof(secret) / sizeof(secret[0]); k++) {
            size_t sl = strlen(secret[k]);
            for (i = 0; i < sl && line[i] && tolower((unsigned char)line[i]) == secret[k][i]; i++) { }
            if (i == sl) drop = 1;
        }
        if (h[len] == '\n') len++;
        if (!drop) { memcpy(out + o, h, len); o += len; }
        h += len;
    }
    out[o] = '\0';
    return out;
}

int rozhttp_request(const char *url, const struct rozhttp_req *req, int out_fd, const struct rozhttp_opts *opts,
                    struct rozhttp_result *r)
{
    char prev_host[256] = "";                    /* ধাপ ৪১জ */
    char *own_headers = NULL;
    struct rozhttp_opts o;
    struct rozhttp_req q;
    const char *method;
    char cur[ROZHTTP_URL_MAX], next[ROZHTTP_URL_MAX];
    int max;

    memset(r, 0, sizeof(*r));
    if (opts) o = *opts;
    else { memset(&o, 0, sizeof(o)); o.header_fd = -1; }
    if (req) q = *req;
    else memset(&q, 0, sizeof(q));
    method = q.method ? q.method : (q.body || q.body_file) ? "POST" : "GET";
    max = o.max_redirects > 0 ? o.max_redirects : 5;
    if (strlen(url) >= sizeof(cur)) {                /* ধাপ ৩৩ঠ */
        snprintf(r->error, sizeof(r->error), "address too long (%lu characters, the limit is %d)",
                 (unsigned long)strlen(url), (int)sizeof(cur) - 1);
        return -1;
    }
    snprintf(cur, sizeof(cur), "%s", url);
    for (;;) {
        struct url u;
        int st;
        if (parse_url(cur, &u, r->error, sizeof(r->error)) < 0) { free(own_headers); return -1; }
        if (prev_host[0] && strcasecmp(prev_host, u.host) && q.headers && !own_headers) {
            own_headers = strip_secret_headers(q.headers);   /* ধাপ ৪১জ: অন্য সাইট */
            q.headers = own_headers ? own_headers : NULL;
        }
        snprintf(prev_host, sizeof(prev_host), "%s", u.host);
        snprintf(r->final_url, sizeof(r->final_url), "%s", cur);
        r->bytes = 0;
        st = one_request(&u, req ? &q : NULL, method, out_fd, &o, r, next);
        if (st < 0) { free(own_headers); return -1; }
        if (st == 0) break;
        if (++r->redirects > max) {
            snprintf(r->error, sizeof(r->error), "too many redirects");
            free(own_headers);
            return -1;
        }
        /* 301/302/303-এর পরে (HEAD ছাড়া) GET, শরীর বাদ — ব্রাউজারের নিয়ম; 307/308 একই অনুরোধ */
        if ((r->status == 301 || r->status == 302 || r->status == 303) && strcmp(method, "HEAD")) {
            method = "GET";
            q.body = NULL;
            q.body_len = 0;
            q.body_file = NULL;
            q.content_type = NULL;
        }
        if (o.verbose) fprintf(stderr, "redirect %d -> %s\n", r->status, next);
        snprintf(cur, sizeof(cur), "%s", next);
    }
    free(own_headers);
    if (o.progress && r->bytes >= 65536) fprintf(stderr, "\n");
    if ((r->status < 200 || r->status >= 300) && !(o.no_follow && r->status >= 300 && r->status < 400)) {
        snprintf(r->error, sizeof(r->error), "server answered HTTP %d", r->status);
        return -1;
    }
    return 0;
}

int rozhttp_get(const char *url, int out_fd, const struct rozhttp_opts *opts, struct rozhttp_result *r)
{
    return rozhttp_request(url, NULL, out_fd, opts, r);
}

/* ---------- SHA-256 (FIPS 180-4) ---------- */

struct sha_state {
    unsigned int h[8];
    unsigned long long len;
    unsigned char buf[64];
    unsigned int used;
};

typedef char sha_size_check[(sizeof(struct sha_state) <= sizeof(struct rozhttp_sha256)) ? 1 : -1];

static const unsigned int K[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2
};

#define RR(x, n) (((x) >> (n)) | ((x) << (32 - (n))))

static void sha_block(struct sha_state *s, const unsigned char *p)
{
    unsigned int w[64], a, b, c, d, e, f, g, h, t1, t2;
    int i;
    for (i = 0; i < 16; i++) {
        w[i] = ((unsigned)p[4 * i] << 24) | ((unsigned)p[4 * i + 1] << 16) | ((unsigned)p[4 * i + 2] << 8) | p[4 * i + 3];
    }
    for (i = 16; i < 64; i++) {
        unsigned int s0 = RR(w[i - 15], 7) ^ RR(w[i - 15], 18) ^ (w[i - 15] >> 3);
        unsigned int s1 = RR(w[i - 2], 17) ^ RR(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    a = s->h[0]; b = s->h[1]; c = s->h[2]; d = s->h[3];
    e = s->h[4]; f = s->h[5]; g = s->h[6]; h = s->h[7];
    for (i = 0; i < 64; i++) {
        t1 = h + (RR(e, 6) ^ RR(e, 11) ^ RR(e, 25)) + ((e & f) ^ (~e & g)) + K[i] + w[i];
        t2 = (RR(a, 2) ^ RR(a, 13) ^ RR(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    s->h[0] += a; s->h[1] += b; s->h[2] += c; s->h[3] += d;
    s->h[4] += e; s->h[5] += f; s->h[6] += g; s->h[7] += h;
}

void rozhttp_sha256_init(struct rozhttp_sha256 *ctx)
{
    static const unsigned int init[8] = { 0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                          0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19 };
    struct sha_state *s = (struct sha_state *)(void *)ctx;
    memset(s, 0, sizeof(*s));
    memcpy(s->h, init, sizeof(init));
}

void rozhttp_sha256_update(struct rozhttp_sha256 *ctx, const void *data, size_t len)
{
    struct sha_state *s = (struct sha_state *)(void *)ctx;
    const unsigned char *p = (const unsigned char *)data;
    s->len += len;
    while (len > 0) {
        size_t take = 64 - s->used < len ? 64 - s->used : len;
        memcpy(s->buf + s->used, p, take);
        s->used += (unsigned)take;
        p += take;
        len -= take;
        if (s->used == 64) {
            sha_block(s, s->buf);
            s->used = 0;
        }
    }
}

void rozhttp_sha256_hex(struct rozhttp_sha256 *ctx, char out[65])
{
    struct sha_state *s = (struct sha_state *)(void *)ctx;
    unsigned long long bits = s->len * 8;
    unsigned char pad = 0x80, zero = 0, lenb[8];
    int i;
    rozhttp_sha256_update(ctx, &pad, 1);
    while (s->used != 56) rozhttp_sha256_update(ctx, &zero, 1);
    for (i = 0; i < 8; i++) lenb[i] = (unsigned char)(bits >> (56 - 8 * i));
    rozhttp_sha256_update(ctx, lenb, 8);
    for (i = 0; i < 32; i++) snprintf(out + 2 * i, 3, "%02x", (s->h[i / 4] >> (24 - 8 * (i % 4))) & 0xFF);
    out[64] = '\0';
}

/* ---------- ধাপ ৩১ক: সাধারণ TLS/TCP socket (IMAP, SMTP, POP3 ...) ----------
 * http-এর একই সংযোগ-কোড: একই বিশ্বস্ত CA, SNI, সার্টিফিকেটের নাম যাচাই, ৩০ s পড়ার সময়সীমা।
 * readline-এর জন্য নিজস্ব বাফার — read আর readline মিশিয়ে ডাকা যায়। */
struct rozhttp_sock {
    struct conn *c;
    size_t pos, len;
    unsigned char buf[16384];
};

rozhttp_sock *rozhttp_sock_open(const char *host, int port, int tls, char *err, size_t errlen)
{
    struct url u;
    struct rozhttp_opts o;
    rozhttp_sock *s;
    memset(&u, 0, sizeof(u));
    memset(&o, 0, sizeof(o));
    if (!host || strlen(host) >= sizeof(u.host)) { snprintf(err, errlen, "bad host name"); return NULL; }
    strcpy(u.host, host);
    u.port = port;
    u.https = tls ? 1 : 0;
    o.verbose = getenv("ROZHTTP_VERBOSE") != NULL;
    s = (rozhttp_sock *)calloc(1, sizeof(*s));
    if (!s) { snprintf(err, errlen, "out of memory"); return NULL; }
    s->c = open_conn(&u, &o, err, errlen);
    if (!s->c) { free(s); return NULL; }
    return s;
}

int rozhttp_sock_starttls(rozhttp_sock *s, const char *host, char *err, size_t errlen)
{
    if (s->c->tls) return 0;
    s->pos = s->len = 0;                     /* STARTTLS-এর আগের অপঠিত বাইট নিরাপদ নয় — ফেলে দেওয়া */
    if (conn_start_tls(s->c, host, getenv("ROZHTTP_VERBOSE") != NULL, err, errlen) < 0) {
        s->c = NULL;                         /* conn_start_tls নিজেই বন্ধ করেছে */
        return -1;
    }
    return 0;
}

int rozhttp_sock_write(rozhttp_sock *s, const void *buf, size_t len)
{
    if (!s || !s->c) return -1;
    return conn_write(s->c, buf, len);
}

int rozhttp_sock_printf(rozhttp_sock *s, const char *fmt, ...)
{
    char small[1024], *p = small;
    va_list ap;
    int n, r;
    va_start(ap, fmt);
    n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if ((size_t)n >= sizeof(small)) {
        p = (char *)malloc((size_t)n + 1);
        if (!p) return -1;
        va_start(ap, fmt);
        vsnprintf(p, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    r = rozhttp_sock_write(s, p, (size_t)n);
    if (p != small) free(p);
    return r;
}

long rozhttp_sock_read(rozhttp_sock *s, void *buf, size_t len, char *err, size_t errlen)
{
    if (!s || !s->c) { snprintf(err, errlen, "not connected"); return -1; }
    if (s->pos < s->len) {
        size_t n = s->len - s->pos;
        if (n > len) n = len;
        memcpy(buf, s->buf + s->pos, n);
        s->pos += n;
        return (long)n;
    }
    return conn_read(s->c, buf, len, err, errlen);
}

long rozhttp_sock_readline(rozhttp_sock *s, char *line, size_t size, char *err, size_t errlen)
{
    size_t n = 0;
    if (!s || !s->c) { snprintf(err, errlen, "not connected"); return -1; }
    if (size == 0) return -1;
    for (;;) {
        while (s->pos < s->len) {
            unsigned char ch = s->buf[s->pos++];
            if (n + 1 < size) line[n++] = (char)ch;
            if (ch == '\n') { line[n] = '\0'; return (long)n; }
        }
        {
            long r = conn_read(s->c, s->buf, sizeof(s->buf), err, errlen);
            if (r < 0) return -1;
            if (r == 0) {
                line[n] = '\0';
                if (n == 0) snprintf(err, errlen, "connection closed by the server");
                return n ? (long)n : -1;
            }
            s->pos = 0;
            s->len = (size_t)r;
        }
    }
}

const char *rozhttp_sock_tls_version(rozhttp_sock *s)
{
    static char v[16];
    v[0] = '\0';
    if (!s || !s->c || !s->c->tls) return v;
#if ROZHTTP_MBED
    snprintf(v, sizeof(v), "%s", mbedtls_ssl_get_version(&s->c->ssl));
#elif ROZHTTP_BEAR
    snprintf(v, sizeof(v), "TLSv1.%d", (br_ssl_engine_get_version(&s->c->sc.eng) & 0xFF) - 1);
#endif
    return v;
}

int rozhttp_sock_fd(rozhttp_sock *s) { return s && s->c ? s->c->fd : -1; }

int rozhttp_sock_pending(rozhttp_sock *s)
{
    if (!s || !s->c) return 0;
    if (s->pos < s->len) return 1;
#if ROZHTTP_MBED
    if (s->c->tls && mbedtls_ssl_get_bytes_avail(&s->c->ssl) > 0) return 1;
#endif
    return 0;
}

void rozhttp_sock_close(rozhttp_sock *s)
{
    if (!s) return;
    if (s->c) conn_close(s->c);
    free(s);
}

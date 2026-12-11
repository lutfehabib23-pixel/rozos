/* rozOS — rozhttp: ছোট http/https ক্লায়েন্ট লাইব্রেরি (ধাপ ১০)
 *
 * http-get আর rozpkg ব্যবহার করে; /usr/lib/librozhttp.a + /usr/include/rozhttp.h হিসেবে
 * অন্য প্রোগ্রামও পারে (tcc prog.c -lrozhttp -lbearssl)।
 *   - http:// ও https:// (ধাপ ২৯গ: Mbed TLS 3.6 — TLS 1.3 আর 1.2; না থাকলে BearSSL, TLS 1.2;
 *     সার্টিফিকেট /etc/ssl/certs.pem দিয়ে যাচাই)
 *   - HTTP/1.1 GET, redirect মানা (301/302/303/307/308), chunked ও Content-Length
 *   - ধাপ ২৯গ: rozhttp_request — POST/PUT/DELETE/HEAD, শরীর (মেমোরি/ফাইল), বাড়তি হেডার,
 *     cookie (rozhttp_jar, cookies.txt ফাইলে রাখা), gzip/deflate উত্তর খোলা */
#ifndef ROZHTTP_H
#define ROZHTTP_H

#include <stddef.h>

/* ধাপ ১৭গ: C++ থেকেও (g++) */
#ifdef __cplusplus
extern "C" {
#endif

#define ROZHTTP_URL_MAX 8192    /* ধাপ ৩৩ঠ: ২০৪৮ → ৮১৯২ (YouTube-এর ভিডিও-সার্ভারের ঠিকানা প্রায়ই ২০০০-এর বেশি) */

struct rozhttp_opts {
    int header_fd;                 /* হেডার কোথায় লিখবে (-1 = কোথাও না) */
    int no_body;                   /* 1 = শরীর পড়বে না (শুধু হেডার) */
    int max_redirects;             /* 0 হলে 5 */
    int no_follow;                 /* 1 = redirect অনুসরণ না করে সেই উত্তরটাই ফেরত */
    int progress;                  /* 1 = stderr-এ কত KiB এল দেখায় */
    int verbose;                   /* 1 = সংযোগের ধাপগুলো stderr-এ */
    /* প্রতিটি শরীরের টুকরো (ফাইলে লেখার পাশাপাশি) — যেমন SHA-256 হিসাবের জন্য */
    void (*on_data)(void *ctx, const void *data, size_t len);
    void *on_data_ctx;
};

struct rozhttp_result {
    int  status;                   /* শেষ উত্তরের HTTP status (200 ...) */
    long bytes;                    /* শরীরের কত বাইট এল */
    long content_length;           /* সার্ভার যা বলেছে (-1 = জানা নেই) */
    int  redirects;
    int  tls;                      /* শেষ সংযোগ https ছিল কিনা */
    char final_url[ROZHTTP_URL_MAX];
    char error[256];               /* ব্যর্থ হলে কারণ */
    /* ধাপ ২৯গ */
    char tls_version[16];          /* "TLSv1.3" / "TLSv1.2" ("" = http) */
    char content_encoding[16];     /* সার্ভার যা পাঠাল ("gzip" ...); "" = সাধারণ */
    int  decoded;                  /* 1 = gzip/deflate খুলে লেখা হয়েছে (bytes = খোলা অবস্থার মাপ) */
};

/* ---------- ধাপ ২৯গ: cookie ---------- */
struct rozhttp_cookie {
    char *name, *value, *domain, *path;
    long long expires;             /* UNIX সেকেন্ড; 0 = শুধু এই সেশন */
    int  secure;                   /* শুধু https-এ পাঠানো */
    int  host_only;                /* 1 = ঠিক এই host, 0 = সাব-ডোমেইনেও */
};
struct rozhttp_jar {
    struct rozhttp_cookie *c;
    int n, cap;
};
void rozhttp_jar_init(struct rozhttp_jar *jar);
void rozhttp_jar_free(struct rozhttp_jar *jar);
/* Netscape/curl-এর cookies.txt — load: কয়টা পড়া হলো (ফাইল না থাকলে 0), -1 ত্রুটি; save: 0 / -1 */
int  rozhttp_jar_load(struct rozhttp_jar *jar, const char *path);
int  rozhttp_jar_save(const struct rozhttp_jar *jar, const char *path);
/* একটা "Set-Cookie:" মান নিজে যোগ করা (url = যে পাতা থেকে এল); 0 = যোগ, -1 = বাতিল */
int  rozhttp_jar_set(struct rozhttp_jar *jar, const char *url, const char *set_cookie);

/* ---------- ধাপ ২৯গ: যেকোনো অনুরোধ ---------- */
struct rozhttp_req {
    const char *method;            /* NULL = GET (শরীর থাকলে POST); "POST" "PUT" "DELETE" "HEAD" ... */
    const void *body;              /* শরীর মেমোরি থেকে (body_len বাইট) */
    size_t body_len;
    const char *body_file;         /* বা ফাইল থেকে (body NULL হলে) */
    const char *content_type;      /* NULL + শরীর = application/x-www-form-urlencoded */
    const char *headers;           /* বাড়তি হেডার: "Name: value\r\n..." (NULL = নেই) */
    struct rozhttp_jar *jar;       /* cookie পাঠানো/নেওয়া (NULL = নয়) */
    int compressed;                /* 1 = gzip/deflate চাওয়া আর খুলে দেওয়া */
};
/* req NULL = rozhttp_get-এর মতো। 301/302/303-এ (HEAD ছাড়া) GET-এ বদলায়, শরীর বাদ; 307/308-এ একই */
int rozhttp_request(const char *url, const struct rozhttp_req *req, int out_fd, const struct rozhttp_opts *opts,
                    struct rozhttp_result *r);
/* TLS কোন লাইব্রেরি: "Mbed TLS 3.6.8 (TLS 1.3, 1.2)" / "BearSSL 0.6 (TLS 1.2)" / "none" */
const char *rozhttp_tls_library(void);

/* url আনা, শরীর out_fd-তে (-1 = শুধু on_data)। সফল (2xx) হলে 0, নইলে -1 (r->error) */
int rozhttp_get(const char *url, int out_fd, const struct rozhttp_opts *opts, struct rozhttp_result *r);

/* https আছে কিনা (BearSSL সহ বিল্ড), আর কয়টা বিশ্বস্ত CA লোড হলো (প্রথমবার ডাকলে লোড করে) */
int rozhttp_tls_available(void);
int rozhttp_trust_anchor_count(void);

/* ---------- ধাপ ৩১ক: সাধারণ TLS/TCP socket (মেইল, যেকোনো লাইন-ভিত্তিক প্রোটোকল) ----------
 * http-এর একই TLS (সার্টিফিকেট আর হোস্টের নাম যাচাই, TLS 1.3/1.2)। পড়ায় ৩০ s সময়সীমা।
 * env ROZHTTP_VERBOSE থাকলে সংযোগের ধাপ stderr-এ। */
typedef struct rozhttp_sock rozhttp_sock;
/* tls = 1: সরাসরি TLS (যেমন 993, 465); 0: সাধারণ TCP (পরে starttls)। ব্যর্থ = NULL (err-এ কারণ) */
rozhttp_sock *rozhttp_sock_open(const char *host, int port, int tls, char *err, size_t errlen);
/* সাধারণ সংযোগে TLS শুরু (SMTP 587 / IMAP 143-এর STARTTLS-এর পরে)। ব্যর্থ হলে -1, তখন শুধু close চলে */
int  rozhttp_sock_starttls(rozhttp_sock *s, const char *host, char *err, size_t errlen);
int  rozhttp_sock_write(rozhttp_sock *s, const void *buf, size_t len);   /* পুরোটা লিখে 0, নইলে -1 */
int  rozhttp_sock_printf(rozhttp_sock *s, const char *fmt, ...);        /* 0 / -1 */
/* > 0 বাইট, 0 = সংযোগ শেষ, < 0 = ত্রুটি */
long rozhttp_sock_read(rozhttp_sock *s, void *buf, size_t len, char *err, size_t errlen);
/* '\n' পর্যন্ত এক লাইন (সহ; লম্বা হলে বাকিটা বাদ) — দৈর্ঘ্য, -1 = ত্রুটি/সংযোগ শেষ */
long rozhttp_sock_readline(rozhttp_sock *s, char *line, size_t size, char *err, size_t errlen);
const char *rozhttp_sock_tls_version(rozhttp_sock *s);   /* "TLSv1.3" / "TLSv1.2" / "" */
int  rozhttp_sock_fd(rozhttp_sock *s);                    /* poll()-এর জন্য */
int  rozhttp_sock_pending(rozhttp_sock *s);               /* 1 = poll ছাড়াই পড়ার মতো বাইট বাফারে আছে */
void rozhttp_sock_close(rozhttp_sock *s);

/* SHA-256 (rozpkg-এর যাচাই) — BearSSL না থাকলে নিজস্ব ছোট বাস্তবায়ন */
struct rozhttp_sha256 { unsigned char opaque[128]; };
void rozhttp_sha256_init(struct rozhttp_sha256 *s);
void rozhttp_sha256_update(struct rozhttp_sha256 *s, const void *data, size_t len);
void rozhttp_sha256_hex(struct rozhttp_sha256 *s, char out[65]);

#ifdef __cplusplus
}
#endif
#endif

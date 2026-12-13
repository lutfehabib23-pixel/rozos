/* rozmail — মেইলের মূল অংশ (ধাপ ৩১ক) — mailcore.h দেখো
 *
 * IMAP4rev1 (RFC 3501): LOGIN, LIST, SELECT, FETCH, UID STORE/MOVE/SEARCH, STATUS।
 * SMTP (RFC 5321) + AUTH PLAIN (RFC 4616), STARTTLS। বার্তা RFC 5322 + MIME (RFC 2045-2047, 2231)।
 * পাসওয়ার্ড ফাইলে ChaCha20-Poly1305 (BearSSL) দিয়ে, চাবি এই যন্ত্রের ~/.config/rozmail/.key। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <time.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <bearssl.h>
#include "mailcore.h"

/* ====================================================================== */
/*  বাফার                                                                  */
/* ====================================================================== */
void mb_add(struct mbuf *b, const void *data, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t nc = (b->n + n + 1) * 2 + 256;
        char *np = (char *)realloc(b->p, nc);
        if (!np) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, data, n);
    b->n += n;
    b->p[b->n] = '\0';
}

void mb_str(struct mbuf *b, const char *s) { mb_add(b, s, strlen(s)); }

void mb_printf(struct mbuf *b, const char *fmt, ...)
{
    char small[512], *p = small;
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof(small)) {
        p = (char *)malloc((size_t)n + 1);
        if (!p) return;
        va_start(ap, fmt);
        vsnprintf(p, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    mb_add(b, p, (size_t)n);
    if (p != small) free(p);
}

void mb_free(struct mbuf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

char *mb_take(struct mbuf *b)
{
    char *p = b->p;
    if (!p) { p = (char *)malloc(1); if (p) *p = '\0'; }
    b->p = NULL;
    b->n = b->cap = 0;
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *d = (char *)malloc(n + 1);
    if (!d) return NULL;
    memcpy(d, s, n);
    d[n] = '\0';
    return d;
}

static int ci_ncmp(const char *a, const char *b, size_t n)
{
    size_t i;
    for (i = 0; i < n; i++) {
        int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
        if (x != y) return x - y;
        if (!x) return 0;
    }
    return 0;
}

static const char *ci_find(const char *h, size_t n, const char *needle)
{
    size_t k = strlen(needle), i;
    if (k == 0 || n < k) return NULL;
    for (i = 0; i + k <= n; i++)
        if (!ci_ncmp(h + i, needle, k)) return h + i;
    return NULL;
}

static void rand_bytes(void *p, size_t n)
{
    unsigned char *b = (unsigned char *)p;
    while (n > 0) {
        ssize_t r = getrandom(b, n, 0);
        if (r <= 0) {
            size_t i;
            for (i = 0; i < n; i++) b[i] = (unsigned char)(rand() ^ (int)time(NULL));
            return;
        }
        b += r;
        n -= (size_t)r;
    }
}

/* ====================================================================== */
/*  Base64, quoted-printable, charset, RFC 2047                            */
/* ====================================================================== */
static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

void mc_base64_enc(struct mbuf *out, const void *data, size_t n, int wrap76)
{
    const unsigned char *s = (const unsigned char *)data;
    char q[4];
    size_t i;
    int col = 0;
    for (i = 0; i < n; i += 3) {
        unsigned v = (unsigned)s[i] << 16;
        if (i + 1 < n) v |= (unsigned)s[i + 1] << 8;
        if (i + 2 < n) v |= s[i + 2];
        q[0] = B64[(v >> 18) & 63];
        q[1] = B64[(v >> 12) & 63];
        q[2] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        q[3] = i + 2 < n ? B64[v & 63] : '=';
        mb_add(out, q, 4);
        col += 4;
        if (wrap76 && col >= 76) { mb_add(out, "\r\n", 2); col = 0; }
    }
    if (wrap76 && col) mb_add(out, "\r\n", 2);
}

static int b64v(int c)
{
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
}

size_t mc_base64_dec(const char *in, size_t n, unsigned char *out)
{
    size_t o = 0, i;
    unsigned v = 0;
    int bits = 0;
    for (i = 0; i < n; i++) {
        int d = b64v((unsigned char)in[i]);
        if (in[i] == '=') break;
        if (d < 0) continue;
        v = (v << 6) | (unsigned)d;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out[o++] = (unsigned char)(v >> bits);
        }
    }
    return o;
}

static int hexv(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

size_t mc_qp_dec(const char *in, size_t n, unsigned char *out, int header_q)
{
    size_t o = 0, i;
    for (i = 0; i < n; i++) {
        char c = in[i];
        if (c == '=' && i + 1 < n && (in[i + 1] == '\r' || in[i + 1] == '\n')) {   /* নরম লাইন-ভাঙা */
            i++;
            if (in[i] == '\r' && i + 1 < n && in[i + 1] == '\n') i++;
        } else if (c == '=' && i + 2 < n && hexv((unsigned char)in[i + 1]) >= 0 && hexv((unsigned char)in[i + 2]) >= 0) {
            out[o++] = (unsigned char)(hexv((unsigned char)in[i + 1]) * 16 + hexv((unsigned char)in[i + 2]));
            i += 2;
        } else if (header_q && c == '_') {
            out[o++] = ' ';
        } else {
            out[o++] = (unsigned char)c;
        }
    }
    return o;
}

static void put_utf8(struct mbuf *out, unsigned cp)
{
    char b[4];
    if (cp < 0x80) { b[0] = (char)cp; mb_add(out, b, 1); }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | (cp >> 6)); b[1] = (char)(0x80 | (cp & 63)); mb_add(out, b, 2); }
    else if (cp < 0x10000) {
        b[0] = (char)(0xE0 | (cp >> 12)); b[1] = (char)(0x80 | ((cp >> 6) & 63)); b[2] = (char)(0x80 | (cp & 63));
        mb_add(out, b, 3);
    } else {
        b[0] = (char)(0xF0 | (cp >> 18)); b[1] = (char)(0x80 | ((cp >> 12) & 63));
        b[2] = (char)(0x80 | ((cp >> 6) & 63)); b[3] = (char)(0x80 | (cp & 63));
        mb_add(out, b, 4);
    }
}

/* Windows-1252-এর 0x80-0x9F */
static const unsigned short CP1252[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178
};

void mc_to_utf8(struct mbuf *out, const char *cs, const unsigned char *in, size_t n)
{
    size_t i;
    int latin1 = 0, w1252 = 0;
    if (cs && *cs) {
        if (!ci_ncmp(cs, "iso-8859-1", 10) || !ci_ncmp(cs, "latin1", 6) || !ci_ncmp(cs, "iso8859-1", 9) ||
            !ci_ncmp(cs, "iso-8859-15", 11))
            latin1 = 1;
        else if (!ci_ncmp(cs, "windows-1252", 12) || !ci_ncmp(cs, "cp1252", 6))
            w1252 = 1;
    }
    if (!latin1 && !w1252) { mb_add(out, in, n); return; }       /* utf-8, us-ascii, অচেনা */
    for (i = 0; i < n; i++) {
        unsigned c = in[i];
        if (c < 0x80) { char ch = (char)c; mb_add(out, &ch, 1); }
        else if (w1252 && c < 0xA0) put_utf8(out, CP1252[c - 0x80]);
        else put_utf8(out, c);
    }
}

char *mc_decode_header(const char *in)
{
    struct mbuf o = { 0 };
    const char *p = in;
    int last_was_word = 0;
    if (!in) return mb_take(&o);
    while (*p) {
        if (p[0] == '=' && p[1] == '?') {
            const char *cs = p + 2, *q1 = strchr(cs, '?'), *q2, *end;
            if (q1 && q1[1] && q1[2] == '?' && (q2 = q1 + 3) && (end = strstr(q2, "?=")) != NULL) {
                char charset[48];
                size_t cl = (size_t)(q1 - cs), tl = (size_t)(end - q2);
                unsigned char *tmp = (unsigned char *)malloc(tl + 4);
                size_t dn;
                char *star;
                if (cl >= sizeof(charset)) cl = sizeof(charset) - 1;
                memcpy(charset, cs, cl);
                charset[cl] = '\0';
                if ((star = strchr(charset, '*')) != NULL) *star = '\0';   /* RFC 2231 ভাষা */
                if (tmp) {
                    if (q1[1] == 'B' || q1[1] == 'b') dn = mc_base64_dec(q2, tl, tmp);
                    else dn = mc_qp_dec(q2, tl, tmp, 1);
                    /* দুটো encoded-word-এর মাঝের ফাঁকা বাদ */
                    if (last_was_word) {
                        while (o.n && (o.p[o.n - 1] == ' ' || o.p[o.n - 1] == '\t')) o.p[--o.n] = '\0';
                    }
                    mc_to_utf8(&o, charset, tmp, dn);
                    free(tmp);
                }
                p = end + 2;
                last_was_word = 1;
                continue;
            }
        }
        if (*p == '\r' || *p == '\n') { p++; continue; }
        if (*p != ' ' && *p != '\t') last_was_word = 0;
        mb_add(&o, p, 1);
        p++;
    }
    return mb_take(&o);
}

static int is_ascii(const char *s)
{
    for (; *s; s++)
        if ((unsigned char)*s >= 0x80) return 0;
    return 1;
}

void mc_encode_header(struct mbuf *out, const char *s)
{
    size_t n = strlen(s), i = 0;
    if (is_ascii(s)) { mb_add(out, s, n); return; }
    /* প্রতি encoded-word ≤ ৪৫ বাইট খোলা লেখা (UTF-8 অক্ষর না কেটে) */
    while (i < n) {
        size_t k = n - i;
        if (k > 45) {
            k = 45;
            while (k > 0 && ((unsigned char)s[i + k] & 0xC0) == 0x80) k--;
        }
        if (i) mb_str(out, "\r\n ");
        mb_str(out, "=?UTF-8?B?");
        mc_base64_enc(out, s + i, k, 0);
        mb_str(out, "?=");
        i += k;
    }
}

void mc_mutf7_to_utf8(const char *in, char *out, size_t size)
{
    struct mbuf o = { 0 };
    const char *p = in;
    while (*p) {
        if (*p == '&' && p[1] == '-') { mb_add(&o, "&", 1); p += 2; continue; }
        if (*p == '&') {
            unsigned v = 0, hi = 0;
            int bits = 0;
            p++;
            while (*p && *p != '-') {
                int d = *p == ',' ? 63 : b64v((unsigned char)*p);
                p++;
                if (d < 0) continue;
                v = (v << 6) | (unsigned)d;
                bits += 6;
                if (bits >= 16) {
                    unsigned u = (v >> (bits - 16)) & 0xFFFF;
                    bits -= 16;
                    if (u >= 0xD800 && u < 0xDC00) hi = u;
                    else if (u >= 0xDC00 && u < 0xE000 && hi) { put_utf8(&o, 0x10000 + ((hi - 0xD800) << 10) + (u - 0xDC00)); hi = 0; }
                    else put_utf8(&o, u);
                }
            }
            if (*p == '-') p++;
            continue;
        }
        mb_add(&o, p, 1);
        p++;
    }
    snprintf(out, size, "%s", o.p ? o.p : "");
    mb_free(&o);
}

/* ====================================================================== */
/*  অ্যাকাউন্ট                                                             */
/* ====================================================================== */
static char g_cfgdir[512], g_cachedir[512];

static const char *home_dir(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static void mkdirs(const char *path)
{
    char tmp[512], *p;
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (p = tmp + 1; *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(tmp, 0700); *p = '/'; }
    mkdir(tmp, 0700);
}

const char *mc_config_dir(void)
{
    if (!g_cfgdir[0]) snprintf(g_cfgdir, sizeof(g_cfgdir), "%s/.config/rozmail", home_dir());
    return g_cfgdir;
}

const char *mc_cache_dir(void)
{
    if (!g_cachedir[0]) snprintf(g_cachedir, sizeof(g_cachedir), "%s/.cache/rozmail", home_dir());
    return g_cachedir;
}

void mc_account_gmail(struct mc_account *a)
{
    snprintf(a->imap_host, sizeof(a->imap_host), "imap.gmail.com");
    a->imap_port = 993;
    snprintf(a->smtp_host, sizeof(a->smtp_host), "smtp.gmail.com");
    a->smtp_port = 465;
}

/* এই যন্ত্রের চাবি (প্রথমবার বানানো, শুধু মালিক পড়তে পারে) */
static int machine_key(unsigned char key[32], int create)
{
    char path[600];
    int fd;
    snprintf(path, sizeof(path), "%s/.key", mc_config_dir());
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t r = read(fd, key, 32);
        close(fd);
        if (r == 32) return 0;
    }
    if (!create) return -1;
    mkdirs(mc_config_dir());
    rand_bytes(key, 32);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (write(fd, key, 32) != 32) { close(fd); return -1; }
    close(fd);
    return 0;
}

static void hex_enc(const unsigned char *b, size_t n, char *out)
{
    static const char H[] = "0123456789abcdef";
    size_t i;
    for (i = 0; i < n; i++) { out[2 * i] = H[b[i] >> 4]; out[2 * i + 1] = H[b[i] & 15]; }
    out[2 * n] = '\0';
}

static int secret_seal(const char *plain, char *out, size_t size)
{
    unsigned char key[32], iv[12], tag[16], buf[256];
    size_t n = strlen(plain);
    if (n > sizeof(buf) || size < 4 + 2 * (12 + 16 + n) + 1) return -1;
    if (machine_key(key, 1) < 0) return -1;
    rand_bytes(iv, sizeof(iv));
    memcpy(buf, plain, n);
    br_poly1305_ctmul_run(key, iv, buf, n, "rozmail", 7, tag, br_chacha20_ct_run, 1);
    strcpy(out, "enc:");
    hex_enc(iv, 12, out + 4);
    hex_enc(tag, 16, out + 4 + 24);
    hex_enc(buf, n, out + 4 + 24 + 32);
    memset(key, 0, sizeof(key));
    return 0;
}

static int secret_open(const char *in, char *out, size_t size)
{
    unsigned char key[32], iv[12], tag[16], tag2[16], buf[256];
    size_t hl, n, i;
    if (strncmp(in, "enc:", 4)) { snprintf(out, size, "%s", in); return 0; }   /* হাতে লেখা খোলা পাসওয়ার্ড */
    in += 4;
    hl = strlen(in);
    if (hl < 56 || hl % 2) return -1;
    n = (hl - 56) / 2;
    if (n >= sizeof(buf) || n >= size) return -1;
    for (i = 0; i < hl / 2; i++) {
        int a = hexv((unsigned char)in[2 * i]), b = hexv((unsigned char)in[2 * i + 1]);
        unsigned char v;
        if (a < 0 || b < 0) return -1;
        v = (unsigned char)(a * 16 + b);
        if (i < 12) iv[i] = v;
        else if (i < 28) tag[i - 12] = v;
        else buf[i - 28] = v;
    }
    if (machine_key(key, 0) < 0) return -1;
    br_poly1305_ctmul_run(key, iv, buf, n, "rozmail", 7, tag2, br_chacha20_ct_run, 0);
    memset(key, 0, sizeof(key));
    {
        unsigned diff = 0;
        for (i = 0; i < 16; i++) diff |= (unsigned)(tag[i] ^ tag2[i]);
        if (diff) return -1;
    }
    memcpy(out, buf, n);
    out[n] = '\0';
    return 0;
}

int mc_account_load(struct mc_account *a)
{
    char path[600], line[1024];
    FILE *f;
    memset(a, 0, sizeof(*a));
    mc_account_gmail(a);
    snprintf(path, sizeof(path), "%s/account", mc_config_dir());
    f = fopen(path, "r");
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        char *eq = strchr(line, '='), *v;
        line[strcspn(line, "\r\n")] = '\0';
        if (!eq || line[0] == '#') continue;
        *eq = '\0';
        v = eq + 1;
        if (!strcmp(line, "name")) snprintf(a->name, sizeof(a->name), "%s", v);
        else if (!strcmp(line, "email")) snprintf(a->email, sizeof(a->email), "%s", v);
        else if (!strcmp(line, "user")) snprintf(a->user, sizeof(a->user), "%s", v);
        else if (!strcmp(line, "imap_host")) snprintf(a->imap_host, sizeof(a->imap_host), "%s", v);
        else if (!strcmp(line, "imap_port")) a->imap_port = atoi(v);
        else if (!strcmp(line, "smtp_host")) snprintf(a->smtp_host, sizeof(a->smtp_host), "%s", v);
        else if (!strcmp(line, "smtp_port")) a->smtp_port = atoi(v);
        else if (!strcmp(line, "pass")) {
            if (secret_open(v, a->pass, sizeof(a->pass)) < 0) a->pass[0] = '\0';
        }
    }
    fclose(f);
    return a->email[0] != '\0';
}

int mc_account_save(const struct mc_account *a, char *err)
{
    char path[600], tmp[620], sealed[700];
    FILE *f;
    mkdirs(mc_config_dir());
    if (secret_seal(a->pass, sealed, sizeof(sealed)) < 0) {
        snprintf(err, MC_ERR, "could not encrypt the password (%s/.key)", mc_config_dir());
        return -1;
    }
    snprintf(path, sizeof(path), "%s/account", mc_config_dir());
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    f = fopen(tmp, "w");
    if (!f) { snprintf(err, MC_ERR, "%s: %s", tmp, strerror(errno)); return -1; }
    fprintf(f, "# rozmail account - the password is encrypted with %s/.key (this machine only)\n", mc_config_dir());
    fprintf(f, "name=%s\nemail=%s\n", a->name, a->email);
    if (a->user[0]) fprintf(f, "user=%s\n", a->user);
    fprintf(f, "imap_host=%s\nimap_port=%d\nsmtp_host=%s\nsmtp_port=%d\npass=%s\n",
            a->imap_host, a->imap_port, a->smtp_host, a->smtp_port, sealed);
    fclose(f);
    chmod(tmp, 0600);
    if (rename(tmp, path) < 0) { snprintf(err, MC_ERR, "%s: %s", path, strerror(errno)); return -1; }
    return 0;
}

static const char *login_name(const struct mc_account *a) { return a->user[0] ? a->user : a->email; }

/* ====================================================================== */
/*  IMAP                                                                   */
/* ====================================================================== */
#define IM_LINE 8192

void (*mc_progress)(size_t done, size_t total);   /* ধাপ ৩১গ */

/* IMAP-এর "quoted" স্ট্রিং */
static void imap_quote(struct mbuf *b, const char *s)
{
    mb_add(b, "\"", 1);
    for (; *s; s++) {
        if (*s == '"' || *s == '\\') mb_add(b, "\\", 1);
        if (*s != '\r' && *s != '\n') mb_add(b, s, 1);
    }
    mb_add(b, "\"", 1);
}

/* উত্তর পড়া: tag-এর লাইন পর্যন্ত; literal {N} হুবহু রাখা */
static int imap_read_resp(struct imap *im, const char *tag, struct mbuf *out, char *status, size_t ssize)
{
    char line[IM_LINE];
    size_t tl = strlen(tag);
    int cont = 0;
    for (;;) {
        long n = rozhttp_sock_readline(im->s, line, sizeof(line), im->err, sizeof(im->err));
        size_t L;
        if (n < 0) return -1;
        L = (size_t)n;
        if (out) mb_add(out, line, L);
        /* literal? লাইন শেষে {N}\r\n */
        if (L >= 4 && line[L - 1] == '\n') {
            size_t e = L - 1;
            if (e > 0 && line[e - 1] == '\r') e--;
            if (e > 0 && line[e - 1] == '}') {
                size_t b = e - 1;
                while (b > 0 && (isdigit((unsigned char)line[b - 1]) || line[b - 1] == '+')) b--;
                if (b > 0 && line[b - 1] == '{') {
                    long want = atol(line + b), total = want;
                    char buf[16384];
                    while (want > 0) {
                        if (mc_progress && total > 65536) mc_progress((size_t)(total - want), (size_t)total);
                        long r = rozhttp_sock_read(im->s, buf, want > (long)sizeof(buf) ? sizeof(buf) : (size_t)want,
                                                   im->err, sizeof(im->err));
                        if (r <= 0) { if (r == 0) snprintf(im->err, sizeof(im->err), "connection closed"); return -1; }
                        if (out) mb_add(out, buf, (size_t)r);
                        want -= r;
                    }
                    if (mc_progress && total > 65536) mc_progress((size_t)total, (size_t)total);
                    cont = 1;
                    continue;
                }
            }
        }
        if (!cont && L > tl && !strncmp(line, tag, tl) && line[tl] == ' ') {
            line[strcspn(line, "\r\n")] = '\0';
            snprintf(status, ssize, "%s", line + tl + 1);
            if (out && out->n >= L) { out->n -= L; out->p[out->n] = '\0'; }   /* tag-লাইন বাদ */
            return 0;
        }
        cont = 0;
    }
}

int imap_cmd(struct imap *im, char **resp, size_t *rlen, const char *fmt, ...)
{
    char tag[16], status[600], small[2048], *cmd = small;
    struct mbuf out = { 0 };
    va_list ap;
    int n;
    if (resp) *resp = NULL;
    if (!im->s) { snprintf(im->err, sizeof(im->err), "not connected"); return -1; }
    va_start(ap, fmt);
    n = vsnprintf(small, sizeof(small), fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    if ((size_t)n >= sizeof(small)) {
        cmd = (char *)malloc((size_t)n + 1);
        if (!cmd) return -1;
        va_start(ap, fmt);
        vsnprintf(cmd, (size_t)n + 1, fmt, ap);
        va_end(ap);
    }
    snprintf(tag, sizeof(tag), "R%04d", ++im->tag);
    if (rozhttp_sock_printf(im->s, "%s %s\r\n", tag, cmd) < 0) {
        if (cmd != small) free(cmd);
        snprintf(im->err, sizeof(im->err), "connection lost while sending");
        return -1;
    }
    if (cmd != small) free(cmd);
    if (imap_read_resp(im, tag, resp ? &out : NULL, status, sizeof(status)) < 0) { mb_free(&out); return -1; }
    if (strncmp(status, "OK", 2)) {
        snprintf(im->err, sizeof(im->err), "server: %s", status);
        mb_free(&out);
        return -1;
    }
    if (resp) {
        if (rlen) *rlen = out.n;
        *resp = mb_take(&out);
    }
    return 0;
}

/* ---------- উত্তরের টোকেন ---------- */
enum { TK_NONE, TK_ATOM, TK_QUOTED, TK_LITERAL, TK_LIST, TK_NIL, TK_EOL };
struct tok { int kind; const char *p; size_t n; };

static void skip_list(const char **pp, const char *end);

static int next_tok(const char **pp, const char *end, struct tok *t)
{
    const char *p = *pp;
    while (p < end && *p == ' ') p++;
    t->kind = TK_NONE; t->p = p; t->n = 0;
    if (p >= end) { *pp = p; t->kind = TK_EOL; return TK_EOL; }
    if (*p == '\r' || *p == '\n') {
        if (*p == '\r') p++;
        if (p < end && *p == '\n') p++;
        *pp = p;
        t->kind = TK_EOL;
        return TK_EOL;
    }
    if (*p == ')') { *pp = p; t->kind = TK_NONE; return TK_NONE; }
    if (*p == '"') {
        const char *s = ++p;
        while (p < end && *p != '"') { if (*p == '\\' && p + 1 < end) p++; p++; }
        t->kind = TK_QUOTED; t->p = s; t->n = (size_t)(p - s);
        if (p < end) p++;
        *pp = p;
        return t->kind;
    }
    if (*p == '{') {
        long n = atol(p + 1);
        while (p < end && *p != '\n') p++;
        if (p < end) p++;
        if (n < 0 || p + n > end) n = (long)(end - p);
        t->kind = TK_LITERAL; t->p = p; t->n = (size_t)n;
        *pp = p + n;
        return t->kind;
    }
    if (*p == '(') {
        const char *s = p;
        skip_list(&p, end);
        t->kind = TK_LIST; t->p = s; t->n = (size_t)(p - s);
        *pp = p;
        return t->kind;
    }
    {
        const char *s = p;
        int br = 0;
        while (p < end && *p != '\r' && *p != '\n') {
            if (*p == '[') br++;
            else if (*p == ']') br--;
            else if (br <= 0 && (*p == ' ' || *p == '(' || *p == ')')) break;
            p++;
        }
        t->p = s; t->n = (size_t)(p - s);
        t->kind = (t->n == 3 && !ci_ncmp(s, "NIL", 3)) ? TK_NIL : TK_ATOM;
        *pp = p;
        return t->kind;
    }
}

static void skip_list(const char **pp, const char *end)
{
    const char *p = *pp;
    int depth = 0;
    while (p < end) {
        if (*p == '(') { depth++; p++; }
        else if (*p == ')') { depth--; p++; if (depth <= 0) break; }
        else if (*p == '"') {
            p++;
            while (p < end && *p != '"') { if (*p == '\\' && p + 1 < end) p++; p++; }
            if (p < end) p++;
        } else if (*p == '{') {
            long n = atol(p + 1);
            while (p < end && *p != '\n') p++;
            if (p < end) p++;
            p += n;
        } else p++;
    }
    if (p > end) p = end;
    *pp = p;
}

static char *tok_str(const struct tok *t)
{
    if (t->kind == TK_QUOTED) {
        char *d = (char *)malloc(t->n + 1), *o = d;
        size_t i;
        if (!d) return NULL;
        for (i = 0; i < t->n; i++) {
            if (t->p[i] == '\\' && i + 1 < t->n) i++;
            *o++ = t->p[i];
        }
        *o = '\0';
        return d;
    }
    if (t->kind == TK_NIL || t->kind == TK_EOL || t->kind == TK_NONE) return xstrndup("", 0);
    return xstrndup(t->p, t->n);
}

/* লাইনের বাকিটা ফেলে দেওয়া */
static void skip_rest(const char **pp, const char *end)
{
    struct tok t;
    for (;;) {
        int k = next_tok(pp, end, &t);
        if (k == TK_EOL) return;
        if (k == TK_NONE) { if (*pp < end) (*pp)++; }
    }
}

int imap_open(struct imap *im, const struct mc_account *a)
{
    char line[IM_LINE];
    char *caps = NULL;
    struct mbuf cmd = { 0 };
    int r;
    memset(im, 0, sizeof(*im));
    if (!a->imap_host[0] || !a->email[0]) { snprintf(im->err, sizeof(im->err), "no account - run setup"); return -1; }
    im->s = rozhttp_sock_open(a->imap_host, a->imap_port, a->imap_port != 143, im->err, sizeof(im->err));
    if (!im->s) return -1;
    if (rozhttp_sock_readline(im->s, line, sizeof(line), im->err, sizeof(im->err)) < 0) goto fail;
    if (strncmp(line, "* OK", 4) && strncmp(line, "* PREAUTH", 9)) {
        line[strcspn(line, "\r\n")] = '\0';
        snprintf(im->err, sizeof(im->err), "server greeting: %s", line);
        goto fail;
    }
    if (a->imap_port == 143) {
        if (imap_cmd(im, NULL, NULL, "STARTTLS") < 0) goto fail;
        if (rozhttp_sock_starttls(im->s, a->imap_host, im->err, sizeof(im->err)) < 0) { im->s = NULL; return -1; }
    }
    imap_quote(&cmd, login_name(a));
    mb_add(&cmd, " ", 1);
    imap_quote(&cmd, a->pass);
    r = imap_cmd(im, NULL, NULL, "LOGIN %s", cmd.p);
    memset(cmd.p, 0, cmd.n);
    mb_free(&cmd);
    if (r < 0) {
        char e[MC_ERR];
        snprintf(e, sizeof(e), "%s", im->err);
        if (ci_find(e, strlen(e), "AUTHENTICATIONFAILED") || ci_find(e, strlen(e), "Invalid credentials"))
            snprintf(im->err, sizeof(im->err), "login failed - check the address and the App Password (%.150s)", e);
        goto fail;
    }
    if (imap_cmd(im, &caps, NULL, "CAPABILITY") == 0 && caps) {
        im->caps_move = ci_find(caps, strlen(caps), " MOVE") != NULL;
        im->caps_uidplus = ci_find(caps, strlen(caps), "UIDPLUS") != NULL;
    }
    free(caps);
    return 0;
fail:
    rozhttp_sock_close(im->s);
    im->s = NULL;
    return -1;
}

void imap_close(struct imap *im)
{
    if (!im->s) return;
    imap_cmd(im, NULL, NULL, "LOGOUT");
    rozhttp_sock_close(im->s);
    im->s = NULL;
}

static void folder_role(struct mc_folder *f, const char *flags, size_t fl)
{
    static const struct { const char *flag, *role; } R[] = {
        { "\\Sent", "sent" }, { "\\Drafts", "drafts" }, { "\\Trash", "trash" }, { "\\Junk", "junk" },
        { "\\All", "all" }, { "\\Flagged", "flagged" }, { "\\Important", "important" },
        { "\\Archive", "archive" }                        /* rozmail 2.0: RFC 6154 Archive */
    };
    size_t i;
    f->role[0] = '\0';
    if (!ci_ncmp(f->raw, "INBOX", 6)) { strcpy(f->role, "inbox"); return; }
    for (i = 0; i < sizeof(R) / sizeof(R[0]); i++) {
        const char *h = ci_find(flags, fl, R[i].flag);
        size_t k = strlen(R[i].flag);
        if (h && (h[k] == ' ' || h[k] == ')')) { strcpy(f->role, R[i].role); return; }
    }
}

static int role_rank(const char *r)
{
    static const char *order[] = { "inbox", "flagged", "important", "sent", "drafts", "archive", "all", "junk", "trash" };
    int i;
    for (i = 0; i < 8; i++) if (!strcmp(r, order[i])) return i;
    return 20;
}

static int folder_cmp(const void *a, const void *b)
{
    const struct mc_folder *x = (const struct mc_folder *)a, *y = (const struct mc_folder *)b;
    int rx = role_rank(x->role), ry = role_rank(y->role);
    if (rx != ry) return rx - ry;
    return strcmp(x->name, y->name);
}

int imap_list(struct imap *im, struct mc_folder **out, int *n)
{
    char *resp = NULL;
    size_t len = 0;
    const char *p, *end;
    struct mc_folder *f = NULL;
    int cnt = 0, cap = 0;
    *out = NULL; *n = 0;
    if (imap_cmd(im, &resp, &len, "LIST \"\" \"*\"") < 0) return -1;
    p = resp; end = resp + len;
    while (p < end) {
        struct tok t, fl, dl, nm;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 4 || ci_ncmp(t.p, "LIST", 4)) { skip_rest(&p, end); continue; }
        if (next_tok(&p, end, &fl) != TK_LIST) { skip_rest(&p, end); continue; }
        next_tok(&p, end, &dl);
        next_tok(&p, end, &nm);
        if (nm.kind == TK_ATOM || nm.kind == TK_QUOTED || nm.kind == TK_LITERAL) {
            char *raw = tok_str(&nm);
            char *dlm = tok_str(&dl);
            if (cnt == cap) {
                struct mc_folder *nf = (struct mc_folder *)realloc(f, sizeof(*f) * (size_t)(cap ? cap * 2 : 16));
                if (!nf) { free(raw); free(dlm); break; }
                f = nf;
                cap = cap ? cap * 2 : 16;
            }
            memset(&f[cnt], 0, sizeof(f[cnt]));
            snprintf(f[cnt].raw, sizeof(f[cnt].raw), "%s", raw ? raw : "");
            mc_mutf7_to_utf8(f[cnt].raw, f[cnt].name, sizeof(f[cnt].name));
            /* "[Gmail]/Sent Mail" → "Sent Mail" */
            if (dlm && dlm[0]) {
                const char *last = strrchr(f[cnt].name, dlm[0]);
                if (last && !strncmp(f[cnt].name, "[Gmail]", 7)) memmove(f[cnt].name, last + 1, strlen(last + 1) + 1);
            }
            if (!strcmp(f[cnt].raw, "INBOX")) snprintf(f[cnt].name, sizeof(f[cnt].name), "Inbox");
            f[cnt].noselect = ci_find(fl.p, fl.n, "\\Noselect") != NULL || ci_find(fl.p, fl.n, "\\NonExistent") != NULL;
            folder_role(&f[cnt], fl.p, fl.n);
            if (!f[cnt].noselect) cnt++;
            free(raw);
            free(dlm);
        }
        skip_rest(&p, end);
    }
    free(resp);
    if (cnt) qsort(f, (size_t)cnt, sizeof(*f), folder_cmp);
    *out = f;
    *n = cnt;
    return 0;
}

int imap_select(struct imap *im, const char *raw)
{
    char *resp = NULL;
    size_t len = 0;
    struct mbuf q = { 0 };
    const char *p;
    int r;
    imap_quote(&q, raw);
    r = imap_cmd(im, &resp, &len, "SELECT %s", q.p);
    mb_free(&q);
    if (r < 0) return -1;
    im->exists = im->uidvalidity = im->uidnext = 0;
    for (p = resp; p && *p; ) {
        const char *nl = strchr(p, '\n');
        if (!strncmp(p, "* ", 2)) {
            long v = atol(p + 2);
            const char *w = p + 2 + strspn(p + 2, "0123456789");
            if (!ci_ncmp(w, " EXISTS", 7)) im->exists = v;
            if ((w = ci_find(p, nl ? (size_t)(nl - p) : strlen(p), "UIDVALIDITY ")) != NULL) im->uidvalidity = atol(w + 12);
            if ((w = ci_find(p, nl ? (size_t)(nl - p) : strlen(p), "UIDNEXT ")) != NULL) im->uidnext = atol(w + 8);
        }
        p = nl ? nl + 1 : NULL;
    }
    free(resp);
    snprintf(im->selected, sizeof(im->selected), "%s", raw);
    return 0;
}

/* হেডারের একটা ঘর (unfold করা, কাঁচা) — malloc, না থাকলে NULL */
static char *hdr_get(const char *h, size_t n, const char *name)
{
    size_t k = strlen(name);
    const char *p = h, *end = h + n;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        if (le == p || (le == p + 1 && *p == '\r')) return NULL;        /* হেডারের শেষ */
        if ((size_t)(le - p) > k && !ci_ncmp(p, name, k) && p[k] == ':') {
            struct mbuf v = { 0 };
            const char *s = p + k + 1;
            for (;;) {
                const char *e = le;
                while (s < e && (*s == ' ' || *s == '\t') && v.n == 0) s++;
                if (e > s && e[-1] == '\r') e--;
                mb_add(&v, s, (size_t)(e - s));
                if (!nl || nl + 1 >= end || (nl[1] != ' ' && nl[1] != '\t')) break;
                s = nl + 1;
                nl = memchr(s, '\n', (size_t)(end - s));
                le = nl ? nl : end;
                if (v.n) mb_add(&v, " ", 1);
                while (s < le && (*s == ' ' || *s == '\t')) s++;
            }
            return mb_take(&v);
        }
        p = nl ? nl + 1 : end;
    }
    return NULL;
}

static void set_dec(char *dst, size_t size, const char *hdr, size_t hl, const char *name)
{
    char *raw = hdr_get(hdr, hl, name), *d;
    dst[0] = '\0';
    if (!raw) return;
    d = mc_decode_header(raw);
    snprintf(dst, size, "%s", d ? d : "");
    free(raw);
    free(d);
}

static int parse_fetch_resp(const char *resp, size_t len, struct mc_header **out, int *n)
{
    const char *p = resp, *end = resp + len;
    struct mc_header *h = NULL;
    int cnt = 0, cap = 0;
    while (p < end) {
        struct tok t;
        long seq;
        struct mc_header m;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        if (next_tok(&p, end, &t) != TK_ATOM) { skip_rest(&p, end); continue; }
        seq = atol(t.p);
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 5 || ci_ncmp(t.p, "FETCH", 5)) { skip_rest(&p, end); continue; }
        while (p < end && *p == ' ') p++;
        if (p >= end || *p != '(') { skip_rest(&p, end); continue; }
        p++;
        memset(&m, 0, sizeof(m));
        m.seq = seq;
        for (;;) {
            struct tok k, v;
            int kk = next_tok(&p, end, &k);
            if (kk == TK_NONE) { p++; break; }          /* ')' */
            if (kk == TK_EOL) break;
            next_tok(&p, end, &v);
            if (k.n == 3 && !ci_ncmp(k.p, "UID", 3)) m.uid = atol(v.p);
            else if (k.n == 11 && !ci_ncmp(k.p, "RFC822.SIZE", 11)) m.size = atol(v.p);
            else if (k.n == 5 && !ci_ncmp(k.p, "FLAGS", 5)) {
                m.seen = ci_find(v.p, v.n, "\\Seen") != NULL;
                m.flagged = ci_find(v.p, v.n, "\\Flagged") != NULL;
                m.answered = ci_find(v.p, v.n, "\\Answered") != NULL;
            } else if (k.n == 12 && !ci_ncmp(k.p, "INTERNALDATE", 12)) {
                char *d = tok_str(&v);
                if (d) { m.date = mc_parse_imap_date(d); free(d); }
            } else if (k.n == 13 && !ci_ncmp(k.p, "BODYSTRUCTURE", 13)) {
                m.attach = ci_find(v.p, v.n, "\"attachment\"") != NULL;
            } else if (k.n > 5 && !ci_ncmp(k.p, "BODY[", 5) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED)) {
                set_dec(m.from, sizeof(m.from), v.p, v.n, "From");
                set_dec(m.to, sizeof(m.to), v.p, v.n, "To");
                set_dec(m.subject, sizeof(m.subject), v.p, v.n, "Subject");
                set_dec(m.msgid, sizeof(m.msgid), v.p, v.n, "Message-ID");
                {
                    char *ct = hdr_get(v.p, v.n, "Content-Type");
                    if (ct && !ci_ncmp(ct, "multipart/mixed", 15)) m.attach = 1;
                    free(ct);
                }
            }
        }
        skip_rest(&p, end);
        if (!m.uid) continue;
        if (cnt == cap) {
            struct mc_header *nh = (struct mc_header *)realloc(h, sizeof(*h) * (size_t)(cap ? cap * 2 : 64));
            if (!nh) break;
            h = nh;
            cap = cap ? cap * 2 : 64;
        }
        h[cnt++] = m;
    }
    *out = h;
    *n = cnt;
    return 0;
}

static int hdr_cmp_new_first(const void *a, const void *b)
{
    const struct mc_header *x = (const struct mc_header *)a, *y = (const struct mc_header *)b;
    if (x->seq != y->seq) return x->seq < y->seq ? 1 : -1;
    return x->uid < y->uid ? 1 : (x->uid > y->uid ? -1 : 0);
}

#define FETCH_ITEMS "(UID FLAGS RFC822.SIZE INTERNALDATE BODY.PEEK[HEADER.FIELDS (FROM TO SUBJECT MESSAGE-ID CONTENT-TYPE)])"

int imap_headers(struct imap *im, long seq_hi, int count, struct mc_header **out, int *n)
{
    char *resp = NULL;
    size_t len = 0;
    long lo;
    *out = NULL; *n = 0;
    if (seq_hi <= 0 || seq_hi > im->exists) seq_hi = im->exists;
    if (seq_hi <= 0) return 0;
    lo = seq_hi - count + 1;
    if (lo < 1) lo = 1;
    if (imap_cmd(im, &resp, &len, "FETCH %ld:%ld " FETCH_ITEMS, lo, seq_hi) < 0) return -1;
    parse_fetch_resp(resp, len, out, n);
    free(resp);
    if (*n > 1) qsort(*out, (size_t)*n, sizeof(**out), hdr_cmp_new_first);
    return 0;
}

int imap_headers_uids(struct imap *im, const long *uids, int n, struct mc_header **out, int *nout)
{
    struct mbuf set = { 0 };
    char *resp = NULL;
    size_t len = 0;
    int i;
    *out = NULL; *nout = 0;
    if (n <= 0) return 0;
    for (i = 0; i < n; i++) mb_printf(&set, "%s%ld", i ? "," : "", uids[i]);
    if (imap_cmd(im, &resp, &len, "UID FETCH %s " FETCH_ITEMS, set.p) < 0) { mb_free(&set); return -1; }
    mb_free(&set);
    parse_fetch_resp(resp, len, out, nout);
    free(resp);
    if (*nout > 1) qsort(*out, (size_t)*nout, sizeof(**out), hdr_cmp_new_first);
    return 0;
}

/* rozmail 2.0: তালিকার দ্বিতীয় লাইন (Outlook-এর মতো মেইলের শুরু) — প্রতি মেইলের MIME হেডার আর
 * লেখার প্রথম ২ KB এনে mc_parse দিয়ে খোলা (base64/QP/HTML/charset সব একই পথে), তারপর সাদা জায়গা গুটিয়ে */
void mc_snippet(const char *hdr, size_t hl, const char *text, size_t tl, char *out, size_t size)
{
    struct mbuf m = { 0 };
    struct mc_view v;
    size_t o = 0;
    const char *p;
    int sp = 0;
    out[0] = '\0';
    mb_add(&m, hdr, hl);
    if (hl < 2 || hdr[hl - 1] != '\n' || hdr[hl - 2] != '\n') mb_str(&m, "\r\n");
    mb_add(&m, text, tl);
    mb_str(&m, "\r\n");
    memset(&v, 0, sizeof(v));
    if (mc_parse(m.p, m.n, &v) == 0 && v.text) {
        for (p = v.text; *p && o + 5 < size; p++) {
            unsigned char c = (unsigned char)*p;
            if (c == '>' && (p == v.text || p[-1] == '\n')) {          /* উদ্ধৃতি বাদ */
                while (*p && *p != '\n') p++;
                if (!*p) break;
                continue;
            }
            if (c < 32 || c == ' ') { sp = o > 0; continue; }
            if (sp) { out[o++] = ' '; sp = 0; }
            out[o++] = (char)c;
        }
        while (o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0x80) o--;      /* কাটা UTF-8 */
        if (o > 0 && ((unsigned char)out[o - 1] & 0xC0) == 0xC0) o--;
        out[o] = '\0';
    }
    mc_view_free(&v);
    mb_free(&m);
}

int imap_previews(struct imap *im, const char *uidset, void (*cb)(long uid, const char *snip, void *ctx), void *ctx)
{
    char *resp = NULL;
    size_t len = 0;
    const char *p, *end;
    if (imap_cmd(im, &resp, &len, "UID FETCH %s (UID BODY.PEEK[HEADER.FIELDS (CONTENT-TYPE CONTENT-TRANSFER-ENCODING MIME-VERSION)] "
                 "BODY.PEEK[TEXT]<0.2048>)", uidset) < 0) return -1;
    p = resp; end = resp + len;
    while (p < end) {
        struct tok t;
        const char *hp = NULL, *tp = NULL;
        size_t hn = 0, tn = 0;
        long uid = 0;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        next_tok(&p, end, &t);
        if (next_tok(&p, end, &t) != TK_ATOM || ci_ncmp(t.p, "FETCH", 5)) { skip_rest(&p, end); continue; }
        while (p < end && *p == ' ') p++;
        if (p < end && *p == '(') p++;
        for (;;) {
            struct tok k, v;
            int kk = next_tok(&p, end, &k);
            if (kk == TK_NONE || kk == TK_EOL) break;
            next_tok(&p, end, &v);
            if (k.n == 3 && !ci_ncmp(k.p, "UID", 3)) uid = atol(v.p);
            else if (k.n >= 6 && !ci_ncmp(k.p, "BODY[HEADER", 11) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED)) { hp = v.p; hn = v.n; }
            else if (k.n >= 6 && !ci_ncmp(k.p, "BODY[TEXT", 9) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED)) { tp = v.p; tn = v.n; }
        }
        skip_rest(&p, end);
        if (uid > 0) {
            char snip[200];
            mc_snippet(hp ? hp : "", hn, tp ? tp : "", tn, snip, sizeof(snip));
            cb(uid, snip, ctx);
        }
    }
    free(resp);
    return 0;
}

int imap_fetch_body(struct imap *im, long uid, char **msg, size_t *mlen)
{
    char *resp = NULL;
    size_t len = 0;
    const char *p, *end;
    *msg = NULL; *mlen = 0;
    if (imap_cmd(im, &resp, &len, "UID FETCH %ld (UID BODY.PEEK[])", uid) < 0) return -1;
    p = resp; end = resp + len;
    while (p < end) {
        struct tok t;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        next_tok(&p, end, &t);
        if (next_tok(&p, end, &t) != TK_ATOM || ci_ncmp(t.p, "FETCH", 5)) { skip_rest(&p, end); continue; }
        while (p < end && *p == ' ') p++;
        if (p < end && *p == '(') p++;
        for (;;) {
            struct tok k, v;
            int kk = next_tok(&p, end, &k);
            if (kk == TK_NONE || kk == TK_EOL) break;
            next_tok(&p, end, &v);
            if (k.n >= 6 && !ci_ncmp(k.p, "BODY[]", 6) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED)) {
                *msg = xstrndup(v.p, v.n);
                *mlen = v.n;
            }
        }
        skip_rest(&p, end);
    }
    free(resp);
    if (!*msg) { snprintf(im->err, sizeof(im->err), "the message is gone from the server"); return -1; }
    return 0;
}

/* ধাপ ৩১গ: একসাথে কয়েকটা (uidset = "12,15,20") — এক মেইলের পুরোনো ফাংশনগুলোও এগুলোই ডাকে */
/* ====================================================================== */
/*  ধাপ ৩১গ: BODYSTRUCTURE — বড় মেইলে আগে শুধু লেখা                         */
/* ====================================================================== */
struct bsctx { struct mc_bpart *p; int n, cap, altid; };

static void str_lower_n(char *s) { for (; *s; s++) *s = (char)tolower((unsigned char)*s); }

/* ("key" "val" ...) তালিকা থেকে key-এর মান (RFC 2231 key* সহ, RFC 2047 খোলা) */
static void bs_param(const struct tok *list, const char *key, char *out, size_t size)
{
    const char *p, *end;
    size_t kl = strlen(key);
    out[0] = '\0';
    if (list->kind != TK_LIST || list->n < 2) return;
    p = list->p + 1;
    end = list->p + list->n - 1;
    for (;;) {
        struct tok k, v;
        char *ks, *vs;
        int kk = next_tok(&p, end, &k);
        if (kk != TK_QUOTED && kk != TK_ATOM && kk != TK_LITERAL) break;
        next_tok(&p, end, &v);
        ks = tok_str(&k);
        vs = tok_str(&v);
        if (ks && vs && !ci_ncmp(ks, key, kl) && ks[kl] == '\0') {
            char *d = mc_decode_header(vs);
            snprintf(out, size, "%s", d ? d : vs);
            free(d);
        } else if (ks && vs && !out[0] && !ci_ncmp(ks, key, kl) && ks[kl] == '*') {    /* name*=utf-8''%E0%A6... */
            const char *q = strchr(vs, '\''), *val = q ? strchr(q + 1, '\'') : NULL;
            size_t o = 0;
            val = val ? val + 1 : vs;
            for (; *val && o + 1 < size; val++) {
                if (*val == '%' && hexv((unsigned char)val[1]) >= 0 && hexv((unsigned char)val[2]) >= 0) {
                    out[o++] = (char)(hexv((unsigned char)val[1]) * 16 + hexv((unsigned char)val[2]));
                    val += 2;
                } else out[o++] = *val;
            }
            out[o] = '\0';
        }
        free(ks);
        free(vs);
    }
}

static void bs_skip_to_close(const char **pp, const char *end)
{
    for (;;) {
        struct tok t;
        int k = next_tok(pp, end, &t);
        if (k == TK_NONE) { if (*pp < end) (*pp)++; return; }
        if (k == TK_EOL) return;
    }
}

static void bs_parse(const char **pp, const char *end, const char *prefix, struct bsctx *c)
{
    const char *p = *pp;
    if (p >= end || *p != '(') return;
    p++;
    while (p < end && *p == ' ') p++;
    if (p < end && *p == '(') {                               /* multipart */
        int idx = 1, start = c->n, i;
        struct tok st;
        char *sub;
        while (p < end && *p == '(') {
            char sec[32];
            snprintf(sec, sizeof sec, "%s%s%d", prefix, prefix[0] ? "." : "", idx++);
            bs_parse(&p, end, sec, c);
            while (p < end && *p == ' ') p++;
        }
        next_tok(&p, end, &st);
        sub = tok_str(&st);
        if (sub && !ci_ncmp(sub, "alternative", 12)) {
            c->altid++;
            for (i = start; i < c->n; i++) if (!c->p[i].alt) c->p[i].alt = c->altid;
        }
        free(sub);
        bs_skip_to_close(&p, end);
    } else {                                                  /* একক অংশ */
        struct tok ty, su, pa, id, de, en, sz, t;
        struct mc_bpart b;
        char *a, *bb;
        char dname[256] = "";
        int dattach = 0;
        memset(&b, 0, sizeof b);
        snprintf(b.section, sizeof b.section, "%s", prefix[0] ? prefix : "1");
        next_tok(&p, end, &ty); next_tok(&p, end, &su); next_tok(&p, end, &pa);
        next_tok(&p, end, &id); next_tok(&p, end, &de); next_tok(&p, end, &en); next_tok(&p, end, &sz);
        a = tok_str(&ty); bb = tok_str(&su);
        snprintf(b.type, sizeof b.type, "%s/%s", a ? a : "text", bb ? bb : "plain");
        str_lower_n(b.type);
        free(a); free(bb);
        bs_param(&pa, "charset", b.charset, sizeof b.charset);
        bs_param(&pa, "name", b.name, sizeof b.name);
        a = tok_str(&en);
        snprintf(b.enc, sizeof b.enc, "%s", a ? a : "7bit");
        str_lower_n(b.enc);
        free(a);
        b.size = atol(sz.p);
        if (!strncmp(b.type, "text/", 5)) next_tok(&p, end, &t);              /* lines */
        else if (!strcmp(b.type, "message/rfc822")) {                       /* envelope, body, lines */
            next_tok(&p, end, &t); next_tok(&p, end, &t); next_tok(&p, end, &t);
        }
        if (next_tok(&p, end, &t) != TK_NONE) {                             /* md5 */
            struct tok ds;
            if (next_tok(&p, end, &ds) == TK_LIST) {                          /* ("attachment" ("filename" "x")) */
                const char *q = ds.p + 1, *qe = ds.p + ds.n - 1;
                struct tok dt, dp;
                char *dts;
                next_tok(&q, qe, &dt);
                dts = tok_str(&dt);
                dattach = dts && !ci_ncmp(dts, "attachment", 10);
                free(dts);
                if (next_tok(&q, qe, &dp) == TK_LIST) bs_param(&dp, "filename", dname, sizeof dname);
            }
        }
        bs_skip_to_close(&p, end);
        if (dname[0]) snprintf(b.name, sizeof b.name, "%s", dname);
        if (!strcmp(b.type, "message/rfc822")) { b.attach = 1; if (!b.name[0]) snprintf(b.name, sizeof b.name, "message.eml"); }
        else if (dattach || b.name[0] || (strcmp(b.type, "text/plain") && strcmp(b.type, "text/html"))) b.attach = 1;
        if (b.attach && !dattach && !strncmp(b.type, "image/", 6) && id.kind != TK_NIL && id.n > 0) b.related_inline = 1;
        if (c->n == c->cap) {
            int nc = c->cap ? c->cap * 2 : 16;
            struct mc_bpart *np = (struct mc_bpart *)realloc(c->p, sizeof(*np) * (size_t)nc);
            if (!np) { *pp = p; return; }
            c->p = np;
            c->cap = nc;
        }
        c->p[c->n++] = b;
    }
    *pp = p;
}

int imap_structure(struct imap *im, long uid, struct mc_bpart **parts, int *n, long *size, char **hdr, size_t *hlen)
{
    char *resp = NULL;
    size_t len = 0;
    const char *p, *end;
    struct bsctx c;
    memset(&c, 0, sizeof c);
    *parts = NULL; *n = 0; *size = 0; *hdr = NULL; *hlen = 0;
    if (imap_cmd(im, &resp, &len, "UID FETCH %ld (UID RFC822.SIZE BODYSTRUCTURE BODY.PEEK[HEADER])", uid) < 0) return -1;
    p = resp; end = resp + len;
    while (p < end) {
        struct tok t;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        next_tok(&p, end, &t);
        if (next_tok(&p, end, &t) != TK_ATOM || ci_ncmp(t.p, "FETCH", 5)) { skip_rest(&p, end); continue; }
        while (p < end && *p == ' ') p++;
        if (p < end && *p == '(') p++;
        for (;;) {
            struct tok k, v;
            int kk = next_tok(&p, end, &k);
            if (kk == TK_NONE || kk == TK_EOL) break;
            next_tok(&p, end, &v);
            if (k.n == 11 && !ci_ncmp(k.p, "RFC822.SIZE", 11)) *size = atol(v.p);
            else if (k.n == 13 && !ci_ncmp(k.p, "BODYSTRUCTURE", 13) && v.kind == TK_LIST) {
                const char *q = v.p;
                bs_parse(&q, v.p + v.n, "", &c);
            } else if (k.n >= 6 && !ci_ncmp(k.p, "BODY[", 5) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED) && !*hdr) {
                *hdr = xstrndup(v.p, v.n);
                *hlen = v.n;
            }
        }
        skip_rest(&p, end);
    }
    free(resp);
    if (!*hdr) { free(c.p); snprintf(im->err, sizeof(im->err), "the message is gone from the server"); return -1; }
    *parts = c.p;
    *n = c.n;
    return 0;
}

int imap_fetch_section(struct imap *im, long uid, const char *section, char **data, size_t *dlen)
{
    char *resp = NULL;
    size_t len = 0;
    const char *p, *end;
    *data = NULL; *dlen = 0;
    if (imap_cmd(im, &resp, &len, "UID FETCH %ld (UID BODY.PEEK[%s])", uid, section) < 0) return -1;
    p = resp; end = resp + len;
    while (p < end && !*data) {
        struct tok t;
        if (next_tok(&p, end, &t) != TK_ATOM || t.n != 1 || t.p[0] != '*') { skip_rest(&p, end); continue; }
        next_tok(&p, end, &t);
        if (next_tok(&p, end, &t) != TK_ATOM || ci_ncmp(t.p, "FETCH", 5)) { skip_rest(&p, end); continue; }
        while (p < end && *p == ' ') p++;
        if (p < end && *p == '(') p++;
        for (;;) {
            struct tok k, v;
            int kk = next_tok(&p, end, &k);
            if (kk == TK_NONE || kk == TK_EOL) break;
            next_tok(&p, end, &v);
            if (k.n >= 6 && !ci_ncmp(k.p, "BODY[", 5) && (v.kind == TK_LITERAL || v.kind == TK_QUOTED)) {
                *data = xstrndup(v.p, v.n);
                *dlen = v.n;
            }
        }
        skip_rest(&p, end);
    }
    free(resp);
    if (!*data) { snprintf(im->err, sizeof(im->err), "that part is not on the server"); return -1; }
    return 0;
}

int imap_set_flag_set(struct imap *im, const char *uidset, const char *flag, int on)
{
    return imap_cmd(im, NULL, NULL, "UID STORE %s %cFLAGS.SILENT (%s)", uidset, on ? '+' : '-', flag);
}

int imap_delete_set(struct imap *im, const char *uidset)
{
    if (imap_set_flag_set(im, uidset, "\\Deleted", 1) < 0) return -1;
    return im->caps_uidplus ? imap_cmd(im, NULL, NULL, "UID EXPUNGE %s", uidset) : imap_cmd(im, NULL, NULL, "EXPUNGE");
}

int imap_move_set(struct imap *im, const char *uidset, const char *dest_raw)
{
    struct mbuf q = { 0 };
    int r;
    imap_quote(&q, dest_raw);
    if (im->caps_move) r = imap_cmd(im, NULL, NULL, "UID MOVE %s %s", uidset, q.p);
    else {
        r = imap_cmd(im, NULL, NULL, "UID COPY %s %s", uidset, q.p);
        if (r == 0) r = imap_delete_set(im, uidset);
    }
    mb_free(&q);
    return r;
}

int imap_set_flag(struct imap *im, long uid, const char *flag, int on)
{
    char set[24];
    snprintf(set, sizeof set, "%ld", uid);
    return imap_set_flag_set(im, set, flag, on);
}

int imap_move(struct imap *im, long uid, const char *dest_raw)
{
    char set[24];
    snprintf(set, sizeof set, "%ld", uid);
    return imap_move_set(im, set, dest_raw);
}

int imap_unseen(struct imap *im, const char *raw)
{
    char *resp = NULL;
    size_t len = 0;
    struct mbuf q = { 0 };
    const char *u;
    int r, v = -1;
    imap_quote(&q, raw);
    r = imap_cmd(im, &resp, &len, "STATUS %s (UNSEEN)", q.p);
    mb_free(&q);
    if (r < 0) return -1;
    if (resp && (u = ci_find(resp, len, "UNSEEN ")) != NULL) v = atoi(u + 7);
    free(resp);
    return v;
}

static int long_desc(const void *a, const void *b)
{
    long x = *(const long *)a, y = *(const long *)b;
    return x < y ? 1 : (x > y ? -1 : 0);
}

int imap_search(struct imap *im, const char *text, long **uids, int *n)
{
    char *resp = NULL;
    size_t len = 0;
    struct mbuf q = { 0 };
    const char *p;
    long *u = NULL;
    int cnt = 0, cap = 0, r;
    *uids = NULL; *n = 0;
    imap_quote(&q, text);
    /* Gmail-এর নিজের খোঁজা (Gmail ওয়েবের মতো ফল); অন্য সার্ভারে TEXT; বাংলা হলে CHARSET UTF-8 */
    r = imap_cmd(im, &resp, &len, "UID SEARCH X-GM-RAW %s", q.p);
    if (r < 0) r = imap_cmd(im, &resp, &len, is_ascii(text) ? "UID SEARCH TEXT %s" : "UID SEARCH CHARSET UTF-8 TEXT %s", q.p);
    mb_free(&q);
    if (r < 0) return -1;
    for (p = resp; p && *p; ) {
        const char *nl = strchr(p, '\n');
        if (!ci_ncmp(p, "* SEARCH", 8)) {
            const char *s = p + 8;
            while (*s && *s != '\r' && *s != '\n') {
                while (*s == ' ') s++;
                if (isdigit((unsigned char)*s)) {
                    if (cnt == cap) {
                        long *nu = (long *)realloc(u, sizeof(long) * (size_t)(cap ? cap * 2 : 64));
                        if (!nu) break;
                        u = nu;
                        cap = cap ? cap * 2 : 64;
                    }
                    u[cnt++] = atol(s);
                    while (isdigit((unsigned char)*s)) s++;
                } else if (*s && *s != '\r' && *s != '\n') s++;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    free(resp);
    if (cnt > 1) qsort(u, (size_t)cnt, sizeof(long), long_desc);
    *uids = u;
    *n = cnt;
    return 0;
}

/* ====================================================================== */
/*  ঠিকানা                                                                 */
/* ====================================================================== */
void mc_addr_email(const char *in, char *out, size_t size)
{
    const char *lt = strrchr(in, '<'), *gt;
    if (lt && (gt = strchr(lt, '>')) != NULL) {
        size_t n = (size_t)(gt - lt - 1);
        if (n >= size) n = size - 1;
        memcpy(out, lt + 1, n);
        out[n] = '\0';
        return;
    }
    while (*in == ' ') in++;
    snprintf(out, size, "%s", in);
    {
        size_t n = strlen(out);
        while (n && (out[n - 1] == ' ' || out[n - 1] == '\r' || out[n - 1] == '\n')) out[--n] = '\0';
    }
}

void mc_addr_name(const char *in, char *out, size_t size)
{
    const char *lt = strrchr(in, '<');
    size_t n;
    if (!lt) { mc_addr_email(in, out, size); return; }
    while (*in == ' ' || *in == '"') in++;
    n = (size_t)(lt - in);
    while (n && (in[n - 1] == ' ' || in[n - 1] == '"')) n--;
    if (n == 0) { mc_addr_email(lt, out, size); return; }
    if (n >= size) n = size - 1;
    memcpy(out, in, n);
    out[n] = '\0';
}

/* কমা দিয়ে আলাদা (উদ্ধৃতির ভেতরের কমা বাদে) — cb প্রতিটা ঠিকানায় */
static void split_addrs(const char *list, void (*cb)(void *ctx, const char *one), void *ctx)
{
    char one[512];
    size_t n = 0;
    int q = 0, ang = 0;
    const char *p;
    if (!list) return;
    for (p = list;; p++) {
        if (!*p || (*p == ',' && !q && !ang) || (*p == ';' && !q && !ang)) {
            one[n] = '\0';
            {
                char *s = one;
                while (*s == ' ' || *s == '\t') s++;
                n = strlen(s);
                while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = '\0';
                if (*s) cb(ctx, s);
            }
            n = 0;
            if (!*p) break;
            continue;
        }
        if (*p == '"') q = !q;
        if (*p == '<') ang = 1;
        if (*p == '>') ang = 0;
        if (n + 1 < sizeof(one)) one[n++] = *p;
    }
}

struct addr_out { struct mbuf *b; int count; };

static void enc_addr_cb(void *ctx, const char *one)
{
    struct addr_out *o = (struct addr_out *)ctx;
    char name[300], email[300];
    if (o->count++) mb_str(o->b, ",\r\n ");
    mc_addr_email(one, email, sizeof(email));
    if (strchr(one, '<')) {
        mc_addr_name(one, name, sizeof(name));
        if (strcmp(name, email)) {
            if (is_ascii(name)) {
                struct mbuf q = { 0 };
                mb_add(&q, "\"", 1);
                {
                    const char *s;
                    for (s = name; *s; s++) { if (*s == '"' || *s == '\\') mb_add(&q, "\\", 1); mb_add(&q, s, 1); }
                }
                mb_add(&q, "\"", 1);
                mb_add(o->b, q.p, q.n);
                mb_free(&q);
            } else mc_encode_header(o->b, name);
            mb_printf(o->b, " <%s>", email);
            return;
        }
    }
    mb_str(o->b, email);
}

static void encode_addr_list(struct mbuf *b, const char *list)
{
    struct addr_out o;
    o.b = b; o.count = 0;
    split_addrs(list, enc_addr_cb, &o);
}

/* ====================================================================== */
/*  বার্তা বানানো আর SMTP                                                  */
/* ====================================================================== */
static const char *mime_type_for(const char *name)
{
    static const struct { const char *ext, *type; } T[] = {
        { ".txt", "text/plain" }, { ".c", "text/plain" }, { ".h", "text/plain" }, { ".cpp", "text/plain" },
        { ".md", "text/plain" }, { ".ics", "text/calendar" }, { ".csv", "text/csv" }, { ".html", "text/html" }, { ".htm", "text/html" },
        { ".png", "image/png" }, { ".jpg", "image/jpeg" }, { ".jpeg", "image/jpeg" }, { ".gif", "image/gif" },
        { ".bmp", "image/bmp" }, { ".pdf", "application/pdf" }, { ".zip", "application/zip" },
        { ".gz", "application/gzip" }, { ".tar", "application/x-tar" },
        { ".docx", "application/vnd.openxmlformats-officedocument.wordprocessingml.document" },
        { ".rwd", "application/octet-stream" }, { ".mp3", "audio/mpeg" }, { ".wav", "audio/wav" },
        { ".mp4", "video/mp4" }, { ".json", "application/json" }, { ".xml", "application/xml" }
    };
    const char *dot = strrchr(name, '.');
    size_t i;
    if (dot)
        for (i = 0; i < sizeof(T) / sizeof(T[0]); i++)
            if (!ci_ncmp(dot, T[i].ext, strlen(T[i].ext) + 1)) return T[i].type;
    return "application/octet-stream";
}

static int read_file(const char *path, char **data, size_t *len, char *err)
{
    struct mbuf b = { 0 };
    char buf[65536];
    int fd = open(path, O_RDONLY);
    ssize_t r;
    if (fd < 0) { snprintf(err, MC_ERR, "%s: %s", path, strerror(errno)); return -1; }
    while ((r = read(fd, buf, sizeof(buf))) > 0) mb_add(&b, buf, (size_t)r);
    close(fd);
    if (r < 0) { mb_free(&b); snprintf(err, MC_ERR, "%s: %s", path, strerror(errno)); return -1; }
    *len = b.n;
    *data = mb_take(&b);
    return 0;
}

/* স্থানীয় সময়ের ফারাক (সেকেন্ড): ডেস্কটপের ঘড়ির মতো /etc/rozos.conf-এর utc_offset, না থাকলে TZ */
static long local_offset(void)
{
    static int done;
    static long off;
    char line[200];
    FILE *f;
    if (done) return off;
    done = 1;
    f = fopen("/etc/rozos.conf", "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            if (!strncmp(line, "utc_offset=", 11)) {
                const char *p = line + 11;
                int sign = 1, h = 0, m = 0;
                if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
                while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
                if (*p == ':') { p++; while (*p >= '0' && *p <= '9') m = m * 10 + (*p++ - '0'); }
                fclose(f);
                off = sign * (h * 3600L + m * 60L);
                return off;
            }
        }
        fclose(f);
    }
    {
        time_t now = time(NULL);
        struct tm l;
        localtime_r(&now, &l);
        off = (long)(timegm(&l) - now);
    }
    return off;
}

static void rfc_date(char *out, size_t size)
{
    static const char *D[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    static const char *M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    long off = local_offset();
    time_t now = time(NULL) + off;
    struct tm l;
    gmtime_r(&now, &l);
    off /= 60;                                     /* মিনিটে */
    snprintf(out, size, "%s, %02d %s %04d %02d:%02d:%02d %c%02ld%02ld", D[l.tm_wday], l.tm_mday, M[l.tm_mon],
             l.tm_year + 1900, l.tm_hour, l.tm_min, l.tm_sec, off < 0 ? '-' : '+', labs(off) / 60, labs(off) % 60);
}

/* লেখাকে CRLF-এ; লম্বা লাইন বা ASCII-ছাড়া হলে base64 */
static int body_needs_b64(const char *s)
{
    int col = 0;
    for (; *s; s++) {
        if ((unsigned char)*s >= 0x80) return 1;
        if (*s == '\n') col = 0;
        else if (++col > 900) return 1;
    }
    return 0;
}

static void crlf(struct mbuf *out, const char *s)
{
    for (; *s; s++) {
        if (*s == '\r') continue;
        if (*s == '\n') mb_add(out, "\r\n", 2);
        else mb_add(out, s, 1);
    }
}

static void add_text_part(struct mbuf *m, const char *body)
{
    if (body_needs_b64(body)) {
        struct mbuf t = { 0 };
        crlf(&t, body);
        mb_str(m, "Content-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: base64\r\n\r\n");
        mc_base64_enc(m, t.p ? t.p : "", t.n, 1);
        mb_free(&t);
    } else {
        mb_str(m, "Content-Type: text/plain; charset=UTF-8\r\nContent-Transfer-Encoding: 7bit\r\n\r\n");
        crlf(m, body);
        mb_str(m, "\r\n");
    }
}

int mc_build_message(const struct mc_account *a, const struct mc_outmsg *msg, struct mbuf *m, char *err)
{
    char date[64], bnd[48], mid[48];
    unsigned char rb[12];
    int natt = 0, i;
    rfc_date(date, sizeof(date));
    rand_bytes(rb, sizeof(rb));
    hex_enc(rb, 8, mid);
    snprintf(bnd, sizeof(bnd), "=_rozmail_");
    hex_enc(rb + 4, 8, bnd + 10);
    while (msg->attach && msg->attach[natt]) natt++;

    mb_str(m, "From: ");
    if (a->name[0]) {
        char full[600];
        snprintf(full, sizeof(full), "%s <%s>", a->name, a->email);
        encode_addr_list(m, full);
    } else mb_str(m, a->email);
    mb_str(m, "\r\n");
    if (msg->to && *msg->to) { mb_str(m, "To: "); encode_addr_list(m, msg->to); mb_str(m, "\r\n"); }
    if (msg->cc && *msg->cc) { mb_str(m, "Cc: "); encode_addr_list(m, msg->cc); mb_str(m, "\r\n"); }
    mb_str(m, "Subject: ");
    mc_encode_header(m, msg->subject ? msg->subject : "");
    mb_printf(m, "\r\nDate: %s\r\nMessage-ID: <%s.rozmail@%s>\r\n", date, mid,
              strchr(a->email, '@') ? strchr(a->email, '@') + 1 : "rozos");
    if (msg->in_reply_to && *msg->in_reply_to) mb_printf(m, "In-Reply-To: %s\r\n", msg->in_reply_to);
    if (msg->references && *msg->references) mb_printf(m, "References: %s\r\n", msg->references);
    mb_str(m, "MIME-Version: 1.0\r\nUser-Agent: rozmail/1.0 (rozOS)\r\n");
    if (!natt) {
        add_text_part(m, msg->body ? msg->body : "");
        return 0;
    }
    mb_printf(m, "Content-Type: multipart/mixed; boundary=\"%s\"\r\n\r\nThis is a MIME message.\r\n", bnd);
    mb_printf(m, "--%s\r\n", bnd);
    add_text_part(m, msg->body ? msg->body : "");
    for (i = 0; i < natt; i++) {
        char *data = NULL;
        size_t len = 0;
        const char *base = strrchr(msg->attach[i], '/');
        struct mbuf nm = { 0 };
        base = base ? base + 1 : msg->attach[i];
        if (read_file(msg->attach[i], &data, &len, err) < 0) return -1;
        mc_encode_header(&nm, base);
        mb_printf(m, "\r\n--%s\r\nContent-Type: %s; name=\"%s\"\r\nContent-Disposition: attachment; filename=\"%s\"\r\n"
                     "Content-Transfer-Encoding: base64\r\n\r\n", bnd, mime_type_for(base), nm.p, nm.p);
        mb_free(&nm);
        mc_base64_enc(m, data, len, 1);
        free(data);
    }
    mb_printf(m, "\r\n--%s--\r\n", bnd);
    return 0;
}

/* SMTP উত্তর: শেষ লাইন "NNN " পর্যন্ত; কোড ফেরত (-1 = সংযোগের ভুল) */
static int smtp_reply(rozhttp_sock *s, char *text, size_t tsize, char *err)
{
    char line[1024];
    for (;;) {
        long n = rozhttp_sock_readline(s, line, sizeof(line), err, MC_ERR);
        if (n < 0) return -1;
        line[strcspn(line, "\r\n")] = '\0';
        if (strlen(line) >= 3 && isdigit((unsigned char)line[0]) && line[3] != '-') {
            if (text) snprintf(text, tsize, "%s", line);
            return atoi(line);
        }
        if (text && strlen(line) >= 4) snprintf(text, tsize, "%s", line);
    }
}

static int smtp_expect(rozhttp_sock *s, int want, const char *what, char *err)
{
    char text[600];
    int c = smtp_reply(s, text, sizeof(text), err);
    if (c < 0) return -1;
    if (c / 100 != want / 100) {
        snprintf(err, MC_ERR, "%s: %s", what, text);
        if (c == 535) snprintf(err, MC_ERR, "login failed - check the address and the App Password (%.150s)", text);
        return -1;
    }
    return 0;
}

static rozhttp_sock *smtp_login(const struct mc_account *a, char *err)
{
    rozhttp_sock *s;
    struct mbuf auth = { 0 }, b64 = { 0 };
    const char *u = login_name(a);
    int tls = a->smtp_port != 587 && a->smtp_port != 25;
    s = rozhttp_sock_open(a->smtp_host, a->smtp_port, tls, err, MC_ERR);
    if (!s) return NULL;
    if (smtp_expect(s, 220, "server greeting", err) < 0) goto fail;
    rozhttp_sock_printf(s, "EHLO rozos.local\r\n");
    if (smtp_expect(s, 250, "EHLO", err) < 0) goto fail;
    if (!tls) {
        rozhttp_sock_printf(s, "STARTTLS\r\n");
        if (smtp_expect(s, 220, "STARTTLS", err) < 0) goto fail;
        if (rozhttp_sock_starttls(s, a->smtp_host, err, MC_ERR) < 0) { rozhttp_sock_close(s); return NULL; }
        rozhttp_sock_printf(s, "EHLO rozos.local\r\n");
        if (smtp_expect(s, 250, "EHLO", err) < 0) goto fail;
    }
    mb_add(&auth, "\0", 1);
    mb_str(&auth, u);
    mb_add(&auth, "\0", 1);
    mb_str(&auth, a->pass);
    mc_base64_enc(&b64, auth.p, auth.n, 0);
    rozhttp_sock_printf(s, "AUTH PLAIN %s\r\n", b64.p);
    memset(auth.p, 0, auth.n);
    memset(b64.p, 0, b64.n);
    mb_free(&auth);
    mb_free(&b64);
    if (smtp_expect(s, 235, "login", err) < 0) goto fail;
    return s;
fail:
    rozhttp_sock_close(s);
    return NULL;
}

int smtp_check(const struct mc_account *a, char *err)
{
    rozhttp_sock *s = smtp_login(a, err);
    if (!s) return -1;
    rozhttp_sock_printf(s, "QUIT\r\n");
    rozhttp_sock_close(s);
    return 0;
}

struct rcpt_ctx { rozhttp_sock *s; char *err; int fail, count; };

static void rcpt_cb(void *ctx, const char *one)
{
    struct rcpt_ctx *r = (struct rcpt_ctx *)ctx;
    char email[300];
    if (r->fail) return;
    mc_addr_email(one, email, sizeof(email));
    if (!strchr(email, '@')) {
        snprintf(r->err, MC_ERR, "\"%s\" is not an email address", email);
        r->fail = 1;
        return;
    }
    rozhttp_sock_printf(r->s, "RCPT TO:<%s>\r\n", email);
    if (smtp_expect(r->s, 250, email, r->err) < 0) { r->fail = 1; return; }
    r->count++;
}

int smtp_send(const struct mc_account *a, const struct mc_outmsg *msg, char *err,
              void (*progress)(void *ctx, size_t done, size_t total), void *ctx)
{
    struct mbuf m = { 0 }, out = { 0 };
    rozhttp_sock *s;
    struct rcpt_ctx rc;
    size_t i, sent = 0;
    if (mc_build_message(a, msg, &m, err) < 0) { mb_free(&m); return -1; }
    /* dot-stuffing: লাইনের শুরুর '.' দুবার */
    for (i = 0; i < m.n; i++) {
        if (m.p[i] == '.' && (i == 0 || m.p[i - 1] == '\n')) mb_add(&out, ".", 1);
        mb_add(&out, m.p + i, 1);
    }
    mb_free(&m);
    if (out.n < 2 || out.p[out.n - 1] != '\n') mb_str(&out, "\r\n");
    s = smtp_login(a, err);
    if (!s) { mb_free(&out); return -1; }
    rozhttp_sock_printf(s, "MAIL FROM:<%s>\r\n", a->email);
    if (smtp_expect(s, 250, "MAIL FROM", err) < 0) goto fail;
    rc.s = s; rc.err = err; rc.fail = 0; rc.count = 0;
    split_addrs(msg->to, rcpt_cb, &rc);
    split_addrs(msg->cc, rcpt_cb, &rc);
    split_addrs(msg->bcc, rcpt_cb, &rc);
    if (rc.fail) goto fail;
    if (!rc.count) { snprintf(err, MC_ERR, "no recipient"); goto fail; }
    rozhttp_sock_printf(s, "DATA\r\n");
    if (smtp_expect(s, 354, "DATA", err) < 0) goto fail;
    while (sent < out.n) {
        size_t k = out.n - sent > 32768 ? 32768 : out.n - sent;
        if (rozhttp_sock_write(s, out.p + sent, k) < 0) { snprintf(err, MC_ERR, "connection lost while sending"); goto fail; }
        sent += k;
        if (progress) progress(ctx, sent, out.n);
    }
    rozhttp_sock_printf(s, ".\r\n");
    if (smtp_expect(s, 250, "the server did not accept the message", err) < 0) goto fail;
    rozhttp_sock_printf(s, "QUIT\r\n");
    rozhttp_sock_close(s);
    mb_free(&out);
    return 0;
fail:
    rozhttp_sock_close(s);
    mb_free(&out);
    return -1;
}

/* ====================================================================== */
/*  MIME পড়া                                                              */
/* ====================================================================== */
/* "type/sub; a=b; c="d"" থেকে একটা প্যারামিটার (RFC 2231 name*=UTF-8''... সহ) */
static int ct_param(const char *v, const char *name, char *out, size_t size)
{
    size_t k = strlen(name);
    const char *p = v;
    struct mbuf cont = { 0 };
    int found = 0;
    out[0] = '\0';
    if (!v) return 0;
    while ((p = strchr(p, ';')) != NULL) {
        const char *s;
        p++;
        while (*p == ' ' || *p == '\t') p++;
        if (ci_ncmp(p, name, k)) continue;
        s = p + k;
        if (*s == '=') {                                    /* সাধারণ */
            s++;
            if (*s == '"') {
                size_t n = 0;
                s++;
                while (*s && *s != '"' && n + 1 < size) { if (*s == '\\' && s[1]) s++; out[n++] = *s++; }
                out[n] = '\0';
            } else {
                size_t n = strcspn(s, "; \t");
                if (n >= size) n = size - 1;
                memcpy(out, s, n);
                out[n] = '\0';
            }
            found = 1;
            break;
        }
        if (*s == '*') {                                    /* RFC 2231: name*=, name*0*=, name*1= ... */
            const char *eq = strchr(s, '=');
            int ext;
            const char *val;
            size_t n;
            if (!eq) continue;
            ext = eq[-1] == '*';
            val = eq + 1;
            if (*val == '"') { val++; n = strcspn(val, "\""); } else n = strcspn(val, "; \t");
            if (ext && cont.n == 0) {                       /* charset'lang'... */
                const char *q1 = memchr(val, '\'', n), *q2 = q1 ? memchr(q1 + 1, '\'', n - (size_t)(q1 + 1 - val)) : NULL;
                if (q2) { n -= (size_t)(q2 + 1 - val); val = q2 + 1; }
            }
            if (ext) {
                size_t i;
                for (i = 0; i < n; i++) {
                    if (val[i] == '%' && i + 2 < n + 1 && hexv((unsigned char)val[i + 1]) >= 0 && hexv((unsigned char)val[i + 2]) >= 0) {
                        char c = (char)(hexv((unsigned char)val[i + 1]) * 16 + hexv((unsigned char)val[i + 2]));
                        mb_add(&cont, &c, 1);
                        i += 2;
                    } else mb_add(&cont, val + i, 1);
                }
            } else mb_add(&cont, val, n);
            found = 2;
        }
    }
    if (found == 2) { snprintf(out, size, "%s", cont.p ? cont.p : ""); mb_free(&cont); }
    if (found == 1 && strstr(out, "=?")) {                  /* ভুল কিন্তু চালু: name="=?UTF-8?B?...?=" */
        char *d = mc_decode_header(out);
        snprintf(out, size, "%s", d);
        free(d);
    }
    return found != 0;
}

static void decode_body(const char *enc, const char *data, size_t len, struct mbuf *out)
{
    if (enc && !ci_ncmp(enc, "base64", 6)) {
        unsigned char *b = (unsigned char *)malloc(len / 4 * 3 + 8);
        if (!b) return;
        mb_add(out, b, mc_base64_dec(data, len, b));
        free(b);
    } else if (enc && !ci_ncmp(enc, "quoted-printable", 16)) {
        unsigned char *b = (unsigned char *)malloc(len + 8);
        if (!b) return;
        mb_add(out, b, mc_qp_dec(data, len, b, 0));
        free(b);
    } else mb_add(out, data, len);
}

static void add_part(struct mc_view *v, const char *name, const char *type, const char *enc, const char *data, size_t len)
{
    struct mc_part *np = (struct mc_part *)realloc(v->parts, sizeof(*np) * (size_t)(v->nparts + 1));
    struct mc_part *p;
    if (!np) return;
    v->parts = np;
    p = &v->parts[v->nparts++];
    memset(p, 0, sizeof(*p));
    snprintf(p->name, sizeof(p->name), "%s", name);
    snprintf(p->type, sizeof(p->type), "%s", type);
    snprintf(p->enc, sizeof(p->enc), "%s", enc ? enc : "");
    p->data = data;
    p->len = len;
    p->size = (enc && !ci_ncmp(enc, "base64", 6)) ? len * 3 / 4 : len;
}

static void parse_entity(const char *p, size_t n, struct mc_view *v, struct mbuf *text, int depth, int in_related);

/* multipart-এর অংশগুলো (শুরু, মাপ) */
static int split_multipart(const char *body, size_t n, const char *bnd, const char ***starts, size_t **lens)
{
    char delim[200];
    size_t dl, i = 0;
    const char *cur = NULL;
    int cnt = 0;
    const char **st = NULL;
    size_t *ln = NULL;
    snprintf(delim, sizeof(delim), "--%s", bnd);
    dl = strlen(delim);
    while (i + dl <= n) {
        if ((i == 0 || body[i - 1] == '\n') && !memcmp(body + i, delim, dl)) {
            const char *after = body + i + dl;
            int last = (size_t)(after - body) + 2 <= n && after[0] == '-' && after[1] == '-';
            if (cur) {
                size_t L = (size_t)(body + i - cur);
                if (L >= 2 && cur[L - 2] == '\r' && cur[L - 1] == '\n') L -= 2;
                else if (L >= 1 && cur[L - 1] == '\n') L -= 1;
                st = (const char **)realloc(st, sizeof(*st) * (size_t)(cnt + 1));
                ln = (size_t *)realloc(ln, sizeof(*ln) * (size_t)(cnt + 1));
                if (!st || !ln) break;
                st[cnt] = cur;
                ln[cnt] = L;
                cnt++;
            }
            if (last) { cur = NULL; break; }
            {
                const char *nl = memchr(after, '\n', n - (size_t)(after - body));
                if (!nl) break;
                cur = nl + 1;
                i = (size_t)(cur - body);
                continue;
            }
        }
        i++;
    }
    if (cur && cur < body + n) {                       /* শেষ সীমানা না থাকলেও */
        st = (const char **)realloc(st, sizeof(*st) * (size_t)(cnt + 1));
        ln = (size_t *)realloc(ln, sizeof(*ln) * (size_t)(cnt + 1));
        if (st && ln) { st[cnt] = cur; ln[cnt] = (size_t)(body + n - cur); cnt++; }
    }
    *starts = st;
    *lens = ln;
    return cnt;
}

static void header_split(const char *p, size_t n, size_t *hl, const char **body, size_t *bl)
{
    size_t i;
    for (i = 0; i < n; i++) {
        if (p[i] == '\n' && (i + 1 < n && p[i + 1] == '\n')) { *hl = i + 1; *body = p + i + 2; *bl = n - i - 2; return; }
        if (p[i] == '\n' && i + 2 < n && p[i + 1] == '\r' && p[i + 2] == '\n') { *hl = i + 1; *body = p + i + 3; *bl = n - i - 3; return; }
    }
    *hl = n; *body = p + n; *bl = 0;
}

static void add_text(struct mbuf *text, const char *ctype, const char *charset, const char *enc, const char *data, size_t len, int *html)
{
    struct mbuf raw = { 0 }, utf = { 0 };
    decode_body(enc, data, len, &raw);
    mc_to_utf8(&utf, charset, (const unsigned char *)(raw.p ? raw.p : ""), raw.n);
    mb_free(&raw);
    if (text->n) mb_str(text, "\n\n----------\n\n");
    if (!ci_ncmp(ctype, "text/html", 9)) { mc_html_to_text(text, utf.p ? utf.p : "", utf.n); if (html) *html = 1; }
    else {
        size_t i;
        for (i = 0; i < utf.n; i++) if (utf.p[i] != '\r') mb_add(text, utf.p + i, 1);
    }
    mb_free(&utf);
}

static void parse_entity(const char *p, size_t n, struct mc_view *v, struct mbuf *text, int depth, int in_related)
{
    size_t hl, bl;
    const char *body;
    char *ct, *cte, *cd, *cid;
    char ctype[96] = "text/plain", charset[48] = "", fname[256] = "";
    header_split(p, n, &hl, &body, &bl);
    ct = hdr_get(p, hl, "Content-Type");
    cte = hdr_get(p, hl, "Content-Transfer-Encoding");
    cd = hdr_get(p, hl, "Content-Disposition");
    cid = hdr_get(p, hl, "Content-ID");
    if (ct) {
        size_t k = strcspn(ct, "; \t");
        if (k >= sizeof(ctype)) k = sizeof(ctype) - 1;
        memcpy(ctype, ct, k);
        ctype[k] = '\0';
        { char *c; for (c = ctype; *c; c++) *c = (char)tolower((unsigned char)*c); }
        ct_param(ct, "charset", charset, sizeof(charset));
    }
    if (!(cd && ct_param(cd, "filename", fname, sizeof(fname)))) ct_param(ct, "name", fname, sizeof(fname));
    if (fname[0] && strstr(fname, "=?")) { char *d = mc_decode_header(fname); snprintf(fname, sizeof(fname), "%s", d); free(d); }

    if (!strncmp(ctype, "multipart/", 10) && depth < 12) {
        char bnd[160];
        const char **st = NULL;
        size_t *ln = NULL;
        int cnt, i;
        if (ct_param(ct, "boundary", bnd, sizeof(bnd)) && (cnt = split_multipart(body, bl, bnd, &st, &ln)) > 0) {
            if (!strcmp(ctype, "multipart/alternative")) {
                /* plain থাকলে সেটা (লেখার জন্য ভালো), নইলে html, নইলে শেষটা */
                int pick = -1, html = -1, cal = -1;
                for (i = 0; i < cnt; i++) {
                    size_t h2, b2;
                    const char *bb;
                    char *c2;
                    header_split(st[i], ln[i], &h2, &bb, &b2);
                    c2 = hdr_get(st[i], h2, "Content-Type");
                    if (!c2 || !ci_ncmp(c2, "text/plain", 10)) { if (b2 > 2) pick = i; }
                    else if (!ci_ncmp(c2, "text/html", 9) || !ci_ncmp(c2, "multipart/", 10)) { if (html < 0 || !ci_ncmp(c2, "multipart/", 10)) html = i; }
                    else if (!ci_ncmp(c2, "text/calendar", 13)) cal = i;     /* rozmail 2.0: আমন্ত্রণ */
                    free(c2);
                }
                if (pick < 0) pick = html >= 0 ? html : cnt - 1;
                parse_entity(st[pick], ln[pick], v, text, depth + 1, in_related);
                if (cal >= 0 && cal != pick) parse_entity(st[cal], ln[cal], v, text, depth + 1, 0);   /* invite.ics অংশ হিসেবে */
                /* বিকল্পের ভেতরে related-এর ছবি থাকলে (html বাছাই না হলেও) — বাদ */
            } else {
                for (i = 0; i < cnt; i++)
                    parse_entity(st[i], ln[i], v, text, depth + 1, !strcmp(ctype, "multipart/related"));
            }
        } else {
            add_text(text, "text/plain", charset, cte, body, bl, NULL);
        }
        free(st);
        free(ln);
    } else {
        int is_att = cd && !ci_ncmp(cd, "attachment", 10);
        int is_text = !strcmp(ctype, "text/plain") || !strcmp(ctype, "text/html");
        if (is_text && !is_att && !fname[0]) {
            add_text(text, ctype, charset, cte, body, bl, &v->was_html);
        } else if (!(in_related && cid && !is_att)) {     /* html-এর ভেতরের ছবি বাদ */
            char nm[256];
            if (fname[0]) snprintf(nm, sizeof(nm), "%s", fname);
            else if (!strcmp(ctype, "message/rfc822")) snprintf(nm, sizeof(nm), "message-%d.eml", v->nparts + 1);
            else if (!strcmp(ctype, "text/calendar")) snprintf(nm, sizeof(nm), "invite.ics");
            else {
                const char *sl = strchr(ctype, '/');
                snprintf(nm, sizeof(nm), "part-%d.%s", v->nparts + 1, sl && strlen(sl + 1) < 8 ? sl + 1 : "bin");
            }
            add_part(v, nm, ctype, cte, body, bl);
        }
    }
    free(ct); free(cte); free(cd); free(cid);
}

int mc_parse(const char *msg, size_t len, struct mc_view *v)
{
    size_t hl, bl;
    const char *body;
    struct mbuf text = { 0 };
    char *r;
    memset(v, 0, sizeof(*v));
    header_split(msg, len, &hl, &body, &bl);
#define DEC(field, name) do { r = hdr_get(msg, hl, name); v->field = mc_decode_header(r); free(r); } while (0)
    DEC(from, "From");
    DEC(to, "To");
    DEC(cc, "Cc");
    DEC(subject, "Subject");
    DEC(date, "Date");
    DEC(reply_to, "Reply-To");
#undef DEC
    r = hdr_get(msg, hl, "Message-ID"); v->msgid = r ? r : xstrndup("", 0);
    r = hdr_get(msg, hl, "References"); v->references = r ? r : xstrndup("", 0);
    parse_entity(msg, len, v, &text, 0, 0);
    v->text = mb_take(&text);
    return 0;
}

void mc_view_free(struct mc_view *v)
{
    free(v->from); free(v->to); free(v->cc); free(v->subject); free(v->date);
    free(v->msgid); free(v->references); free(v->reply_to); free(v->text); free(v->parts);
    memset(v, 0, sizeof(*v));
}

/* ধাপ ৩১গ: বড় মেইল — কোন অংশগুলো লেখা */
void mc_pick_text_parts(const struct mc_bpart *parts, int n, int *want)
{
    int i, j;
    for (i = 0; i < n; i++)
        want[i] = !parts[i].attach && !parts[i].related_inline &&
                  (!strcmp(parts[i].type, "text/plain") || !strcmp(parts[i].type, "text/html"));
    for (i = 0; i < n; i++) {                               /* alternative: plain থাকলে html বাদ */
        if (!want[i] || !parts[i].alt || strcmp(parts[i].type, "text/html")) continue;
        for (j = 0; j < n; j++)
            if (j != i && want[j] && parts[j].alt == parts[i].alt && !strcmp(parts[j].type, "text/plain") && parts[j].size > 2) {
                want[i] = 0;
                break;
            }
    }
}

int mc_view_from_structure(struct mc_view *v, const char *hdr, size_t hlen, const struct mc_bpart *parts, int n,
                           char *const *texts, const size_t *tlens)
{
    struct mbuf text = { 0 };
    int i;
    mc_parse(hdr, hlen, v);                                 /* শুধু হেডার (লেখা খালি) */
    free(v->text);
    v->text = NULL;
    for (i = 0; i < n; i++) {
        if (texts && texts[i]) add_text(&text, parts[i].type, parts[i].charset, parts[i].enc, texts[i], tlens[i], &v->was_html);
        else if (parts[i].attach && !parts[i].related_inline) {
            struct mc_part *pp;
            char nm[256];
            if (parts[i].name[0]) snprintf(nm, sizeof nm, "%s", parts[i].name);
            else {
                const char *sl = strchr(parts[i].type, '/');
                snprintf(nm, sizeof nm, "part-%d.%s", v->nparts + 1, sl && strlen(sl + 1) < 8 ? sl + 1 : "bin");
            }
            add_part(v, nm, parts[i].type, parts[i].enc, NULL, 0);
            pp = &v->parts[v->nparts - 1];
            snprintf(pp->section, sizeof pp->section, "%s", parts[i].section);
            pp->lazy = 1;
            pp->size = !strcmp(parts[i].enc, "base64") ? (size_t)parts[i].size * 3 / 4 : (size_t)parts[i].size;
        }
    }
    v->text = mb_take(&text);
    return 0;
}

int mc_part_save(const struct mc_part *p, const char *path, char *err)
{
    struct mbuf b = { 0 };
    int fd;
    size_t off = 0;
    decode_body(p->enc, p->data, p->len, &b);
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) { snprintf(err, MC_ERR, "%s: %s", path, strerror(errno)); mb_free(&b); return -1; }
    while (off < b.n) {
        ssize_t w = write(fd, b.p + off, b.n - off);
        if (w <= 0) { snprintf(err, MC_ERR, "%s: %s", path, strerror(errno)); close(fd); mb_free(&b); return -1; }
        off += (size_t)w;
    }
    close(fd);
    mb_free(&b);
    return 0;
}

/* ---------- HTML → লেখা ---------- */
static const struct { const char *name; unsigned cp; } ENT[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", ' ' },
    { "copy", 0xA9 }, { "reg", 0xAE }, { "trade", 0x2122 }, { "hellip", 0x2026 }, { "mdash", 0x2014 },
    { "ndash", 0x2013 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 }, { "ldquo", 0x201C }, { "rdquo", 0x201D },
    { "bull", 0x2022 }, { "middot", 0xB7 }, { "euro", 0x20AC }, { "pound", 0xA3 }, { "zwnj", 0x200C },
    { "zwj", 0x200D }, { "times", 0xD7 }, { "laquo", 0xAB }, { "raquo", 0xBB }, { "deg", 0xB0 }
};

static void html_nl(struct mbuf *o, int want)
{
    int have = 0;
    size_t i = o->n;
    while (o->n && o->p[o->n - 1] == ' ') o->p[--o->n] = '\0';
    i = o->n;
    while (i > 0 && o->p[i - 1] == '\n') { have++; i--; }
    if (o->n == 0) return;
    while (have < want) { mb_add(o, "\n", 1); have++; }
}

void mc_html_to_text(struct mbuf *o, const char *h, size_t n)
{
    size_t i = 0;
    int skip = 0, pre = 0, space = 0;
    char href[512] = "";
    size_t link_start = 0;
    while (i < n) {
        char c = h[i];
        if (c == '<') {
            size_t j = i + 1, k;
            char tag[16];
            int close = 0;
            if (i + 4 <= n && !strncmp(h + i, "<!--", 4)) {
                const char *e = NULL;
                size_t q;
                for (q = i + 4; q + 3 <= n; q++) if (!strncmp(h + q, "-->", 3)) { e = h + q; break; }
                i = e ? (size_t)(e - h) + 3 : n;
                continue;
            }
            if (j < n && h[j] == '/') { close = 1; j++; }
            for (k = 0; j < n && k + 1 < sizeof(tag) && (isalnum((unsigned char)h[j])); j++) tag[k++] = (char)tolower((unsigned char)h[j]);
            tag[k] = '\0';
            /* ট্যাগের শেষ (উদ্ধৃতির ভেতরের '>' বাদ) */
            {
                size_t q = j;
                char quote = 0;
                const char *attr = h + j;
                size_t alen;
                while (q < n && (quote || h[q] != '>')) {
                    if (quote && h[q] == quote) quote = 0;
                    else if (!quote && (h[q] == '"' || h[q] == '\'')) quote = h[q];
                    q++;
                }
                alen = (size_t)(h + q - attr);
                i = q < n ? q + 1 : n;
                if (!strcmp(tag, "style") || !strcmp(tag, "script") || !strcmp(tag, "head") || !strcmp(tag, "title")) {
                    skip = close ? (skip > 0 ? skip - 1 : 0) : skip + 1;
                    continue;
                }
                if (skip) continue;
                if (!strcmp(tag, "br")) { while (o->n && o->p[o->n - 1] == ' ') o->p[--o->n] = '\0'; mb_add(o, "\n", 1); space = 0; }
                else if (!strcmp(tag, "p") || !strcmp(tag, "div") || !strcmp(tag, "table") || !strcmp(tag, "blockquote") ||
                         !strcmp(tag, "h1") || !strcmp(tag, "h2") || !strcmp(tag, "h3") || !strcmp(tag, "h4") ||
                         !strcmp(tag, "ul") || !strcmp(tag, "ol") || !strcmp(tag, "hr"))
                    html_nl(o, (!strcmp(tag, "div")) ? 1 : 2), space = 0;
                else if (!strcmp(tag, "tr")) html_nl(o, 1), space = 0;
                else if (!strcmp(tag, "li") && !close) { html_nl(o, 1); mb_str(o, "  \xE2\x80\xA2 "); space = 0; }
                else if ((!strcmp(tag, "td") || !strcmp(tag, "th")) && !close) { if (o->n && o->p[o->n - 1] != '\n') mb_str(o, "  "); }
                else if (!strcmp(tag, "pre")) pre = !close;
                else if (!strcmp(tag, "a")) {
                    if (!close) {
                        const char *hr = ci_find(attr, alen, "href=");
                        href[0] = '\0';
                        if (hr) {
                            const char *s = hr + 5;
                            char qch = (*s == '"' || *s == '\'') ? *s++ : 0;
                            size_t L = 0;
                            while (s < h + i && L + 1 < sizeof(href) && (qch ? *s != qch : (*s != ' ' && *s != '>'))) href[L++] = *s++;
                            href[L] = '\0';
                        }
                        link_start = o->n;
                    } else if (href[0] && (!strncmp(href, "http", 4))) {
                        /* লিংকের লেখা আর ঠিকানা আলাদা হলে ঠিকানাও */
                        size_t L = o->n - link_start;
                        if (L == 0 || strncmp(o->p + link_start, href, L)) mb_printf(o, " <%s>", href);
                        href[0] = '\0';
                    }
                }
                if (!strcmp(tag, "h1") || !strcmp(tag, "h2") || !strcmp(tag, "h3")) { if (close) html_nl(o, 2); }
            }
            continue;
        }
        if (skip) { i++; continue; }
        if (c == '&') {
            size_t j = i + 1, k = 0;
            char nm[12];
            while (j < n && k + 1 < sizeof(nm) && h[j] != ';' && h[j] != ' ' && h[j] != '<') nm[k++] = h[j++];
            nm[k] = '\0';
            if (j < n && h[j] == ';') {
                unsigned cp = 0;
                size_t e;
                if (nm[0] == '#') cp = (unsigned)((nm[1] == 'x' || nm[1] == 'X') ? strtoul(nm + 2, NULL, 16) : strtoul(nm + 1, NULL, 10));
                else for (e = 0; e < sizeof(ENT) / sizeof(ENT[0]); e++) if (!strcmp(nm, ENT[e].name)) { cp = ENT[e].cp; break; }
                if (cp) {
                    if (cp == ' ' || cp == 0xA0) { if (!space) mb_add(o, " ", 1); space = 1; }
                    else { put_utf8(o, cp); space = 0; }
                    i = j + 1;
                    continue;
                }
            }
            mb_add(o, "&", 1);
            space = 0;
            i++;
            continue;
        }
        if (!pre && (c == ' ' || c == '\t' || c == '\r' || c == '\n')) {
            if (!space && o->n && o->p[o->n - 1] != '\n') mb_add(o, " ", 1);
            space = 1;
            i++;
            continue;
        }
        if (c != '\r') mb_add(o, &c, 1);
        space = 0;
        i++;
    }
    while (o->n && (o->p[o->n - 1] == ' ' || o->p[o->n - 1] == '\n')) o->p[--o->n] = '\0';
}

/* ====================================================================== */
/*  তারিখ, নাম                                                             */
/* ====================================================================== */
static long days_from_civil(long y, int m, int d)
{
    long era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

long mc_parse_imap_date(const char *s)
{
    static const char *M = "JanFebMarAprMayJunJulAugSepOctNovDec";
    int d, y, hh, mm, ss, mon = 0, i;
    char mn[4] = "", sign = '+';
    int off = 0;
    long t;
    while (*s == ' ') s++;
    if (sscanf(s, "%d-%3s-%d %d:%d:%d %c%d", &d, mn, &y, &hh, &mm, &ss, &sign, &off) < 6) return 0;
    for (i = 0; i < 12; i++) if (!ci_ncmp(M + i * 3, mn, 3)) { mon = i + 1; break; }
    if (!mon) return 0;
    t = days_from_civil(y, mon, d) * 86400L + hh * 3600L + mm * 60L + ss;
    t -= (sign == '-' ? -1 : 1) * ((off / 100) * 3600L + (off % 100) * 60L);
    return t;
}

long mc_local_offset(void) { return local_offset(); }      /* rozmail 2.0: তারিখের দল */

void mc_format_date(long t, char *out, size_t size, int full)
{
    static const char *M[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    static const char *D[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    long off = local_offset();
    time_t tt = (time_t)(t + off), now = time(NULL) + off;
    struct tm a, b;
    if (!t) { snprintf(out, size, "-"); return; }
    gmtime_r(&tt, &a);
    gmtime_r(&now, &b);
    if (full) snprintf(out, size, "%s %d %s %d, %02d:%02d", D[a.tm_wday], a.tm_mday, M[a.tm_mon], a.tm_year + 1900, a.tm_hour, a.tm_min);
    else if (a.tm_year == b.tm_year && a.tm_yday == b.tm_yday) snprintf(out, size, "%02d:%02d", a.tm_hour, a.tm_min);
    else if (a.tm_year == b.tm_year) snprintf(out, size, "%d %s", a.tm_mday, M[a.tm_mon]);
    else snprintf(out, size, "%d %s %d", a.tm_mday, M[a.tm_mon], a.tm_year + 1900);
}

void mc_safe_name(const char *in, char *out, size_t size)
{
    size_t n = 0;
    for (; *in && n + 1 < size; in++) {
        unsigned char c = (unsigned char)*in;
        out[n++] = (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' ||
                    c == '|' || c < 32) ? '_' : (char)c;
    }
    out[n] = '\0';
    if (!n || !strcmp(out, ".") || !strcmp(out, "..")) snprintf(out, size, "file");
}

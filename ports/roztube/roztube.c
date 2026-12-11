/* rozTube 1.0 — rozOS-এর YouTube অ্যাপ (ধাপ ৩৩জ, rozpkg প্যাকেজ "roztube")
 *
 *   roztube                    জানালা: খোঁজা, ছবিসহ ফল, চালানো, নামিয়ে রাখা
 *   roztube "খোঁজার কথা"       শুরুতেই খোঁজে
 *   roztube URL                YouTube-এর লিংক (watch?v=, youtu.be/, shorts/) বা যেকোনো ভিডিও লিংক চালায়
 *   roztube --download URL PART FINAL   (ভেতরের কাজ) URL নামিয়ে PART-এ, শেষে FINAL নামে
 *
 * YouTube-এর তথ্য আসে Invidious API থেকে (https://docs.invidious.io/api/) — YouTube-এর নিজের API-তে
 * key আর Google অ্যাকাউন্ট লাগে, আর ওয়েবসাইট JavaScript ছাড়া চলে না। Invidious সার্ভার ভিডিও নিজের
 * মাধ্যমে পাঠায় (local=true), তাই rozOS-এ সাধারণ HTTPS দিয়েই MP4 (H.264 + AAC, সাধারণত 360p) আসে।
 * সার্ভারের তালিকা: Settings-এ দেওয়া নিজের সার্ভার → শেষ যেটা চলেছিল → জানা পাবলিক সার্ভার →
 * api.invidious.io-র তালিকা। একটা না চললে পরেরটা (পাবলিক সার্ভার প্রায়ই বন্ধ বা ব্যস্ত থাকে)।
 *
 * চালানো: ভিডিও $HOME/Videos/rozTube-এ নামে (আলাদা প্রক্রিয়া, রেঞ্জ দিয়ে ছেঁড়া জায়গা থেকে আবার),
 * ১ MB আসতেই rozplay --follow দিয়ে চালু — নামা শেষ হওয়ার আগেই দেখা যায়, আর পরে Saved-এ থাকে।
 *
 * নকশা: নেটওয়ার্কের সব কাজ (খোঁজা, ছবি, ভিডিওর ঠিকানা) একটা কর্মী-থ্রেডে, একটার পর একটা
 * (librozhttp-এর TLS একসাথে দুই থ্রেডে নয়); জানালা কখনো আটকায় না।
 *
 *   কী: Enter = খোঁজা, Ctrl+F = খোঁজার ঘর, F5 = আবার, PgUp/PgDn/চাকা = সরানো, Ctrl+Q = বন্ধ
 *   বানানো (rozOS-এ): make   (tcc roztube.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <dirent.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhttp.h>

#define APP      "rozTube"
#define VERSION  "1.1.0"
#define MAXV     120            /* ফলের সর্বোচ্চ সংখ্যা */
#define MAXI     24             /* সার্ভারের তালিকা */
#define TW       256            /* ছবির মাপ (16:9) */
#define TH       144
#define CW       (TW + 20)      /* কার্ডের ঘর */
#define CH       (TH + 92)
#define TOP_H    (UI_MENUBAR_H + 48)
#define START_AT (1024 * 1024)  /* এতটা নামলে rozplay চালু */

static const char *DEFAULT_INST[] = {
    "https://inv.nadeko.net", "https://invidious.nerdvpn.de",
    "https://yt.chocolatemoo53.com", "https://invidious.tiekoetter.com",
};
#define INST_LIST_URL "https://api.invidious.io/instances.json?sort_by=type,users"

/* ====================================================================== */
/*  ছোট JSON পাঠক (শুধু পড়া; মান খুঁজে বের করা)                          */
/* ====================================================================== */
static const char *js_ws(const char *p) { while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; return p; }

/* একটা মান পার হওয়া — পরের অক্ষর (ভুল হলে NULL) */
static const char *js_skip(const char *p)
{
    int depth = 0;
    p = js_ws(p);
    if (!p || !*p) return NULL;
    for (;;) {
        if (!*p) return NULL;
        if (*p == '"') {
            for (p++; *p && *p != '"'; p++) if (*p == '\\' && p[1]) p++;
            if (!*p) return NULL;
            p++;
        } else if (*p == '{' || *p == '[') { depth++; p++; }
        else if (*p == '}' || *p == ']') { if (depth == 0) return p; depth--; p++; }
        else if (depth == 0) {
            while (*p && *p != ',' && *p != '}' && *p != ']' && !isspace((unsigned char)*p)) p++;
            return p;
        } else p++;
        if (depth == 0) return p;
    }
}

/* বস্তু ({...}) থেকে ওপরের স্তরের key-র মান */
static const char *js_get(const char *obj, const char *key)
{
    const char *p = js_ws(obj);
    size_t kl = strlen(key);
    if (!p || *p != '{') return NULL;
    p++;
    for (;;) {
        const char *k, *ke;
        p = js_ws(p);
        if (!p || *p != '"') return NULL;
        k = p + 1;
        if (!(p = js_skip(p))) return NULL;
        ke = p - 1;                                  /* শেষের " */
        p = js_ws(p);
        if (*p != ':') return NULL;
        p = js_ws(p + 1);
        if ((size_t)(ke - k) == kl && !strncmp(k, key, kl)) return p;
        if (!(p = js_skip(p))) return NULL;
        p = js_ws(p);
        if (*p == ',') { p++; continue; }
        return NULL;
    }
}

/* তালিকার ([...]) প্রথম উপাদান (it = NULL) বা পরেরটা; শেষ হলে NULL */
static const char *js_next(const char *arr, const char *it)
{
    const char *p;
    if (!it) {
        p = js_ws(arr);
        if (!p || *p != '[') return NULL;
        p = js_ws(p + 1);
        return (*p == ']' || !*p) ? NULL : p;
    }
    p = js_skip(it);
    if (!p) return NULL;
    p = js_ws(p);
    if (*p != ',') return NULL;
    p = js_ws(p + 1);
    return *p ? p : NULL;
}

static void put_utf8(char **o, char *end, unsigned cp)
{
    char b[4];
    int n, i;
    if (cp < 0x80) { b[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { b[0] = (char)(0xC0 | cp >> 6); b[1] = (char)(0x80 | (cp & 63)); n = 2; }
    else if (cp < 0x10000) { b[0] = (char)(0xE0 | cp >> 12); b[1] = (char)(0x80 | ((cp >> 6) & 63)); b[2] = (char)(0x80 | (cp & 63)); n = 3; }
    else { b[0] = (char)(0xF0 | cp >> 18); b[1] = (char)(0x80 | ((cp >> 12) & 63)); b[2] = (char)(0x80 | ((cp >> 6) & 63)); b[3] = (char)(0x80 | (cp & 63)); n = 4; }
    if (*o + n >= end) return;
    for (i = 0; i < n; i++) *(*o)++ = b[i];
}

/* স্ট্রিং মান (\uXXXX সহ খুলে UTF-8-এ); স্ট্রিং না হলে 0 */
static int js_str(const char *v, char *out, size_t size)
{
    char *o = out, *end = out + size - 1;
    if (!v || *v != '"' || size == 0) { if (size) out[0] = 0; return 0; }
    for (v++; *v && *v != '"'; v++) {
        if (*v == '\\' && v[1]) {
            v++;
            switch (*v) {
            case 'n': if (o < end) *o++ = ' '; break;
            case 't': case 'r': if (o < end) *o++ = ' '; break;
            case 'b': case 'f': break;
            case 'u': {
                unsigned cp = 0, lo = 0;
                if (sscanf(v + 1, "%4x", &cp) != 1) break;
                v += 4;
                if (cp >= 0xD800 && cp < 0xDC00 && v[1] == '\\' && v[2] == 'u' && sscanf(v + 3, "%4x", &lo) == 1) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    v += 6;
                }
                put_utf8(&o, end + 1, cp);
                break;
            }
            default: if (o < end) *o++ = *v;
            }
        } else if (o < end) *o++ = *v;
    }
    *o = 0;
    return 1;
}

static double js_num(const char *v, double def)
{
    if (!v) return def;
    if (*v == '"') v++;
    if (*v == '-' || isdigit((unsigned char)*v)) return atof(v);
    return def;
}

static int js_true(const char *v) { return v && !strncmp(v, "true", 4); }

/* ====================================================================== */
/*  HTTP                                                                  */
/* ====================================================================== */
struct buf { char *p; size_t n, cap; };

static void on_data(void *ctx, const void *data, size_t len)
{
    struct buf *b = ctx;
    if (b->n + len + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 16384;
        char *np;
        while (nc < b->n + len + 1) nc *= 2;
        if (nc > 8u * 1024 * 1024) return;
        if (!(np = realloc(b->p, nc))) return;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, data, len);
    b->n += len;
    b->p[b->n] = 0;
}

static int http_get_buf(const char *url, struct buf *b, char *err, size_t es)
{
    struct rozhttp_opts o;
    struct rozhttp_result r;
    struct rozhttp_req q;
    memset(&o, 0, sizeof o);
    memset(&r, 0, sizeof r);
    memset(&q, 0, sizeof q);
    memset(b, 0, sizeof *b);
    o.header_fd = -1;
    o.on_data = on_data;
    o.on_data_ctx = b;
    q.headers = "Accept: application/json, image/*;q=0.9, */*;q=0.5\r\n";
    q.compressed = 1;
    if (rozhttp_request(url, &q, -1, &o, &r) < 0 || r.status != 200 || !b->p) {
        if (r.status && r.status != 200) snprintf(err, es, "HTTP %d", r.status);
        else snprintf(err, es, "%s", r.error[0] ? r.error : "empty reply");
        free(b->p);
        memset(b, 0, sizeof *b);
        return -1;
    }
    return 0;
}

static void url_encode(const char *s, char *out, size_t size)
{
    static const char hx[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; *s && o + 4 < size; s++) {
        unsigned char c = (unsigned char)*s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out[o++] = (char)c;
        else if (c == ' ') out[o++] = '+';
        else { out[o++] = '%'; out[o++] = hx[c >> 4]; out[o++] = hx[c & 15]; }
    }
    out[o] = 0;
}

/* ====================================================================== */
/*  অবস্থা (কর্মী-থ্রেড ↔ জানালা) — সব mtx-এর নিচে                        */
/* ====================================================================== */
struct video {
    char id[16];
    char title[200];
    char author[100];
    char when[40];
    int secs, live;
    long long views;
    gfx_surface *thumb;
    int tstate;                 /* 0 = আনা হয়নি, 1 = আনা হচ্ছে, 2 = আছে, 3 = পাওয়া গেল না */
};

static pthread_mutex_t mtx = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cnd = PTHREAD_COND_INITIALIZER;
static struct video g_v[MAXV];
static int g_nv, g_gen, g_more;            /* g_more = আরও পাতা থাকতে পারে */
static int g_quit;
static int w_search, w_page, w_append;     /* খোঁজার অনুরোধ */
static char w_query[256];
static int w_resolve;                      /* ভিডিওর ঠিকানার অনুরোধ */
static char w_rid[16], w_rurl[ROZHTTP_URL_MAX], w_rtitle[200];
static int w_rmode;                        /* 1 = চালাও, 2 = শুধু নামাও */
static int w_busy;                         /* 1 = খুঁজছে, 2 = ভিডিও খুঁজছে */
static char g_status[300] = "Search YouTube, or paste a video link and press Enter.";
static int g_status_err;

struct resolved {
    int ready, ok, mode;
    char id[16], title[200], url[ROZHTTP_URL_MAX], err[240];
    long long size;
    char aurl[ROZHTTP_URL_MAX];          /* 1.1: শব্দ আলাদা ফাইলে (YouTube adaptive); "" = একসাথে */
    long long asize;
};
/* 1.1: শেষ ব্যর্থতার পুরো বিবরণ (প্রতিটা সার্ভার কেন পারল না) — "Copy" দিয়ে কপি করা যায় */
static char g_errlog[4096];
static struct resolved g_res;

/* সার্ভার */
static char g_inst[MAXI][128];
static int g_ninst, g_cur, g_list_fetched;
static char g_server[128];                 /* Settings-এ দেওয়া নিজের সার্ভার ("" = নিজে বাছাই) */
static char g_last[128];                   /* শেষ যেটা চলেছিল */

/* ====================================================================== */
/*  সেটিংস ($HOME/.config/roztube.conf)                                    */
/* ====================================================================== */
static const char *home_dir(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static void conf_path(char *out, size_t n) { snprintf(out, n, "%s/.config/roztube.conf", home_dir()); }

static void save_conf(void)
{
    char p[512], d[512];
    FILE *f;
    snprintf(d, sizeof d, "%s/.config", home_dir());
    mkdir(d, 0755);
    conf_path(p, sizeof p);
    if (!(f = fopen(p, "w"))) return;
    fprintf(f, "# rozTube settings\nserver=%s\nlast=%s\n", g_server, g_last);
    fclose(f);
}

static void load_conf(void)
{
    char p[512], line[300];
    FILE *f;
    conf_path(p, sizeof p);
    if (!(f = fopen(p, "r"))) return;
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!strncmp(line, "server=", 7)) snprintf(g_server, sizeof g_server, "%s", line + 7);
        else if (!strncmp(line, "last=", 5)) snprintf(g_last, sizeof g_last, "%s", line + 5);
    }
    fclose(f);
}

static void inst_add(const char *u)
{
    char t[128];
    size_t l;
    int i;
    if (!u || !*u || g_ninst >= MAXI) return;
    if (strncmp(u, "http://", 7) && strncmp(u, "https://", 8)) snprintf(t, sizeof t, "https://%s", u);
    else snprintf(t, sizeof t, "%s", u);
    l = strlen(t);
    while (l && t[l - 1] == '/') t[--l] = 0;
    for (i = 0; i < g_ninst; i++) if (!strcmp(g_inst[i], t)) return;
    snprintf(g_inst[g_ninst++], sizeof g_inst[0], "%s", t);
}

static void inst_build(void)
{
    size_t i;
    g_ninst = 0;
    g_cur = 0;
    g_list_fetched = 0;
    inst_add(g_server);
    inst_add(g_last);
    for (i = 0; i < sizeof DEFAULT_INST / sizeof DEFAULT_INST[0]; i++) inst_add(DEFAULT_INST[i]);
}

/* api.invidious.io থেকে আরও সার্ভার (API চালু আর https) */
static void inst_fetch_list(void)
{
    struct buf b;
    char err[160];
    const char *it = NULL;
    g_list_fetched = 1;
    if (http_get_buf(INST_LIST_URL, &b, err, sizeof err) < 0) return;
    while ((it = js_next(b.p, it)) != NULL) {
        const char *info = js_next(it, js_next(it, NULL));       /* ["domain", {...}] */
        char type[16], uri[128];
        if (!info || !js_true(js_get(info, "api"))) continue;
        js_str(js_get(info, "type"), type, sizeof type);
        if (strcmp(type, "https")) continue;
        if (js_str(js_get(info, "uri"), uri, sizeof uri)) inst_add(uri);
    }
    free(b.p);
}

/* সার্ভারগুলোর একটা থেকে API-র JSON; সফল হলে 0 (g_cur = যেটা চলল) */
static int api_get(const char *path, struct buf *b, char *err, size_t es)
{
    int tried = 0, k, round;
    char e1[200] = "";
    for (round = 0; round < 2; round++) {
        for (k = 0; k < g_ninst; k++) {
            int i = (g_cur + k) % g_ninst;
            char url[ROZHTTP_URL_MAX];
            const char *p;
            if (round == 1 && i < tried) continue;
            snprintf(url, sizeof url, "%s%s", g_inst[i], path);
            pthread_mutex_lock(&mtx);
            snprintf(g_status, sizeof g_status, "Asking %s ...", g_inst[i] + (strncmp(g_inst[i], "https://", 8) ? 7 : 8));
            g_status_err = 0;
            pthread_mutex_unlock(&mtx);
            if (http_get_buf(url, b, e1, sizeof e1) < 0) continue;
            p = js_ws(b->p);
            if (*p != '[' && *p != '{') {
                snprintf(e1, sizeof e1, "not an API answer (the server may block apps)");
                free(b->p); memset(b, 0, sizeof *b);
                continue;
            }
            if (*p == '{' && js_get(p, "error")) {
                char m[160];
                js_str(js_get(p, "error"), m, sizeof m);
                snprintf(e1, sizeof e1, "%s", m);
                free(b->p); memset(b, 0, sizeof *b);
                continue;
            }
            if (g_cur != i || strcmp(g_last, g_inst[i])) {
                g_cur = i;
                snprintf(g_last, sizeof g_last, "%s", g_inst[i]);
                save_conf();
            }
            return 0;
        }
        if (round == 0) {                          /* সবগুলো ব্যর্থ — নতুন তালিকা একবার */
            if (g_list_fetched) break;
            tried = g_ninst;
            pthread_mutex_lock(&mtx);
            snprintf(g_status, sizeof g_status, "Looking for more Invidious servers ...");
            pthread_mutex_unlock(&mtx);
            inst_fetch_list();
            if (g_ninst <= tried) break;
            g_cur = 0;
        }
    }
    snprintf(err, es, "No Invidious server answered (last: %s). Try again later, or set your own server in Settings.", e1);
    return -1;
}

/* ====================================================================== */
/*  কর্মী-থ্রেড: খোঁজা, ভিডিওর ঠিকানা, ছবি                                */
/* ====================================================================== */
static int do_search(const char *q, int page, struct video *out, int max, char *err, size_t es)
{
    char enc[600], path[900];
    struct buf b;
    const char *it = NULL;
    int n = 0;
    url_encode(q, enc, sizeof enc);
    snprintf(path, sizeof path, "/api/v1/search?q=%s&type=video&page=%d"
             "&fields=type,title,videoId,author,lengthSeconds,viewCount,publishedText,liveNow", enc, page);
    if (api_get(path, &b, err, es) < 0) return -1;
    while (n < max && (it = js_next(b.p, it)) != NULL) {
        struct video *v = &out[n];
        char type[16] = "video";
        if (*it != '{') continue;
        js_str(js_get(it, "type"), type, sizeof type);
        if (strcmp(type, "video")) continue;
        memset(v, 0, sizeof *v);
        if (!js_str(js_get(it, "videoId"), v->id, sizeof v->id) || !v->id[0]) continue;
        js_str(js_get(it, "title"), v->title, sizeof v->title);
        js_str(js_get(it, "author"), v->author, sizeof v->author);
        js_str(js_get(it, "publishedText"), v->when, sizeof v->when);
        v->secs = (int)js_num(js_get(it, "lengthSeconds"), 0);
        v->views = (long long)js_num(js_get(it, "viewCount"), -1);
        v->live = js_true(js_get(it, "liveNow"));
        n++;
    }
    free(b.p);
    return n;
}

/* ভিডিওর ফাইলের ঠিকানা আর মাপ (শরীর না পড়ে শুধু হেডার) */
static int probe(const char *url, char *final, size_t fs, long long *size, char *err, size_t es)
{
    struct rozhttp_opts o;
    struct rozhttp_result r;
    memset(&o, 0, sizeof o);
    memset(&r, 0, sizeof r);
    o.header_fd = -1;
    o.no_body = 1;
    o.max_redirects = 8;
    if (rozhttp_get(url, -1, &o, &r) < 0 || (r.status != 200 && r.status != 206)) {
        /* 1.1: আসল কারণও (যেমন "too many redirects", "redirect address too long") */
        int extra = r.error[0] && strncmp(r.error, "server answered", 15);
        if (r.status) snprintf(err, es, "HTTP %d%s%s", r.status, extra ? " - " : "", extra ? r.error : "");
        else snprintf(err, es, "%s", r.error[0] ? r.error : "no answer");
        return -1;
    }
    snprintf(final, fs, "%s", r.final_url[0] ? r.final_url : url);
    *size = r.content_length;
    return 0;
}

/* 1.1: একটা নির্দিষ্ট সার্ভারে API (ঘোরানো ছাড়া) */
static int inst_api(int i, const char *path, struct buf *b, char *err, size_t es)
{
    char url[ROZHTTP_URL_MAX];
    const char *p;
    snprintf(url, sizeof url, "%s%s", g_inst[i], path);
    if (http_get_buf(url, b, err, es) < 0) return -1;
    p = js_ws(b->p);
    if (*p != '[' && *p != '{') {
        snprintf(err, es, "not an API answer (the server may block apps)");
        free(b->p); memset(b, 0, sizeof *b);
        return -1;
    }
    if (*p == '{' && js_get(p, "error")) {
        char m[160];
        js_str(js_get(p, "error"), m, sizeof m);
        snprintf(err, es, "%s", m);
        free(b->p); memset(b, 0, sizeof *b);
        return -1;
    }
    return 0;
}

static void abs_url(int i, const char *u, char *out, size_t n)
{
    if (u[0] == '/') snprintf(out, n, "%s%s", g_inst[i], u);
    else snprintf(out, n, "%s", u);
}

/* একটা সার্ভারে: একসাথের MP4 → latest_version itag 18 → ছবি আর শব্দ আলাদা (adaptive)।
 * 0 = পেলাম, -1 = পারল না (why-তে কারণ), -2 = থামো (live) */
static int try_instance(int i, const char *id, struct resolved *o, char *why, size_t wn)
{
    char path[300], url[ROZHTTP_URL_MAX], e1[220] = "no combined MP4", e2[220] = "", e3[220] = "no separate formats";
    char vurl[ROZHTTP_URL_MAX] = "", aurl[ROZHTTP_URL_MAX] = "";
    struct buf b;
    snprintf(path, sizeof path, "/api/v1/videos/%s?local=true&fields=title,lengthSeconds,liveNow,formatStreams,adaptiveFormats", id);
    if (inst_api(i, path, &b, e1, sizeof e1) < 0) { snprintf(why, wn, "video info: %s", e1); return -1; }
    {
        char t[200] = "";
        const char *fs = js_get(b.p, "formatStreams"), *af = js_get(b.p, "adaptiveFormats"), *it = NULL;
        int best = -1, vbest = -1, abest = -1;
        if (js_str(js_get(b.p, "title"), t, sizeof t) && t[0]) snprintf(o->title, sizeof o->title, "%s", t);
        if (js_true(js_get(b.p, "liveNow"))) {
            snprintf(why, wn, "Live streams can't be played yet - only finished videos.");
            free(b.p);
            return -2;
        }
        /* একসাথের MP4 (H.264 + AAC) — itag 22 (720p) > 18 (360p) */
        url[0] = 0;
        while (fs && (it = js_next(fs, it)) != NULL) {
            char cont[16] = "", u[ROZHTTP_URL_MAX], res[16] = "";
            int itag = (int)js_num(js_get(it, "itag"), 0), score;
            js_str(js_get(it, "container"), cont, sizeof cont);
            js_str(js_get(it, "resolution"), res, sizeof res);
            if (!js_str(js_get(it, "url"), u, sizeof u) || !u[0]) continue;
            score = atoi(res) + (strcmp(cont, "mp4") ? 0 : 5000) + (itag == 22 ? 100 : itag == 18 ? 50 : 0);
            if (score > best) { best = score; abs_url(i, u, url, sizeof url); }
        }
        /* 1.1: আলাদা ছবি (H.264 MP4, ৭২০p পর্যন্ত — বেশি হলে CPU-তে ধীর) আর শব্দ (AAC m4a, না পেলে Opus) */
        it = NULL;
        while (af && (it = js_next(af, it)) != NULL) {
            char type[96] = "", u[ROZHTTP_URL_MAX], res[16] = "";
            int itag = (int)js_num(js_get(it, "itag"), 0), score;
            js_str(js_get(it, "type"), type, sizeof type);
            js_str(js_get(it, "resolution"), res, sizeof res);
            if (!js_str(js_get(it, "url"), u, sizeof u) || !u[0]) continue;
            if (!strncmp(type, "video/mp4", 9) && strstr(type, "avc1")) {
                int h = atoi(res);
                score = h <= 720 ? 1000 + h : 1000 - h;          /* ৭২০-এর নিচে সবচেয়ে বড়, নইলে সবচেয়ে ছোট */
                if (score > vbest) { vbest = score; abs_url(i, u, vurl, sizeof vurl); }
            } else if (!strncmp(type, "audio/", 6)) {
                score = itag == 140 ? 300 : !strncmp(type, "audio/mp4", 9) ? 200 : strstr(type, "opus") ? 100 : 0;
                if (score > abest) { abest = score; abs_url(i, u, aurl, sizeof aurl); }
            }
        }
        free(b.p);
    }
    o->aurl[0] = 0;
    o->asize = 0;
    if (url[0] && probe(url, o->url, sizeof o->url, &o->size, e1, sizeof e1) == 0) return 0;
    snprintf(url, sizeof url, "%s/latest_version?id=%s&itag=18&local=true", g_inst[i], id);
    if (probe(url, o->url, sizeof o->url, &o->size, e2, sizeof e2) == 0) return 0;
    if (vurl[0] && aurl[0]) {
        char ve[200] = "", ae[200] = "";
        if (probe(vurl, o->url, sizeof o->url, &o->size, ve, sizeof ve) == 0 &&
            probe(aurl, o->aurl, sizeof o->aurl, &o->asize, ae, sizeof ae) == 0) return 0;
        snprintf(e3, sizeof e3, "separate picture: %s, sound: %s", ve[0] ? ve : "ok", ae[0] ? ae : (ve[0] ? "not tried" : "-"));
        o->aurl[0] = 0;
    }
    snprintf(why, wn, "combined: %s; itag 18: %s; %s", e1, e2, e3);
    return -1;
}

static int do_resolve(const char *id, const char *direct, struct resolved *o)
{
    int k, tries = 0, round, done = 0;
    char why[700];
    char tried[MAXI];

    if (direct && *direct) {                       /* YouTube নয় — সরাসরি লিংক */
        if (probe(direct, o->url, sizeof o->url, &o->size, o->err, sizeof o->err) < 0) {
            pthread_mutex_lock(&mtx);
            snprintf(g_errlog, sizeof g_errlog, "%s: %s", direct, o->err);
            pthread_mutex_unlock(&mtx);
            return -1;
        }
        return 0;
    }
    memset(tried, 0, sizeof tried);
    pthread_mutex_lock(&mtx);
    g_errlog[0] = 0;
    pthread_mutex_unlock(&mtx);
    /* 1.1: এক সার্ভারে না পেলে পরেরটা (শেষ যেটা চলেছিল আগে); সব শেষে একবার নতুন তালিকা */
    for (round = 0; round < 2 && !done; round++) {
        int n0 = g_ninst, start = g_cur;
        for (k = 0; k < n0 && tries < 10; k++) {
            int i = (start + k) % n0, r;
            if (tried[i]) continue;
            tried[i] = 1;
            tries++;
            pthread_mutex_lock(&mtx);
            snprintf(g_status, sizeof g_status, "Getting the video from %s (try %d) ...",
                     g_inst[i] + (strncmp(g_inst[i], "https://", 8) ? 7 : 8), tries);
            g_status_err = 0;
            pthread_mutex_unlock(&mtx);
            r = try_instance(i, id, o, why, sizeof why);
            if (r == 0) {
                if (g_cur != i || strcmp(g_last, g_inst[i])) {
                    g_cur = i;
                    snprintf(g_last, sizeof g_last, "%s", g_inst[i]);
                    save_conf();
                }
                done = 1;
                break;
            }
            pthread_mutex_lock(&mtx);
            {
                size_t l = strlen(g_errlog);
                snprintf(g_errlog + l, sizeof g_errlog - l, "%s: %s\n", g_inst[i], why);
            }
            pthread_mutex_unlock(&mtx);
            if (r == -2) { snprintf(o->err, sizeof o->err, "%s", why); return -1; }
        }
        if (!done && round == 0) {
            if (g_list_fetched) break;
            pthread_mutex_lock(&mtx);
            snprintf(g_status, sizeof g_status, "Looking for more Invidious servers ...");
            pthread_mutex_unlock(&mtx);
            inst_fetch_list();
        }
    }
    if (!done) {
        snprintf(o->err, sizeof o->err, "No server could send this video (%d tried). Press Copy for the reasons.", tries);
        return -1;
    }
    return 0;
}

static gfx_surface *fetch_thumb(const char *id)
{
    char url[256], err[160];
    struct buf b;
    gfx_surface *img, *t;
    snprintf(url, sizeof url, "https://i.ytimg.com/vi/%s/mqdefault.jpg", id);
    if (http_get_buf(url, &b, err, sizeof err) < 0) {
        if (!g_ninst) return NULL;
        snprintf(url, sizeof url, "%s/vi/%s/mqdefault.jpg", g_inst[g_cur], id);
        if (http_get_buf(url, &b, err, sizeof err) < 0) return NULL;
    }
    img = gfx_load_image_stb((const unsigned char *)b.p, (long)b.n);
    free(b.p);
    if (!img) return NULL;
    if (!(t = gfx_surface_new(TW, TH))) { gfx_surface_free(img); return NULL; }
    gfx_blit_scaled(t, 0, 0, TW, TH, img);
    gfx_surface_free(img);
    return t;
}

static void clear_videos_locked(void)
{
    int i;
    for (i = 0; i < g_nv; i++) if (g_v[i].thumb) gfx_surface_free(g_v[i].thumb);
    g_nv = 0;
    g_gen++;
}

static void *worker(void *arg)
{
    static struct video tmp[50];
    (void)arg;
    for (;;) {
        int i, k;
        pthread_mutex_lock(&mtx);
        for (;;) {
            if (g_quit || w_search || w_resolve) break;
            for (i = 0; i < g_nv; i++) if (g_v[i].tstate == 0) break;
            if (i < g_nv) break;
            pthread_cond_wait(&cnd, &mtx);
        }
        if (g_quit) { pthread_mutex_unlock(&mtx); break; }

        if (w_search) {
            char q[256], err[300];
            int page = w_page, append = w_append, n;
            snprintf(q, sizeof q, "%s", w_query);
            w_search = 0;
            w_busy = 1;
            pthread_mutex_unlock(&mtx);
            n = do_search(q, page, tmp, 50, err, sizeof err);
            pthread_mutex_lock(&mtx);
            w_busy = 0;
            if (!w_search) {                        /* এর মধ্যে নতুন খোঁজা এলে এটা বাদ */
                if (n < 0) {
                    snprintf(g_status, sizeof g_status, "%s", err);
                    g_status_err = 1;
                } else {
                    if (!append) clear_videos_locked();
                    for (k = 0; k < n && g_nv < MAXV; k++) {
                        for (i = 0; i < g_nv; i++) if (!strcmp(g_v[i].id, tmp[k].id)) break;
                        if (i == g_nv) g_v[g_nv++] = tmp[k];
                    }
                    g_more = n > 0 && g_nv < MAXV;
                    if (g_nv) snprintf(g_status, sizeof g_status, "%d videos for \"%s\"  -  click one to watch (right-click: more)", g_nv, q);
                    else snprintf(g_status, sizeof g_status, "Nothing found for \"%s\"", q);
                    g_status_err = 0;
                }
            }
            pthread_mutex_unlock(&mtx);
            continue;
        }

        if (w_resolve) {
            struct resolved r;
            char direct[ROZHTTP_URL_MAX];
            memset(&r, 0, sizeof r);
            snprintf(r.id, sizeof r.id, "%s", w_rid);
            snprintf(r.title, sizeof r.title, "%s", w_rtitle);
            snprintf(direct, sizeof direct, "%s", w_rurl);
            r.mode = w_rmode;
            w_resolve = 0;
            w_busy = 2;
            pthread_mutex_unlock(&mtx);
            r.ok = do_resolve(r.id, direct, &r) == 0;
            pthread_mutex_lock(&mtx);
            w_busy = 0;
            r.ready = 1;
            g_res = r;
            pthread_mutex_unlock(&mtx);
            continue;
        }

        /* ছবি */
        for (i = 0; i < g_nv; i++) if (g_v[i].tstate == 0) break;
        if (i < g_nv) {
            char id[16];
            int gen = g_gen;
            gfx_surface *t;
            snprintf(id, sizeof id, "%s", g_v[i].id);
            g_v[i].tstate = 1;
            pthread_mutex_unlock(&mtx);
            t = fetch_thumb(id);
            pthread_mutex_lock(&mtx);
            if (gen == g_gen && i < g_nv && !strcmp(g_v[i].id, id)) {
                g_v[i].thumb = t;
                g_v[i].tstate = t ? 2 : 3;
                t = NULL;
            }
            if (t) gfx_surface_free(t);
        }
        pthread_mutex_unlock(&mtx);
    }
    return NULL;
}

/* ====================================================================== */
/*  নামানো (আলাদা প্রক্রিয়া: roztube --download URL PART FINAL)           */
/* ====================================================================== */
struct dlctx { int fd; int resume; int started; struct rozhttp_result *r; long long have; int bad; };

static void dl_data(void *ctx, const void *data, size_t len)
{
    struct dlctx *c = ctx;
    const char *p = data;
    if (c->bad) return;
    if (!c->started) {
        c->started = 1;
        if (c->r->status != 200 && c->r->status != 206) { c->bad = 1; return; }
        if (c->resume && c->r->status == 200) {    /* সার্ভার রেঞ্জ মানেনি — গোড়া থেকে */
            ftruncate(c->fd, 0);
            c->have = 0;
        }
        lseek(c->fd, (off_t)c->have, SEEK_SET);
    }
    while (len > 0) {
        ssize_t w = write(c->fd, p, len);
        if (w <= 0) { c->bad = 1; return; }
        p += w; len -= (size_t)w; c->have += w;
    }
}

static int download_main(const char *url, const char *part, const char *final)
{
    int fd = open(part, O_WRONLY | O_CREAT, 0644), attempt;
    long long total = -1;
    char err[300] = "";
    if (fd < 0) { fprintf(stderr, "roztube: %s: %s\n", part, strerror(errno)); return 1; }
    signal(SIGPIPE, SIG_IGN);
    for (attempt = 0; attempt < 8; attempt++) {
        struct rozhttp_opts o;
        struct rozhttp_result r;
        struct rozhttp_req q;
        struct dlctx c;
        struct stat st;
        char hdr[80];
        long long have0;
        memset(&o, 0, sizeof o);
        memset(&r, 0, sizeof r);
        memset(&q, 0, sizeof q);
        memset(&c, 0, sizeof c);
        c.fd = fd;
        c.r = &r;
        c.have = have0 = fstat(fd, &st) == 0 ? (long long)st.st_size : 0;
        if (total > 0 && c.have >= total) break;
        c.resume = c.have > 0;
        if (c.resume) {
            snprintf(hdr, sizeof hdr, "Range: bytes=%lld-\r\n", c.have);
            q.headers = hdr;
        }
        o.header_fd = -1;
        o.max_redirects = 8;
        o.on_data = dl_data;
        o.on_data_ctx = &c;
        rozhttp_request(url, &q, -1, &o, &r);
        if (r.status == 200 && r.content_length > 0) total = r.content_length;
        else if (r.status == 206 && r.content_length > 0) total = have0 + r.content_length;
        else if (r.status == 416 && c.have > 0) break;               /* আগেই সবটা আছে */
        if (c.bad || (r.status && r.status != 200 && r.status != 206)) {
            snprintf(err, sizeof err, "HTTP %d", r.status);
            if (r.status >= 400 && r.status < 500 && r.status != 408 && r.status != 429) break;
        } else if (r.error[0]) snprintf(err, sizeof err, "%s", r.error);
        if (total > 0 && c.have >= total) break;
        if (total < 0 && r.status == 200 && !r.error[0] && !c.bad) break;    /* মাপ অজানা, শেষ পর্যন্ত এল */
        sleep(attempt < 2 ? 1 : 3);
    }
    {
        struct stat st;
        long long have = fstat(fd, &st) == 0 ? (long long)st.st_size : 0;
        close(fd);
        if (have > 0 && (total <= 0 || have >= total)) {
            if (rename(part, final) == 0) return 0;
            snprintf(err, sizeof err, "can't rename to %s", final);
        }
    }
    {   /* কারণটা জানালার জন্য */
        char ef[1100];
        FILE *f;
        snprintf(ef, sizeof ef, "%s.err", part);
        if ((f = fopen(ef, "w"))) { fprintf(f, "%s\n", err[0] ? err : "network error"); fclose(f); }
    }
    return 1;
}

/* ====================================================================== */
/*  জানালার দিকের নামানো/চালানো                                           */
/* ====================================================================== */
/* 1.1: দুটো পর্যন্ত নামানো একসাথে — ছবি (বা একসাথের ফাইল) আর শব্দ */
struct dlpart {
    pid_t pid;
    long long total;
    char part[1024], final[1024];
    int done, failed;
    char why[200];
};
static struct {
    struct dlpart v, a;
    int two;                     /* 1 = শব্দ আলাদা ফাইলে */
    int play, player_started;
    char title[200];
    long t0, last_ms;
    long long last_bytes;
    double speed;
} D;

static int dl_active(void) { return D.v.pid > 0 || D.a.pid > 0; }

static char g_dir[512];

static void make_dirs(void)
{
    char p[512];
    snprintf(p, sizeof p, "%s/Videos", home_dir());
    mkdir(p, 0755);
    snprintf(g_dir, sizeof g_dir, "%s/Videos/rozTube", home_dir());
    mkdir(g_dir, 0755);
}

static void safe_name(const char *title, char *out, size_t n)
{
    size_t o = 0;
    for (; *title && o + 1 < n && o < 80; title++) {
        unsigned char c = (unsigned char)*title;
        if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|' || c < 32)
            c = '_';
        out[o++] = (char)c;
    }
    while (o > 0 && (out[o - 1] & 0xC0) == 0x80) o--;     /* আধখানা UTF-8 অক্ষর নয় */
    if (o > 0 && (out[o - 1] & 0xC0) == 0xC0) o--;
    out[o] = 0;
    if (!o) snprintf(out, n, "video");
}

/* আগে নামানো থাকলে তার পথ ("... [ID].mp4") */
static int find_saved(const char *id, char *out, size_t n)
{
    DIR *d = opendir(g_dir);
    struct dirent *e;
    char tag[32];
    int found = 0;
    if (!d || !id[0]) { if (d) closedir(d); return 0; }
    snprintf(tag, sizeof tag, "[%s].mp4", id);
    while ((e = readdir(d)) != NULL) {
        size_t l = strlen(e->d_name), tl = strlen(tag);
        if (l >= tl && !strcmp(e->d_name + l - tl, tag)) {
            snprintf(out, n, "%s/%s", g_dir, e->d_name);
            found = 1;
            break;
        }
    }
    closedir(d);
    return found;
}

static int have_rozplay(void) { return access("/usr/bin/rozplay", X_OK) == 0; }

/* 1.1: ".mp4"-এর পাশের ".m4a" (শব্দ আলাদা নামানো হলে) — আছে হলে 1 */
static int companion_audio(const char *mp4, char *out, size_t n)
{
    size_t l = strlen(mp4);
    struct stat st;
    if (l < 4 || strcmp(mp4 + l - 4, ".mp4") || l + 1 > n) return 0;
    snprintf(out, n, "%.*s.m4a", (int)(l - 4), mp4);
    return stat(out, &st) == 0;
}

static void play_file_av(const char *path, long long follow, const char *title, const char *audio, long long afollow)
{
    char sz[32], asz[32];
    const char *av[12];
    int n = 0;
    av[n++] = "rozplay";
    if (follow > 0) {
        snprintf(sz, sizeof sz, "%lld", follow);
        av[n++] = "--follow"; av[n++] = sz;
    }
    if (audio && *audio) {                         /* 1.1: শব্দ আলাদা (rozplay 1.4+) */
        av[n++] = "--audio"; av[n++] = audio;
        if (afollow > 0) {
            snprintf(asz, sizeof asz, "%lld", afollow);
            av[n++] = "--audio-follow"; av[n++] = asz;
        }
    }
    if (title && *title) { av[n++] = "--title"; av[n++] = title; }
    av[n++] = path;
    av[n] = NULL;
    ui_launch(av, NULL);
}

static void play_file(const char *path, long long follow, const char *title)
{
    char a[1100];
    if (follow <= 0 && companion_audio(path, a, sizeof a)) play_file_av(path, 0, title, a, 0);   /* 1.1 */
    else play_file_av(path, follow, title, NULL, 0);
}

static long long file_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long long)st.st_size : -1;
}

static void dl_kill(struct dlpart *d, int remove_part)
{
    if (d->pid > 0) {
        kill(d->pid, SIGKILL);
        waitpid(d->pid, NULL, 0);
        if (remove_part) unlink(d->part);
    }
    d->pid = 0;
}

static void dl_cancel(int remove_part)
{
    dl_kill(&D.v, remove_part);
    dl_kill(&D.a, remove_part);
}

static void set_status(const char *msg, int err)
{
    pthread_mutex_lock(&mtx);
    snprintf(g_status, sizeof g_status, "%s", msg);
    g_status_err = err;
    pthread_mutex_unlock(&mtx);
}

/* একটা নামানো শুরু (আলাদা প্রক্রিয়া) */
static int dl_spawn(struct dlpart *d, const char *url)
{
    char self[64] = "/usr/bin/roztube", ef[1100];
    pid_t p;
    snprintf(d->part, sizeof d->part, "%s.part", d->final);
    unlink(d->part);
    snprintf(ef, sizeof ef, "%s.err", d->part);
    unlink(ef);
    if (access(self, X_OK) != 0) snprintf(self, sizeof self, "roztube");
    p = fork();
    if (p == 0) {
        int fd;
        for (fd = 3; fd < 64; fd++) close(fd);
        execlp(self, "roztube", "--download", url, d->part, d->final, (char *)NULL);
        _exit(127);
    }
    if (p < 0) return -1;
    d->pid = p;
    return 0;
}

static void dl_start(const struct resolved *r)
{
    char name[200];
    if (dl_active()) dl_cancel(1);
    memset(&D, 0, sizeof D);
    safe_name(r->title[0] ? r->title : "video", name, sizeof name);
    if (r->id[0]) {
        snprintf(D.v.final, sizeof D.v.final, "%s/%s [%s].mp4", g_dir, name, r->id);
    } else {                                       /* সরাসরি লিংক: নাম ঠিকানা থেকে */
        const char *b = strrchr(r->url, '/');
        char nm[200];
        snprintf(nm, sizeof nm, "%s", b && b[1] ? b + 1 : "video.mp4");
        nm[strcspn(nm, "?#")] = 0;
        safe_name(nm, name, sizeof name);
        snprintf(D.v.final, sizeof D.v.final, "%s/%s", g_dir, name);
        if (!strchr(name, '.')) strncat(D.v.final, ".mp4", sizeof D.v.final - strlen(D.v.final) - 1);
    }
    snprintf(D.title, sizeof D.title, "%s", r->title[0] ? r->title : name);
    D.v.total = r->size;
    D.play = r->mode == 1;
    D.two = r->aurl[0] != 0;
    if (D.two) {                                   /* 1.1: শব্দ পাশে ".m4a" (Opus হলেও rozplay চেনে) */
        companion_audio(D.v.final, D.a.final, sizeof D.a.final);
        D.a.total = r->asize;
    }
    if (dl_spawn(&D.v, r->url) < 0 || (D.two && dl_spawn(&D.a, r->aurl) < 0)) {
        dl_cancel(1);
        set_status("Can't start the download (fork failed).", 1);
        return;
    }
    D.t0 = D.last_ms = gfx_ticks_ms();
}

static long long part_have(const struct dlpart *d)
{
    long long h = file_size(d->part);
    if (h < 0) h = file_size(d->final);
    return h < 0 ? 0 : h;
}

static long long dl_have(void) { return part_have(&D.v) + (D.two ? part_have(&D.a) : 0); }
static long long dl_total(void) { return D.v.total > 0 && (!D.two || D.a.total > 0) ? D.v.total + (D.two ? D.a.total : 0) : -1; }

/* একটা প্রক্রিয়া শেষ হলো কিনা; শেষ হলে done/failed আর কারণ */
static void part_poll(struct dlpart *d)
{
    int st = 0;
    if (d->pid <= 0) return;
    if (waitpid(d->pid, &st, WNOHANG) != d->pid) return;
    d->pid = 0;
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) d->done = 1;
    else {
        char ef[1100];
        FILE *f;
        snprintf(d->why, sizeof d->why, "network error");
        snprintf(ef, sizeof ef, "%s.err", d->part);
        if ((f = fopen(ef, "r"))) { if (fgets(d->why, sizeof d->why, f)) d->why[strcspn(d->why, "\n")] = 0; fclose(f); unlink(ef); }
        d->failed = 1;
    }
}

/* প্রতি ফ্রেমে: অগ্রগতি, rozplay চালু, শেষ হলো কিনা */
static void dl_poll(long now)
{
    long long have;
    if (!dl_active()) return;
    have = dl_have();
    if (now - D.last_ms >= 1000) {
        double sp = (double)(have - D.last_bytes) * 1000.0 / (double)(now - D.last_ms);
        D.speed = D.speed > 0 ? D.speed * 0.6 + sp * 0.4 : sp;
        D.last_ms = now;
        D.last_bytes = have;
    }
    if (D.play && !D.player_started && D.v.total > 0 && file_size(D.v.part) >= 0) {
        long long hv = part_have(&D.v), ha = D.two ? part_have(&D.a) : 0;
        int vok = hv >= START_AT || hv >= D.v.total;
        int aok = !D.two || (D.a.total > 0 && (ha >= 256 * 1024 || ha >= D.a.total) && file_size(D.a.part) >= 0);
        if (vok && aok) {
            if (D.two) play_file_av(D.v.part, D.v.total, D.title, D.a.part, D.a.total);
            else play_file(D.v.part, D.v.total, D.title);
            D.player_started = 1;
        }
    }
    part_poll(&D.v);
    part_poll(&D.a);
    if (D.v.failed || D.a.failed) {                /* একটা ব্যর্থ — অন্যটাও থামানো */
        char msg[500];
        dl_cancel(!D.player_started);
        snprintf(msg, sizeof msg, "Download failed: %s%s%s", D.v.failed ? D.v.why : "",
                 D.v.failed && D.a.failed ? "; sound: " : D.a.failed ? "sound: " : "", D.a.failed ? D.a.why : "");
        pthread_mutex_lock(&mtx);
        snprintf(g_errlog, sizeof g_errlog, "%s\npicture/file: %s\nsound: %s\n", msg, D.v.part, D.two ? D.a.part : "-");
        pthread_mutex_unlock(&mtx);
        set_status(msg, 1);
        if (!D.player_started) { unlink(D.v.part); if (D.two) unlink(D.a.part); }
        D.v.failed = D.a.failed = 0;
        D.v.done = D.a.done = 0;
        return;
    }
    if (D.v.done && (!D.two || D.a.done)) {
        char msg[1200];
        if (D.play && !D.player_started) {
            if (D.two) play_file_av(D.v.final, 0, D.title, D.a.final, 0);
            else play_file(D.v.final, 0, D.title);
        }
        snprintf(msg, sizeof msg, "Saved: %s%s", D.v.final, D.two ? " (+ sound .m4a)" : "");
        set_status(msg, 0);
        D.v.done = D.a.done = 0;
    }
}

/* ====================================================================== */
/*  YouTube লিংক চেনা                                                     */
/* ====================================================================== */
static int is_id_char(int c) { return isalnum(c) || c == '-' || c == '_'; }

static int parse_youtube(const char *s, char id[16])
{
    static const char *pre[] = { "watch?v=", "youtu.be/", "/shorts/", "/embed/", "/live/", "&v=", "/v/" };
    size_t i;
    if (strncmp(s, "http", 4) && strncmp(s, "www.", 4) && strncmp(s, "youtu", 5) && strncmp(s, "m.you", 5)) return 0;
    if (!strstr(s, "youtu")) return 0;
    for (i = 0; i < sizeof pre / sizeof pre[0]; i++) {
        const char *p = strstr(s, pre[i]);
        int n = 0;
        if (!p) continue;
        p += strlen(pre[i]);
        while (n < 11 && is_id_char((unsigned char)p[n])) n++;
        if (n == 11) { memcpy(id, p, 11); id[11] = 0; return 1; }
    }
    return 0;
}

/* ====================================================================== */
/*  আঁকা                                                                  */
/* ====================================================================== */
static gfx_font *f_ui, *f_title, *f_small, *f_logo;

static void fmt_dur(int s, char *b, size_t n)
{
    if (s >= 3600) snprintf(b, n, "%d:%02d:%02d", s / 3600, s / 60 % 60, s % 60);
    else snprintf(b, n, "%d:%02d", s / 60, s % 60);
}

static void fmt_count(long long v, char *b, size_t n)
{
    if (v >= 1000000000LL) snprintf(b, n, "%.1fB", v / 1e9);
    else if (v >= 1000000) snprintf(b, n, "%.1fM", v / 1e6);
    else if (v >= 1000) snprintf(b, n, "%.1fK", v / 1e3);
    else snprintf(b, n, "%lld", v);
}

static void fmt_mb(long long v, char *b, size_t n) { snprintf(b, n, "%.1f MB", v / 1048576.0); }

/* লেখা maxw-এ আঁটানো: ২ লাইন পর্যন্ত (শব্দের ফাঁকে ভেঙে), শেষে "..." */
static int wrap_lines(gfx_font *f, const char *t, int maxw, char out[2][200])
{
    int line;
    out[0][0] = out[1][0] = 0;
    for (line = 0; line < 2 && *t; line++) {
        size_t n = strlen(t), best = 0, sp = 0, i;
        char tmp[200];
        for (i = 1; i <= n && i < sizeof tmp; i++) {
            if (i < n && (t[i] & 0xC0) == 0x80) continue;             /* অক্ষরের মাঝখান নয় */
            memcpy(tmp, t, i); tmp[i] = 0;
            if (gfx_text_width(f, tmp) > maxw) break;
            best = i;
            if (i < n && t[i] == ' ') sp = i;
        }
        if (best == n || best == 0) { snprintf(out[line], 200, "%s", t); t += strlen(t); break; }
        if (line == 0 && sp > 0) best = sp;
        if (line == 1) {                                               /* শেষ লাইন — "..." */
            size_t b2 = best;
            while (b2 > 0) {
                memcpy(tmp, t, b2); tmp[b2] = 0;
                strcat(tmp, "...");
                if (gfx_text_width(f, tmp) <= maxw) break;
                do b2--; while (b2 > 0 && (t[b2] & 0xC0) == 0x80);
            }
            memcpy(out[1], t, b2); out[1][b2] = 0;
            strcat(out[1], "...");
            return 2;
        }
        memcpy(out[line], t, best); out[line][best] = 0;
        t += best;
        while (*t == ' ') t++;
    }
    return out[1][0] ? 2 : 1;
}

static void draw_logo(gfx_surface *s, int x, int y, uint32_t text)
{
    gfx_fill_round_rect(s, x, y + 3, 34, 24, 7, GFX_RGB(230, 33, 23));
    gfx_fill_triangle(s, x + 13, y + 9, x + 13, y + 21, x + 23, y + 15, GFX_WHITE);
    gfx_text(s, f_logo, x + 40, y + 4, "rozTube", text);
}

static int light_theme(void) { const struct ui_theme *T = ui_theme_get(); return ((T->window_bg >> 8) & 0xFF) > 150; }

enum { M_SAVED = 1, M_OPENDIR, M_QUIT, M_SERVER, M_SERVERS, M_HELP, M_ABOUT, M_RESULTS, M_COPYERR };
static const struct ui_menuitem file_items[] = {
    { "Search results", "Ctrl+R", M_RESULTS }, { "Saved videos", "Ctrl+S", M_SAVED },
    { "Open the videos folder", NULL, M_OPENDIR }, { "Copy the last error", "F9", M_COPYERR },   /* 1.1 */
    { "-", NULL, 0 }, { "Quit", "Ctrl+Q", M_QUIT },
};
static const struct ui_menuitem set_items[] = {
    { "Server...", NULL, M_SERVER }, { "Find servers again", NULL, M_SERVERS },
};
static const struct ui_menuitem help_items[] = { { "Help", "F1", M_HELP }, { "About rozTube", NULL, M_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 6 }, { "Settings", set_items, 2 }, { "Help", help_items, 2 },
};

/* Saved তালিকা */
static char g_sv_name[200][160];
static char g_sv_disp[200][200];
static const char *g_sv_items[200];
static int g_nsv, g_sv_sel = -1, g_sv_top;

static void load_saved(void)
{
    DIR *d = opendir(g_dir);
    struct dirent *e;
    g_nsv = 0;
    if (!d) return;
    while ((e = readdir(d)) != NULL && g_nsv < 200) {
        size_t l = strlen(e->d_name);
        char p[800], mb[32];
        char comp[820];
        int has_comp;
        if (e->d_name[0] == '.' || (l > 5 && !strcmp(e->d_name + l - 5, ".part")) || (l > 4 && !strcmp(e->d_name + l - 4, ".err")))
            continue;
        if (l > 4 && !strcmp(e->d_name + l - 4, ".m4a")) {     /* 1.1: ভিডিওর শব্দ — ভিডিওর সাথেই দেখানো */
            struct stat vst2;
            snprintf(p, sizeof p, "%s/%.*s.mp4", g_dir, (int)(l - 4), e->d_name);
            if (stat(p, &vst2) == 0) continue;
        }
        snprintf(g_sv_name[g_nsv], sizeof g_sv_name[0], "%s", e->d_name);
        snprintf(p, sizeof p, "%s/%s", g_dir, e->d_name);
        has_comp = companion_audio(p, comp, sizeof comp);
        fmt_mb(file_size(p) + (has_comp ? file_size(comp) : 0), mb, sizeof mb);
        snprintf(g_sv_disp[g_nsv], sizeof g_sv_disp[0], "%s   (%s%s)", e->d_name, mb, has_comp ? ", sound separate" : "");
        g_sv_items[g_nsv] = g_sv_disp[g_nsv];
        g_nsv++;
    }
    closedir(d);
    if (g_sv_sel >= g_nsv) g_sv_sel = g_nsv - 1;
}

/* 1.1: অবস্থা-রেখার ভুল আর পুরো কারণ (প্রতিটা সার্ভারের) clipboard-এ */
static void copy_error(void)
{
    char t[300 + 4096 + 64];
    pthread_mutex_lock(&mtx);
    if (g_errlog[0]) snprintf(t, sizeof t, "rozTube " VERSION ": %s\n\nDetails:\n%s", g_status, g_errlog);
    else snprintf(t, sizeof t, "rozTube " VERSION ": %s\n", g_status);
    pthread_mutex_unlock(&mtx);
    ui_clip_set(t, (int)strlen(t));
}

static void request_search(const char *q, int append)
{
    pthread_mutex_lock(&mtx);
    snprintf(w_query, sizeof w_query, "%s", q);
    w_page = append ? w_page + 1 : 1;
    w_append = append;
    w_search = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

static void request_video(const char *id, const char *direct, const char *title, int mode)
{
    char saved[1024];
    if (!have_rozplay() && mode == 1) {
        ui_msgbox(APP, "rozTube plays videos with rozplay, which is not installed yet.\n\n"
                       "Install it in a terminal:\n    rozpkg install rozplay\n\n"
                       "(Download still works without it.)", UI_MB_OK | UI_MB_INFO);
        return;
    }
    if (id && id[0] && find_saved(id, saved, sizeof saved)) {     /* আগেই নামানো */
        char msg[1200];
        if (mode == 1) play_file(saved, 0, title);
        snprintf(msg, sizeof msg, "%s %s", mode == 1 ? "Playing the saved copy:" : "Already saved:", saved);
        set_status(msg, 0);
        return;
    }
    pthread_mutex_lock(&mtx);
    snprintf(w_rid, sizeof w_rid, "%s", id ? id : "");
    snprintf(w_rurl, sizeof w_rurl, "%s", direct ? direct : "");
    snprintf(w_rtitle, sizeof w_rtitle, "%s", title ? title : "");
    w_rmode = mode;
    w_resolve = 1;
    snprintf(g_status, sizeof g_status, "Getting the video \"%s\" ...", title && *title ? title : id ? id : direct);
    g_status_err = 0;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
}

static void submit(const char *text)
{
    char id[16];
    while (*text == ' ') text++;
    if (!*text) return;
    if (parse_youtube(text, id)) request_video(id, NULL, "", 1);
    else if (!strncmp(text, "http://", 7) || !strncmp(text, "https://", 8)) request_video("", text, "", 1);
    else request_search(text, 0);
}

static void show_about(void)
{
    char t[600];
    snprintf(t, sizeof t, "rozTube " VERSION " for rozOS\n\n"
             "Search and watch YouTube videos. Video data comes from Invidious\n"
             "servers (open-source YouTube front-ends); videos play in rozplay\n"
             "while they download, and stay in Videos/rozTube.\n\n"
             "Server now: %s", g_ninst ? g_inst[g_cur] : "-");
    ui_msgbox("About rozTube", t, UI_MB_OK | UI_MB_INFO);
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    pthread_t th;
    static char input[512];
    int view = 0, scroll = 0, focus_once = 1, ai, hover_menu = -1;
    const char *start = NULL;

    if (argc >= 5 && !strcmp(argv[1], "--download")) return download_main(argv[2], argv[3], argv[4]);
    for (ai = 1; ai < argc; ai++) {
        if (!strcmp(argv[ai], "-h") || !strcmp(argv[ai], "--help")) {
            printf("usage: roztube                 the window\n"
                   "       roztube \"words\"         search at once\n"
                   "       roztube URL             play a YouTube link (or any video link)\n"
                   "       roztube --version\n");
            return 0;
        }
        if (!strcmp(argv[ai], "--version")) { printf("rozTube %s\n", VERSION); return 0; }
        start = argv[ai];
    }
    signal(SIGPIPE, SIG_IGN);
    load_conf();
    inst_build();
    make_dirs();

    if (gfx_init_window(APP, 900, 640) < 0) {
        fprintf(stderr, "roztube: needs the rozOS desktop\n");
        return 1;
    }
    ui_init(u);
    f_ui = gfx_font_system(0, 14);
    f_title = gfx_font_system(0, 15);
    f_small = gfx_font_system(0, 13);
    f_logo = gfx_font_system(0, 21);
    if (pthread_create(&th, NULL, worker, NULL) != 0) {
        ui_msgbox(APP, "Can't start the network thread.", UI_MB_OK | UI_MB_ERROR);
        return 1;
    }
    if (start) { snprintf(input, sizeof input, "%s", start); submit(input); }

    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, act, bx, cols, gx, gy0, gh, total_h, i, busy, nv, dl_h;
        int barh = 26, light = light_theme();
        uint32_t bg = T->window_bg, card_hover = light ? GFX_RGB(235, 237, 242) : GFX_RGB(52, 55, 62);
        uint32_t dim = T->text_dim;
        char status[300], buf[400];
        int status_err;

        dl_poll(u->now);
        pthread_mutex_lock(&mtx);
        busy = w_busy || w_search || w_resolve;
        nv = g_nv;
        snprintf(status, sizeof status, "%s", g_status);
        status_err = g_status_err;
        if (g_res.ready) {
            struct resolved r = g_res;
            g_res.ready = 0;
            pthread_mutex_unlock(&mtx);
            if (r.ok) {
                dl_start(&r);
                snprintf(buf, sizeof buf, "%s \"%s\"", r.mode == 1 ? "Starting" : "Downloading",
                         r.title[0] ? r.title : r.id[0] ? r.id : r.url);
                set_status(buf, 0);
            } else set_status(r.err, 1);
            pthread_mutex_lock(&mtx);
        }
        pthread_mutex_unlock(&mtx);

        gfx_fill_rect(s, 0, 0, W, H, bg);
        act = ui_menubar(u, 0, 0, W, menus, 3);

        /* ---------- ওপরের সারি ---------- */
        draw_logo(s, 14, UI_MENUBAR_H + 9, T->text);
        bx = 150;
        if (focus_once) { ui_focus_next(u); focus_once = 0; }
        {
            int tbw = W - bx - 14 - 96 - 8 - 96 - 8;
            if (tbw < 160) tbw = 160;
            if (ui_do_textbox(u, bx, UI_MENUBAR_H + 12, tbw, input, sizeof input) == 2) { submit(input); view = 0; scroll = 0; }
            if (ui_do_button(u, bx + tbw + 8, UI_MENUBAR_H + 10, 96, 28, "Search")) { submit(input); view = 0; scroll = 0; }
            if (ui_do_button(u, bx + tbw + 112, UI_MENUBAR_H + 10, 96, 28, view == 1 ? "Results" : "Saved")) {
                view = !view;
                if (view == 1) load_saved();
            }
        }
        gfx_fill_rect(s, 0, TOP_H - 1, W, 1, T->line);

        /* menubar / কী */
        if (act == M_QUIT || u->key == 17) ui_quit(u);
        else if (act == M_SAVED || u->key == 19) { view = 1; load_saved(); }
        else if (act == M_RESULTS || u->key == 18) view = 0;
        else if (act == M_OPENDIR) { const char *av[] = { "files", g_dir, NULL }; ui_launch(av, NULL); }
        else if (act == M_COPYERR || u->key == GFX_KEY_F9) { copy_error(); set_status("Copied the last error and its details.", 0); }
        else if (act == M_SERVER) {
            char t[128];
            snprintf(t, sizeof t, "%s", g_server);
            if (ui_inputbox("rozTube server", "Your own Invidious server, like https://yt.example.org\n"
                            "(empty = choose a public server by itself):", t, sizeof t)) {
                pthread_mutex_lock(&mtx);
                snprintf(g_server, sizeof g_server, "%s", t);
                save_conf();
                inst_build();
                pthread_mutex_unlock(&mtx);
                set_status(g_server[0] ? "Server set - search again." : "Public servers will be chosen by themselves.", 0);
            }
        } else if (act == M_SERVERS) {
            pthread_mutex_lock(&mtx);
            g_last[0] = 0;
            save_conf();
            inst_build();
            pthread_mutex_unlock(&mtx);
            set_status("The server list starts over at the next search.", 0);
        } else if (act == M_HELP || u->key == GFX_KEY_F1) { const char *av[] = { "help", "roztube", NULL }; ui_launch(av, NULL); }
        else if (act == M_ABOUT) show_about();
        if (u->key == 6) { ui_focus_next(u); u->key = 0; }                              /* Ctrl+F */
        if (u->key == GFX_KEY_F5 && w_query[0] && !busy) { request_search(w_query, 0); view = 0; }

        /* ---------- নিচে: নামানোর ফিতা + অবস্থা ---------- */
        dl_h = dl_active() ? 40 : 0;
        if (dl_h) {
            int y = H - barh - dl_h, pct;
            long long have = dl_have(), tot = dl_total();
            char a[32], b[32], sp[32];
            if (have < 0) have = 0;
            pct = tot > 0 ? (int)(have * 100 / tot) : 0;
            gfx_fill_rect(s, 0, y, W, dl_h, light ? GFX_RGB(243, 244, 248) : GFX_RGB(38, 40, 46));
            gfx_fill_rect(s, 0, y, W, 1, T->line);
            fmt_mb(have, a, sizeof a);
            fmt_mb(tot, b, sizeof b);
            fmt_mb((long long)D.speed, sp, sizeof sp);
            snprintf(buf, sizeof buf, "%s  %s of %s  -  %s/s", D.player_started ? "Playing while downloading:" :
                     D.play ? "Starting soon:" : "Downloading:", a, tot > 0 ? b : "?", sp);
            gfx_text(s, f_small, 14, y + 5, buf, T->text);
            ui_progress(s, 14, y + 24, W - 14 - 110, 8, pct);
            if (ui_do_button(u, W - 96, y + 7, 82, 26, "Cancel")) {
                dl_cancel(!D.player_started);
                set_status("Download stopped.", 0);
            }
        }
        gfx_fill_rect(s, 0, H - barh, W, barh, light ? GFX_RGB(240, 241, 245) : GFX_RGB(34, 36, 41));
        if (busy) {
            static const char *spin[] = { "|", "/", "-", "\\" };
            snprintf(buf, sizeof buf, "%s  %s", spin[(u->now / 200) % 4], status);
        } else snprintf(buf, sizeof buf, "%s", status);
        gfx_text(s, f_small, 14, H - barh + 6, buf, status_err ? (light ? GFX_RGB(190, 30, 30) : GFX_RGB(255, 150, 140)) : dim);
        if (status_err && !busy && ui_do_button(u, W - 76, H - barh + 2, 66, barh - 4, "Copy")) {   /* 1.1 */
            copy_error();
            set_status("The error and its details are copied (paste them anywhere).", 0);
        }
        gy0 = TOP_H;
        gh = H - barh - dl_h - gy0;

        if (view == 1) {
            /* ---------- Saved ---------- */
            int lx = 14, ly = gy0 + 36, lw = W - 28, lh = gh - 36 - 48, r;
            gfx_text(s, f_title, lx, gy0 + 10, g_nsv ? "Saved videos (Videos/rozTube) - double-click to play" :
                     "No saved videos yet - every video you watch is kept here", T->text);
            if (lh < 60) lh = 60;
            ui_list_font(f_ui);
            r = ui_do_list(u, lx, ly, lw, lh, g_sv_items, g_nsv, &g_sv_sel, &g_sv_top);
            ui_list_font(NULL);
            {
                int by = ly + lh + 10, sel_ok = g_sv_sel >= 0 && g_sv_sel < g_nsv;
                char p[800];
                if (sel_ok) snprintf(p, sizeof p, "%s/%s", g_dir, g_sv_name[g_sv_sel]);
                if ((ui_do_button(u, lx, by, 90, 28, "Play") || (r && u->dclick) || (u->key == '\n' && sel_ok)) && sel_ok) {
                    if (have_rozplay()) play_file(p, 0, NULL);
                    else ui_msgbox(APP, "Install rozplay first:  rozpkg install rozplay", UI_MB_OK | UI_MB_INFO);
                }
                if ((ui_do_button(u, lx + 98, by, 90, 28, "Delete") || u->key == GFX_KEY_DELETE) && sel_ok) {
                    char q[400];
                    snprintf(q, sizeof q, "Delete \"%s\"?", g_sv_name[g_sv_sel]);
                    if (ui_msgbox(APP, q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
                        char comp[820];
                        if (companion_audio(p, comp, sizeof comp)) unlink(comp);   /* 1.1: শব্দের ফাইলও */
                        unlink(p);
                        load_saved();
                    }
                }
                if (ui_do_button(u, lx + 196, by, 120, 28, "Open folder")) { const char *av[] = { "files", g_dir, NULL }; ui_launch(av, NULL); }
                if (ui_do_button(u, lx + 324, by, 90, 28, "Refresh")) load_saved();
            }
        } else {
            /* ---------- ফলের ছবির ঘর ---------- */
            int rows, maxscroll, sbw = 12;
            cols = (W - 24 - sbw) / CW;
            if (cols < 1) cols = 1;
            gx = (W - sbw - cols * CW) / 2;
            rows = (nv + cols - 1) / cols;
            total_h = rows * CH + (nv ? 56 : 0) + 12;
            maxscroll = total_h - gh > 0 ? total_h - gh : 0;
            if (u->wheel && u->my > gy0 && u->my < gy0 + gh) scroll += u->wheel * 60;
            if (u->key == GFX_KEY_PAGE_DOWN) scroll += gh - 40;
            if (u->key == GFX_KEY_PAGE_UP) scroll -= gh - 40;
            if (u->key == GFX_KEY_HOME) scroll = 0;
            if (scroll > maxscroll) scroll = maxscroll;
            if (scroll < 0) scroll = 0;

            if (!nv) {
                int cy = gy0 + gh / 2 - 40;
                gfx_fill_round_rect(s, W / 2 - 40, cy - 40, 80, 56, 16, GFX_RGB(230, 33, 23));
                gfx_fill_triangle(s, W / 2 - 10, cy - 26, W / 2 - 10, cy + 2, W / 2 + 14, cy - 12, GFX_WHITE);
                {
                    const char *m1 = busy ? "Searching ..." : "Search YouTube";
                    const char *m2 = "Type words and press Enter - or paste a YouTube link to play it.";
                    gfx_text(s, f_logo, W / 2 - gfx_text_width(f_logo, m1) / 2, cy + 30, m1, T->text);
                    gfx_text(s, f_ui, W / 2 - gfx_text_width(f_ui, m2) / 2, cy + 62, m2, dim);
                }
            }

            gfx_set_clip(s, 0, gy0, W, gh);
            hover_menu = -1;
            for (i = 0; i < nv; i++) {
                int col = i % cols, row = i / cols;
                int x = gx + col * CW + 10, y = gy0 + 12 + row * CH - scroll, hov;
                struct video v;
                char lines[2][200], meta[160], tmp[40];
                if (y + CH < gy0 || y > gy0 + gh) continue;
                pthread_mutex_lock(&mtx);
                if (i >= g_nv) { pthread_mutex_unlock(&mtx); break; }
                v = g_v[i];
                hov = u->my >= gy0 && u->my < gy0 + gh && ui_hover(u, x - 6, y - 6, TW + 12, CH - 6);
                if (hov) gfx_fill_round_rect(s, x - 6, y - 6, TW + 12, CH - 6, 10, card_hover);
                if (v.thumb) gfx_blit(s, x, y, v.thumb, 0, 0, TW, TH);
                else {
                    gfx_fill_round_rect(s, x, y, TW, TH, 8, light ? GFX_RGB(222, 224, 230) : GFX_RGB(60, 63, 70));
                    gfx_fill_triangle(s, x + TW / 2 - 8, y + TH / 2 - 11, x + TW / 2 - 8, y + TH / 2 + 11,
                                      x + TW / 2 + 12, y + TH / 2, light ? GFX_RGB(190, 192, 200) : GFX_RGB(95, 98, 108));
                }
                pthread_mutex_unlock(&mtx);
                /* সময়ের ছাপ */
                if (v.live) snprintf(tmp, sizeof tmp, "LIVE");
                else if (v.secs > 0) fmt_dur(v.secs, tmp, sizeof tmp);
                else tmp[0] = 0;
                if (tmp[0]) {
                    int tw = gfx_text_width(f_small, tmp) + 10;
                    gfx_fill_round_rect(s, x + TW - tw - 6, y + TH - 24, tw, 19, 4,
                                        v.live ? GFX_RGBA(204, 0, 0, 230) : GFX_RGBA(0, 0, 0, 200));
                    gfx_text(s, f_small, x + TW - tw - 1, y + TH - 22, tmp, GFX_WHITE);
                }
                wrap_lines(f_title, v.title, TW, lines);
                gfx_text(s, f_title, x, y + TH + 8, lines[0], T->text);
                if (lines[1][0]) gfx_text(s, f_title, x, y + TH + 28, lines[1], T->text);
                gfx_text(s, f_small, x, y + TH + 50, v.author, dim);
                meta[0] = 0;
                if (v.views >= 0) { fmt_count(v.views, tmp, sizeof tmp); snprintf(meta, sizeof meta, "%s views", tmp); }
                if (v.when[0]) snprintf(meta + strlen(meta), sizeof meta - strlen(meta), "%s%s", meta[0] ? "  \xe2\x80\xa2  " : "", v.when);
                gfx_text(s, f_small, x, y + TH + 68, meta, dim);

                if (hov && u->my >= gy0 && u->my < gy0 + gh) {
                    if (u->released && !u->rpressed) request_video(v.id, NULL, v.title, 1);
                    else if (u->rpressed) hover_menu = i;
                }
            }
            /* আরও ফল */
            if (nv) {
                int my = gy0 + 12 + rows * CH - scroll + 4;
                if (my > gy0 - 40 && my < gy0 + gh) {
                    pthread_mutex_lock(&mtx);
                    i = g_more;
                    pthread_mutex_unlock(&mtx);
                    if (i && ui_do_button(u, W / 2 - 80, my, 160, 30, busy ? "Loading ..." : "More results") && !busy)
                        request_search(w_query, 1);
                }
            }
            gfx_reset_clip(s);
            if (maxscroll > 0) ui_do_vscroll(u, W - sbw - 2, gy0 + 2, sbw, gh - 4, &scroll, total_h, gh);

            if (hover_menu >= 0) {
                static const struct ui_menuitem R[] = {
                    { "Play", NULL, 1 }, { "Download only", NULL, 2 }, { "-", NULL, 0 },
                    { "Copy link", NULL, 3 }, { "Open in the web browser", NULL, 4 },
                };
                struct video v;
                int c;
                char link[80];
                pthread_mutex_lock(&mtx);
                v = g_v[hover_menu];
                v.thumb = NULL;
                pthread_mutex_unlock(&mtx);
                snprintf(link, sizeof link, "https://www.youtube.com/watch?v=%s", v.id);
                c = ui_popup_menu(R, 5, u->mx, u->my);
                if (c == 1) request_video(v.id, NULL, v.title, 1);
                else if (c == 2) request_video(v.id, NULL, v.title, 2);
                else if (c == 3) { ui_clip_set(link, (int)strlen(link)); set_status("Link copied.", 0); }
                else if (c == 4) {
                    char il[256];
                    const char *av[] = { "netsurf", il, NULL };
                    snprintf(il, sizeof il, "%s/watch?v=%s", g_ninst ? g_inst[g_cur] : "https://www.youtube.com", v.id);
                    ui_launch(av, NULL);
                }
            }
        }

        /* কাজ চললে নিয়মিত ফ্রেম (অগ্রগতি, ছবি আসা) */
        {
            int pending_thumbs = 0;
            pthread_mutex_lock(&mtx);
            for (i = 0; i < g_nv; i++) if (g_v[i].tstate < 2) { pending_thumbs = 1; break; }
            pthread_mutex_unlock(&mtx);
            u->tick_ms = (busy || pending_thumbs || dl_active() || g_res.ready) ? 250 : 0;
        }
    }

    pthread_mutex_lock(&mtx);
    g_quit = 1;
    pthread_cond_broadcast(&cnd);
    pthread_mutex_unlock(&mtx);
    /* নেটওয়ার্কের মাঝে থাকলে অপেক্ষা নয় — প্রক্রিয়া শেষ হলে থ্রেডও শেষ। নামানো চলতে থাকে (আলাদা প্রক্রিয়া)। */
    gfx_quit();
    return 0;
}

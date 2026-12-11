/*
 * rozOS — NetSurf-এর http/https fetcher, librozhttp দিয়ে (ধাপ ৩৩ক; curl-এর বদলে)।
 *
 * প্রতিটা fetch আলাদা pthread-এ rozhttp_request চালায় (একসাথে সর্বোচ্চ MAX_RUN টা);
 * redirect নিজে অনুসরণ করে না (no_follow) — NetSurf-কে FETCH_REDIRECT দেয়, যেমন curl fetcher।
 * থ্রেড হেডার (pipe দিয়ে) আর শরীরের টুকরো সারিতে রাখে; NetSurf-এর মূল থ্রেড poll()-এ সেগুলো
 * তুলে callback পাঠায় — তাই NetSurf-এর কোনো কাজ অন্য থ্রেডে হয় না। cookie NetSurf-এর urldb-এ
 * (পাঠানো Cookie: হেডার, আসা Set-Cookie → fetch_set_cookie)। gzip/deflate rozhttp খোলে।
 * থামানো (abort): থ্রেড চলতে থাকলেও ফলাফল ফেলে দেওয়া হয়; প্রসঙ্গ মুক্ত হয় দুপক্ষ ছাড়লে।
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>

#include <libwapcaplet/libwapcaplet.h>
#include <rozhttp.h>

#include "utils/corestrings.h"
#include "utils/log.h"
#include "utils/messages.h"
#include "utils/utils.h"
#include "utils/nsurl.h"
#include "utils/useragent.h"
#include "utils/file.h"
#include "content/fetch.h"
#include "content/fetchers.h"
#include "content/urldb.h"
#include "content/fetchers/rozhttp.h"

#define MAX_RUN 6

struct chunk { struct chunk *next; size_t len; unsigned char d[]; };

struct rf {
    struct rf *next;
    struct fetch *parent;
    nsurl *url;
    char *urlstr;                   /* মূল থ্রেডে বানানো (থ্রেড nsurl ছোঁয় না) */
    char *method;
    char *body; size_t body_len;
    char *ctype;
    char *headers;
    bool only_2xx;
    /* NetSurf দিক (মূল থ্রেড) */
    bool started, running, aborted, ns_done, hdr_sent;
    /* থ্রেড দিক — mu দিয়ে */
    pthread_mutex_t mu;
    int hpipe[2];
    char *hdr;                      /* পুরো হেডার (থ্রেড পাইপ থেকে পড়ে রাখে) */
    struct chunk *qh, *qt;
    int finished;                   /* 1 = rozhttp_request ফিরেছে */
    int status;
    char error[256];
    int refs;                       /* NetSurf + থ্রেড */
};

static struct rf *list;
static int nrun;

static void rf_unref(struct rf *f)
{
    int left;
    pthread_mutex_lock(&f->mu);
    left = --f->refs;
    pthread_mutex_unlock(&f->mu);
    if (left > 0) return;
    while (f->qh) { struct chunk *c = f->qh; f->qh = c->next; free(c); }
    if (f->hpipe[0] >= 0) close(f->hpipe[0]);
    if (f->hpipe[1] >= 0) close(f->hpipe[1]);
    pthread_mutex_destroy(&f->mu);
    free(f->hdr); free(f->urlstr); free(f->method); free(f->body); free(f->ctype); free(f->headers);
    free(f);
}

/* থ্রেড: পাইপে যা হেডার এসেছে তা f->hdr-এ (প্রথম শরীর-টুকরোর আগে বা শেষে) */
static void grab_headers(struct rf *f)
{
    char buf[4096];
    size_t have = 0;
    char *h = NULL;
    ssize_t n;
    pthread_mutex_lock(&f->mu);
    if (f->hdr) { pthread_mutex_unlock(&f->mu); return; }
    pthread_mutex_unlock(&f->mu);
    /* হেডারের শেষ (\r\n\r\n) পর্যন্ত — লেখার মুখ এখনো খোলা, তাই এর বেশি পড়লে আটকে যেত */
    while (!(h && strstr(h, "\r\n\r\n")) && (n = read(f->hpipe[0], buf, sizeof(buf))) > 0) {
        char *nh = realloc(h, have + (size_t)n + 1);
        if (!nh) break;
        h = nh;
        memcpy(h + have, buf, (size_t)n);
        have += (size_t)n;
        h[have] = '\0';
    }
    if (!h) return;
    pthread_mutex_lock(&f->mu);
    f->hdr = h;
    pthread_mutex_unlock(&f->mu);
}

static void on_data(void *ctx, const void *data, size_t len)
{
    struct rf *f = ctx;
    struct chunk *c;
    grab_headers(f);
    if (f->aborted || len == 0) return;
    c = malloc(sizeof(*c) + len);
    if (!c) return;
    c->next = NULL; c->len = len;
    memcpy(c->d, data, len);
    pthread_mutex_lock(&f->mu);
    if (f->qt) f->qt->next = c; else f->qh = c;
    f->qt = c;
    pthread_mutex_unlock(&f->mu);
}

static void *worker(void *arg)
{
    struct rf *f = arg;
    struct rozhttp_req req;
    struct rozhttp_opts o;
    struct rozhttp_result r;
    int rc;

    memset(&req, 0, sizeof(req));
    memset(&o, 0, sizeof(o));
    memset(&r, 0, sizeof(r));
    req.method = f->method;
    req.body = f->body;
    req.body_len = f->body_len;
    req.content_type = f->ctype;
    req.headers = f->headers;
    req.compressed = 1;
    o.header_fd = f->hpipe[1];
    o.no_follow = 1;
    o.on_data = on_data;
    o.on_data_ctx = f;
    rc = f->urlstr ? rozhttp_request(f->urlstr, &req, -1, &o, &r) : -1;
    close(f->hpipe[1]);
    pthread_mutex_lock(&f->mu);
    f->hpipe[1] = -1;
    pthread_mutex_unlock(&f->mu);
    grab_headers(f);
    pthread_mutex_lock(&f->mu);
    f->status = r.status;
    if (rc != 0 && r.status == 0)
        snprintf(f->error, sizeof(f->error), "%s", r.error[0] ? r.error : "connection failed");
    f->finished = 1;
    pthread_mutex_unlock(&f->mu);
    rf_unref(f);
    return NULL;
}

static bool launch(struct rf *f)
{
    pthread_t t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    pthread_mutex_lock(&f->mu);
    f->refs++;
    pthread_mutex_unlock(&f->mu);
    if (pthread_create(&t, &a, worker, f) != 0) {
        pthread_attr_destroy(&a);
        pthread_mutex_lock(&f->mu);
        f->refs--;
        snprintf(f->error, sizeof(f->error), "cannot start a fetch thread");
        f->finished = 1;
        pthread_mutex_unlock(&f->mu);
        return false;
    }
    pthread_attr_destroy(&a);
    f->running = true;
    nrun++;
    return true;
}

static bool rf_initialise(lwc_string *scheme) { (void)scheme; return true; }
static void rf_finalise(lwc_string *scheme) { (void)scheme; }
static bool rf_acceptable(const nsurl *url) { (void)url; return true; }

static void addhdr(char **h, const char *line)
{
    size_t old = *h ? strlen(*h) : 0, n = strlen(line);
    char *nh = realloc(*h, old + n + 3);
    if (!nh) return;
    memcpy(nh + old, line, n);
    memcpy(nh + old + n, "\r\n", 3);
    *h = nh;
}

/* multipart/form-data শরীর (ফাইলও) */
static char *build_multipart(const struct fetch_multipart_data *m, size_t *len, char **ctype)
{
    static unsigned seq;
    char bnd[64];
    char *b = NULL;
    size_t n = 0;
    snprintf(bnd, sizeof(bnd), "----rozOSNetSurf%08x%04x", (unsigned)getpid() * 2654435761u, ++seq);
#define APP(p, l) do { char *nb = realloc(b, n + (l) + 1); if (!nb) { free(b); return NULL; } b = nb; \
        memcpy(b + n, (p), (l)); n += (l); b[n] = 0; } while (0)
    for (; m; m = m->next) {
        char head[1024];
        int hl;
        if (m->file) {
            const char *leaf = strrchr(m->value, '/');
            hl = snprintf(head, sizeof(head), "--%s\r\nContent-Disposition: form-data; name=\"%s\"; filename=\"%s\"\r\n"
                          "Content-Type: application/octet-stream\r\n\r\n", bnd, m->name, leaf ? leaf + 1 : m->value);
            APP(head, (size_t)hl);
            if (m->rawfile) {
                FILE *fp = fopen(m->rawfile, "rb");
                char buf[8192];
                size_t r;
                while (fp && (r = fread(buf, 1, sizeof(buf), fp)) > 0) APP(buf, r);
                if (fp) fclose(fp);
            }
            APP("\r\n", 2);
        } else {
            hl = snprintf(head, sizeof(head), "--%s\r\nContent-Disposition: form-data; name=\"%s\"\r\n\r\n", bnd, m->name);
            APP(head, (size_t)hl);
            APP(m->value, strlen(m->value));
            APP("\r\n", 2);
        }
    }
    {
        char tail[96];
        int tl = snprintf(tail, sizeof(tail), "--%s--\r\n", bnd);
        APP(tail, (size_t)tl);
    }
#undef APP
    *len = n;
    *ctype = malloc(128);
    if (*ctype) snprintf(*ctype, 128, "multipart/form-data; boundary=%s", bnd);
    return b;
}

static void *rf_setup(struct fetch *parent, nsurl *url, bool only_2xx, bool downgrade_tls,
                      const char *post_urlenc, const struct fetch_multipart_data *post_multipart,
                      const char **headers)
{
    struct rf *f = calloc(1, sizeof(*f));
    char *cookie;
    int i;
    (void)downgrade_tls;
    if (!f) return NULL;
    pthread_mutex_init(&f->mu, NULL);
    f->hpipe[0] = f->hpipe[1] = -1;
    if (pipe(f->hpipe) != 0) { pthread_mutex_destroy(&f->mu); free(f); return NULL; }
    f->refs = 1;
    f->parent = parent;
    f->url = nsurl_ref(url);
    {
        size_t ulen;
        if (nsurl_get(url, NSURL_COMPLETE, &f->urlstr, &ulen) != NSERROR_OK) f->urlstr = NULL;
    }
    f->only_2xx = only_2xx;
    if (post_urlenc) {
        f->method = strdup("POST");
        f->body = strdup(post_urlenc);
        f->body_len = strlen(post_urlenc);
        f->ctype = strdup("application/x-www-form-urlencoded");
    } else if (post_multipart) {
        f->method = strdup("POST");
        f->body = build_multipart(post_multipart, &f->body_len, &f->ctype);
    }
    for (i = 0; headers && headers[i]; i++) addhdr(&f->headers, headers[i]);
    cookie = urldb_get_cookie(url, true);
    if (cookie) {
        char *line = malloc(strlen(cookie) + 16);
        if (line) { sprintf(line, "Cookie: %s", cookie); addhdr(&f->headers, line); free(line); }
        free(cookie);
    }
    f->next = list;
    list = f;
    return f;
}

static bool rf_start(void *ctx)
{
    struct rf *f = ctx;
    f->started = true;
    if (nrun < MAX_RUN) launch(f);
    return true;
}

static void rf_abort(void *ctx)
{
    struct rf *f = ctx;
    f->aborted = true;               /* পরিষ্কার poll-এ */
}

static void rf_free(void *ctx)
{
    struct rf *f = ctx, **pp;
    for (pp = &list; *pp; pp = &(*pp)->next)
        if (*pp == f) { *pp = f->next; break; }
    if (f->running) nrun--;
    f->running = false;
    if (f->url) { nsurl_unref(f->url); f->url = NULL; }    /* lwc/nsurl শুধু মূল থ্রেডে */
    rf_unref(f);
}

static void send_msg(struct rf *f, fetch_msg *m) { if (!f->aborted) fetch_send_callback(m, f->parent); }

/* হেডার: NetSurf-কে প্রতিটা লাইন; ফেরত true = এখানেই শেষ (redirect/304/ত্রুটি) */
static bool process_headers(struct rf *f, const char *hdr)
{
    fetch_msg msg;
    char *copy = strdup(hdr), *line, *save = NULL, *location = NULL;
    int code = 0;
    bool stop = false;
    if (!copy) return false;
    sscanf(copy, "HTTP/%*d.%*d %d", &code);
    if (code == 0) sscanf(copy, "HTTP/%*d %d", &code);
    f->status = code;
    fetch_set_http_code(f->parent, code);
    for (line = strtok_r(copy, "\r\n", &save); line && !f->aborted; line = strtok_r(NULL, "\r\n", &save)) {
        if (!strncmp(line, "HTTP/", 5)) continue;
        if (!strncasecmp(line, "Content-Encoding:", 17) || !strncasecmp(line, "Content-Length:", 15) ||
            !strncasecmp(line, "Transfer-Encoding:", 18))
            continue;                               /* rozhttp নিজে খুলে দেয় */
        if (!strncasecmp(line, "Set-Cookie:", 11)) {
            const char *v = line + 11;
            while (*v == ' ' || *v == '\t') v++;
            fetch_set_cookie(f->parent, v);
        }
        if (!strncasecmp(line, "Location:", 9)) {
            const char *v = line + 9;
            while (*v == ' ' || *v == '\t') v++;
            free(location);
            location = strdup(v);
        }
        msg.type = FETCH_HEADER;
        msg.data.header_or_data.buf = (const uint8_t *)line;
        msg.data.header_or_data.len = strlen(line);
        send_msg(f, &msg);
    }
    if (f->aborted) stop = true;
    else if (code == 304 && f->method == NULL) {
        msg.type = FETCH_NOTMODIFIED;
        send_msg(f, &msg);
        stop = true;
    } else if (code >= 300 && code < 400 && location) {
        msg.type = FETCH_REDIRECT;
        msg.data.redirect = location;
        send_msg(f, &msg);
        stop = true;
    } else if (f->only_2xx && (code < 200 || code > 299)) {
        msg.type = FETCH_ERROR;
        msg.data.error = messages_get("Not2xx");
        send_msg(f, &msg);
        stop = true;
    }
    free(location);
    free(copy);
    return stop;
}

static void finish(struct rf *f)
{
    f->ns_done = true;
    if (f->running) { nrun--; f->running = false; }
    fetch_remove_from_queues(f->parent);
    fetch_free(f->parent);               /* → rf_free */
}

static void rf_poll(lwc_string *scheme)
{
    struct rf *f, *next;
    (void)scheme;
    /* সারিতে অপেক্ষারত fetch চালু */
    for (f = list; f && nrun < MAX_RUN; f = f->next)
        if (f->started && !f->running && !f->ns_done && !f->aborted && !f->finished) launch(f);

    for (f = list; f; f = next) {
        struct chunk *c;
        char *hdr = NULL;
        int fin;
        fetch_msg msg;
        next = f->next;
        if (f->ns_done) continue;
        if (f->aborted) { finish(f); continue; }
        if (!f->started) continue;
        pthread_mutex_lock(&f->mu);
        if (!f->hdr_sent && f->hdr) { hdr = f->hdr; f->hdr = NULL; f->hdr_sent = true; }
        c = f->hdr_sent ? f->qh : NULL;
        if (c) f->qh = f->qt = NULL;
        fin = f->finished;
        pthread_mutex_unlock(&f->mu);

        if (hdr) {
            bool stop = process_headers(f, hdr);
            free(hdr);
            if (stop) {
                while (c) { struct chunk *n = c->next; free(c); c = n; }
                finish(f);
                continue;
            }
        }
        while (c) {
            struct chunk *n = c->next;
            if (!f->aborted) {
                msg.type = FETCH_DATA;
                msg.data.header_or_data.buf = c->d;
                msg.data.header_or_data.len = c->len;
                send_msg(f, &msg);
            }
            free(c);
            c = n;
        }
        if (f->aborted) { finish(f); continue; }
        if (fin) {
            pthread_mutex_lock(&f->mu);
            c = f->qh;                              /* শেষ মুহূর্তে আসা টুকরো */
            f->qh = f->qt = NULL;
            pthread_mutex_unlock(&f->mu);
            while (c) {
                struct chunk *n = c->next;
                if (!f->aborted && f->hdr_sent) {
                    msg.type = FETCH_DATA;
                    msg.data.header_or_data.buf = c->d;
                    msg.data.header_or_data.len = c->len;
                    send_msg(f, &msg);
                }
                free(c);
                c = n;
            }
            if (!f->aborted) {
                if (!f->hdr_sent || f->error[0]) {
                    msg.type = FETCH_ERROR;
                    msg.data.error = f->error[0] ? f->error : "no response";
                } else {
                    msg.type = FETCH_FINISHED;
                }
                send_msg(f, &msg);
            }
            finish(f);
        }
    }
}

nserror fetch_rozhttp_register(void)
{
    const struct fetcher_operation_table ops = {
        .initialise = rf_initialise,
        .acceptable = rf_acceptable,
        .setup = rf_setup,
        .start = rf_start,
        .abort = rf_abort,
        .free = rf_free,
        .poll = rf_poll,
        .finalise = rf_finalise,
    };
    nserror e = fetcher_add(lwc_string_ref(corestring_lwc_http), &ops);
    if (e != NSERROR_OK) return e;
    return fetcher_add(lwc_string_ref(corestring_lwc_https), &ops);
}

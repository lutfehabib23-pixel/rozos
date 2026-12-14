/* Gemini — Google Gemini AI-র সাথে কথা বলা, rozOS-এর জন্য (librozui + librozgfx + librozhttp)
 *
 * rozOS-এর ভেতরে কম্পাইল:
 *     tcc gemini.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm -o gemini
 * (বা /usr/src/gemini-তে `make`)। প্যাকেজ: `rozpkg install gemini`।
 *
 * সংস্করণ ৩ (rozOS প্যাকেজ 1.0) — ইউজারের দেওয়া সংস্করণ ২ থেকে:
 *  - নেটওয়ার্ক: নিজের Mbed TLS কোড (mbedtls_net_*, যা rozOS-এ নেই; VERIFY_NONE — সার্টিফিকেট
 *    যাচাই ছাড়া, তাই API key চুরি হতে পারত; psa_crypto_init ছাড়া TLS 1.3 হত না; নিজের chunked
 *    খোলা) বাদ — এখন rozhttp_request() (ধাপ ২৯গ): TLS 1.3/1.2, /etc/ssl/certs.pem দিয়ে যাচাই,
 *    chunked, gzip, রিডাইরেক্ট — সব লাইব্রেরি করে।
 *  - অনুরোধ আলাদা thread-এ: অপেক্ষার সময় জানালা জমে থাকে না ("Thinking... 3 s")।
 *  - কথোপকথন: আগের প্রশ্ন-উত্তর সাথে যায় ("আগেরটা ঠিক করো" বোঝে); New chat।
 *  - উত্তরের মাপের সীমা নেই (আগে ~১২ KB); লাইন ভাঙা পর্দার চওড়া (পিক্সেল) দেখে, শব্দ না কেটে;
 *    জানালা বড়-ছোট করলে আবার সাজায়। সমান-চওড়া ফন্ট — কোডের indent ঠিক থাকে।
 *  - কপি: শেষ উত্তর আসল রূপে (ভাঙা লাইন ছাড়া), পুরো কথোপকথন, বা Notepad-এ খোলা।
 *  - চাবি: $HOME/.config/gemini.key (আগে যে ফোল্ডার থেকে চালানো হত সেখানে লেখা হত);
 *    পুরোনো /etc/gemini.key আর ./gemini.key-ও পড়ে। মডেল বদলানো যায় (Settings > Model...),
 *    $HOME/.config/gemini.conf-এ থাকে।
 *  - ব্যর্থ উত্তরে Google-এর বার্তা, finishReason (যেমন SAFETY) দেখায়।
 *  - টার্মিনালে: `gemini -p "প্রশ্ন"` — উত্তর stdout-এ (জানালা ছাড়া)।
 *  - $GEMINI_API_BASE = অন্য সার্ভার (যেমন পরীক্ষার বা proxy), ডিফল্ট Google।
 *
 * সংস্করণ 1.1 (ধাপ ৩০খ):
 *  - File > Attach file... (Ctrl+O): একটা লেখার ফাইল (≤১ MiB — .c, .h, .txt, rozOS-এর
 *    rozos-for-games-ai.txt / rozos-for-system-ai.txt (ধাপ ৩৪চ) …) পরের প্রশ্নের সাথে যায়;
 *    চ্যাটে শুধু "[attached: নাম]" দেখায়।
 *  - কোড: Edit > Copy code only (F5) — শেষ উত্তরের ```…``` ব্লকগুলোর ভেতরটুকুই, indent সহ;
 *    Save code as... (Ctrl+S); Open code in Code (F8) — সাথে সাথে F5 চাপলে চলে।
 *    (প্রশ্নের ঘর এক লাইনের, তাই সেখানে পেস্ট করা কোডের নতুন-লাইন হারায় — কোড পাঠাতে Attach।)
 *
 * সংস্করণ 1.2 (ধাপ ৩০গ): প্রশ্নের ঘর ৪ লাইনের (librozui-র ui_do_textarea) — Enter নতুন লাইন,
 * Ctrl+Enter বা Ask পাঠায়; পেস্ট করা কোডের লাইন আর indent থাকে।
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include <sys/stat.h>
#include <rozui.h>
#include <rozgfx.h>
#include <rozhttp.h>

#define APP_NAME      "Gemini AI - rozOS"
#define APP_VERSION   "1.2.2"
#define WIN_W         760
#define WIN_H         (540 + UI_MENUBAR_H)
/* মডেল: gemini-2.5-flash বাতিলের পথে (Google-এর deprecations পাতা); নতুন কাজের জন্য
 * Google 3.5 Flash-Lite সুপারিশ করে। Settings > Model... দিয়ে বদলানো যায়। */
#define DEFAULT_MODEL "gemini-3.5-flash-lite"
#define API_BASE      "https://generativelanguage.googleapis.com"
#define API_PATH_FMT  "%s/v1beta/models/%s:generateContent"
#define MAX_TURNS     200             /* মনে রাখা বার্তা (পর্দায়) */
#define MAX_SEND      40              /* প্রতি অনুরোধে আগের কতগুলো বার্তা যায় */
#define MAX_RESP      (8 * 1024 * 1024)
#define SYSTEM_HINT   "You are a helpful assistant running inside rozOS, a hobby 64-bit operating " \
                      "system. Its C compiler is TinyCC (tcc) with rozlibc (POSIX-like), and g++ may " \
                      "be installed. When you show code, put it in fenced code blocks. Answer in the " \
                      "language the user writes in."

/* ---------- বাড়তে-পারা স্ট্রিং ---------- */
struct sbuf { char *p; size_t n, cap; };

static int sb_add(struct sbuf *b, const void *d, size_t n)
{
    if (b->n + n + 1 > b->cap) {
        size_t c = b->cap ? b->cap : 256;
        char *np;
        while (c < b->n + n + 1) c *= 2;
        np = realloc(b->p, c);
        if (!np) return -1;
        b->p = np;
        b->cap = c;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
    b->p[b->n] = '\0';
    return 0;
}
static void sb_adds(struct sbuf *b, const char *s) { sb_add(b, s, strlen(s)); }
static void sb_addc(struct sbuf *b, char c) { sb_add(b, &c, 1); }
static void sb_free(struct sbuf *b) { free(b->p); b->p = NULL; b->n = b->cap = 0; }

/* ---------- কথোপকথন ---------- */
enum { R_USER = 0, R_MODEL = 1, R_INFO = 2, R_USER_FAILED = 3 };
struct turn { int role; char *text; char *disp; };   /* disp: পর্দায় (NULL = text) — ধাপ ৩০খ */

static struct turn g_hist[MAX_TURNS];
static int  g_nhist = 0;

static char g_api_key[256] = "";
static char g_model[96]    = DEFAULT_MODEL;
static char g_prompt[16384] = "";     /* ধাপ ৩০গ: কয়েক লাইনের ঘর — কোড পেস্ট করা যায় */
static char g_status[192]  = "Ready. Set your API Key from File -> Set API Key...";

static gfx_font *g_font = NULL;        /* কথোপকথনের ফন্ট (সমান চওড়া) */
static gfx_font *g_title_font = NULL;

static void hist_add_disp(int role, const char *text, const char *disp)
{
    int i;
    if (g_nhist == MAX_TURNS) {                 /* পুরোনোটা ফেলে জায়গা */
        free(g_hist[0].text);
        free(g_hist[0].disp);
        for (i = 1; i < MAX_TURNS; i++) g_hist[i - 1] = g_hist[i];
        g_nhist--;
    }
    g_hist[g_nhist].role = role;
    g_hist[g_nhist].text = strdup(text ? text : "");
    g_hist[g_nhist].disp = disp ? strdup(disp) : NULL;
    g_nhist++;
}

static void hist_add(int role, const char *text) { hist_add_disp(role, text, NULL); }

static void hist_clear(void)
{
    int i;
    for (i = 0; i < g_nhist; i++) { free(g_hist[i].text); free(g_hist[i].disp); }
    g_nhist = 0;
}

/* ---------- পর্দার লাইন (পিক্সেল চওড়া দেখে ভাঙা) ---------- */
static char **g_lines = NULL;
static int  g_nlines = 0, g_capl = 0;
static int  g_sel = -1, g_top = 0;
static int  g_wrap_w = -1;                     /* যে চওড়ায় শেষবার সাজানো হয়েছিল */
static int  g_dirty = 1;                       /* লাইন আবার সাজাতে হবে */
static int  g_ascii_w[128];                    /* ASCII অক্ষরের চওড়া (ক্যাশ) */

static void lines_clear(void)
{
    int i;
    for (i = 0; i < g_nlines; i++) free(g_lines[i]);
    g_nlines = 0;
}

static void lines_push(const char *s, size_t n)
{
    char *l;
    if (g_nlines == g_capl) {
        int c = g_capl ? g_capl * 2 : 256;
        char **np = realloc(g_lines, sizeof(char *) * (size_t)c);
        if (!np) return;
        g_lines = np;
        g_capl = c;
    }
    l = malloc(n + 1);
    if (!l) return;
    memcpy(l, s, n);
    l[n] = '\0';
    g_lines[g_nlines++] = l;
}

static size_t utf8_len(unsigned char c)
{
    if (c < 0x80) return 1;
    if ((c & 0xE0) == 0xC0) return 2;
    if ((c & 0xF0) == 0xE0) return 3;
    if ((c & 0xF8) == 0xF0) return 4;
    return 1;
}

static int char_w(const char *s, size_t len)
{
    char tmp[8];
    unsigned char c = (unsigned char)s[0];
    if (len == 1 && c < 128) {
        if (g_ascii_w[c] < 0) {
            tmp[0] = (char)c;
            tmp[1] = '\0';
            g_ascii_w[c] = gfx_text_width(g_font, tmp);
        }
        return g_ascii_w[c];
    }
    if (len > 4) len = 4;
    memcpy(tmp, s, len);
    tmp[len] = '\0';
    return gfx_text_width(g_font, tmp);
}

/* এক লাইন (নতুন-লাইন ছাড়া) maxw পিক্সেলে ভেঙে তালিকায়; সম্ভব হলে ফাঁকা জায়গায় ভাঙে */
static void wrap_line(const char *s, size_t n, int maxw)
{
    size_t start = 0;
    if (n == 0) { lines_push("", 0); return; }
    while (start < n) {
        size_t i = start, last_space = 0;
        int w = 0;
        while (i < n) {
            size_t cl = utf8_len((unsigned char)s[i]);
            int cw;
            if (i + cl > n) cl = n - i;
            cw = char_w(s + i, cl);
            if (w + cw > maxw && i > start) break;
            w += cw;
            if (s[i] == ' ') last_space = i + 1;
            i += cl;
        }
        if (i < n && last_space > start) i = last_space;    /* শব্দ না কেটে */
        lines_push(s + start, i - start);
        start = i;
    }
}

/* লেখা (একাধিক লাইন) → পর্দার লাইন; ট্যাব = ৪ ফাঁকা, \r বাদ */
static void wrap_text(const char *text, int maxw)
{
    struct sbuf line = {0};
    const char *p = text;
    for (;;) {
        if (*p == '\n' || *p == '\0') {
            wrap_line(line.p ? line.p : "", line.n, maxw);
            line.n = 0;
            if (line.p) line.p[0] = '\0';
            if (*p == '\0') break;
            p++;
            continue;
        }
        if (*p == '\t') sb_adds(&line, "    ");
        else if (*p != '\r') sb_addc(&line, *p);
        p++;
    }
    sb_free(&line);
}

static void rebuild_lines(int maxw)
{
    int i;
    if (maxw < 40) maxw = 40;
    lines_clear();
    for (i = 0; i < g_nhist; i++) {
        const struct turn *t = &g_hist[i];
        if (t->role == R_USER || t->role == R_USER_FAILED)
            lines_push(t->role == R_USER ? "You:" : "You (not sent):", t->role == R_USER ? 4 : 15);
        else if (t->role == R_MODEL)
            lines_push("Gemini:", 7);
        wrap_text(t->disp ? t->disp : t->text, t->role == R_INFO ? maxw : maxw - 16);
        lines_push("", 0);
    }
    if (g_sel >= g_nlines) g_sel = -1;
    g_wrap_w = maxw;
    g_dirty = 0;
}

/* দেখার অংশ নিচে নিয়ে যাওয়া (নতুন উত্তর এলে) */
static int g_scroll_end = 0;
/* প্রশ্নের ঘরে কার্সর (শুরুতে আর পাঠানোর পরে) — না হলে টাইপ করা কোথাও যেত না */
static int g_focus_prompt = 1;

/* ---------- JSON ---------- */
static void json_escape_sb(struct sbuf *b, const char *src)
{
    char esc[8];
    for (; *src; src++) {
        unsigned char c = (unsigned char)*src;
        if (c == '"' || c == '\\') { sb_addc(b, '\\'); sb_addc(b, (char)c); }
        else if (c == '\n') sb_adds(b, "\\n");
        else if (c == '\r') sb_adds(b, "\\r");
        else if (c == '\t') sb_adds(b, "\\t");
        else if (c < 32) { snprintf(esc, sizeof(esc), "\\u%04x", c); sb_adds(b, esc); }
        else sb_addc(b, (char)c);
    }
}

static int hex4(const char *p)             /* 4টা হেক্স অঙ্ক → মান, ভুল হলে -1 */
{
    int i, v = 0;
    for (i = 0; i < 4; i++) {
        char c = p[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return -1;
    }
    return v;
}

static void put_utf8(struct sbuf *b, unsigned long cp)
{
    char o[4];
    size_t n;
    if (cp < 0x80) { o[0] = (char)cp; n = 1; }
    else if (cp < 0x800) { o[0] = (char)(0xC0 | (cp >> 6)); o[1] = (char)(0x80 | (cp & 0x3F)); n = 2; }
    else if (cp < 0x10000) {
        o[0] = (char)(0xE0 | (cp >> 12)); o[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        o[2] = (char)(0x80 | (cp & 0x3F)); n = 3;
    } else {
        o[0] = (char)(0xF0 | (cp >> 18)); o[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        o[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); o[3] = (char)(0x80 | (cp & 0x3F)); n = 4;
    }
    sb_add(b, o, n);
}

/* p = খোলা " এর ঠিক পরের অক্ষর; \uXXXX (surrogate জোড়াসহ) UTF-8 হয়। ফেরত: বন্ধ " এর পরে */
static const char *json_read_string(const char *p, struct sbuf *out)
{
    while (*p && *p != '"') {
        if (*p == '\\' && p[1]) {
            p++;
            if (*p == 'n') sb_addc(out, '\n');
            else if (*p == 'r') { /* বাদ */ }
            else if (*p == 't') sb_addc(out, '\t');
            else if (*p == 'b' || *p == 'f') { /* বাদ */ }
            else if (*p == 'u') {
                int v = hex4(p + 1);
                if (v < 0) sb_addc(out, 'u');
                else {
                    unsigned long cp = (unsigned long)v;
                    p += 4;
                    if (cp >= 0xD800 && cp < 0xDC00 && p[1] == '\\' && p[2] == 'u') {
                        int lo = hex4(p + 3);
                        if (lo >= 0xDC00 && lo < 0xE000) {
                            cp = 0x10000UL + ((cp - 0xD800UL) << 10) + (unsigned long)(lo - 0xDC00);
                            p += 6;
                        }
                    }
                    put_utf8(out, cp);
                }
            }
            else sb_addc(out, *p);
            p++;
        } else {
            sb_addc(out, *p++);
        }
    }
    return *p == '"' ? p + 1 : p;
}

/* json-এ key-এর পরের স্ট্রিং মান (প্রথমটা) out-এ; পেলে 1 */
static int json_find_string(const char *json, const char *key, struct sbuf *out)
{
    const char *p = strstr(json, key);
    if (!p) return 0;
    p += strlen(key);
    while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r' || *p == ':') p++;
    if (*p != '"') return 0;
    json_read_string(p + 1, out);
    return 1;
}

/* সব "text" অংশ জুড়ে উত্তর; না পেলে 0 (তখন err-এ Google-এর বার্তা/finishReason) */
static int extract_gemini_text(const char *json, struct sbuf *out, struct sbuf *err)
{
    const char *key = "\"text\"";
    const char *p = json;
    int found = 0;
    while ((p = strstr(p, key)) != NULL) {
        p += strlen(key);
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p != ':') continue;
        p++;
        while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r') p++;
        if (*p != '"') continue;
        found = 1;
        p = json_read_string(p + 1, out);
    }
    if (found) return 1;
    if (json_find_string(json, "\"message\"", err)) return 0;
    if (json_find_string(json, "\"finishReason\"", err)) {
        struct sbuf t = {0};
        sb_adds(&t, "No answer (finishReason: ");
        sb_add(&t, err->p, err->n);
        sb_adds(&t, ")");
        sb_free(err);
        *err = t;
        return 0;
    }
    if (json && *json) {
        sb_adds(err, "Unexpected response: ");
        sb_add(err, json, strlen(json) > 400 ? 400 : strlen(json));
    }
    return 0;
}

/* ---------- অনুরোধ (আলাদা thread) ---------- */
struct job {
    char url[256];
    char headers[320];
    struct sbuf body;
    /* ফল */
    int ok;
    int status;
    struct sbuf answer;
    struct sbuf error;
};

static struct job *g_job = NULL;
static volatile int g_busy = 0, g_done = 0;
static long g_busy_since = 0;

static void on_data(void *ctx, const void *d, size_t n)
{
    struct sbuf *b = ctx;
    if (b->n + n < MAX_RESP) sb_add(b, d, n);
}

static void *worker(void *arg)
{
    struct job *j = arg;
    struct sbuf resp = {0};
    struct rozhttp_req q;
    struct rozhttp_opts o;
    struct rozhttp_result r;
    int rc;

    memset(&q, 0, sizeof(q));
    memset(&o, 0, sizeof(o));
    memset(&r, 0, sizeof(r));
    q.method = "POST";
    q.body = j->body.p;
    q.body_len = j->body.n;
    q.content_type = "application/json";
    q.headers = j->headers;
    q.compressed = 1;
    o.header_fd = -1;
    o.on_data = on_data;
    o.on_data_ctx = &resp;

    rc = rozhttp_request(j->url, &q, -1, &o, &r);
    j->status = r.status;
    if (resp.p) j->ok = extract_gemini_text(resp.p, &j->answer, &j->error);
    if (rc < 0 && !j->ok) {
        if (!j->error.n) sb_adds(&j->error, r.error[0] ? r.error : "request failed");
    } else if (rc < 0) {
        j->ok = 0;                               /* 2xx নয়, অথচ লেখা এল — ভুল হিসেবে দেখাই */
        sb_free(&j->error);
        sb_adds(&j->error, j->answer.p ? j->answer.p : r.error);
    } else if (!j->ok && !j->error.n) {
        sb_adds(&j->error, "Empty response.");
    }
    sb_free(&resp);
    /* চাবি মেমোরিতে কম সময় থাকুক */
    memset(j->headers, 0, sizeof(j->headers));
    g_done = 1;
    return NULL;
}

/* এখনকার কথোপকথন থেকে JSON শরীর; শেষে নতুন প্রশ্ন (g_hist-এর শেষটা) */
static void build_body(struct sbuf *b)
{
    int i, first = 0, cnt = 0, sent = 0;
    for (i = g_nhist - 1; i >= 0; i--) {         /* শেষ MAX_SEND-টা user/model বার্তা */
        if (g_hist[i].role != R_USER && g_hist[i].role != R_MODEL) continue;
        if (++cnt > MAX_SEND) break;
        first = i;
    }
    while (first < g_nhist && g_hist[first].role != R_USER) first++;   /* user দিয়ে শুরু */
    sb_adds(b, "{\"systemInstruction\":{\"parts\":[{\"text\":\"");
    json_escape_sb(b, SYSTEM_HINT);
    sb_adds(b, "\"}]},\"contents\":[");
    for (i = first; i < g_nhist; i++) {
        const struct turn *t = &g_hist[i];
        if (t->role != R_USER && t->role != R_MODEL) continue;
        if (sent++) sb_addc(b, ',');
        sb_adds(b, t->role == R_USER ? "{\"role\":\"user\",\"parts\":[{\"text\":\""
                                     : "{\"role\":\"model\",\"parts\":[{\"text\":\"");
        json_escape_sb(b, t->text);
        sb_adds(b, "\"}]}");
    }
    sb_adds(b, "]}");
}

static const char *api_base(void)
{
    const char *b = getenv("GEMINI_API_BASE");
    return (b && *b) ? b : API_BASE;
}

/* ---------- সংযুক্ত ফাইল (ধাপ ৩০খ) ---------- */
#define ATTACH_MAX (1024 * 1024)
static char g_att_name[256];
static char *g_att_text;
static size_t g_att_len;

static void attach_clear(void)
{
    free(g_att_text);
    g_att_text = NULL;
    g_att_len = 0;
    g_att_name[0] = '\0';
}

static void attach_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    struct sbuf b = {0};
    char buf[4096];
    size_t n, i;
    const char *base = strrchr(path, '/');
    if (!f) { snprintf(g_status, sizeof(g_status), "Cannot open %s.", path); return; }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (i = 0; i < n; i++) if (buf[i] == '\0') break;
        if (i < n) { fclose(f); sb_free(&b); snprintf(g_status, sizeof(g_status), "Not a text file - only text can be attached."); return; }
        if (b.n + n > ATTACH_MAX) { fclose(f); sb_free(&b); snprintf(g_status, sizeof(g_status), "The file is larger than 1 MiB."); return; }
        sb_add(&b, buf, n);
    }
    fclose(f);
    attach_clear();
    g_att_text = b.p ? b.p : strdup("");
    g_att_len = b.n;
    snprintf(g_att_name, sizeof(g_att_name), "%s", base ? base + 1 : path);
    snprintf(g_status, sizeof(g_status), "Attached %s (%lu KB) - it goes with your next question.",
             g_att_name, (unsigned long)((g_att_len + 1023) / 1024));
}

static void ask_gemini(ui_ctx *u, const char *prompt)
{
    struct job *j;
    pthread_t th;

    if (g_busy) return;
    if (g_api_key[0] == '\0') {
        ui_msgbox("API Key Missing", "Please set your Gemini API Key first (File -> Set API Key).",
                  UI_MB_OK | UI_MB_WARN);
        return;
    }
    if (!prompt || prompt[0] == '\0') return;

    j = calloc(1, sizeof(*j));
    if (!j) { snprintf(g_status, sizeof(g_status), "Error: out of memory."); return; }
    if (g_att_text) {                          /* ধাপ ৩০খ: ফাইলটা প্রশ্নের সাথে */
        struct sbuf full = {0}, disp = {0};
        char tail[320];
        sb_adds(&full, prompt);
        sb_adds(&full, "\n\nFile `");
        sb_adds(&full, g_att_name);
        sb_adds(&full, "`:\n```\n");
        sb_add(&full, g_att_text, g_att_len);
        sb_adds(&full, "\n```\n");
        sb_adds(&disp, prompt);
        snprintf(tail, sizeof(tail), "\n[attached: %s, %lu KB]", g_att_name, (unsigned long)((g_att_len + 1023) / 1024));
        sb_adds(&disp, tail);
        hist_add_disp(R_USER, full.p, disp.p);
        sb_free(&full);
        sb_free(&disp);
        attach_clear();
    } else {
        hist_add(R_USER, prompt);
    }
    snprintf(j->url, sizeof(j->url), API_PATH_FMT, api_base(), g_model);
    /* চাবি URL-এ (?key=...) নয় — হেডারে, যাতে লগ/ইতিহাসে না থাকে */
    snprintf(j->headers, sizeof(j->headers), "x-goog-api-key: %s\r\n", g_api_key);
    build_body(&j->body);

    g_job = j;
    g_done = 0;
    g_busy = 1;
    g_busy_since = u->now;
    if (pthread_create(&th, NULL, worker, j) != 0) {
        g_busy = 0;
        g_job = NULL;
        g_hist[g_nhist - 1].role = R_USER_FAILED;
        sb_free(&j->body);
        free(j);
        snprintf(g_status, sizeof(g_status), "Error: could not start a thread.");
    } else {
        pthread_detach(th);
        snprintf(g_status, sizeof(g_status), "Thinking... please wait.");
    }
    g_dirty = 1;
    g_scroll_end = 1;
}

/* thread শেষ হলে ফল কথোপকথনে */
static void finish_job(void)
{
    struct job *j = g_job;
    if (!j) return;
    if (j->ok) {
        hist_add(R_MODEL, j->answer.p ? j->answer.p : "");
        snprintf(g_status, sizeof(g_status), "Done (HTTP %d).", j->status);
    } else {
        struct sbuf m = {0};
        /* প্রশ্নটা পরের অনুরোধে আর যাবে না (user/model পালা ঠিক রাখতে) */
        if (g_nhist > 0 && g_hist[g_nhist - 1].role == R_USER) g_hist[g_nhist - 1].role = R_USER_FAILED;
        if (j->status > 0) {
            char h[48];
            snprintf(h, sizeof(h), "Error (HTTP %d): ", j->status);
            sb_adds(&m, h);
        } else sb_adds(&m, "Error: ");
        sb_add(&m, j->error.p ? j->error.p : "", j->error.n);
        hist_add(R_INFO, m.p);
        sb_free(&m);
        if (j->status > 0) snprintf(g_status, sizeof(g_status), "HTTP %d. See the message above.", j->status);
        else snprintf(g_status, sizeof(g_status), "Failed. See the message above.");
    }
    sb_free(&j->body);
    sb_free(&j->answer);
    sb_free(&j->error);
    free(j);
    g_job = NULL;
    g_busy = 0;
    g_done = 0;
    g_dirty = 1;
    g_scroll_end = 1;
}

/* ---------- চাবি আর সেটিং ---------- */
static void trim_key(char *k)       /* পেস্ট করা চাবির আগে-পরের ফাঁকা/নতুন লাইন বাদ */
{
    size_t len = strlen(k), start = 0;
    while (len > 0 && (k[len - 1] == ' ' || k[len - 1] == '\t' || k[len - 1] == '\n' || k[len - 1] == '\r'))
        k[--len] = '\0';
    while (k[start] == ' ' || k[start] == '\t') start++;
    if (start) memmove(k, k + start, strlen(k + start) + 1);
}

static void config_path(char *out, size_t n, const char *file)
{
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/home";
    snprintf(out, n, "%s/.config/%s", home, file);
}

static int ensure_config_dir(void)
{
    char d[256];
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/home";
    snprintf(d, sizeof(d), "%s/.config", home);
    if (mkdir(d, 0700) < 0) {
        struct stat st;
        if (stat(d, &st) < 0 || !S_ISDIR(st.st_mode)) return -1;
    }
    return 0;
}

static int read_first_line(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    buf[0] = '\0';
    if (!fgets(buf, (int)n, f)) buf[0] = '\0';
    fclose(f);
    trim_key(buf);
    return buf[0] != '\0';
}

static void load_settings(void)
{
    char path[256], line[160];
    FILE *f;
    config_path(path, sizeof(path), "gemini.key");
    if (!read_first_line(path, g_api_key, sizeof(g_api_key)))
        if (!read_first_line("/etc/gemini.key", g_api_key, sizeof(g_api_key)))
            read_first_line("gemini.key", g_api_key, sizeof(g_api_key));     /* পুরোনো জায়গা */
    config_path(path, sizeof(path), "gemini.conf");
    f = fopen(path, "r");
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            trim_key(line);
            if (strncmp(line, "model=", 6) == 0 && line[6]) snprintf(g_model, sizeof(g_model), "%s", line + 6);
        }
        fclose(f);
    }
}

static int save_api_key(void)
{
    char path[256];
    FILE *f;
    if (ensure_config_dir() < 0) return -1;
    config_path(path, sizeof(path), "gemini.key");
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "%s\n", g_api_key);
    fclose(f);
    return 0;
}

static int save_conf(void)
{
    char path[256];
    FILE *f;
    if (ensure_config_dir() < 0) return -1;
    config_path(path, sizeof(path), "gemini.conf");
    f = fopen(path, "w");
    if (!f) return -1;
    fprintf(f, "model=%s\n", g_model);
    fclose(f);
    return 0;
}

/* ---------- কপি / Notepad ---------- */
static const char *last_answer(void)
{
    int i;
    for (i = g_nhist - 1; i >= 0; i--)
        if (g_hist[i].role == R_MODEL) return g_hist[i].text;
    return NULL;
}

static void copy_last_answer(void)
{
    const char *a = last_answer();
    if (!a) { snprintf(g_status, sizeof(g_status), "No answer to copy yet."); return; }
    ui_clip_set(a, (int)strlen(a));
    snprintf(g_status, sizeof(g_status), "Copied the last answer to the clipboard.");
}

static void copy_chat(void)
{
    struct sbuf b = {0};
    int i;
    for (i = 0; i < g_nhist; i++) {
        const struct turn *t = &g_hist[i];
        sb_adds(&b, t->role == R_MODEL ? "Gemini:\n" : t->role == R_INFO ? "" : "You:\n");
        sb_adds(&b, t->text);
        sb_adds(&b, "\n\n");
    }
    if (b.n) {
        ui_clip_set(b.p, (int)b.n);
        snprintf(g_status, sizeof(g_status), "Copied the whole chat to the clipboard.");
    }
    sb_free(&b);
}

static void copy_selected_line(void)
{
    if (g_sel < 0 || g_sel >= g_nlines) return;
    ui_clip_set(g_lines[g_sel], (int)strlen(g_lines[g_sel]));
    snprintf(g_status, sizeof(g_status), "Copied one line.");
}

static void open_in_notepad(void)
{
    const char *a = last_answer();
    const char *argv[3];
    char path[64];
    FILE *f;
    if (!a) { snprintf(g_status, sizeof(g_status), "No answer yet."); return; }
    snprintf(path, sizeof(path), "/tmp/gemini-answer-%d.md", (int)getpid());
    f = fopen(path, "w");
    if (!f) { snprintf(g_status, sizeof(g_status), "Could not write %s.", path); return; }
    fputs(a, f);
    fclose(f);
    argv[0] = "notepad";
    argv[1] = path;
    argv[2] = NULL;
    if (ui_launch(argv, NULL) < 0) snprintf(g_status, sizeof(g_status), "Could not start Notepad.");
    else snprintf(g_status, sizeof(g_status), "Opened the last answer in Notepad (%s).", path);
}

/* ---------- উত্তরের কোড (ধাপ ৩০খ) ---------- */
/* ```lang … ``` ব্লকগুলোর ভেতরটুকু (indent অক্ষত) out-এ; প্রথম ব্লকের ভাষা lang-এ। ফেরত: কয়টা ব্লক */
static int extract_code(const char *a, struct sbuf *out, char *lang, size_t lsize)
{
    int inside = 0, blocks = 0;
    const char *p = a;
    lang[0] = '\0';
    while (p && *p) {
        const char *e = strchr(p, '\n'), *q = p;
        size_t len = e ? (size_t)(e - p) : strlen(p);
        while (q < p + len && (*q == ' ' || *q == '\t')) q++;
        if ((size_t)(p + len - q) >= 3 && !strncmp(q, "```", 3)) {
            if (!inside) {
                blocks++;
                if (blocks > 1) sb_addc(out, '\n');
                if (!lang[0]) {
                    size_t k = 0;
                    q += 3;
                    while (q < p + len && k + 1 < lsize && *q != ' ' && *q != '\r') lang[k++] = *q++;
                    lang[k] = '\0';
                }
            }
            inside = !inside;
        } else if (inside) {
            sb_add(out, p, len);
            if (len && p[len - 1] == '\r') out->p[--out->n] = '\0';
            sb_addc(out, '\n');
        }
        p = e ? e + 1 : NULL;
    }
    return blocks;
}

static const char *code_ext(const char *lang)
{
    if (!strcmp(lang, "c") || !strcmp(lang, "C") || !strcmp(lang, "h")) return ".c";
    if (!strcmp(lang, "cpp") || !strcmp(lang, "c++") || !strcmp(lang, "cc") || !strcmp(lang, "cxx")) return ".cpp";
    if (!strcmp(lang, "lua")) return ".lua";
    if (!strcmp(lang, "sh") || !strcmp(lang, "bash") || !strcmp(lang, "shell")) return ".sh";
    if (!strcmp(lang, "make") || !strcmp(lang, "makefile")) return ".mk";
    return ".txt";
}

/* what: 0 = কপি, 1 = ফাইলে সেভ, 2 = Code-এ খোলা */
static void code_action(int what)
{
    const char *a = last_answer();
    struct sbuf code = {0};
    char lang[16], path[256];
    FILE *f;
    if (!a) { snprintf(g_status, sizeof(g_status), "No answer yet."); return; }
    if (!extract_code(a, &code, lang, sizeof(lang)) || !code.n) {
        sb_free(&code);
        snprintf(g_status, sizeof(g_status), "The last answer has no ``` code block - F2 copies the whole answer.");
        return;
    }
    if (what == 0) {
        ui_clip_set(code.p, (int)code.n);
        {
            unsigned long lines = 0;
            size_t i;
            for (i = 0; i < code.n; i++) if (code.p[i] == '\n') lines++;
            snprintf(g_status, sizeof(g_status), "Copied the code (%lu lines) - paste it in Code with Ctrl+V.", lines);
        }
    } else {
        if (what == 1) {
            const char *home = getenv("HOME");
            snprintf(path, sizeof(path), "%s/gemini-code%s", home && *home ? home : "/home", code_ext(lang));
            if (!ui_filedlg("Save code as", path, sizeof(path), 1)) { sb_free(&code); return; }
        } else {
            snprintf(path, sizeof(path), "/tmp/gemini-code-%d%s", (int)getpid(), code_ext(lang));
        }
        f = fopen(path, "w");
        if (!f) snprintf(g_status, sizeof(g_status), "Could not write %s.", path);
        else {
            fwrite(code.p, 1, code.n, f);
            fclose(f);
            if (what == 2) {
                const char *argv[3];
                argv[0] = "code"; argv[1] = path; argv[2] = NULL;
                if (ui_launch(argv, NULL) < 0) snprintf(g_status, sizeof(g_status), "Could not start Code.");
                else snprintf(g_status, sizeof(g_status), "Opened the code in Code (%s) - F5 compiles and runs.", path);
            } else snprintf(g_status, sizeof(g_status), "Saved the code to %s.", path);
        }
    }
    sb_free(&code);
}

/* ---------- মেনু ---------- */
enum { M_SET_KEY = 1, M_CLEAR, M_COPY, M_QUIT, M_ABOUT, M_COPY_CHAT, M_COPY_LINE, M_NOTEPAD, M_MODEL,
       M_ATTACH, M_CODE_COPY, M_CODE_SAVE, M_CODE_OPEN };              /* ধাপ ৩০খ */

static const struct ui_menuitem file_items[] = {
    { "Attach file...",    "Ctrl+O", M_ATTACH },
    { "Set API Key...",    "Ctrl+K", M_SET_KEY },
    { "New chat (clear)",  "Ctrl+L", M_CLEAR },
    { "-",                 NULL,     0 },
    { "Exit",              "Ctrl+Q", M_QUIT }
};
/* "Ctrl+C" মেনুর শর্টকাট হলে ui_menubar কী নিয়ে নেয় — প্রম্পট বক্সে Ctrl+C (কপি) চলত না।
 * তাই F-কী। */
static const struct ui_menuitem edit_items[] = {
    { "Copy last answer",            "F2", M_COPY },
    { "Copy whole chat",             "F3", M_COPY_CHAT },
    { "Copy selected line",          "F7", M_COPY_LINE },
    { "Open last answer in Notepad", "F4", M_NOTEPAD },
    { "Copy code only",              "F5", M_CODE_COPY },
    { "Save code as...",             "Ctrl+S", M_CODE_SAVE },
    { "Open code in Code",           "F8", M_CODE_OPEN }
};
static const struct ui_menuitem set_items[] = { { "Model...", "F6", M_MODEL } };
static const struct ui_menuitem help_items[] = { { "About", "F1", M_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 5 },
    { "Edit", edit_items, 7 },
    { "Settings", set_items, 1 },
    { "Help", help_items, 1 }
};

static void welcome(void)
{
    hist_add(R_INFO,
             "Welcome to Gemini AI on rozOS!\n"
             "1. Get a free key at https://aistudio.google.com/apikey\n"
             "2. File -> Set API Key... and paste it (saved in ~/.config/gemini.key).\n"
             "3. Type your question below and press Ctrl+Enter or click Ask (Enter = new line).\n"
             "Earlier questions and answers go with each new question; File -> New chat starts over.\n"
             "F2 copies the last answer, F4 opens it in Notepad. Ctrl+Space types Bangla.\n"
             "Code: F5 copies only the code (with its indent), F8 opens it in Code, Ctrl+S saves it.\n"
             "Ctrl+O attaches a file to your next question (your code, or /usr/share/doc/rozos/\n"
             "rozos-for-games-ai.txt / rozos-for-system-ai.txt so Gemini knows rozOS's C libraries).");
}

/* টার্মিনাল: gemini -p "প্রশ্ন" (বা -m MODEL) — জানালা ছাড়া, উত্তর stdout-এ */
static int cli_main(int argc, char **argv)
{
    struct job j;
    int i;
    const char *prompt = NULL;

    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) prompt = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) snprintf(g_model, sizeof(g_model), "%s", argv[++i]);
        else {
            fprintf(stderr, "usage: gemini                  (the window)\n"
                            "       gemini [-m MODEL] -p \"question\"   (answer on stdout)\n");
            return 2;
        }
    }
    if (!prompt) { fprintf(stderr, "gemini: -p \"question\" needed\n"); return 2; }
    if (!g_api_key[0]) {
        fprintf(stderr, "gemini: no API key - put it in ~/.config/gemini.key (or use the window)\n");
        return 1;
    }
    memset(&j, 0, sizeof(j));
    hist_add(R_USER, prompt);
    snprintf(j.url, sizeof(j.url), API_PATH_FMT, api_base(), g_model);
    snprintf(j.headers, sizeof(j.headers), "x-goog-api-key: %s\r\n", g_api_key);
    build_body(&j.body);
    worker(&j);
    if (j.ok) {
        fputs(j.answer.p ? j.answer.p : "", stdout);
        if (!j.answer.n || j.answer.p[j.answer.n - 1] != '\n') putchar('\n');
    } else if (j.status > 0) fprintf(stderr, "gemini: HTTP %d: %s\n", j.status, j.error.p ? j.error.p : "");
    else fprintf(stderr, "gemini: %s\n", j.error.p ? j.error.p : "failed");
    return j.ok ? 0 : 1;
}

int main(int argc, char **argv)
{
    ui_ctx ui;
    ui_ctx *u = &ui;
    int i;

    if (argc > 1) {
        load_settings();
        return cli_main(argc, argv);
    }
    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "gemini: needs the desktop (rozwm)\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);

    g_font = gfx_font_system(1, 14);              /* সমান চওড়া: কোডের indent ঠিক থাকে */
    g_title_font = gfx_font_system(0, 22);
    for (i = 0; i < 128; i++) g_ascii_w[i] = -1;

    load_settings();
    if (g_api_key[0] != '\0')
        snprintf(g_status, sizeof(g_status), "API Key loaded. Type your question below.");
    welcome();

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *t = ui_theme_get();
        int W = u->w, H = u->h, oy = UI_MENUBAR_H, margin = 16;
        int input_h = 4 * 18 + 6;                 /* ধাপ ৩০গ: ৪ লাইনের প্রশ্নের ঘর */
        int list_y = oy + 44, list_h = H - list_y - 96 - (input_h - UI_TEXTBOX_H);
        int list_w = W - margin * 2;
        int input_y = H - 72 - (input_h - UI_TEXTBOX_H), btn_w = 90;
        int act, tb_ret, vis;
        char title[160];

        if (g_busy && g_done) finish_job();
        u->tick_ms = g_busy ? 250 : 0;            /* অপেক্ষার সময় সেকেন্ড গোনা আর ফল ধরা */
        if (g_busy)
            snprintf(g_status, sizeof(g_status), "Thinking... %ld s", (u->now - g_busy_since) / 1000);

        if (g_dirty || g_wrap_w != list_w - 16 - 12) rebuild_lines(list_w - 16 - 12);
        if (list_h < 40) list_h = 40;
        vis = (list_h - 4) / 20;                  /* ui_do_list-এর সারি ২০ px */
        if (g_scroll_end) {
            g_top = g_nlines > vis ? g_nlines - vis : 0;
            g_scroll_end = 0;
        }

        gfx_clear(s, t->window_bg);
        act = ui_menubar(u, 0, 0, W, menus, 4);

        ui_draw_icon(s, margin, oy + 10, 24, "gemini", 'n');
        snprintf(title, sizeof(title), "Gemini  (%s)", g_model);
        gfx_text(s, g_title_font, margin + 32, oy + 10, title, t->text);
        ui_label(s, W - 160, oy + 16, (g_api_key[0] != '\0') ? "Key: Configured" : "Key: Not Set",
                 (g_api_key[0] != '\0') ? GFX_GREEN : GFX_YELLOW);

        /* প্রশ্নের ঘর তালিকার আগে: তালিকায় স্ক্রলবার এলে উইজেটের নম্বর সরে যায়, তখন ফোকাস হারাত */
        ui_label(s, margin, input_y - 18,
                 g_busy ? "Waiting for the answer..." : "Prompt - Ctrl+Enter or Ask sends, Enter = new line:", t->text_dim);
        if (g_focus_prompt) { ui_focus_next(u); g_focus_prompt = 0; }
        tb_ret = ui_do_textarea(u, margin, input_y, W - margin * 2 - btn_w - 8, input_h, g_prompt, sizeof(g_prompt));

        ui_list_font(g_font);
        ui_do_list(u, margin, list_y, list_w, list_h, (const char *const *)g_lines, g_nlines, &g_sel, &g_top);
        ui_list_font(NULL);

        if (g_att_text) {                         /* ধাপ ৩০খ: সংযুক্ত ফাইল (তালিকার পরে — উইজেট নম্বর স্থির) */
            char al[300];
            snprintf(al, sizeof(al), "Attached: %s (%lu KB)", g_att_name, (unsigned long)((g_att_len + 1023) / 1024));
            ui_label(s, margin + 380, input_y - 18, al, GFX_GREEN);
            if (ui_do_button(u, W - margin - btn_w, input_y - 22, btn_w, 18, "Remove")) {
                attach_clear();
                snprintf(g_status, sizeof(g_status), "Attachment removed.");
                ui_redraw(u);
            }
        }

        if (ui_do_button(u, W - margin - btn_w, input_y, btn_w, UI_TEXTBOX_H + 4, g_busy ? "..." : "Ask")
            || tb_ret == 2) {
            if (g_prompt[0] != '\0' && !g_busy) {
                ask_gemini(u, g_prompt);
                if (g_busy) g_prompt[0] = '\0';
                g_focus_prompt = 1;
                ui_redraw(u);
            }
        }

        ui_statusbar(s, 0, H - 24, W, 24, g_status);

        if (act == M_SET_KEY) {
            /* আলাদা বাফারে — Cancel করলে পুরনো চাবি অক্ষত */
            char tmp[sizeof(g_api_key)];
            tmp[0] = '\0';
            if (ui_passwordbox("Gemini API Key", "Enter your Google AI Studio API Key:", tmp, sizeof(tmp), 0)) {
                trim_key(tmp);
                if (tmp[0] != '\0') {
                    snprintf(g_api_key, sizeof(g_api_key), "%s", tmp);
                    if (save_api_key() == 0)
                        snprintf(g_status, sizeof(g_status), "API Key saved to ~/.config/gemini.key.");
                    else
                        snprintf(g_status, sizeof(g_status), "API Key set, but could not write ~/.config/gemini.key.");
                }
            }
            memset(tmp, 0, sizeof(tmp));
            ui_redraw(u);
        } else if (act == M_CLEAR) {
            if (g_busy) snprintf(g_status, sizeof(g_status), "Wait for the answer first.");
            else {
                hist_clear();
                g_sel = -1;
                g_top = 0;
                g_dirty = 1;
                snprintf(g_status, sizeof(g_status), "New chat.");
            }
            g_focus_prompt = 1;
            ui_redraw(u);
        } else if (act == M_COPY) {
            copy_last_answer();
            ui_redraw(u);
        } else if (act == M_COPY_CHAT) {
            copy_chat();
            ui_redraw(u);
        } else if (act == M_COPY_LINE) {
            copy_selected_line();
            ui_redraw(u);
        } else if (act == M_ATTACH) {
            char ap[256];
            const char *home = getenv("HOME");
            snprintf(ap, sizeof(ap), "%s/", home && *home ? home : "/home");
            if (ui_filedlg("Attach a text file", ap, sizeof(ap), 0)) attach_file(ap);
            ui_redraw(u);
        } else if (act == M_CODE_COPY || act == M_CODE_SAVE || act == M_CODE_OPEN) {
            code_action(act == M_CODE_COPY ? 0 : act == M_CODE_SAVE ? 1 : 2);
            ui_redraw(u);
        } else if (act == M_NOTEPAD) {
            open_in_notepad();
            ui_redraw(u);
        } else if (act == M_MODEL) {
            char tmp[sizeof(g_model)];
            snprintf(tmp, sizeof(tmp), "%s", g_model);
            if (ui_inputbox("Gemini model", "Model name (e.g. " DEFAULT_MODEL "):", tmp, sizeof(tmp))) {
                trim_key(tmp);
                if (tmp[0] && !strchr(tmp, '/') && !strchr(tmp, '?')) {
                    snprintf(g_model, sizeof(g_model), "%s", tmp);
                    if (save_conf() == 0) snprintf(g_status, sizeof(g_status), "Model: %s (saved).", g_model);
                    else snprintf(g_status, sizeof(g_status), "Model: %s (could not save).", g_model);
                }
            }
            ui_redraw(u);
        } else if (act == M_QUIT) {
            u->closing = 1;
        } else if (act == M_ABOUT) {
            ui_msgbox("About Gemini for rozOS",
                      "Gemini AI client for rozOS " APP_VERSION "\n"
                      "Built with librozui, librozgfx and rozhttp (TLS 1.3, Mbed TLS).\n"
                      "More: help gemini", UI_MB_OK | UI_MB_INFO);
            ui_redraw(u);
        }

        if (u->closing) {
            u->closing = 0;
            if (ui_msgbox("Exit", g_busy ? "An answer is still coming. Close Gemini AI?" : "Close Gemini AI?",
                          UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) ui_quit(u);
            ui_redraw(u);
        }
    }

    if (g_title_font) gfx_font_free(g_title_font);
    if (g_font) gfx_font_free(g_font);
    gfx_quit();
    memset(g_api_key, 0, sizeof(g_api_key));
    return 0;
}

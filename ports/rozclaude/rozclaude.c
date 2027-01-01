/* rozClaude — rozOS-এ Claude (Anthropic API) দিয়ে লগ দেখা, সমস্যা খোঁজা আর রিপোর্ট (ধাপ ৩৩ট, প্যাকেজ)
 *
 *   rozclaude                      জানালা (Start > System > rozClaude)
 *   rozclaude --check              লগ দেখে রিপোর্ট (টার্মিনালে, শুধু পড়ার কাজ)
 *   rozclaude [-m MODEL] -p "প্রশ্ন"
 *
 * Claude-কে কয়েকটা "টুল" দেওয়া হয় (Messages API-র tool use): run_command, kmon (কার্নেলের শুধু-পড়ার
 * তালিকা — rozos_kcmd), read_file, write_file, save_report। Claude টুল চাইলে rozClaude চালায় আর ফল
 * ফেরত পাঠায় — উত্তর শেষ না হওয়া পর্যন্ত (প্রতি প্রশ্নে ৩০ ধাপ পর্যন্ত)। শুধু পড়ার কমান্ড (dmesg, cat,
 * grep, ls ... — > < ; & ` $ ছাড়া, গোপন ফাইল নয়) আর kmon সাথে সাথে চলে; বাকি সব (লেখা, বদল) আগে
 * জিজ্ঞেস করে: Allow / Skip / Stop। প্রতিটা ধাপ চ্যাটে দেখা যায় ("> run: ...")।
 * চাবি: ~/.config/rozclaude/key, এই যন্ত্রের চাবিতে ChaCha20-Poly1305 (rozmail-এর মতো)।
 * রিপোর্ট: ~/Documents/rozClaude/report-*.md (দ্বিতীয় USB থাকলে rozOS-reports/-এও)।
 * চ্যাটের জানালা, লাইন ভাঙা, JSON পড়া আর কপি/কোডের অংশ gemini.c (gemini প্যাকেজ) থেকে।
 * $ROZCLAUDE_API = অন্য ঠিকানা (পরীক্ষা/proxy)।
 *
 * 1.1.0 (২০২৬-১২-১৪, ইউজারের পরিকল্পনা `claude/rozos-plan-rozclaude11.md`):
 *  - Attach (Ctrl+O / Files থেকে টেনে ছাড়া): শুধু লেখার ফাইল (≤১ MiB, ৮টা পর্যন্ত), প্রশ্নের সাথে যায়।
 *  - অনুমতির স্তর (Settings, ডিফল্ট Safe): Safe = আগের মতো (লেখা/বানানো/চালানো শুধু ~/rozClaude/work);
 *    Developer = /home আর /tmp-এর যেকোনো জায়গায় ফাইল বানানো/বদলানো, যেকোনো ফোল্ডারে বানানো, cp/mv/mkdir/
 *    tar/rozpkg install ...; Agent = সিস্টেমের ফাইলও (/bin /etc /boot /usr ...) — শুধু এই স্তরে, সবসময় জিজ্ঞেস।
 *  - সব স্তরে কখনোই নয় (ইউজারের নিয়ম, জিজ্ঞেসও নয়): NVMe; rm -r / অনেক ফাইল মোছা; mkfs, dd, /dev/sd*-এ
 *    লেখা; rozinstall, kinstall; reboot, poweroff; kill; গোপন ফাইল (চাবি, পাসওয়ার্ড, মেইল)।
 *  - এজেন্ট: নতুন টুল edit_file (খোঁজা-বদল), list_dir, search; ধাপের সীমা Settings-এ; জিজ্ঞাসায়
 *    "Allow all (this task)" (সিস্টেমের ফাইল আর প্রোগ্রাম চালানো তবুও প্রতিবার জিজ্ঞেস)।
 *  - Undo: বদলের আগে কপি ~/.rozclaude/backup/<সময়>/ (File > Undo last task); কাজের খাতা
 *    ~/.config/rozclaude/actions.log।
 * 1.1.1: সময় স্থানীয় (/etc/rozos.conf-এর utc_offset — ডেস্কটপের ঘড়ির মতো; আগে UTC); Undo করলে পরের প্রশ্নের
 *    সাথে Claude জানে কোন ফাইল ফেরানো/মোছা হলো; system prompt-এ ~ = /home আর আপেক্ষিক পথ = কাজের ফোল্ডার।
 *
 * বানানো (rozOS-এ): make   (tcc rozclaude.c -lrozui -lrozgfx -lrozhttp -lbearssl -lm) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <ctype.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/random.h>
#include <dirent.h>
#include <rozos.h>
#include <rozui.h>
#include <rozgfx.h>
#include <rozhttp.h>
#include <bearssl.h>

#define APP_NAME      "rozClaude"
#define APP_VERSION   "1.1.1"
#define WIN_W         820
#define WIN_H         (580 + UI_MENUBAR_H)
#define DEFAULT_MODEL "claude-haiku-5-5"
#define API_URL       "https://api.anthropic.com/v1/messages"
/* 1.0.1: OpenRouter — একই Anthropic Messages ফরম্যাট, চাবি "Authorization: Bearer", মডেলের নাম "anthropic/..." */
#define OR_URL        "https://openrouter.ai/api/v1/messages"
#define OR_MODEL      "anthropic/claude-haiku-5.5"
#define MAX_TURNS     400
#define MAX_RESP      (8 * 1024 * 1024)
#define MAX_STEPS     15                 /* 1.0.2: ৩০ → ১৫ (টোকেন বাঁচানো); 1.1.0: ডিফল্ট, Settings-এ ৫–১০০ */
#define OUT_MAX       (16 * 1024)      /* 1.0.2: ৪৮ → ১৬ KB — প্রতিটা ফল পরের সব অনুরোধে যায় */
#define READ_MAX      (20 * 1024)      /* 1.0.2: read_file ৬৪ → ২০ KB */
#define HIST_LIMIT    (160 * 1024)     /* 1.0.2: পাঠানো ইতিহাস ৬০০ → ১৬০ KB */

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
static char g_status[256]  = "Ready. Set your API key: File > Set API Key...";
static char g_work[300];                  /* 1.0.2: ~/rozClaude/work — শুধু এখানে লেখা/বানানো/চালানো */
static unsigned long long g_tok_in, g_tok_out, g_tok_cread, g_tok_cwrite;   /* 1.0.2: এই সেশনের টোকেন */
/* 1.1.0 */
enum { LV_SAFE = 0, LV_DEV = 1, LV_AGENT = 2 };
static int g_level = LV_SAFE;             /* অনুমতির স্তর (conf "level=") */
static int g_max_steps = MAX_STEPS;       /* প্রতি প্রশ্নে ধাপ (conf "steps=") */
static int g_allow_task;                  /* জিজ্ঞাসায় "Allow all (this task)" চাপা */
static const char *const LEVEL_NAME[3] = { "Safe", "Developer", "Agent" };
static char g_undo_note[2048];            /* 1.1.1: Undo-র খবর — পরের প্রশ্নের সাথে Claude-কে */

/* 1.1.1: স্থানীয় সময় = UTC + /etc/rozos.conf-এর utc_offset (rozlog-এর একই নিয়ম, ডেস্কটপের ঘড়ির মতো) */
static struct tm *local_tm(void)
{
    static long off = -999999;
    time_t t;
    if (off == -999999) {
        char line[200];
        FILE *f = fopen("/etc/rozos.conf", "r");
        off = 0;
        if (f) {
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "utc_offset=", 11)) {
                    const char *p = line + 11;
                    int sign = 1, h = 0, m = 0;
                    if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
                    while (*p >= '0' && *p <= '9') h = h * 10 + (*p++ - '0');
                    if (*p == ':') { p++; while (*p >= '0' && *p <= '9') m = m * 10 + (*p++ - '0'); }
                    off = sign * (h * 3600L + m * 60L);
                }
            }
            fclose(f);
        }
    }
    t = time(NULL) + off;
    return gmtime(&t);
}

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
            lines_push("Claude:", 7);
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

/* ====================================================================== */
/*  ধাপ ৩৩ট: Anthropic Messages API + টুল (rozClaude-এর নিজের অংশ)       */
/* ====================================================================== */

/* ---------- ছোট JSON পাঠক (rozTube-এর একই) ---------- */
static const char *js_ws(const char *p) { while (p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')) p++; return p; }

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
            while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' && *p != '\n' && *p != '\r' && *p != '\t') p++;
            return p;
        } else p++;
        if (depth == 0) return p;
    }
}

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
        ke = p - 1;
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

/* স্ট্রিং মান → sbuf (খোলা), না হলে 0 */
static int js_string(const char *v, struct sbuf *out)
{
    if (!v || *v != '"') return 0;
    json_read_string(v + 1, out);
    if (!out->p) sb_adds(out, "");
    return 1;
}

static int js_streq(const char *v, const char *s)
{
    struct sbuf b = {0};
    int r = js_string(v, &b) && !strcmp(b.p, s);
    sb_free(&b);
    return r;
}

/* ভুল UTF-8 বাইট '?' (কমান্ডের আউটপুট বাইনারি হলেও JSON ঠিক থাকে) */
static void utf8_clean(char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned char c = (unsigned char)s[i];
        size_t need = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : 9, k;
        if (c == 0) { s[i++] = '?'; continue; }
        if (need == 9 || i + need >= n + (need ? 0 : 1)) { s[i++] = '?'; continue; }
        for (k = 1; k <= need; k++) if (((unsigned char)s[i + k] & 0xC0) != 0x80) break;
        if (k <= need) { s[i++] = '?'; continue; }
        i += need + 1;
    }
}

/* ---------- API-র বার্তা (JSON বস্তু, যেমন যাবে) ---------- */
struct amsg { char *json; int plain_user; };
static struct amsg g_msgs[MAX_TURNS];
static int g_nmsgs;
static struct sbuf g_pending_results;           /* থামানো কাজের tool_result — পরের প্রশ্নের সাথে যায় */

static void msgs_push(const char *json, int plain_user)
{
    int i;
    if (g_nmsgs == MAX_TURNS) {
        free(g_msgs[0].json);
        for (i = 1; i < MAX_TURNS; i++) g_msgs[i - 1] = g_msgs[i];
        g_nmsgs--;
    }
    g_msgs[g_nmsgs].json = strdup(json);
    g_msgs[g_nmsgs].plain_user = plain_user;
    g_nmsgs++;
}

static void msgs_truncate(int n)
{
    while (g_nmsgs > n) free(g_msgs[--g_nmsgs].json);
}

static void msgs_clear(void) { msgs_truncate(0); sb_free(&g_pending_results); }

/* পুরোনো বার্তা ফেলা (খুব বড় হলে) — শুরু সবসময় সাধারণ প্রশ্ন দিয়ে */
static void msgs_trim(size_t limit)
{
    size_t tot = 0;
    int i, first = 0;
    for (i = 0; i < g_nmsgs; i++) tot += strlen(g_msgs[i].json);
    while (tot > limit && first < g_nmsgs - 1) tot -= strlen(g_msgs[first++].json);
    while (first < g_nmsgs - 1 && !g_msgs[first].plain_user) first++;
    if (first > 0) {
        for (i = 0; i < first; i++) free(g_msgs[i].json);
        for (i = first; i < g_nmsgs; i++) g_msgs[i - first] = g_msgs[i];
        g_nmsgs -= first;
    }
}

static const char *TOOLS_JSON =
    "["
    "{\"name\":\"run_command\",\"description\":\"Run a non-interactive shell command in rozOS (rozsh: pipes |, &&, ||) "
    "and get stdout+stderr and the exit status. It starts in the work folder ~/rozClaude/work (cd DIR && ... to work "
    "elsewhere, if your permission level allows). What may change files depends on the user's permission level (see the "
    "system prompt); refused commands say why. Long output is cut (start and end kept). Time limit 120 s.\",\"input_schema\":{\"type\":\"object\",\"properties\":"
    "{\"command\":{\"type\":\"string\"}},\"required\":[\"command\"]}},"
    "{\"name\":\"kmon\",\"description\":\"Run a read-only rozOS kernel monitor command and get its text. Allowed: bootlog, "
    "usbstat, nic, netlog, net, disks, df, mount, ps, pmm, heap, lspci, shm, date, irq, acpi, apic, cpus.\","
    "\"input_schema\":{\"type\":\"object\",\"properties\":{\"command\":{\"type\":\"string\"}},\"required\":[\"command\"]}},"
    "{\"name\":\"read_file\",\"description\":\"Read a text file (up to 20 KB; if bigger, the last 20 KB unless offset is "
    "given).\",\"input_schema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"offset\":"
    "{\"type\":\"integer\"}},\"required\":[\"path\"]}},"
    "{\"name\":\"list_dir\",\"description\":\"List a folder: names, sizes, folders end with /. Up to 500 entries.\","
    "\"input_schema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}},"
    "{\"name\":\"search\",\"description\":\"Search text files under a folder (or one file) for a plain string, like grep -rn. "
    "Returns path:line: text, up to 200 matches. ignore_case is optional.\",\"input_schema\":{\"type\":\"object\",\"properties\":"
    "{\"pattern\":{\"type\":\"string\"},\"path\":{\"type\":\"string\"},\"ignore_case\":{\"type\":\"boolean\"}},"
    "\"required\":[\"pattern\",\"path\"]}},"
    "{\"name\":\"write_file\",\"description\":\"Create or replace a whole text file. A relative path like hello.c goes into "
    "the work folder ~/rozClaude/work. Where you may write depends on the permission level. Folders are made as needed. "
    "For small changes to an existing file use edit_file instead.\",\"input_schema\":{\"type\":\"object\",\"properties\":{\"path\":"
    "{\"type\":\"string\"},\"content\":{\"type\":\"string\"}},\"required\":[\"path\",\"content\"]}},"
    "{\"name\":\"edit_file\",\"description\":\"Change part of an existing text file: old_string (exact text, must appear "
    "exactly once unless replace_all is true) becomes new_string. Cheaper and safer than write_file for changes.\","
    "\"input_schema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"old_string\":"
    "{\"type\":\"string\"},\"new_string\":{\"type\":\"string\"},\"replace_all\":{\"type\":\"boolean\"}},"
    "\"required\":[\"path\",\"old_string\",\"new_string\"]}},"
    "{\"name\":\"save_report\",\"description\":\"Save a Markdown report for the user in ~/Documents/rozClaude (and on a "
    "second USB stick if one is plugged in). Use it at the end of a log check.\",\"input_schema\":{\"type\":\"object\","
    "\"properties\":{\"title\":{\"type\":\"string\"},\"markdown\":{\"type\":\"string\"}},\"required\":[\"title\",\"markdown\"]},"
    "\"cache_control\":{\"type\":\"ephemeral\"}}"          /* 1.0.2: prompt caching — tools অংশ */
    "]";

#define SYSTEM_BASE \
    "You are rozClaude, an assistant running inside rozOS, a hobby 64-bit operating system written from scratch " \
    "(own kernel, rozlibc, rozsh shell, rozwm desktop, rozpkg packages, TinyCC and optional GCC). The user wants you to " \
    "check logs, find the cause of problems and write clear reports, and to write, build and fix C programs and " \
    "package build files - working like an agent: for a bigger task first list the steps, then do them one by one, " \
    "build and test, read the errors and fix them yourself, and finish with a short summary of what you changed.\n" \
    "Use the tools to look, do not guess. Useful sources: `dmesg` (this boot), `dmesg -p 1` (last boot), " \
    "/var/log/kernel.log, `rozlog -n` (collects everything into /var/log/rozlog-*.txt and prints the path), kmon " \
    "commands (usbstat, nic, netlog, disks, cpus, ps, bootlog), `ifconfig`, `df`, `ls`, `cat`, `grep`, `rozpkg list`. " \
    "Sound driver lines start with \"hda:\", USB with \"usb\"/\"xhci\", network with \"[net]\"/\"rtl8168\"/\"e1000\".\n" \
    "rozsh notes: no `VAR=value cmd` (use export), no backquotes or $( ), commands must not wait for input (no edit, no " \
    "menus). Build C with `tcc file.c -o file` (add -lrozui -lrozgfx -lrozhttp -lbearssl -lm for rozOS GUI/network " \
    "libraries) or gcc/g++ if installed.\n" \
    "Paths: ~ is the user's own folder (HOME, its real path is given below); write ~/test/a.c, not test/a.c. A path that " \
    "starts with neither / nor ~ is inside the work folder ~/rozClaude/work. Commands also start in that folder.\n" \
    "If a message starts with [Note from rozClaude ...], it is from the program, not the user - take it into account.\n" \
    "Prefer list_dir, search, read_file and edit_file over shell commands for files. " \
    "Commands: ls cat head tail grep wc sort uniq cut find stat du df dmesg [-p N] rozlog -n ifconfig ping nslookup " \
    "lsusb uname date which env rozpkg list|search|info, cref NAME (C/rozOS library reference). Docs: " \
    "/usr/share/doc/rozos/rozos-for-system-ai.txt and rozos-for-games-ai.txt (all rozOS APIs + headers, big - search " \
    "them), /usr/share/help/TOPIC.txt, " \
    "`ls /bin /usr/bin` for all programs. Keep tool output small (grep, head, tail) - every result costs tokens.\n" \
    "When you checked logs, finish with save_report (what you looked at, what is wrong, likely cause, what to try) and " \
    "then give a short answer. Answer in the language the user writes in (often Bengali).\n"

#define RULES_ALWAYS \
    "THE USER'S RULES (enforced by rozClaude at every level, never asked, do not try to get around them): never touch " \
    "the NVMe drive (/dev/nvme*, /mnt/nvme*), not even to read; never rm -r or delete many files at once (delete files " \
    "one by one, by name); never mkfs, dd or write to /dev/sd* or any /dev device; never rozinstall or kinstall; never " \
    "reboot, poweroff or halt; never kill/killall/pkill; never read or write secret files (keys, passwords, mail: " \
    ".config, .key, cookies, rozmail, shadow, .ssh). No sh -c. If one of these is needed, explain it and give the user " \
    "the exact command to run themselves.\n"

static void system_prompt(struct sbuf *b)
{
    const char *home = getenv("HOME");           /* ধাপ ৪২al: আগে "HOME is /home" বাঁধা ছিল; সাইন-ইন করা ইউজারের HOME /home/NAME */
    sb_adds(b, SYSTEM_BASE RULES_ALWAYS);
    sb_adds(b, "HOME is ");
    sb_adds(b, home && *home ? home : "/home");
    sb_adds(b, geteuid() ? ". Put the user's files there: other folders in /home belong to other users, and system folders need the "
                           "administrator (the user runs such a command with runas).\n" : ".\n");
    if (g_level == LV_SAFE)
        sb_adds(b, "PERMISSION LEVEL: Safe. You may read and look anywhere (except the rules above). You may change files "
                   "ONLY inside the work folder ~/rozClaude/work: write_file/edit_file there, build there (commands run in "
                   "that folder; use relative paths), and run ./program from there (the user is asked each time). No rm, mv, "
                   "cp, chmod, mkdir, tee, mount, rozpkg install/remove, and no > redirection except to /dev/null or inside "
                   "the work folder. If a fix needs a change elsewhere, explain it and give the user the exact command.\n");
    else if (g_level == LV_DEV)
        sb_adds(b, "PERMISSION LEVEL: Developer. You may create, change and delete (one by one) files anywhere under /home "
                   "and /tmp (not secret files), build in any folder there (cd DIR && make), use cp, mv, mkdir, touch, tar, "
                   "rozpkg install, http-get -o. Changes are backed up so the user can undo the whole task. System folders "
                   "(/bin /etc /boot /usr /lib /var ...) are read-only for you at this level - give the user the command. "
                   "Running programs, make and file-changing commands may ask the user first.\n");
    else
        sb_adds(b, "PERMISSION LEVEL: Agent. Like Developer (anything under /home and /tmp), and you may also change system "
                   "files (/bin /etc /boot /usr /lib /var ...) - the user is asked every single time for those, so explain "
                   "why in your text before the tool call. Changed files are backed up for undo.\n");
}

/* অনুরোধের শরীর */
static void build_request(struct sbuf *b)
{
    int i;
    sb_adds(b, "{\"model\":\"");
    json_escape_sb(b, g_model);
    sb_adds(b, "\",\"max_tokens\":8192,\"tools\":");
    sb_adds(b, TOOLS_JSON);
    /* 1.0.2: prompt caching — system-এর শেষে আর শেষ বার্তায় cache_control; পরের ধাপে আগের সব
     * অংশ cache থেকে পড়া হয় (দাম ~১০%) */
    sb_adds(b, ",\"system\":[{\"type\":\"text\",\"text\":\"");
    {                                                     /* 1.1.0: স্তর অনুযায়ী নিয়ম */
        struct sbuf sp = {0};
        system_prompt(&sp);
        json_escape_sb(b, sp.p ? sp.p : "");
        sb_free(&sp);
    }
    sb_adds(b, "\",\"cache_control\":{\"type\":\"ephemeral\"}}],\"messages\":[");
    for (i = 0; i < g_nmsgs; i++) {
        const char *m = g_msgs[i].json;
        size_t n = strlen(m);
        static const char plain[] = "{\"role\":\"user\",\"content\":\"";
        if (i) sb_addc(b, ',');
        if (i == g_nmsgs - 1 && n > sizeof(plain) && !strncmp(m, plain, sizeof(plain) - 1) && m[n - 1] == '}') {
            sb_adds(b, "{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":");
            sb_add(b, m + sizeof(plain) - 2, n - (sizeof(plain) - 2) - 1);      /* "..." লেখাটা হুবহু */
            sb_adds(b, ",\"cache_control\":{\"type\":\"ephemeral\"}}]}");
        } else if (i == g_nmsgs - 1 && n > 4 && !strcmp(m + n - 3, "}]}")) {
            sb_add(b, m, n - 3);                                          /* শেষ ব্লকের } -এর আগে */
            sb_adds(b, ",\"cache_control\":{\"type\":\"ephemeral\"}}]}");
        } else {
            sb_add(b, m, n);
        }
    }
    sb_adds(b, "]}");
}

/* ---------- টুল চালানো (কর্মী-থ্রেডে) ---------- */
enum { T_RUN, T_KMON, T_READ, T_WRITE, T_REPORT, T_EDIT, T_LIST, T_SEARCH, T_UNKNOWN };   /* 1.1.0: EDIT LIST SEARCH */
struct toolcall {
    char id[80];
    int kind;
    int allowed;                 /* 1 = চালাও, 0 = ইউজার না বলল */
    char *arg1, *arg2;           /* command/path/title, content/markdown (search: pattern; edit: old_string) */
    char *arg3;                  /* 1.1.0: edit_file-এর new_string */
    int flag;                    /* 1.1.0: replace_all / ignore_case */
    int sys;                     /* 1.1.0: সিস্টেমের ফাইল বদলায় — সবসময় জিজ্ঞেস */
    int prog;                    /* 1.1.0: প্রোগ্রাম/স্ক্রিপ্ট চালায় — সবসময় জিজ্ঞেস */
    long offset;
    struct sbuf result;
    int is_error;
};
#define MAX_TOOLS 16

static int tool_kind(const char *name)
{
    if (!strcmp(name, "run_command")) return T_RUN;
    if (!strcmp(name, "kmon")) return T_KMON;
    if (!strcmp(name, "read_file")) return T_READ;
    if (!strcmp(name, "write_file")) return T_WRITE;
    if (!strcmp(name, "save_report")) return T_REPORT;
    if (!strcmp(name, "edit_file")) return T_EDIT;
    if (!strcmp(name, "list_dir")) return T_LIST;
    if (!strcmp(name, "search")) return T_SEARCH;
    return T_UNKNOWN;
}

/* বড় লেখা ছোট করা: শুরু ৮ KB + শেষ (মোট OUT_MAX) */
static void add_clipped(struct sbuf *r, const char *s, size_t n)
{
    if (n <= OUT_MAX) { sb_add(r, s, n); return; }
    {
        char note[96];
        size_t head = 8192, tail = OUT_MAX - head;
        while (head > 0 && ((unsigned char)s[head] & 0xC0) == 0x80) head--;
        sb_add(r, s, head);
        snprintf(note, sizeof(note), "\n... [%lu bytes cut] ...\n", (unsigned long)(n - head - tail));
        sb_adds(r, note);
        {
            const char *t = s + n - tail;
            while (((unsigned char)*t & 0xC0) == 0x80 && t < s + n) t++;
            sb_add(r, t, (size_t)(s + n - t));
        }
    }
}

static char *slurp(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    struct sbuf b = {0};
    char buf[16384];
    size_t n;
    if (!f) return NULL;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        if (b.n < 16u * 1024 * 1024) sb_add(&b, buf, n);
    }
    fclose(f);
    if (!b.p) sb_adds(&b, "");
    *len = b.n;
    return b.p;
}

static void backup_before(const char *full);     /* 1.1.0: নিচে */
static void tool_run(struct toolcall *t)
{
    char out[96];
    pid_t pid;
    int st = 0, waited = 0, killed = 0;
    snprintf(out, sizeof(out), "/tmp/.rozclaude-out-%d", (int)getpid());
    if (t->arg2) {                                   /* 1.1.0: যে ফাইলগুলো বদলাবে/মুছবে — আগে কপি (Undo) */
        char *cp = strdup(t->arg2), *l, *sv = NULL;
        for (l = cp ? strtok_r(cp, "\n", &sv) : NULL; l; l = strtok_r(NULL, "\n", &sv)) backup_before(l);
        free(cp);
    }
    pid = fork();
    if (pid == 0) {
        int fd = open(out, O_WRONLY | O_CREAT | O_TRUNC, 0600), nul = open("/dev/null", O_RDONLY), k;
        if (nul >= 0) dup2(nul, 0);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        for (k = 3; k < 64; k++) close(k);
        if (g_work[0]) chdir(g_work);                /* 1.0.2: সব কমান্ড কাজের ফোল্ডারে */
        execl("/bin/sh", "sh", "-c", t->arg1, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) { sb_adds(&t->result, "could not start the command (fork failed)"); t->is_error = 1; return; }
    for (;;) {
        pid_t w = waitpid(pid, &st, WNOHANG);
        if (w == pid) break;
        if (waited >= 120000) { kill(pid, SIGKILL); waitpid(pid, &st, 0); killed = 1; break; }
        usleep(100000);
        waited += 100;
    }
    {
        size_t n = 0;
        char *s = slurp(out, &n), h[96];
        unlink(out);
        if (s) { utf8_clean(s, n); add_clipped(&t->result, s, n); free(s); }
        if (killed) snprintf(h, sizeof(h), "\n[stopped after 120 s]");
        else snprintf(h, sizeof(h), "\n[exit status %d]", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        sb_adds(&t->result, h);
    }
}

static void tool_kmon(struct toolcall *t)
{
    size_t cap = 256 * 1024;
    char *buf = malloc(cap);
    long n;
    if (!buf) { sb_adds(&t->result, "out of memory"); t->is_error = 1; return; }
    n = rozos_kcmd(t->arg1, buf, cap - 1);
    if (n < 0) {
        sb_adds(&t->result, "not allowed or unknown (read-only list: bootlog usbstat nic netlog net disks df mount ps pmm heap lspci shm date irq acpi apic cpus)");
        t->is_error = 1;
    } else {
        utf8_clean(buf, (size_t)n);
        add_clipped(&t->result, buf, (size_t)n);
        if (!n) sb_adds(&t->result, "(no output)");
    }
    free(buf);
}

static void tool_read(struct toolcall *t)
{
    int fd = open(t->arg1, O_RDONLY);
    struct stat st;
    char *buf;
    long off = t->offset, n;
    if (fd < 0 || fstat(fd, &st) < 0) {
        char m[300];
        snprintf(m, sizeof(m), "cannot open %s: %s", t->arg1, strerror(errno));
        sb_adds(&t->result, m);
        t->is_error = 1;
        if (fd >= 0) close(fd);
        return;
    }
    if (S_ISDIR(st.st_mode)) { sb_adds(&t->result, "this is a folder - use run_command with ls"); t->is_error = 1; close(fd); return; }
    if (off <= 0 && st.st_size > READ_MAX) off = (long)st.st_size - READ_MAX;
    if (off < 0) off = 0;
    buf = malloc(READ_MAX + 1);
    if (!buf) { close(fd); sb_adds(&t->result, "out of memory"); t->is_error = 1; return; }
    lseek(fd, off, SEEK_SET);
    n = (long)read(fd, buf, READ_MAX);
    close(fd);
    if (n < 0) n = 0;
    utf8_clean(buf, (size_t)n);
    {
        char h[160];
        snprintf(h, sizeof(h), "[%s: %ld bytes, showing %ld-%ld]\n", t->arg1, (long)st.st_size, off, off + n);
        sb_adds(&t->result, h);
    }
    sb_add(&t->result, buf, (size_t)n);
    free(buf);
}

static void mkdirs_for(const char *path)
{
    char d[600], *p;
    snprintf(d, sizeof(d), "%s", path);
    for (p = d + 1; *p; p++)
        if (*p == '/') { *p = '\0'; mkdir(d, 0755); *p = '/'; }
}

static void tool_write(struct toolcall *t)
{
    FILE *f;
    char m[700];
    mkdirs_for(t->arg1);
    backup_before(t->arg1);                       /* 1.1.0: Undo */
    f = fopen(t->arg1, "w");
    if (!f) {
        snprintf(m, sizeof(m), "cannot write %s: %s", t->arg1, strerror(errno));
        sb_adds(&t->result, m);
        t->is_error = 1;
        return;
    }
    fputs(t->arg2 ? t->arg2 : "", f);
    fclose(f);
    snprintf(m, sizeof(m), "wrote %s (%lu bytes)", t->arg1, (unsigned long)strlen(t->arg2 ? t->arg2 : ""));
    sb_adds(&t->result, m);
}

/* ---------- 1.1.0: Undo-র কপি আর কাজের খাতা ---------- */
static int secret_path(const char *s);
static int nvme_path(const char *s);
static char g_task_stamp[32];             /* এই প্রশ্নের (কাজের) সময় — ব্যাকআপ ফোল্ডারের নাম */
static char g_task_desc[96];

static void backup_root(char *out, size_t n)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.rozclaude/backup", home && *home ? home : "/home");
}

static void act_log(const char *what)
{
    char path[300];
    FILE *f;
    const char *home = getenv("HOME");
    struct tm *tm = local_tm();                    /* 1.1.1 */
    snprintf(path, sizeof(path), "%s/.config/rozclaude/x", home && *home ? home : "/home");
    mkdirs_for(path);
    snprintf(path, sizeof(path), "%s/.config/rozclaude/actions.log", home && *home ? home : "/home");
    if (!(f = fopen(path, "a"))) return;
    fprintf(f, "%04d-%02d-%02d %02d:%02d:%02d [%s] %s\n", tm->tm_year + 1900, tm->tm_mon + 1, tm->tm_mday,
            tm->tm_hour, tm->tm_min, tm->tm_sec, LEVEL_NAME[g_level], what);
    fclose(f);
}

static int copy_plain(const char *from, const char *to)
{
    FILE *a = fopen(from, "rb"), *b;
    char buf[16384];
    size_t n;
    int ok = 1;
    if (!a) return -1;
    mkdirs_for(to);
    if (!(b = fopen(to, "wb"))) { fclose(a); return -1; }
    while ((n = fread(buf, 1, sizeof(buf), a)) > 0) if (fwrite(buf, 1, n, b) != n) { ok = 0; break; }
    fclose(a);
    if (fclose(b) != 0) ok = 0;
    return ok ? 0 : -1;
}

/* বদলানোর আগে: আগে থেকে থাকলে কপি ("M"), না থাকলে "C" (Undo-তে মোছা হবে); এই কাজে একবারই */
static void backup_before(const char *full)
{
    char root[300], dir[400], man[460], line[700], cp[1000];
    struct stat st;
    FILE *f;
    if (!g_task_stamp[0] || !full || full[0] != '/') return;
    backup_root(root, sizeof(root));
    snprintf(dir, sizeof(dir), "%s/%s", root, g_task_stamp);
    snprintf(man, sizeof(man), "%s/manifest.txt", dir);
    if ((f = fopen(man, "r"))) {                          /* আগেই নেওয়া? */
        while (fgets(line, sizeof(line), f)) {
            size_t l = strlen(line);
            if (l && line[l - 1] == '\n') line[--l] = '\0';
            if (l > 2 && !strcmp(line + 2, full)) { fclose(f); return; }
        }
        fclose(f);
    }
    if (stat(full, &st) == 0) {
        if (!S_ISREG(st.st_mode) || st.st_size > 64L * 1024 * 1024) return;   /* ফোল্ডার / খুব বড় নয় */
        snprintf(cp, sizeof(cp), "%s/files%s", dir, full);
        if (copy_plain(full, cp) < 0) return;
    }
    mkdirs_for(man);
    if (!(f = fopen(man, "a"))) return;
    if (ftell(f) == 0) fprintf(f, "# %s\n", g_task_desc);
    fprintf(f, "%c %s\n", stat(full, &st) == 0 ? 'M' : 'C', full);
    fclose(f);
    snprintf(line, sizeof(line), "%s/last", root);
    if ((f = fopen(line, "w"))) { fprintf(f, "%s\n", g_task_stamp); fclose(f); }
}

/* File > Undo last task: ফেরত = কয়টা ফাইল ফেরানো; msg-এ বিবরণ */
static int undo_last_task(char *msg, size_t mn, int dry)
{
    char root[300], stamp[64] = "", dir[400], man[460], line[700], cp[1000];
    FILE *f;
    int n = 0, bad = 0;
    backup_root(root, sizeof(root));
    snprintf(line, sizeof(line), "%s/last", root);
    if ((f = fopen(line, "r"))) {
        if (fgets(stamp, sizeof(stamp), f)) { size_t l = strlen(stamp); if (l && stamp[l - 1] == '\n') stamp[l - 1] = '\0'; }
        fclose(f);
    }
    if (!stamp[0]) { snprintf(msg, mn, "Nothing to undo - rozClaude has not changed any file yet."); return 0; }
    snprintf(dir, sizeof(dir), "%s/%s", root, stamp);
    snprintf(man, sizeof(man), "%s/manifest.txt", dir);
    if (!(f = fopen(man, "r"))) { snprintf(msg, mn, "Nothing to undo (the last task was undone already)."); return 0; }
    if (!dry) g_undo_note[0] = '\0';
    while (fgets(line, sizeof(line), f)) {
        size_t l = strlen(line);
        if (l && line[l - 1] == '\n') line[--l] = '\0';
        if (l < 3 || line[0] == '#') continue;
        n++;
        if (dry) continue;
        if (line[0] == 'M') {
            snprintf(cp, sizeof(cp), "%s/files%s", dir, line + 2);
            if (copy_plain(cp, line + 2) < 0) bad++;
            else if (strlen(g_undo_note) + strlen(line) + 40 < sizeof(g_undo_note)) {      /* 1.1.1 */
                strcat(g_undo_note, "\n- put back as before: ");
                strcat(g_undo_note, line + 2);
            }
        } else if (line[0] == 'C') {
            if (unlink(line + 2) < 0 && errno != ENOENT) bad++;
            else if (strlen(g_undo_note) + strlen(line) + 40 < sizeof(g_undo_note)) {
                strcat(g_undo_note, "\n- deleted again (you had made it): ");
                strcat(g_undo_note, line + 2);
            }
        }
    }
    fclose(f);
    if (!dry) {
        char done[480];
        snprintf(done, sizeof(done), "%s/manifest.undone", dir);
        rename(man, done);
        snprintf(cp, sizeof(cp), "undo task %s: %d files, %d failed", stamp, n, bad);
        act_log(cp);
    }
    if (!dry) snprintf(msg, mn, "Undone: %d file(s) of task %s put back%s.", n, stamp, bad ? " (some could not be)" : "");
    else snprintf(msg, mn, "The last task (%s) changed %d file(s).", stamp, n);
    return n;
}

/* ---------- 1.1.0: edit_file, list_dir, search ---------- */
static void tool_edit(struct toolcall *t)
{
    size_t n = 0, ol = t->arg2 ? strlen(t->arg2) : 0, nl = t->arg3 ? strlen(t->arg3) : 0;
    char *s, m[700];
    const char *p;
    int cnt = 0;
    struct sbuf out = {0};
    FILE *f;
    if (!ol) { sb_adds(&t->result, "old_string is empty - use write_file to make a new file"); t->is_error = 1; return; }
    if (!(s = slurp(t->arg1, &n))) {
        snprintf(m, sizeof(m), "cannot open %s: %s", t->arg1, strerror(errno));
        sb_adds(&t->result, m); t->is_error = 1; return;
    }
    if (memchr(s, '\0', n)) { free(s); sb_adds(&t->result, "not a text file"); t->is_error = 1; return; }
    for (p = strstr(s, t->arg2); p; p = strstr(p + ol, t->arg2)) cnt++;
    if (cnt == 0 || (cnt > 1 && !t->flag)) {
        if (!cnt) snprintf(m, sizeof(m), "old_string was not found in %s (it must match exactly, spaces too)", t->arg1);
        else snprintf(m, sizeof(m), "old_string appears %d times in %s - give more context or replace_all", cnt, t->arg1);
        free(s); sb_adds(&t->result, m); t->is_error = 1; return;
    }
    {
        const char *q = s, *hit;
        while ((hit = strstr(q, t->arg2)) != NULL) {
            sb_add(&out, q, (size_t)(hit - q));
            sb_add(&out, t->arg3 ? t->arg3 : "", nl);
            q = hit + ol;
            if (!t->flag) break;
        }
        sb_adds(&out, q);
    }
    free(s);
    backup_before(t->arg1);
    if (!(f = fopen(t->arg1, "w"))) {
        snprintf(m, sizeof(m), "cannot write %s: %s", t->arg1, strerror(errno));
        sb_free(&out); sb_adds(&t->result, m); t->is_error = 1; return;
    }
    if (out.n) fwrite(out.p, 1, out.n, f);
    fclose(f);
    snprintf(m, sizeof(m), "edited %s (%d place%s, now %lu bytes)", t->arg1, t->flag ? cnt : 1,
             (t->flag ? cnt : 1) == 1 ? "" : "s", (unsigned long)out.n);
    sb_free(&out);
    sb_adds(&t->result, m);
}

static void tool_list(struct toolcall *t)
{
    DIR *d = opendir(t->arg1);
    struct dirent *e;
    int k = 0;
    char line[600], full[900];
    if (!d) {
        snprintf(line, sizeof(line), "cannot open %s: %s", t->arg1, strerror(errno));
        sb_adds(&t->result, line); t->is_error = 1; return;
    }
    while ((e = readdir(d)) != NULL) {
        struct stat st;
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (++k > 500) { sb_adds(&t->result, "... (more than 500 entries)\n"); break; }
        snprintf(full, sizeof(full), "%s/%s", t->arg1, e->d_name);
        if (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) snprintf(line, sizeof(line), "%s/\n", e->d_name);
        else snprintf(line, sizeof(line), "%s  %ld\n", e->d_name, stat(full, &st) == 0 ? (long)st.st_size : -1L);
        sb_adds(&t->result, line);
    }
    closedir(d);
    if (!k) sb_adds(&t->result, "(empty folder)");
}

static const char *find_ci(const char *h, const char *n, int ci)
{
    size_t nl = strlen(n);
    if (!ci) return strstr(h, n);
    for (; *h; h++) {
        size_t i;
        for (i = 0; i < nl && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)n[i]); i++) ;
        if (i == nl) return h;
    }
    return NULL;
}

struct srch { struct toolcall *t; int hits, files; };

static void search_file(struct srch *sr, const char *path)
{
    size_t n = 0;
    char *s, *line, *save = NULL;
    int ln = 0;
    struct stat st;
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size > 4L * 1024 * 1024) return;
    if (secret_path(path) || nvme_path(path)) return;
    if (!(s = slurp(path, &n))) return;
    sr->files++;
    if (memchr(s, '\0', n)) { free(s); return; }        /* বাইনারি বাদ */
    for (line = strtok_r(s, "\n", &save); line && sr->hits < 200; line = strtok_r(NULL, "\n", &save)) {
        ln++;
        if (find_ci(line, sr->t->arg2, sr->t->flag)) {
            char b[400];
            snprintf(b, sizeof(b), "%s:%d: %.300s\n", path, ln, line);
            utf8_clean(b, strlen(b));
            sb_adds(&sr->t->result, b);
            sr->hits++;
        }
    }
    free(s);
}

static void search_walk(struct srch *sr, const char *dir, int depth)
{
    DIR *d;
    struct dirent *e;
    char full[900];
    if (depth > 8 || sr->hits >= 200 || sr->files > 3000 || secret_path(dir) || nvme_path(dir)) return;
    if (!(d = opendir(dir))) return;
    while ((e = readdir(d)) != NULL && sr->hits < 200) {
        struct stat st;
        if (e->d_name[0] == '.') continue;                  /* লুকানো ফাইল/ফোল্ডার বাদ */
        snprintf(full, sizeof(full), "%s/%s", strcmp(dir, "/") ? dir : "", e->d_name);
        if (stat(full, &st) < 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!strcmp(full, "/dev") || !strcmp(full, "/proc") || !strncmp(full, "/mnt", 4)) continue;
            search_walk(sr, full, depth + 1);
        } else search_file(sr, full);
    }
    closedir(d);
}

static void tool_search(struct toolcall *t)
{
    struct srch sr;
    struct stat st;
    char h[160];
    memset(&sr, 0, sizeof(sr));
    sr.t = t;
    if (!t->arg2 || !t->arg2[0]) { sb_adds(&t->result, "pattern is empty"); t->is_error = 1; return; }
    if (stat(t->arg1, &st) < 0) { snprintf(h, sizeof(h), "cannot open %.100s", t->arg1); sb_adds(&t->result, h); t->is_error = 1; return; }
    if (S_ISDIR(st.st_mode)) search_walk(&sr, t->arg1, 0);
    else search_file(&sr, t->arg1);
    snprintf(h, sizeof(h), "[%d match%s in %d file%s%s]", sr.hits, sr.hits == 1 ? "" : "es", sr.files,
             sr.files == 1 ? "" : "s", sr.hits >= 200 ? ", stopped at 200" : "");
    sb_adds(&t->result, h);
}

static char g_last_report[600];

static void tool_report(struct toolcall *t)
{
    const char *home = getenv("HOME");
    char dir[300], path[600], slug[48], m[1400], usb[300];
    struct tm *tm = local_tm();                    /* 1.1.1 */
    FILE *f;
    int i, k = 0;
    if (!home || !*home) home = "/home";
    snprintf(dir, sizeof(dir), "%s/Documents/rozClaude/x", home);
    mkdirs_for(dir);
    dir[strlen(dir) - 2] = '\0';
    for (i = 0; t->arg1[i] && k < 40; i++) {
        unsigned char c = (unsigned char)t->arg1[i];
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) slug[k++] = (char)c;
        else if (c >= 'A' && c <= 'Z') slug[k++] = (char)(c - 'A' + 'a');
        else if (k && slug[k - 1] != '-') slug[k++] = '-';
    }
    while (k && slug[k - 1] == '-') k--;
    slug[k] = '\0';
    snprintf(path, sizeof(path), "%s/report-%04d-%02d-%02d-%02d%02d%02d%s%s.md", dir, tm->tm_year + 1900, tm->tm_mon + 1,
             tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec, k ? "-" : "", slug);
    if (!(f = fopen(path, "w"))) {
        snprintf(m, sizeof(m), "cannot write %s: %s", path, strerror(errno));
        sb_adds(&t->result, m);
        t->is_error = 1;
        return;
    }
    fprintf(f, "# %s\n\n_rozClaude report, %04d-%02d-%02d %02d:%02d, model %s_\n\n%s\n", t->arg1, tm->tm_year + 1900,
            tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, g_model, t->arg2 ? t->arg2 : "");
    fclose(f);
    snprintf(g_last_report, sizeof(g_last_report), "%s", path);
    snprintf(m, sizeof(m), "saved %s", path);
    if (gfx_usb_stick_dir(usb, sizeof(usb)) == 0) {          /* দ্বিতীয় USB-তেও (rozlog-এর মতো) */
        char d2[400], p2[800];
        size_t n = 0;
        char *s = slurp(path, &n);
        snprintf(d2, sizeof(d2), "%s/rozOS-reports", usb);
        mkdir(d2, 0755);
        snprintf(p2, sizeof(p2), "%s/%s", d2, strrchr(path, '/') + 1);
        if (s && (f = fopen(p2, "w"))) {
            fwrite(s, 1, n, f);
            fclose(f);
            sync();
            strncat(m, " and ", sizeof(m) - strlen(m) - 1);
            strncat(m, p2, sizeof(m) - strlen(m) - 1);
        }
        free(s);
    }
    sb_adds(&t->result, m);
}

static void describe(const struct toolcall *t, char *out, size_t n);
static void tool_exec(struct toolcall *t)
{
    {                                                 /* 1.1.0: কাজের খাতা */
        char d[600], l[700];
        describe(t, d, sizeof(d));
        snprintf(l, sizeof(l), "%s %s", t->allowed ? "do" : "skip", d);
        act_log(l);
    }
    if (!t->allowed) {
        if (!t->result.n) sb_adds(&t->result, "The user did not allow this.");   /* 1.0.2: নিয়মে আটকালে কারণ আগেই লেখা */
        t->is_error = 1;
        return;
    }
    switch (t->kind) {
    case T_RUN: tool_run(t); break;
    case T_KMON: tool_kmon(t); break;
    case T_READ: tool_read(t); break;
    case T_WRITE: tool_write(t); break;
    case T_REPORT: tool_report(t); break;
    case T_EDIT: tool_edit(t); break;               /* 1.1.0 */
    case T_LIST: tool_list(t); break;
    case T_SEARCH: tool_search(t); break;
    default: sb_adds(&t->result, "unknown tool"); t->is_error = 1;
    }
}

/* tool_result-গুলোর বিষয়বস্তু-তালিকা (কমা দিয়ে, [] ছাড়া) */
static void results_json(struct sbuf *b, struct toolcall *tc, int n)
{
    int i;
    for (i = 0; i < n; i++) {
        if (b->n) sb_addc(b, ',');
        sb_adds(b, "{\"type\":\"tool_result\",\"tool_use_id\":\"");
        json_escape_sb(b, tc[i].id);
        sb_adds(b, "\",\"content\":\"");
        json_escape_sb(b, tc[i].result.p ? tc[i].result.p : "");
        sb_adds(b, tc[i].is_error ? "\",\"is_error\":true}" : "\"}");
    }
}

/* ---------- অনুমতি ---------- */
static int g_ask_all;                     /* Settings: সব কমান্ডে জিজ্ঞেস */

static int secret_path(const char *s)
{
    return strstr(s, ".config") || strstr(s, ".key") || strstr(s, "cookies") || strstr(s, "rozmail") ||
           strstr(s, "shadow") || strstr(s, ".ssh");
}

/* শুধু পড়ার কমান্ড? (প্রতিটা | অংশের প্রথম শব্দ তালিকায়; > < ; & ` $ নয়) */
static int safe_command(const char *c)
{
    static const char *const ok[] = { "dmesg", "cat", "ls", "head", "tail", "grep", "egrep", "wc", "uname", "date",
        "df", "du", "ifconfig", "nslookup", "ping", "stat", "sort", "uniq", "cut", "tr", "echo", "pwd", "find",
        "which", "rozlog", "lsattr", "file", "md5sum", "sha256sum", "volume", "cmp", "diff", "uptime", "id",
        "hexdump", "od", "strings", "nm", "size", "readelf", "objdump", "tcc", NULL };
    char buf[1024], *seg, *save = NULL;
    if (strlen(c) >= sizeof(buf) || strpbrk(c, "<>;&`$\n") || secret_path(c)) return 0;
    snprintf(buf, sizeof(buf), "%s", c);
    for (seg = strtok_r(buf, "|", &save); seg; seg = strtok_r(NULL, "|", &save)) {
        char w[64];
        int i, good = 0;
        while (*seg == ' ' || *seg == '\t') seg++;
        if (sscanf(seg, "%63s", w) != 1) return 0;
        if (!strcmp(w, "tcc") && !strstr(seg, " -v")) return 0;           /* tcc শুধু -v (সংস্করণ) */
        if (!strcmp(w, "rozpkg")) {
            char sub[32] = "";
            sscanf(seg, "%*s %31s", sub);
            if (!strcmp(sub, "list") || !strcmp(sub, "search") || !strcmp(sub, "info") || !strcmp(sub, "installed")) good = 1;
        }
        for (i = 0; ok[i] && !good; i++) if (!strcmp(w, ok[i])) good = 1;
        if (!strcmp(w, "find") && (strstr(seg, "-exec") || strstr(seg, "-delete"))) good = 0;
        if (!good) return 0;
    }
    return 1;
}

/* ---------- 1.0.2: ইউজারের নিয়ম — কাজের ফোল্ডারের বাইরে বদল নয়, NVMe ছোঁয়া নয় ---------- */
static void work_init(void)
{
    const char *home = getenv("HOME");
    char d[340];
    if (!home || !*home) home = "/home";
    snprintf(g_work, sizeof(g_work), "%s/rozClaude/work", home);
    snprintf(d, sizeof(d), "%s/x", g_work);
    mkdirs_for(d);
}

/* পথ বা কমান্ডে NVMe: নামে "nvme", অথবা NVMe ডিভাইসের mount-এর পথ ("/" বাদে) */
static int nvme_path(const char *s)
{
    char buf[4096], *line, *save = NULL;
    long n;
    const char *q;
    for (q = s; *q; q++)
        if ((q[0] | 32) == 'n' && (q[1] | 32) == 'v' && (q[2] | 32) == 'm' && (q[3] | 32) == 'e') return 1;
    n = rozos_mounts(buf, sizeof(buf) - 1);
    if (n <= 0) return 0;
    buf[n] = '\0';
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char src[128], mp[256];
        if (sscanf(line, "%127s %255s", src, mp) != 2 || !strstr(src, "nvme") || !strcmp(mp, "/")) continue;
        if (strstr(s, mp)) return 1;
    }
    return 0;
}

/* "~/", আপেক্ষিক → পুরো পথ (আপেক্ষিক = কাজের ফোল্ডারে) */
static void work_resolve(const char *in, char *out, size_t n)
{
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/home";
    if (in[0] == '~' && in[1] == '/') snprintf(out, n, "%s/%s", home, in + 2);
    else if (in[0] != '/') snprintf(out, n, "%s/%s", g_work, in);
    else snprintf(out, n, "%s", in);
}

static int in_work(const char *full)
{
    size_t n = strlen(g_work);
    if (strstr(full, "..")) return 0;
    return !strncmp(full, g_work, n) && (full[n] == '/' || full[n] == '\0');
}

/* কমান্ডের একটা শব্দ (পথ) কাজের ফোল্ডারে / সিস্টেমের শুধু-পড়ার জায়গায়? */
static int path_ok_for_build(const char *w, int output)
{
    char full[600];
    if (strstr(w, "..")) return 0;
    if (w[0] != '/' && w[0] != '~') return 1;                 /* আপেক্ষিক = কাজের ফোল্ডারে */
    work_resolve(w, full, sizeof(full));
    if (in_work(full)) return 1;
    if (output) return 0;
    return !strncmp(w, "/usr/", 5) || !strncmp(w, "/lib/", 5) || !strncmp(w, "/home/", 6) || !strncmp(w, "/tmp/", 5);
}

enum { CMD_READ = 1, CMD_BUILD, CMD_MAKE, CMD_CHANGE, CMD_PROG, CMD_OTHER };   /* 1.1.0: CHANGE, OTHER */

/* ---------- 1.1.0: সব স্তরের নিয়ম + Developer/Agent-এর কমান্ড বিচার ---------- */
static int g_pol_sys, g_pol_prog;             /* শেষ cmd_policy: সিস্টেমের ফাইল বদলায় / প্রোগ্রাম চালায় */
static struct sbuf g_pol_backup;              /* শেষ cmd_policy: চালানোর আগে যেগুলোর কপি (লাইনে লাইনে) */

/* /home বা /tmp-এর ভেতরে (কাজের ফোল্ডারও) — Developer-এর লেখার জায়গা */
static int in_home_tmp(const char *full)
{
    if (strstr(full, "..")) return 0;
    return !strcmp(full, "/home") || !strncmp(full, "/home/", 6) || !strcmp(full, "/tmp") || !strncmp(full, "/tmp/", 5);
}

/* /dev-এর যন্ত্র (null/stdout/stderr বাদে) — লেখা সব স্তরে নিষেধ */
static int dev_target(const char *full)
{
    return !strncmp(full, "/dev/", 5) && strcmp(full, "/dev/null") && strcmp(full, "/dev/stdout") && strcmp(full, "/dev/stderr");
}

static void resolve_in(const char *cur, const char *in, char *out, size_t n)
{
    const char *home = getenv("HOME");
    if (!home || !*home) home = "/home";
    if (in[0] == '~' && (in[1] == '/' || !in[1])) snprintf(out, n, "%s%s", home, in + 1);
    else if (in[0] == '/') snprintf(out, n, "%s", in);
    else if (in[0] == '.' && in[1] == '/') snprintf(out, n, "%s/%s", cur, in + 2);
    else snprintf(out, n, "%s/%s", cur, in);
}

static int forbid_word(const char *w)
{
    static const char *const no[] = { "dd", "rozinstall", "rozinstall-gui", "kinstall", "reboot", "poweroff", "halt",
        "shutdown", "kill", "killall", "pkill", NULL };
    const char *b = strrchr(w, '/');
    int i;
    b = b ? b + 1 : w;
    if (!strncmp(b, "mkfs", 4) || !strncmp(b, "mke2fs", 6) || !strncmp(b, "mkdosfs", 7)) return 1;
    for (i = 0; no[i]; i++) if (!strcmp(b, no[i])) return 1;
    return 0;
}

static int is_wrapper(const char *w)
{
    static const char *const wr[] = { "env", "nohup", "time", "exec", "xargs", "nice", "sudo", "busybox", "command", NULL };
    int i;
    for (i = 0; wr[i]; i++) if (!strcmp(w, wr[i])) return 1;
    return 0;
}

/* এক অংশ → শব্দ (উদ্ধৃতি চিহ্ন বাদ); ফেরত শব্দের সংখ্যা */
static int tokenize(char *seg, char **tok, int max)
{
    int n = 0;
    char *p;
    for (p = seg; *p; p++) if (*p == '"' || *p == '\'') *p = ' ';
    for (p = strtok(seg, " \t"); p && n < max; p = strtok(NULL, " \t")) tok[n++] = p;
    return n;
}

/* শব্দ থেকে > এর লক্ষ্য (">f", "2>f", ">>f", ">" "f"); না হলে NULL, i এগোতে পারে */
static const char *redir_target(char **tok, int n, int *i)
{
    char *g = strchr(tok[*i], '>');
    if (!g) return NULL;
    while (*g == '>') g++;
    if (*g == '&') return "";                                /* 2>&1 */
    if (*g) return g;
    if (*i + 1 < n) return tok[++*i];
    return "";
}

/* সব স্তরে: NVMe, গোপন ফাইল, নিষিদ্ধ কমান্ড, rm -r / অনেক ফাইল, find -delete, যন্ত্রে লেখা, sh -c */
static const char *hard_rules(const char *c, const char *cur, char *why, size_t wn)
{
    char buf[1100], *seg, *segs[64], *tok[96], full[600];
    int ns = 0, si, i, n;
    if (nvme_path(c)) { snprintf(why, wn, "the NVMe drive is off limits (the user's rule)"); return why; }
    if (secret_path(c)) { snprintf(why, wn, "secret files (keys, passwords, mail) are off limits (the user's rule)"); return why; }
    if (strlen(c) >= sizeof(buf) - 1) { snprintf(why, wn, "command too long"); return why; }
    snprintf(buf, sizeof(buf), "%s", c);
    for (seg = buf; *seg; seg++) if (*seg == '|' || *seg == '&' || *seg == ';' || *seg == '\n') *seg = '\x01';
    for (seg = strtok(buf, "\x01"); seg && ns < 64; seg = strtok(NULL, "\x01")) segs[ns++] = seg;
    for (si = 0; si < ns; si++) {
        int first = 0, files = 0, rec = 0, wild = 0;
        const char *w;
        n = tokenize(segs[si], tok, 96);
        if (!n) continue;
        while (first < n && (is_wrapper(tok[first]) || tok[first][0] == '-' || strchr(tok[first], '='))) first++;
        if (first >= n) continue;
        w = strrchr(tok[first], '/') ? strrchr(tok[first], '/') + 1 : tok[first];
        if (forbid_word(tok[first])) {
            snprintf(why, wn, "'%s' is never allowed (the user's rule) - give the user the command instead", w);
            return why;
        }
        if ((!strcmp(w, "sh") || !strcmp(w, "rozsh") || !strcmp(w, "bash")))
            for (i = first + 1; i < n; i++) if (!strcmp(tok[i], "-c")) { snprintf(why, wn, "no sh -c - run the command itself"); return why; }
        if (!strcmp(w, "rm") || !strcmp(w, "rmdir") || !strcmp(w, "unlink")) {
            for (i = first + 1; i < n; i++) {
                if (strchr(tok[i], '>')) break;
                if (tok[i][0] == '-' && tok[i][1] != '-' && (strchr(tok[i], 'r') || strchr(tok[i], 'R'))) rec = 1;
                else if (!strcmp(tok[i], "--recursive")) rec = 1;
                else if (tok[i][0] != '-') { files++; if (strpbrk(tok[i], "*?[")) wild = 1; }
            }
            if (rec) { snprintf(why, wn, "rm -r is never allowed (the user's rule) - delete files one by one, or tell the user"); return why; }
            if (wild) { snprintf(why, wn, "deleting with * ? is never allowed (the user's rule) - name each file"); return why; }
            if (files > 8) { snprintf(why, wn, "deleting many files at once is never allowed (the user's rule) - at most 8, by name"); return why; }
        }
        if (!strcmp(w, "find"))
            for (i = first + 1; i < n; i++)
                if (!strcmp(tok[i], "-delete") || !strcmp(tok[i], "-exec") || !strcmp(tok[i], "-execdir") || !strcmp(tok[i], "-ok")) {
                    snprintf(why, wn, "find -delete / -exec is not allowed - list the files, then handle them one by one");
                    return why;
                }
        for (i = first; i < n; i++) {
            const char *tg = redir_target(tok, n, &i);
            if (tg && *tg) {
                resolve_in(cur, tg, full, sizeof(full));
                if (dev_target(full)) { snprintf(why, wn, "writing to %s is never allowed (the user's rule)", tg); return why; }
            }
            if (!strncmp(tok[i], "of=", 3)) { snprintf(why, wn, "of= (dd-style writing) is never allowed (the user's rule)"); return why; }
        }
    }
    return NULL;
}

/* স্ক্রিপ্ট চালানো হবে: লেখার ফাইল হলে প্রতিটা লাইন hard_rules দিয়ে দেখা (বাইনারি = প্রোগ্রাম, দেখা যায় না) */
static const char *script_rules(const char *full, char *why, size_t wn)
{
    size_t n = 0;
    char *s = slurp(full, &n), *line, *save = NULL;
    const char *r = NULL;
    if (!s) return NULL;
    if (n >= 4 && !memcmp(s, "\x7f" "ELF", 4)) { free(s); return NULL; }
    if (memchr(s, '\0', n)) { free(s); return NULL; }
    for (line = strtok_r(s, "\n", &save); line && !r; line = strtok_r(NULL, "\n", &save)) {
        while (*line == ' ' || *line == '\t') line++;
        if (!*line || *line == '#') continue;
        r = hard_rules(line, g_work, why, wn);
    }
    free(s);
    if (r) { char tmp[400]; snprintf(tmp, sizeof(tmp), "the script %s has a forbidden line: %s", full, why); snprintf(why, wn, "%s", tmp); }
    return r;
}

/* লেখার লক্ষ্য একটা পথ: ফেরত NULL = ঠিক (Agent-এ সিস্টেম হলে g_pol_sys), নইলে কেন নয় */
static const char *check_target(const char *cur, const char *path, int backup, char *why, size_t wn)
{
    char full[600];
    resolve_in(cur, path, full, sizeof(full));
    if (strstr(full, "..")) { snprintf(why, wn, "no .. in paths - use the full path (%s)", path); return why; }
    if (nvme_path(full)) { snprintf(why, wn, "the NVMe drive is off limits (the user's rule)"); return why; }
    if (secret_path(full)) { snprintf(why, wn, "secret files are off limits (the user's rule): %s", path); return why; }
    if (dev_target(full)) { snprintf(why, wn, "writing to %s is never allowed (the user's rule)", path); return why; }
    if (!in_home_tmp(full)) {
        if (g_level < LV_AGENT) {
            snprintf(why, wn, "%s is outside /home and /tmp - at the Developer level system files are read-only (the "
                     "Agent level can change them, asking each time); give the user the command instead", path);
            return why;
        }
        g_pol_sys = 1;
    }
    if (backup) { sb_adds(&g_pol_backup, full); sb_addc(&g_pol_backup, '\n'); }
    return NULL;
}

/* Developer / Agent: প্রতিটা অংশের ধরন আর লেখার লক্ষ্য দেখা */
static const char *cmd_policy_lvl(const char *c, int *cls, char *why, size_t wn)
{
    static const char *const build[] = { "tcc", "gcc", "g++", "cc", "c++", "ar", "as", "ld", "ranlib", "strip", NULL };
    static const char *const extra_read[] = { "lsusb", "env", "printenv", "whoami", "cref", "basename", "dirname",
        "true", "false", "test", "seq", "nl", "rev", "fold", "cksum", "sha1sum", "sha512sum", "tty", "sleep", "xxd", NULL };
    static const char *const change[] = { "cp", "mv", "mkdir", "rmdir", "rm", "unlink", "touch", "ln", "chmod", "tee",
        "tar", "gzip", "gunzip", "unzip", "zip", "patch", "truncate", "install", "sed", NULL };
    char buf[1100], *seg, *segs[64], *tok[96], cur[600], one[1100];
    const char *r;
    int ns = 0, si, i, n, worst = CMD_READ;
    snprintf(cur, sizeof(cur), "%s", g_work);
    if (strchr(c, '`') || strstr(c, "$(") || strchr(c, '\n')) { snprintf(why, wn, "no backquotes, $( ) or new lines"); return why; }
    if ((r = hard_rules(c, cur, why, wn))) return r;
    snprintf(buf, sizeof(buf), "%s", c);
    for (seg = buf; *seg; seg++) if (*seg == '|' || *seg == '&' || *seg == ';') *seg = '\x01';
    for (seg = strtok(buf, "\x01"); seg && ns < 64; seg = strtok(NULL, "\x01")) segs[ns++] = seg;
    for (si = 0; si < ns; si++) {
        int first = 0, kind = 0, nargs = 0, k;
        char *args[96];
        const char *w;
        snprintf(one, sizeof(one), "%s", segs[si]);
        n = tokenize(segs[si], tok, 96);
        if (!n) continue;
        while (first < n && (is_wrapper(tok[first]) || tok[first][0] == '-' || strchr(tok[first], '='))) first++;
        if (first >= n) continue;
        /* > লক্ষ্য দেখা আর শব্দ-তালিকা থেকে বাদ */
        for (i = first; i < n; i++) {
            const char *tg;
            if (strchr(tok[i], '<')) { if (!strchr(tok[i], '<')[1] && i + 1 < n) i++; continue; }
            tg = redir_target(tok, n, &i);
            if (tg) {
                if (*tg && strcmp(tg, "/dev/null")) {
                    if ((r = check_target(cur, tg, 1, why, wn))) return r;
                    if (worst < CMD_CHANGE) worst = CMD_CHANGE;
                }
                continue;
            }
            args[nargs++] = tok[i];
        }
        if (!nargs) continue;
        w = strrchr(args[0], '/') ? strrchr(args[0], '/') + 1 : args[0];
        if (!strcmp(args[0], "cd")) {
            char full[600];
            if (nargs > 1) { resolve_in(cur, args[1], full, sizeof(full)); snprintf(cur, sizeof(cur), "%s", full); }
            continue;
        }
        {                                                   /* শুধু পড়া? (safe_command-এর তালিকা) */
            char *rd = strpbrk(one, "<>");
            if (rd) { if (rd > one && isdigit((unsigned char)rd[-1])) rd--; *rd = '\0'; }
            if (safe_command(one)) kind = CMD_READ;
        }
        for (i = 0; !kind && extra_read[i]; i++) if (!strcmp(w, extra_read[i])) kind = CMD_READ;
        if (!kind && !strcmp(w, "rozpkg")) {
            const char *sub = nargs > 1 ? args[1] : "";
            kind = (!strcmp(sub, "list") || !strcmp(sub, "search") || !strcmp(sub, "info") || !strcmp(sub, "installed"))
                   ? CMD_READ : CMD_CHANGE;
        }
        if (!kind && !strcmp(w, "http-get")) {
            kind = CMD_READ;
            for (i = 1; i < nargs; i++)
                if (!strcmp(args[i], "-o") && i + 1 < nargs) {
                    if ((r = check_target(cur, args[++i], 1, why, wn))) return r;
                    kind = CMD_CHANGE;
                }
        }
        for (k = 0; !kind && build[k]; k++)
            if (!strcmp(w, build[k])) {
                kind = CMD_BUILD;
                for (i = 1; i < nargs; i++) {
                    const char *o = NULL;
                    if (!strcmp(args[i], "-o") && i + 1 < nargs) o = args[++i];
                    else if (!strncmp(args[i], "-o", 2) && args[i][2]) o = args[i] + 2;
                    if (o && (r = check_target(cur, o, 0, why, wn))) return r;
                }
                if (!strcmp(w, "ar") || !strcmp(w, "strip") || !strcmp(w, "ranlib"))
                    for (i = 1; i < nargs; i++) if (args[i][0] != '-' && (r = check_target(cur, args[i], 0, why, wn))) return r;
            }
        if (!kind && !strcmp(w, "make")) {
            kind = CMD_MAKE;
            for (i = 1; i < nargs; i++) {
                if (!strcmp(args[i], "install") || !strncmp(args[i], "install", 7)) {
                    if (g_level < LV_AGENT) { snprintf(why, wn, "make install writes system files - only at the Agent level"); return why; }
                    g_pol_sys = 1;
                }
                if (!strcmp(args[i], "-C") && i + 1 < nargs && (r = check_target(cur, args[++i], 0, why, wn))) return r;
            }
            if ((r = check_target(cur, ".", 0, why, wn))) return r;       /* make-এর ফোল্ডারেই লেখে */
        }
        for (k = 0; !kind && change[k]; k++)
            if (!strcmp(w, change[k])) {
                int last = -1, sedscript = !strcmp(w, "sed"), inplace = 0;
                kind = CMD_CHANGE;
                if (!strcmp(w, "sed")) {
                    for (i = 1; i < nargs; i++) if (!strncmp(args[i], "-i", 2)) inplace = 1;
                    if (!inplace) { kind = CMD_READ; break; }
                    for (i = 1; i < nargs; i++) if (!strcmp(args[i], "-e")) sedscript = 0;
                }
                for (i = 1; i < nargs; i++) if (args[i][0] != '-') last = i;
                for (i = 1; i < nargs; i++) {
                    if (args[i][0] == '-') { if ((!strcmp(args[i], "-C") || !strcmp(args[i], "-f") || !strcmp(args[i], "-t")) && i + 1 < nargs && strcmp(w, "sed")) { if ((r = check_target(cur, args[++i], 0, why, wn))) return r; } continue; }
                    if (sedscript) { sedscript = 0; continue; }                  /* sed-এর প্রথম শব্দ = স্ক্রিপ্ট */
                    if (!strcmp(w, "chmod") && i == 1) continue;                  /* chmod-এর মোড */
                    if ((!strcmp(w, "cp") || !strcmp(w, "ln") || !strcmp(w, "install")) && i != last) continue;   /* উৎস = পড়া */
                    if (!strcmp(w, "tar")) { if (i == 1 && !strchr(args[i], '/')) continue; }
                    if ((r = check_target(cur, args[i], !strcmp(w, "rm") || !strcmp(w, "mv") || !strcmp(w, "cp") ||
                                          !strcmp(w, "sed") || !strcmp(w, "patch") || !strcmp(w, "truncate") ||
                                          !strcmp(w, "tee") || !strcmp(w, "gzip") || !strcmp(w, "gunzip"), why, wn))) return r;
                }
                if (!strcmp(w, "tar") || !strcmp(w, "unzip") || !strcmp(w, "patch")) {     /* এখানেই বের করে */
                    if ((r = check_target(cur, ".", 0, why, wn))) return r;
                }
            }
        if (!kind && (args[0][0] == '.' || args[0][0] == '/' || args[0][0] == '~' ||
                      !strcmp(w, "sh") || !strcmp(w, "rozsh") || !strcmp(w, "lua"))) {
            char full[600];
            const char *file = (!strcmp(w, "sh") || !strcmp(w, "rozsh") || !strcmp(w, "lua")) ? (nargs > 1 ? args[1] : NULL) : args[0];
            if (file) {
                resolve_in(cur, file, full, sizeof(full));
                if (nvme_path(full) || secret_path(full)) { snprintf(why, wn, "that path is off limits (the user's rule)"); return why; }
                if ((r = script_rules(full, why, wn))) return r;
            }
            kind = CMD_PROG;
            g_pol_prog = 1;
        }
        if (!kind) { kind = CMD_OTHER; g_pol_prog = 1; }       /* অচেনা প্রোগ্রাম — সবসময় জিজ্ঞেস */
        if (kind > worst) worst = kind;
    }
    *cls = worst;
    return NULL;
}

/* ফেরত: NULL = চলতে পারে (cls-এ ধরন), নইলে কেন নয় (why-তে) */
static const char *cmd_policy(const char *c, int *cls, char *why, size_t wn)
{
    static const char *const build[] = { "tcc", "gcc", "g++", "cc", "c++", "ar", NULL };
    static const char *const extra_read[] = { "lsusb", "env", "printenv", "whoami", "cref", "basename", "dirname",
        "true", "false", "test", "seq", "nl", "rev", "fold", "cksum", "sha1sum", "sha512sum", "tty", "cd", NULL };
    char buf[1100], *p, *seg;
    int worst = CMD_READ;
    g_pol_sys = g_pol_prog = 0;
    sb_free(&g_pol_backup);
    if (g_level != LV_SAFE) return cmd_policy_lvl(c, cls, why, wn);      /* 1.1.0 */
    if (strlen(c) >= sizeof(buf) - 1) { snprintf(why, wn, "command too long"); return why; }
    if (nvme_path(c)) { snprintf(why, wn, "the NVMe drive is off limits (the user's rule)"); return why; }
    if (strpbrk(c, ";`$\n")) { snprintf(why, wn, "no ; ` $ or new lines - one command (pipes, && and || are fine)"); return why; }
    if (secret_path(c)) { snprintf(why, wn, "secret files (keys, passwords, mail) are off limits"); return why; }
    /* > দেখা: /dev/null, 2>&1, বা কাজের ফোল্ডারে */
    for (p = strchr(c, '>'); p; p = strchr(p + 1, '>')) {
        const char *t = p + 1;
        char tgt[300];
        int k = 0;
        if (*t == '>') t++;
        if (*t == '&') continue;                               /* 2>&1 */
        while (*t == ' ') t++;
        while (*t && *t != ' ' && *t != '|' && *t != '&' && k < 299) tgt[k++] = *t++;
        tgt[k] = '\0';
        if (!strcmp(tgt, "/dev/null")) continue;
        if (!k || !path_ok_for_build(tgt, 1)) {
            snprintf(why, wn, "> may only write inside ~/rozClaude/work or to /dev/null (the user's rule)");
            return why;
        }
        if (worst < CMD_BUILD) worst = CMD_BUILD;
    }
    snprintf(buf, sizeof(buf), "%s", c);
    for (p = buf; *p; p++) if (*p == '&' || *p == '|') *p = '\x01';   /* &&, ||, | সব ভাগ */
    for (seg = strtok(buf, "\x01"); seg; seg = strtok(NULL, "\x01")) {
        char w[64], tok[600], one[700];
        int i, kind = 0, off = 0, prev_o = 0;
        const char *q;
        while (*seg == ' ' || *seg == '\t') seg++;
        if (!*seg) continue;
        if (sscanf(seg, "%63s", w) != 1) continue;
        if (w[strlen(w) - 1] == '>' || isdigit((unsigned char)w[0])) continue;   /* "2>&1"-এর বাকি টুকরো */
        snprintf(one, sizeof(one), "%s", seg);
        {                                                  /* > < (ওপরে দেখা হয়েছে) বাদ দিয়ে শব্দগুলো */
            char *rd = strpbrk(one, "<>");
            if (rd) {
                if (rd > one && isdigit((unsigned char)rd[-1])) rd--;
                *rd = '\0';
            }
        }
        if (safe_command(one)) kind = CMD_READ;
        for (i = 0; !kind && extra_read[i]; i++) if (!strcmp(w, extra_read[i])) kind = CMD_READ;
        for (i = 0; !kind && build[i]; i++) if (!strcmp(w, build[i])) kind = CMD_BUILD;
        if (!kind && !strcmp(w, "make")) kind = CMD_MAKE;
        if (!kind && (!strncmp(w, "./", 2) || w[0] == '/' || w[0] == '~')) {
            char full[600];
            work_resolve(w, full, sizeof(full));
            if (w[0] == '.') snprintf(full, sizeof(full), "%s/%s", g_work, w + 2);
            if (in_work(full)) kind = CMD_PROG;
        }
        if (!kind) {
            snprintf(why, wn, "'%s' is not allowed: rozClaude may only read, and build or run inside ~/rozClaude/work "
                     "(the user's rule) - tell the user the command instead", w);
            return why;
        }
        if (kind == CMD_READ && !strcmp(w, "sort") && strstr(seg, " -o")) {
            snprintf(why, wn, "sort -o writes a file - not allowed");
            return why;
        }
        if (kind == CMD_READ && !strcmp(w, "cd")) {
            char t2[300] = "";
            sscanf(seg, "%*s %299s", t2);
            if (t2[0] && !path_ok_for_build(t2, 1)) { snprintf(why, wn, "cd only inside ~/rozClaude/work"); return why; }
        }
        if (kind == CMD_BUILD || kind == CMD_MAKE) {        /* কোনো পথ কাজের ফোল্ডারের বাইরে লেখে? */
            for (q = seg; sscanf(q, "%599s%n", tok, &off) == 1; q += off) {
                const char *path = tok;
                int out = prev_o;
                prev_o = !strcmp(tok, "-o") || !strcmp(tok, "-C") || !strcmp(tok, "-f");
                if (!strncmp(tok, "-o", 2) && tok[2]) { path = tok + 2; out = 1; }
                else if ((!strncmp(tok, "-I", 2) || !strncmp(tok, "-L", 2)) && tok[2]) path = tok + 2;
                else if (tok[0] == '-' && !out) continue;
                if (strchr(path, '/') || strstr(path, "..") || out) {
                    if (!path_ok_for_build(path, out)) {
                        snprintf(why, wn, "%s may only use files inside ~/rozClaude/work (%s)", w, tok);
                        return why;
                    }
                }
            }
        }
        if (kind > worst) worst = kind;
    }
    *cls = worst;
    if (worst == CMD_PROG) g_pol_prog = 1;                 /* 1.1.0: প্রোগ্রাম চালানো সবসময় জিজ্ঞেস */
    return NULL;
}

/* টুলটা নিয়ম মানে? না মানলে result-এ কারণ লিখে 1 */
static int policy_refuse(struct toolcall *t, int *cls)
{
    char why[400], full[600];
    const char *r = NULL;
    *cls = 0;
    switch (t->kind) {
    case T_READ: case T_LIST: case T_SEARCH:                 /* 1.1.0: আপেক্ষিক পথ = কাজের ফোল্ডার */
        work_resolve(t->arg1[0] ? t->arg1 : ".", full, sizeof(full));
        if (nvme_path(full)) r = "the NVMe drive is off limits (the user's rule)";
        else { free(t->arg1); t->arg1 = strdup(full); }
        break;
    case T_WRITE: case T_EDIT:
        work_resolve(t->arg1, full, sizeof(full));
        if (nvme_path(full)) r = "the NVMe drive is off limits (the user's rule)";
        else if (g_level == LV_SAFE && !in_work(full)) {
            snprintf(why, sizeof(why), "%s may only write inside ~/rozClaude/work at the Safe level (the user's rule) - "
                     "use a relative path like hello.c; %s was refused", t->kind == T_EDIT ? "edit_file" : "write_file", t->arg1);
            r = why;
        } else if (g_level != LV_SAFE && (g_pol_sys = 0, check_target(g_work, full, 0, why, sizeof(why)))) {
            r = why;
        } else {
            if (g_level != LV_SAFE) t->sys = g_pol_sys;
            free(t->arg1);
            t->arg1 = strdup(full);
        }
        break;
    case T_RUN:
        r = cmd_policy(t->arg1, cls, why, sizeof(why));
        if (!r) {                                            /* 1.1.0 */
            t->sys = g_pol_sys;
            t->prog = g_pol_prog;
            if (g_pol_backup.n) { free(t->arg2); t->arg2 = strdup(g_pol_backup.p); }
        }
        break;
    default:
        break;
    }
    if (!r) return 0;
    sb_adds(&t->result, "Refused: ");
    sb_adds(&t->result, r);
    return 1;
}

/* টুলটা কী করবে (চ্যাটে আর জিজ্ঞাসায়) */
static void describe(const struct toolcall *t, char *out, size_t n)
{
    switch (t->kind) {
    case T_RUN: snprintf(out, n, "run: %s", t->arg1); break;
    case T_KMON: snprintf(out, n, "kmon: %s", t->arg1); break;
    case T_READ: snprintf(out, n, "read: %s", t->arg1); break;
    case T_WRITE: snprintf(out, n, "write: %s (%lu bytes)", t->arg1, (unsigned long)strlen(t->arg2 ? t->arg2 : "")); break;
    case T_REPORT: snprintf(out, n, "save report: %s", t->arg1); break;
    case T_EDIT: snprintf(out, n, "edit: %s%s", t->arg1, t->flag ? " (all places)" : ""); break;     /* 1.1.0 */
    case T_LIST: snprintf(out, n, "list: %s", t->arg1); break;
    case T_SEARCH: snprintf(out, n, "search: \"%.60s\" in %s", t->arg2 ? t->arg2 : "", t->arg1); break;
    default: snprintf(out, n, "unknown tool");
    }
}

/* স্বয়ংক্রিয় হলে 1, জিজ্ঞেস করতে হলে 0 (interactive = 0 হলে জিজ্ঞেস = না) */
static int auto_allowed(const struct toolcall *t, int cls)
{
    /* 1.1.0: সিস্টেমের ফাইল বদল (Agent) আর প্রোগ্রাম/অচেনা কমান্ড চালানো — সবসময় জিজ্ঞেস, "Allow all"-এও না */
    if (t->sys || t->prog) return 0;
    switch (t->kind) {
    case T_KMON: case T_REPORT: return 1;
    case T_READ: case T_LIST: case T_SEARCH: return (!g_ask_all || g_allow_task) && !secret_path(t->arg1);
    case T_RUN:
        if (cls == CMD_READ || cls == CMD_BUILD) return !g_ask_all || g_allow_task;   /* 1.0.2 */
        return g_allow_task;                     /* make, ফাইল বদলের কমান্ড: "Allow all (this task)" দিলে */
    case T_WRITE: case T_EDIT:
        if (g_level == LV_SAFE) return g_allow_task;
        return !g_ask_all || g_allow_task;       /* Developer/Agent: /home আর /tmp-এ (কপি থাকে, Undo) */
    default: return 0;
    }
}

/* response-এর content থেকে টুল-ডাক বের করা; লেখা answer-এ */
static int parse_content(const char *content, struct sbuf *answer, struct toolcall *tc, int max)
{
    const char *it = NULL;
    int n = 0;
    while ((it = js_next(content, it)) != NULL) {
        const char *type = js_get(it, "type");
        if (js_streq(type, "text")) {
            struct sbuf s = {0};
            if (js_string(js_get(it, "text"), &s) && s.n) {
                if (answer->n) sb_adds(answer, "\n");
                sb_add(answer, s.p, s.n);
            }
            sb_free(&s);
        } else if (js_streq(type, "tool_use") && n < max) {
            struct toolcall *t = &tc[n];
            struct sbuf id = {0}, name = {0}, a1 = {0}, a2 = {0};
            const char *in = js_get(it, "input");
            memset(t, 0, sizeof(*t));
            js_string(js_get(it, "id"), &id);
            js_string(js_get(it, "name"), &name);
            snprintf(t->id, sizeof(t->id), "%s", id.p ? id.p : "");
            t->kind = tool_kind(name.p ? name.p : "");
            if (in) {
                const char *k1 = t->kind == T_RUN || t->kind == T_KMON ? "command" : t->kind == T_REPORT ? "title" : "path";
                const char *k2 = t->kind == T_WRITE ? "content" : t->kind == T_REPORT ? "markdown" :
                                 t->kind == T_EDIT ? "old_string" : t->kind == T_SEARCH ? "pattern" : NULL;
                const char *ov = js_get(in, "offset"), *fl;
                js_string(js_get(in, k1), &a1);
                if (k2) js_string(js_get(in, k2), &a2);
                if (ov) t->offset = atol(ov);
                if (t->kind == T_EDIT) {                     /* 1.1.0 */
                    struct sbuf a3 = {0};
                    js_string(js_get(in, "new_string"), &a3);
                    t->arg3 = strdup(a3.p ? a3.p : "");
                    sb_free(&a3);
                }
                fl = js_get(in, t->kind == T_EDIT ? "replace_all" : "ignore_case");
                if (fl && !strncmp(fl, "true", 4)) t->flag = 1;
            }
            t->arg1 = strdup(a1.p ? a1.p : "");
            t->arg2 = a2.p ? strdup(a2.p) : NULL;
            sb_free(&id); sb_free(&name); sb_free(&a1); sb_free(&a2);
            n++;
        }
    }
    return n;
}

static void tools_free(struct toolcall *tc, int n)
{
    int i;
    for (i = 0; i < n; i++) { free(tc[i].arg1); free(tc[i].arg2); free(tc[i].arg3); sb_free(&tc[i].result); }
}

/* ---------- কর্মী-থ্রেড: (দরকারে টুল চালিয়ে) API ডাকা ---------- */
struct job {
    char url[512];
    char headers[512];
    struct toolcall tc[MAX_TOOLS];
    int ntc;                       /* > 0: আগে এগুলো চালাও, ফল নতুন user বার্তা হয়ে যায় */
    struct sbuf results;           /* টুলের ফল (JSON টুকরো) */
    struct sbuf body;
    struct sbuf resp;
    int status, rc;
    char err[256];
    volatile int phase;            /* 1 = টুল চলছে, 2 = Claude ভাবছে */
    volatile int cur_tool;
};

static struct job *g_job;
static volatile int g_busy, g_done;
static long g_busy_since;

static void on_data(void *ctx, const void *d, size_t n)
{
    struct sbuf *b = ctx;
    if (b->n + n < MAX_RESP) sb_add(b, d, n);
}

static int g_provider;                            /* 1.0.1: 0 = Anthropic, 1 = OpenRouter */

static const char *api_url(void)
{
    const char *b = getenv("ROZCLAUDE_API");          /* পরীক্ষা/proxy */
    return (b && *b) ? b : g_provider == 1 ? OR_URL : API_URL;
}

static void job_request(struct job *j)
{
    struct rozhttp_req q;
    struct rozhttp_opts o;
    struct rozhttp_result r;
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
    o.on_data_ctx = &j->resp;
    j->rc = rozhttp_request(j->url, &q, -1, &o, &r);
    j->status = r.status;
    snprintf(j->err, sizeof(j->err), "%s", r.error);
}

static void *worker(void *arg)
{
    struct job *j = arg;
    int i;
    if (j->ntc > 0) {
        j->phase = 1;
        for (i = 0; i < j->ntc; i++) { j->cur_tool = i; tool_exec(&j->tc[i]); }
        results_json(&j->results, j->tc, j->ntc);
        /* user বার্তা হিসেবে যোগ (মূল থ্রেড এখন g_msgs ছোঁয় না — g_busy) */
        {
            struct sbuf m = {0};
            sb_adds(&m, "{\"role\":\"user\",\"content\":[");
            sb_adds(&m, j->results.p ? j->results.p : "");
            sb_adds(&m, "]}");
            msgs_push(m.p, 0);
            sb_free(&m);
        }
        build_request(&j->body);
    }
    j->phase = 2;
    job_request(j);
    memset(j->headers, 0, sizeof(j->headers));
    g_done = 1;
    return NULL;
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
        sb_adds(&b, t->role == R_MODEL ? "Claude:\n" : t->role == R_INFO ? "" : "You:\n");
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
    snprintf(path, sizeof(path), "/tmp/rozclaude-answer-%d.md", (int)getpid());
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
            snprintf(path, sizeof(path), "%s/rozclaude-code%s", home && *home ? home : "/home", code_ext(lang));
            if (!ui_filedlg("Save code as", path, sizeof(path), 1)) { sb_free(&code); return; }
        } else {
            snprintf(path, sizeof(path), "/tmp/rozclaude-code-%d%s", (int)getpid(), code_ext(lang));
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

/* ---------- চাবি (এই যন্ত্রের চাবিতে ChaCha20-Poly1305 — rozmail-এর একই নিয়ম) ---------- */
static void cfg_path(char *out, size_t n, const char *file)
{
    const char *home = getenv("HOME");
    snprintf(out, n, "%s/.config/rozclaude/%s", home && *home ? home : "/home", file);
}

static void cfg_dir(void)
{
    char p[300];
    cfg_path(p, sizeof(p), "x");
    mkdirs_for(p);
}

static void trim_key(char *k)
{
    size_t len = strlen(k), start = 0;
    while (len > 0 && (k[len - 1] == ' ' || k[len - 1] == '\t' || k[len - 1] == '\n' || k[len - 1] == '\r'))
        k[--len] = '\0';
    while (k[start] == ' ' || k[start] == '\t') start++;
    if (start) memmove(k, k + start, strlen(k + start) + 1);
}

static int machine_key(unsigned char key[32], int create)
{
    char path[300];
    int fd;
    cfg_path(path, sizeof(path), ".key");
    fd = open(path, O_RDONLY);
    if (fd >= 0) {
        ssize_t r = read(fd, key, 32);
        close(fd);
        if (r == 32) return 0;
    }
    if (!create) return -1;
    cfg_dir();
    if (getrandom(key, 32, 0) != 32) return -1;
    fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
    if (fd < 0) return -1;
    if (write(fd, key, 32) != 32) { close(fd); return -1; }
    close(fd);
    return 0;
}

static int hexv(int c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }

static int key_save(const char *plain)
{
    unsigned char key[32], iv[12], tag[16], buf[256];
    static const char H[] = "0123456789abcdef";
    char path[300], out[700];
    size_t n = strlen(plain), i;
    FILE *f;
    if (n > sizeof(buf) || machine_key(key, 1) < 0 || getrandom(iv, sizeof(iv), 0) != (ssize_t)sizeof(iv)) return -1;
    memcpy(buf, plain, n);
    br_poly1305_ctmul_run(key, iv, buf, n, "rozclaude", 9, tag, br_chacha20_ct_run, 1);
    memset(key, 0, sizeof(key));
    strcpy(out, "enc:");
    for (i = 0; i < 12 + 16 + n; i++) {
        unsigned char v = i < 12 ? iv[i] : i < 28 ? tag[i - 12] : buf[i - 28];
        out[4 + 2 * i] = H[v >> 4];
        out[5 + 2 * i] = H[v & 15];
    }
    out[4 + 2 * (12 + 16 + n)] = '\0';
    cfg_path(path, sizeof(path), "key");
    if (!(f = fopen(path, "w"))) return -1;
    fprintf(f, "%s\n", out);
    fclose(f);
    chmod(path, 0600);
    return 0;
}

static int key_load(char *out, size_t size)
{
    unsigned char key[32], iv[12], tag[16], tag2[16], buf[256];
    char path[300], line[800];
    size_t hl, n, i;
    unsigned diff = 0;
    FILE *f;
    cfg_path(path, sizeof(path), "key");
    if (!(f = fopen(path, "r"))) return -1;
    line[0] = '\0';
    if (!fgets(line, sizeof(line), f)) line[0] = '\0';
    fclose(f);
    trim_key(line);
    if (strncmp(line, "enc:", 4)) { snprintf(out, size, "%s", line); return out[0] ? 0 : -1; }   /* হাতে লেখা */
    hl = strlen(line + 4);
    if (hl < 56 || hl % 2) return -1;
    n = (hl - 56) / 2;
    if (n >= sizeof(buf) || n >= size) return -1;
    for (i = 0; i < hl / 2; i++) {
        int a = hexv(line[4 + 2 * i]), b = hexv(line[5 + 2 * i]);
        unsigned char v;
        if (a < 0 || b < 0) return -1;
        v = (unsigned char)(a * 16 + b);
        if (i < 12) iv[i] = v; else if (i < 28) tag[i - 12] = v; else buf[i - 28] = v;
    }
    if (machine_key(key, 0) < 0) return -1;
    br_poly1305_ctmul_run(key, iv, buf, n, "rozclaude", 9, tag2, br_chacha20_ct_run, 0);
    memset(key, 0, sizeof(key));
    for (i = 0; i < 16; i++) diff |= (unsigned)(tag[i] ^ tag2[i]);
    if (diff) return -1;
    memcpy(out, buf, n);
    out[n] = '\0';
    return 0;
}

static void load_settings(void)
{
    char path[300], line[200];
    FILE *f;
    const char *ek = getenv("ANTHROPIC_API_KEY"), *ok = getenv("OPENROUTER_API_KEY");
    if (key_load(g_api_key, sizeof(g_api_key)) < 0) g_api_key[0] = '\0';
    if (!g_api_key[0] && ek && *ek) snprintf(g_api_key, sizeof(g_api_key), "%s", ek);
    if (!g_api_key[0] && ok && *ok) { snprintf(g_api_key, sizeof(g_api_key), "%s", ok); g_provider = 1; }
    cfg_path(path, sizeof(path), "conf");
    if ((f = fopen(path, "r"))) {
        while (fgets(line, sizeof(line), f)) {
            trim_key(line);
            if (!strncmp(line, "model=", 6) && line[6]) snprintf(g_model, sizeof(g_model), "%s", line + 6);
            else if (!strncmp(line, "ask_all=", 8)) g_ask_all = atoi(line + 8);
            else if (!strncmp(line, "provider=", 9)) g_provider = !strcmp(line + 9, "openrouter");
            else if (!strncmp(line, "level=", 6)) {                      /* 1.1.0 */
                int lv = atoi(line + 6);
                g_level = lv == LV_DEV ? LV_DEV : lv == LV_AGENT ? LV_AGENT : LV_SAFE;
            } else if (!strncmp(line, "steps=", 6)) {
                int st = atoi(line + 6);
                if (st >= 5 && st <= 100) g_max_steps = st;
            }
        }
        fclose(f);
    }
    if (!strncmp(g_api_key, "sk-or-", 6)) {               /* 1.0.1: OpenRouter-এর চাবি */
        g_provider = 1;
        if (!strchr(g_model, '/')) snprintf(g_model, sizeof(g_model), "%s", OR_MODEL);
    }
}

static int save_conf(void)
{
    char path[300];
    FILE *f;
    cfg_dir();
    cfg_path(path, sizeof(path), "conf");
    if (!(f = fopen(path, "w"))) return -1;
    fprintf(f, "model=%s\nask_all=%d\nprovider=%s\nlevel=%d\nsteps=%d\n", g_model, g_ask_all,
            g_provider == 1 ? "openrouter" : "anthropic", g_level, g_max_steps);
    fclose(f);
    return 0;
}

/* ---------- প্রশ্ন → উত্তর (টুলের চক্রসহ) ---------- */
static int g_steps, g_mark_msgs;
static int g_stopped;                    /* Stop চাপা — এই প্রশ্নের বাকি কাজ বাদ */

static struct job *new_job(void)
{
    struct job *j = calloc(1, sizeof(*j));
    if (!j) return NULL;
    snprintf(j->url, sizeof(j->url), "%s", api_url());
    if (g_provider == 1)                          /* 1.0.1: OpenRouter */
        snprintf(j->headers, sizeof(j->headers), "Authorization: Bearer %s\r\nanthropic-version: 2023-06-01\r\n"
                 "HTTP-Referer: https://github.com/lutfehabib23-pixel/rozos\r\nX-Title: rozClaude (rozOS)\r\n", g_api_key);
    else
        snprintf(j->headers, sizeof(j->headers), "x-api-key: %s\r\nanthropic-version: 2023-06-01\r\n", g_api_key);
    return j;
}

static void job_free(struct job *j)
{
    if (!j) return;
    tools_free(j->tc, j->ntc);
    sb_free(&j->results);
    sb_free(&j->body);
    sb_free(&j->resp);
    memset(j->headers, 0, sizeof(j->headers));
    free(j);
}

static int start_job(struct job *j, long now)
{
    pthread_t th;
    g_job = j;
    g_done = 0;
    g_busy = 1;
    g_busy_since = now;
    if (pthread_create(&th, NULL, worker, j) != 0) {
        g_busy = 0;
        g_job = NULL;
        job_free(j);
        snprintf(g_status, sizeof(g_status), "Error: could not start a thread.");
        return -1;
    }
    pthread_detach(th);
    return 0;
}

/* user-এর প্রশ্ন g_msgs-এ (থামানো কাজের ফল থাকলে সাথে) */
static void push_question(const char *prompt)
{
    struct sbuf m = {0};
    g_mark_msgs = g_nmsgs;
    if (g_pending_results.n) {
        sb_adds(&m, "{\"role\":\"user\",\"content\":[");
        sb_add(&m, g_pending_results.p, g_pending_results.n);
        sb_adds(&m, ",{\"type\":\"text\",\"text\":\"");
        json_escape_sb(&m, prompt);
        sb_adds(&m, "\"}]}");
        msgs_push(m.p, 0);
        sb_free(&g_pending_results);
    } else {
        sb_adds(&m, "{\"role\":\"user\",\"content\":\"");
        json_escape_sb(&m, prompt);
        sb_adds(&m, "\"}");
        msgs_push(m.p, 1);
    }
    sb_free(&m);
}

static void mark_question_failed(void)
{
    int i;
    for (i = g_nhist - 1; i >= 0; i--)
        if (g_hist[i].role == R_USER) { g_hist[i].role = R_USER_FAILED; break; }
}

/* ইউজারকে জিজ্ঞেস: UI_YES = চালাও, UI_NO = না, UI_CANCEL = পুরো কাজ থামাও */
static int ask_permission(const struct toolcall *t)
{
    /* 1.1.0: Allow / Allow all (this task) / Skip-Stop... (দ্বিতীয় প্রশ্নে Skip বা Stop) */
    static const char *const lab[3] = { "Allow", "Allow all", "Skip/Stop" };
    static const char *const lab1[3] = { "Allow", "Skip", "Stop" };
    static const char *const lab2[3] = { "Skip", "Stop task", NULL };
    struct sbuf m = {0};
    char d[700];
    int once = t->sys || t->prog;                 /* "Allow all" এগুলোতে খাটে না — তাই সেই বোতাম নেই */
    describe(t, d, sizeof(d));
    sb_adds(&m, t->kind == T_WRITE ? "rozClaude wants to write a file:\n\n" :
                t->kind == T_EDIT ? "rozClaude wants to change a file:\n\n" : "rozClaude wants to do this:\n\n");
    sb_adds(&m, d);
    if (t->sys)
        sb_adds(&m, "\n\nThis changes SYSTEM files (Agent level) - it asks every time.\nA copy is kept (File > Undo last task).");
    if (t->kind == T_RUN && strstr(t->arg1, "./"))     /* 1.0.2 */
        sb_adds(&m, "\n\nThis runs a program Claude built - a program can do anything you can,\n"
                    "so allow it only if you checked what it does.");
    else if (t->kind == T_RUN && !strncmp(t->arg1, "make", 4))
        sb_adds(&m, "\n\nmake runs the commands in the Makefile (in ~/rozClaude/work).");
    if (t->kind == T_WRITE && t->arg2) {
        char head[420];
        size_t k = strlen(t->arg2) > 400 ? 400 : strlen(t->arg2);
        while (k > 0 && ((unsigned char)t->arg2[k] & 0xC0) == 0x80) k--;
        memcpy(head, t->arg2, k);
        head[k] = '\0';
        sb_adds(&m, "\n\n");
        sb_adds(&m, head);
        if (k < strlen(t->arg2)) sb_adds(&m, "\n...");
    }
    if (t->kind == T_EDIT && t->arg2) {                 /* 1.1.0: কী বদলাবে */
        char a[260], b[260];
        snprintf(a, sizeof(a), "%.250s", t->arg2);
        snprintf(b, sizeof(b), "%.250s", t->arg3 ? t->arg3 : "");
        sb_adds(&m, "\n\n- "); sb_adds(&m, a);
        sb_adds(&m, "\n+ "); sb_adds(&m, b);
    }
    if (once) {
        int r;
        sb_adds(&m, "\n\nAllow = do it, Skip = not this one, Stop = stop the whole task.");
        r = ui_msgbox_ex("rozClaude - allow?", m.p, UI_MB_YESNOCANCEL | UI_MB_QUESTION, lab1);
        sb_free(&m);
        return r;
    }
    sb_adds(&m, "\n\nAllow = do it.\nAllow all = this and the rest of this task without asking\n"
                "   (system files and running programs still ask).\nSkip/Stop = skip this one, or stop the whole task.");
    {
        int r = ui_msgbox_ex("rozClaude - allow?", m.p, UI_MB_YESNOCANCEL | UI_MB_QUESTION, lab);
        sb_free(&m);
        if (r == UI_NO) { g_allow_task = 1; return UI_YES; }
        if (r == UI_CANCEL) {
            r = ui_msgbox_ex("rozClaude", "Skip only this step, or stop the whole task?\n\nSkip = Claude goes on without it.\n"
                             "Stop task = nothing more is done for this question.", UI_MB_YESNO | UI_MB_QUESTION, lab2);
            return r == UI_NO ? UI_CANCEL : UI_NO;
        }
        return r;
    }
}

/* টুলের ফল চ্যাটে এক লাইনে */
static void show_results(struct job *j)
{
    int i;
    for (i = 0; i < j->ntc; i++) {
        const struct toolcall *t = &j->tc[i];
        char line[200];
        const char *r = t->result.p ? t->result.p : "";
        if (!t->allowed) snprintf(line, sizeof(line), "   (skipped)");
        else if (t->is_error) snprintf(line, sizeof(line), "   error: %.150s", r);
        else if (t->kind == T_REPORT) snprintf(line, sizeof(line), "   %.150s  (F10 opens it)", r);
        else if (t->kind == T_WRITE || t->kind == T_EDIT) snprintf(line, sizeof(line), "   %.180s", r);
        else if (t->kind == T_SEARCH) { const char *e = strrchr(r, '['); snprintf(line, sizeof(line), "   %.150s", e ? e : "done"); }
        else snprintf(line, sizeof(line), "   ok, %lu bytes", (unsigned long)t->result.n);
        hist_add(R_INFO, line);
    }
}

/* উত্তর এল: ভুল / লেখা / টুল। ফেরত: 1 = পরের কাজ (g_next-এ), 0 = শেষ */
static struct job *g_next;

static int handle_response(struct job *j, int interactive)
{
    const char *resp = j->resp.p ? j->resp.p : "", *content, *end;
    struct sbuf answer = {0};
    struct toolcall *tc;
    int ntc, i, stop = 0;

    g_next = NULL;
    if (j->ntc) show_results(j);
    content = j->status == 200 ? js_get(resp, "content") : NULL;
    if (!content || !(end = js_skip(content))) {
        struct sbuf m = {0}, em = {0};
        const char *e = js_get(resp, "error");
        char h[64];
        if (j->status > 0) { snprintf(h, sizeof(h), "Error (HTTP %d): ", j->status); sb_adds(&m, h); }
        else sb_adds(&m, "Error: ");
        if (e && js_string(js_get(e, "message"), &em)) sb_add(&m, em.p, em.n);
        else sb_adds(&m, j->err[0] ? j->err : "no answer");
        if (j->status == 401) sb_adds(&m, g_provider == 1 ? "\n(The key is wrong, or Settings > Provider is not OpenRouter - File > Set API Key.)"
                                                           : "\n(The API key is wrong - File > Set API Key. An OpenRouter key? Settings > Provider.)");
        else if (j->status == 402) sb_adds(&m, "\n(No credit left on OpenRouter - openrouter.ai > Credits, or the key's limit.)");
        else if (j->status == 400 && em.p && strstr(em.p, "credit")) sb_adds(&m, "\n(Add credits at console.anthropic.com > Billing.)");
        else if ((j->status == 404 || j->status == 400) && em.p && strstr(em.p, "model"))
            sb_adds(&m, g_provider == 1 ? "\n(Check Settings > Model - OpenRouter names look like anthropic/claude-haiku-5.5.)"
                                        : "\n(Check Settings > Model.)");
        hist_add(R_INFO, m.p);
        sb_free(&m);
        sb_free(&em);
        msgs_truncate(g_mark_msgs);              /* এই প্রশ্নের অর্ধেক কাজ পরের অনুরোধে যাবে না */
        sb_free(&g_pending_results);
        mark_question_failed();
        snprintf(g_status, sizeof(g_status), "Failed - see the message above.");
        return 0;
    }
    {                                            /* 1.0.2: টোকেন গোনা (status bar) */
        const char *us = js_get(resp, "usage"), *v;
        if (us) {
            if ((v = js_get(us, "input_tokens"))) g_tok_in += (unsigned long long)atoll(v);
            if ((v = js_get(us, "output_tokens"))) g_tok_out += (unsigned long long)atoll(v);
            if ((v = js_get(us, "cache_read_input_tokens"))) g_tok_cread += (unsigned long long)atoll(v);
            if ((v = js_get(us, "cache_creation_input_tokens"))) g_tok_cwrite += (unsigned long long)atoll(v);
        }
    }
    {                                            /* Claude-এর উত্তর হুবহু ইতিহাসে (tool_use সহ) */
        struct sbuf m = {0};
        sb_adds(&m, "{\"role\":\"assistant\",\"content\":");
        sb_add(&m, content, (size_t)(end - content));
        sb_adds(&m, "}");
        msgs_push(m.p, 0);
        sb_free(&m);
    }
    tc = calloc(MAX_TOOLS, sizeof(*tc));
    if (!tc) return 0;
    ntc = parse_content(content, &answer, tc, MAX_TOOLS);
    if (answer.n) hist_add(R_MODEL, answer.p);
    sb_free(&answer);
    if (ntc == 0) {
        free(tc);
        snprintf(g_status, sizeof(g_status), "Done.");
        return 0;
    }
    if (++g_steps > g_max_steps) {                   /* 1.1.0: Settings-এ */
        hist_add(R_INFO, "Stopped: the step limit for one question (Settings > Steps per question) - say \"continue\" to go on.");
        stop = 1;
    }
    for (i = 0; i < ntc; i++) {
        char d[400];
        int cls = 0, refused;
        refused = policy_refuse(&tc[i], &cls);           /* 1.0.2: ইউজারের নিয়ম — জিজ্ঞেস ছাড়াই না */
        describe(&tc[i], d, sizeof(d));
        if (stop || g_stopped) { tc[i].allowed = 0; continue; }
        if (refused) tc[i].allowed = 0;
        else if (auto_allowed(&tc[i], cls)) tc[i].allowed = 1;
        else if (!interactive) tc[i].allowed = 0;
        else {
            int r = ask_permission(&tc[i]);
            if (r == UI_YES) tc[i].allowed = 1;
            else if (r == UI_NO) tc[i].allowed = 0;
            else { tc[i].allowed = 0; stop = 1; g_stopped = 1; }
        }
        {
            char line[460];
            if (refused) snprintf(line, sizeof(line), "x %.200s  -- %.200s", d, tc[i].result.p ? tc[i].result.p : "refused");
            else snprintf(line, sizeof(line), "%s %s", tc[i].allowed ? ">" : "x", d);
            hist_add(R_INFO, line);
        }
    }
    if (stop) {                                  /* ফল পরের প্রশ্নের সাথে যাবে */
        for (i = 0; i < ntc; i++) sb_adds(&tc[i].result, "The user stopped this task.");
        for (i = 0; i < ntc; i++) tc[i].is_error = 1;
        sb_free(&g_pending_results);
        results_json(&g_pending_results, tc, ntc);
        tools_free(tc, ntc);
        free(tc);
        snprintf(g_status, sizeof(g_status), "Stopped.");
        return 0;
    }
    {
        struct job *nj = new_job();
        if (!nj) { tools_free(tc, ntc); free(tc); return 0; }
        memcpy(nj->tc, tc, sizeof(*tc) * (size_t)ntc);
        nj->ntc = ntc;
        free(tc);
        g_next = nj;
    }
    return 1;
}

/* ---------- 1.1.0: সংযুক্ত ফাইল (শুধু লেখা; gemini-র নিয়ম, কয়েকটা) ---------- */
#define ATT_MAX_FILES 8
#define ATT_MAX (1024 * 1024)
struct attach { char name[128]; char path[300]; char *text; size_t len; };
static struct attach g_att[ATT_MAX_FILES];
static int g_natt;

static void attach_remove(int i)
{
    if (i < 0 || i >= g_natt) return;
    free(g_att[i].text);
    for (; i < g_natt - 1; i++) g_att[i] = g_att[i + 1];
    g_natt--;
}

static void attach_clear_all(void) { while (g_natt) attach_remove(g_natt - 1); }

static size_t attach_total(void)
{
    size_t t = 0;
    int i;
    for (i = 0; i < g_natt; i++) t += g_att[i].len;
    return t;
}

static int attach_file(const char *path)
{
    static const char *const bin[] = { ".png", ".jpg", ".jpeg", ".gif", ".bmp", ".pdf", ".zip", ".gz", ".tar", ".mp3",
        ".mp4", ".mkv", ".webm", ".wav", ".ogg", ".o", ".a", ".so", ".elf", ".iso", ".img", ".rwd", ".docx", ".rpk", NULL };
    FILE *f;
    struct sbuf b = {0};
    char buf[4096];
    size_t n, i;
    const char *base = strrchr(path, '/'), *dot;
    struct stat st;
    int k;
    base = base ? base + 1 : path;
    dot = strrchr(base, '.');
    if (g_natt >= ATT_MAX_FILES) { snprintf(g_status, sizeof(g_status), "At most %d files at once.", ATT_MAX_FILES); return -1; }
    if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) { snprintf(g_status, sizeof(g_status), "%.120s is not a file.", base); return -1; }
    for (k = 0; dot && bin[k]; k++)
        if (!strcasecmp(dot, bin[k])) { snprintf(g_status, sizeof(g_status), "%.120s: only text files (.c .cpp .h .txt logs ...).", base); return -1; }
    for (k = 0; k < g_natt; k++) if (!strcmp(g_att[k].path, path)) { snprintf(g_status, sizeof(g_status), "%.120s is attached already.", base); return -1; }
    if (st.st_size > ATT_MAX) { snprintf(g_status, sizeof(g_status), "%.120s is larger than 1 MiB.", base); return -1; }
    if (!(f = fopen(path, "rb"))) { snprintf(g_status, sizeof(g_status), "Cannot open %.120s.", base); return -1; }
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        for (i = 0; i < n; i++) if (buf[i] == '\0') break;
        if (i < n) { fclose(f); sb_free(&b); snprintf(g_status, sizeof(g_status), "%.120s is not a text file - only text can be attached.", base); return -1; }
        if (b.n + n > ATT_MAX) { fclose(f); sb_free(&b); snprintf(g_status, sizeof(g_status), "%.120s is larger than 1 MiB.", base); return -1; }
        sb_add(&b, buf, n);
    }
    fclose(f);
    memset(&g_att[g_natt], 0, sizeof(g_att[g_natt]));
    snprintf(g_att[g_natt].name, sizeof(g_att[g_natt].name), "%s", base);
    snprintf(g_att[g_natt].path, sizeof(g_att[g_natt].path), "%s", path);
    g_att[g_natt].text = b.p ? b.p : strdup("");
    g_att[g_natt].len = b.n;
    if (g_att[g_natt].text) utf8_clean(g_att[g_natt].text, g_att[g_natt].len);
    g_natt++;
    snprintf(g_status, sizeof(g_status), "Attached %.100s (%lu KB, about %lu tokens) - it goes with your next question.",
             base, (unsigned long)((b.n + 1023) / 1024), (unsigned long)(b.n / 3 + 1));
    return 0;
}

/* 1.1.0: নতুন কাজ — Undo-র ফোল্ডারের নাম, "Allow all" শূন্য */
static void task_begin(const char *prompt)
{
    struct tm *tm = local_tm();                    /* 1.1.1 */
    snprintf(g_task_stamp, sizeof(g_task_stamp), "%04d%02d%02d-%02d%02d%02d", tm->tm_year + 1900, tm->tm_mon + 1,
             tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec);
    snprintf(g_task_desc, sizeof(g_task_desc), "%.90s", prompt);
    g_allow_task = 0;
}

static void ask_claude(ui_ctx *u, const char *prompt)
{
    struct job *j;
    char *prompt_note = NULL;                        /* 1.1.1: Undo-র নোট + প্রশ্ন (malloc) */
    if (g_busy || !prompt || !*prompt) return;
    if (!g_api_key[0]) {
        ui_msgbox("API key missing", "Set your Anthropic API key first: File > Set API Key...\n"
                  "(Make one at console.anthropic.com - the API is paid separately from Claude Free/Pro.)",
                  UI_MB_OK | UI_MB_WARN);
        return;
    }
    msgs_trim(HIST_LIMIT);
    task_begin(prompt);                              /* 1.1.0 */
    if (g_undo_note[0]) {                            /* 1.1.1: Claude জানুক ইউজার Undo করেছে (পর্দায় দেখায় না) */
        struct sbuf nb = {0};
        sb_adds(&nb, "[Note from rozClaude, not typed by the user: after your last task the user pressed "
                     "File > Undo last task. These files were restored:");
        sb_adds(&nb, g_undo_note);
        sb_adds(&nb, "\nFiles made by programs or tcc (like a compiled binary) were not touched.]\n\n");
        sb_adds(&nb, prompt);
        g_undo_note[0] = '\0';
        if (!g_natt) {
            push_question(nb.p);
            hist_add_disp(R_USER, nb.p, prompt);
            sb_free(&nb);
            goto asked;
        }
        prompt_note = nb.p;                          /* সংযুক্ত ফাইলের সাথে নিচে */
    }
    if (g_natt) {                                    /* 1.1.0: সংযুক্ত ফাইল প্রশ্নের সাথে */
        struct sbuf full = {0}, disp = {0};
        char tail[200];
        int i;
        sb_adds(&full, prompt_note ? prompt_note : prompt);
        sb_adds(&disp, prompt);
        sb_adds(&disp, "\n[attached:");
        for (i = 0; i < g_natt; i++) {
            sb_adds(&full, "\n\nFile `");
            sb_adds(&full, g_att[i].name);
            sb_adds(&full, "` (");
            sb_adds(&full, g_att[i].path);
            sb_adds(&full, "):\n```\n");
            sb_add(&full, g_att[i].text, g_att[i].len);
            sb_adds(&full, "\n```");
            snprintf(tail, sizeof(tail), "%s %s %lu KB", i ? "," : "", g_att[i].name, (unsigned long)((g_att[i].len + 1023) / 1024));
            sb_adds(&disp, tail);
        }
        sb_adds(&disp, "]");
        push_question(full.p);
        hist_add_disp(R_USER, full.p, disp.p);
        sb_free(&full);
        sb_free(&disp);
        attach_clear_all();
    } else {
        push_question(prompt);
        hist_add(R_USER, prompt);
    }
asked:
    free(prompt_note);
    g_steps = 0;
    g_stopped = 0;
    if (!(j = new_job())) return;
    build_request(&j->body);
    if (start_job(j, u->now) == 0) snprintf(g_status, sizeof(g_status), "Claude is thinking...");
    g_dirty = 1;
    g_scroll_end = 1;
}

static void finish_job(ui_ctx *u)
{
    struct job *j = g_job;
    if (!j) return;
    g_job = NULL;
    g_busy = 0;
    g_done = 0;
    if (handle_response(j, 1) && g_next) {
        struct job *nj = g_next;
        g_next = NULL;
        start_job(nj, u->now);
    }
    job_free(j);
    g_dirty = 1;
    g_scroll_end = 1;
}

/* ---------- মেনু ---------- */
enum { M_SET_KEY = 1, M_CLEAR, M_COPY, M_QUIT, M_ABOUT, M_COPY_CHAT, M_COPY_LINE, M_NOTEPAD, M_MODEL,
       M_CODE_COPY, M_CODE_SAVE, M_CODE_OPEN, M_CHECK, M_REPORTS, M_LASTREP, M_ASKALL, M_HELP,
       M_PROVIDER,                                                 /* 1.0.1 */
       M_ATTACH, M_UNDO, M_ACTLOG, M_LEVEL, M_STEPS };             /* 1.1.0 */

#define CHECK_PROMPT "Check my rozOS logs for problems: dmesg (this boot and the last boot), /var/log/kernel.log, " \
                     "and kmon usbstat, nic, netlog, disks and cpus. Tell me what is wrong and why, and save a report."

static const struct ui_menuitem file_items[] = {
    { "Attach file...",       "Ctrl+O", M_ATTACH },                /* 1.1.0 */
    { "-",                    NULL,     0 },
    { "Check my logs now",    "F9",     M_CHECK },
    { "Open last report",     "F10",    M_LASTREP },
    { "Open reports folder",  NULL,     M_REPORTS },
    { "Undo last task...",    NULL,     M_UNDO },                  /* 1.1.0 */
    { "Open action log",      NULL,     M_ACTLOG },
    { "-",                    NULL,     0 },
    { "Set API Key...",       "Ctrl+K", M_SET_KEY },
    { "New chat (clear)",     "Ctrl+L", M_CLEAR },
    { "-",                    NULL,     0 },
    { "Exit",                 "Ctrl+Q", M_QUIT }
};
static const struct ui_menuitem edit_items[] = {
    { "Copy last answer",            "F2", M_COPY },
    { "Copy whole chat",             "F3", M_COPY_CHAT },
    { "Copy selected line",          "F7", M_COPY_LINE },
    { "Open last answer in Notepad", "F4", M_NOTEPAD },
    { "Copy code only",              "F5", M_CODE_COPY },
    { "Save code as...",             "Ctrl+S", M_CODE_SAVE },
    { "Open code in Code",           "F8", M_CODE_OPEN }
};
static const struct ui_menuitem set_items[] = {
    { "Permission level: Safe / Developer / Agent...", NULL, M_LEVEL },   /* 1.1.0 */
    { "Steps per question...", NULL, M_STEPS },
    { "-", NULL, 0 },
    { "Provider: Anthropic / OpenRouter...", NULL, M_PROVIDER },
    { "Model...", "F6", M_MODEL },
    { "Ask before every command (on/off)", NULL, M_ASKALL }
};
static const struct ui_menuitem help_items[] = { { "Help", "F1", M_HELP }, { "About", NULL, M_ABOUT } };
static const struct ui_menu menus[] = {
    { "File", file_items, 12 },
    { "Edit", edit_items, 7 },
    { "Settings", set_items, 6 },
    { "Help", help_items, 2 }
};

static void welcome(void)
{
    hist_add(R_INFO,
             "Welcome to rozClaude! Claude looks at your rozOS logs, finds problems and writes reports.\n"
             "1. Make an API key at https://console.anthropic.com (the API is paid by use, separately from\n"
             "   Claude Free/Pro - a log check with the default model costs very little),\n"
             "   or use OpenRouter credit (openrouter.ai > Keys): its sk-or-v1-... key works too.\n"
             "2. File > Set API Key... and paste it (kept encrypted in ~/.config/rozclaude).\n"
             "3. F9 = check my logs now, or type a question (Ctrl+Enter or Ask sends).\n"
             "Claude runs read-only commands and kmon at once (you see each one here: > ...).\n"
             "Anything that changes files asks you first: Allow / Allow all / Skip / Stop.\n"
             "Reports go to ~/Documents/rozClaude.\n"
             "Ctrl+O (or drag files here) attaches text files (.c .h .txt logs) to your next question.\n"
             "Settings > Permission level: Safe (default - changes only in ~/rozClaude/work),\n"
             "   Developer (all of /home and /tmp), Agent (system files too - always asks).\n"
             "Never, at any level: NVMe, rm -r, mkfs/dd, rozinstall, kinstall, reboot/poweroff, kill,\n"
             "   secret files. File > Undo last task puts the changed files back.\n"
             "Model: Settings > Model (default " DEFAULT_MODEL "; claude-sonnet-5-5 for harder work).");
}

/* টার্মিনাল: rozclaude [-m MODEL] -p "প্রশ্ন" — শুধু পড়ার কাজ চলে (জিজ্ঞেস করার মতো কাজ বাদ) */
static int cli_main(int argc, char **argv)
{
    int i, shown = 0;
    const char *prompt = NULL;
    struct job *j;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-p") && i + 1 < argc) prompt = argv[++i];
        else if (!strcmp(argv[i], "-m") && i + 1 < argc) snprintf(g_model, sizeof(g_model), "%s", argv[++i]);
        else if (!strcmp(argv[i], "--check")) prompt = CHECK_PROMPT;
        else {
            fprintf(stderr, "usage: rozclaude                         the window (key: ANTHROPIC_API_KEY or OPENROUTER_API_KEY)\n"
                            "       rozclaude [-m MODEL] -p \"question\" answer on stdout (read-only tools only)\n"
                            "       rozclaude --check                 check the logs and save a report\n");
            return 2;
        }
    }
    if (!prompt) return 2;
    if (!g_api_key[0]) {
        fprintf(stderr, "rozclaude: no API key - set it in the window (File > Set API Key) or export ANTHROPIC_API_KEY\n");
        return 1;
    }
    task_begin(prompt);                              /* 1.1.0: Undo-র কপি টার্মিনালেও */
    push_question(prompt);
    hist_add(R_USER, prompt);
    shown = g_nhist;
    if (!(j = new_job())) return 1;
    build_request(&j->body);
    for (;;) {
        int more;
        worker(j);
        more = handle_response(j, 0);
        for (; shown < g_nhist; shown++) {
            if (g_hist[shown].role == R_MODEL) printf("%s\n", g_hist[shown].text);
            else fprintf(stderr, "%s\n", g_hist[shown].text);
        }
        fflush(stdout);
        job_free(j);
        if (!more || !g_next) break;
        j = g_next;
        g_next = NULL;
    }
    return 0;
}

static void open_path_in(const char *prog, const char *path)
{
    const char *av[3];
    av[0] = prog; av[1] = path; av[2] = NULL;
    ui_launch(av, NULL);
}

int main(int argc, char **argv)
{
    ui_ctx ui;
    ui_ctx *u = &ui;
    int i;

    load_settings();
    work_init();                                 /* 1.0.2: ~/rozClaude/work */
    if (argc > 1) return cli_main(argc, argv);
    if (gfx_init_window(APP_NAME, WIN_W, WIN_H) < 0) {
        fprintf(stderr, "rozclaude: needs the desktop (rozwm)\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    g_font = gfx_font_system(1, 14);
    g_title_font = gfx_font_system(0, 22);
    for (i = 0; i < 128; i++) g_ascii_w[i] = -1;
    if (g_api_key[0]) snprintf(g_status, sizeof(g_status), "API key loaded. F9 checks your logs, or type a question.");
    welcome();

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *t = ui_theme_get();
        int W = u->w, H = u->h, oy = UI_MENUBAR_H, margin = 16;
        int input_h = 4 * 18 + 6;
        int list_y = oy + 44, list_h = H - list_y - 96 - (input_h - UI_TEXTBOX_H);
        int list_w = W - margin * 2;
        int input_y = H - 72 - (input_h - UI_TEXTBOX_H), btn_w = 100;
        int act, tb_ret, vis, k = u->key;
        char title[160];

        if (g_busy && g_done) finish_job(u);
        u->tick_ms = g_busy ? 250 : 0;
        if (g_busy && g_job) {
            long sec = (u->now - g_busy_since) / 1000;
            if (g_job->phase == 1 && g_job->cur_tool < g_job->ntc) {
                char d[160];
                describe(&g_job->tc[g_job->cur_tool], d, sizeof(d));
                snprintf(g_status, sizeof(g_status), "Running %s ... %ld s", d, sec);
            } else snprintf(g_status, sizeof(g_status), "Claude is thinking... %ld s", sec);
        }

        if (g_dirty || g_wrap_w != list_w - 16 - 12) rebuild_lines(list_w - 16 - 12);
        if (list_h < 40) list_h = 40;
        vis = (list_h - 4) / 20;
        if (g_scroll_end) { g_top = g_nlines > vis ? g_nlines - vis : 0; g_scroll_end = 0; }

        gfx_clear(s, t->window_bg);
        act = ui_menubar(u, 0, 0, W, menus, 4);

        ui_draw_icon(s, margin, oy + 10, 24, "rozclaude", 'n');
        snprintf(title, sizeof(title), "rozClaude  (%s%s)", g_provider == 1 ? "OpenRouter: " : "", g_model);
        gfx_text(s, g_title_font, margin + 32, oy + 10, title, t->text);
        {                                            /* 1.1.0: স্তর */
            char lv[80];
            snprintf(lv, sizeof(lv), "%s level%s", LEVEL_NAME[g_level], g_ask_all ? ", asks always" : "");
            ui_label(s, W - 290, oy + 16, lv, g_level == LV_AGENT ? GFX_YELLOW : t->text_dim);
        }
        ui_label(s, W - 100, oy + 16, g_api_key[0] ? "Key: set" : "Key: not set", g_api_key[0] ? GFX_GREEN : GFX_YELLOW);

        ui_label(s, margin, input_y - 18,
                 g_busy ? "Working... (each step shows in the chat)" : "Question - Ctrl+Enter or Ask sends, Enter = new line:",
                 t->text_dim);
        if (g_focus_prompt) { ui_focus_next(u); g_focus_prompt = 0; }
        tb_ret = ui_do_textarea(u, margin, input_y, W - margin * 2 - btn_w - 8, input_h, g_prompt, sizeof(g_prompt));

        ui_list_font(g_font);
        ui_do_list(u, margin, list_y, list_w, list_h, (const char *const *)g_lines, g_nlines, &g_sel, &g_top);
        ui_list_font(NULL);

        if (g_natt) {                                /* 1.1.0: সংযুক্ত ফাইলের চিপ (তালিকার পরে — উইজেট নম্বর স্থির) */
            int ax = margin + 12 + gfx_text_width(NULL, g_busy ? "Working... (each step shows in the chat)" :
                                                  "Question - Ctrl+Enter or Ask sends, Enter = new line:"), ai, gone = -1;
            char al[160];
            for (ai = 0; ai < g_natt; ai++) {
                int bw;
                snprintf(al, sizeof(al), "%.24s  x", g_att[ai].name);
                bw = gfx_text_width(NULL, al) + 16;
                if (ax + bw > W - margin - btn_w - 8 - 70) {
                    snprintf(al, sizeof(al), "+%d more", g_natt - ai);
                    ui_label(s, ax, input_y - 18, al, GFX_GREEN);
                    break;
                }
                if (ui_do_button(u, ax, input_y - 22, bw, 18, al)) gone = ai;
                ax += bw + 4;
            }
            snprintf(al, sizeof(al), "~%luk tok", (unsigned long)(attach_total() / 3000 + 1));
            ui_label(s, W - margin - btn_w - 8 - 64, input_y - 18, al, t->text_dim);
            if (gone >= 0) {
                snprintf(g_status, sizeof(g_status), "Removed %.100s.", g_att[gone].name);
                attach_remove(gone);
                ui_redraw(u);
            }
        }
        if (u->drop && !g_busy) {                    /* 1.1.0: Files থেকে টেনে ছাড়া */
            char **dl = NULL;
            int dn = ui_drop_files(&dl), di, ok = 0;
            for (di = 0; di < dn; di++) if (attach_file(dl[di]) == 0) ok++;
            if (dn > 1 && ok) snprintf(g_status, sizeof(g_status), "Attached %d of %d files.", ok, dn);
            ui_drop_free(dl, dn);
            ui_redraw(u);
        }

        if (ui_do_button(u, W - margin - btn_w, input_y, btn_w, UI_TEXTBOX_H + 4, g_busy ? "..." : "Ask") || tb_ret == 2) {
            if (g_prompt[0] && !g_busy) {
                ask_claude(u, g_prompt);
                if (g_busy) g_prompt[0] = '\0';
                g_focus_prompt = 1;
                ui_redraw(u);
            }
        }
        if (ui_do_button(u, W - margin - btn_w, input_y + UI_TEXTBOX_H + 10, btn_w, 26, "Check logs") && !g_busy) act = M_CHECK;

        ui_statusbar(s, 0, H - 24, W, 24, g_status);
        if (g_tok_in || g_tok_out) {             /* 1.0.2: এই সেশনের টোকেন (cache থেকে পড়া ~১০% দাম) */
            char tk[96];
            unsigned long long all_in = g_tok_in + g_tok_cread + g_tok_cwrite;
            snprintf(tk, sizeof(tk), "tokens: in %llu.%lluk (%llu%% cached), out %llu.%lluk", all_in / 1000,
                     all_in % 1000 / 100, all_in ? g_tok_cread * 100 / all_in : 0ULL, g_tok_out / 1000,
                     g_tok_out % 1000 / 100);
            gfx_fill_rect(s, W - 300, H - 22, 296, 20, t->window_bg);
            ui_label(s, W - 292, H - 19, tk, t->text_dim);
        }

        if (k == GFX_KEY_F1) act = M_HELP;
        if (act == M_ATTACH) {                       /* 1.1.0 */
            char ap[300];
            snprintf(ap, sizeof(ap), "%s", g_work);
            if (ui_filedlg("Attach a text file", ap, sizeof(ap), 0)) attach_file(ap);
            g_focus_prompt = 1;
            ui_redraw(u);
        } else if (act == M_UNDO) {
            char msg[300];
            if (g_busy) snprintf(g_status, sizeof(g_status), "Wait for the work to finish first.");
            else if (undo_last_task(msg, sizeof(msg), 1) <= 0) ui_msgbox("Undo last task", msg, UI_MB_OK | UI_MB_INFO);
            else {
                char q[500];
                snprintf(q, sizeof(q), "%s\n\nPut them back as they were before the task?\n(Files rozClaude made are "
                         "deleted again.\nChanges made by programs it ran cannot be undone.)", msg);
                if (ui_msgbox("Undo last task", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
                    undo_last_task(msg, sizeof(msg), 0);
                    snprintf(g_status, sizeof(g_status), "%s", msg);
                    hist_add(R_INFO, msg);
                    g_dirty = 1;
                }
            }
            ui_redraw(u);
        } else if (act == M_ACTLOG) {
            char lp[300];
            cfg_path(lp, sizeof(lp), "actions.log");
            if (access(lp, F_OK) == 0) open_path_in("notepad", lp);
            else snprintf(g_status, sizeof(g_status), "No actions yet.");
            ui_redraw(u);
        } else if (act == M_LEVEL) {
            static const char *const lab[3] = { "Safe", "Developer", "Agent" };
            int rr = ui_msgbox_ex("rozClaude - permission level",
                                  "What may Claude change?\n\n"
                                  "Safe (default) - only files in ~/rozClaude/work; builds and runs there.\n"
                                  "Developer - files anywhere in /home and /tmp, cp/mv/mkdir/tar, make in any\n"
                                  "   folder there, rozpkg install. Changes are backed up (File > Undo last task).\n"
                                  "Agent - like Developer, and system files too (/bin /etc /boot /usr ...),\n"
                                  "   asking you every single time.\n\n"
                                  "Never, at any level: the NVMe drive, rm -r or many files at once, mkfs/dd or\n"
                                  "writing to /dev, rozinstall, kinstall, reboot/poweroff, kill, secret files.\n"
                                  "Running programs always asks. (Esc = keep the level)",
                                  UI_MB_YESNOCANCEL | UI_MB_QUESTION, lab);
            int nl = rr == UI_YES ? LV_SAFE : rr == UI_NO ? LV_DEV : rr == UI_CANCEL ? LV_AGENT : -1;
            if (nl >= 0 && !g_busy) {
                g_level = nl;
                snprintf(g_status, sizeof(g_status), "Permission level: %s%s", LEVEL_NAME[g_level],
                         save_conf() == 0 ? " (saved)." : " (not saved).");
                {
                    char l[64];
                    snprintf(l, sizeof(l), "level set to %s", LEVEL_NAME[g_level]);
                    act_log(l);
                }
            } else if (g_busy) snprintf(g_status, sizeof(g_status), "Wait for the work to finish first.");
            ui_redraw(u);
        } else if (act == M_STEPS) {
            char tmp[16];
            snprintf(tmp, sizeof(tmp), "%d", g_max_steps);
            if (ui_inputbox("Steps per question", "How many tool steps Claude may take for one question (5-100;\n"
                            "more = bigger tasks, more tokens):", tmp, sizeof(tmp))) {
                int st = atoi(tmp);
                if (st < 5) st = 5;
                if (st > 100) st = 100;
                g_max_steps = st;
                snprintf(g_status, sizeof(g_status), "Steps per question: %d%s", g_max_steps, save_conf() == 0 ? " (saved)." : ".");
            }
            ui_redraw(u);
        } else if (act == M_CHECK) {
            if (!g_busy) ask_claude(u, CHECK_PROMPT);
            ui_redraw(u);
        } else if (act == M_SET_KEY) {
            char tmp[sizeof(g_api_key)];
            tmp[0] = '\0';
            if (ui_passwordbox(g_provider == 1 ? "OpenRouter API key" : "Anthropic API key",
                               g_provider == 1 ? "Paste your OpenRouter key (sk-or-v1-..., from openrouter.ai > Keys):"
                                               : "Paste your API key (from console.anthropic.com):", tmp, sizeof(tmp), 0)) {
                trim_key(tmp);
                if (tmp[0]) {
                    /* 1.0.1: OpenRouter-এর চাবি চিনে নিজেই Provider বদলানো */
                    if (!strncmp(tmp, "sk-or-", 6) && g_provider != 1) {
                        g_provider = 1;
                        if (!strchr(g_model, '/')) snprintf(g_model, sizeof(g_model), "%s", OR_MODEL);
                        save_conf();
                    } else if (!strncmp(tmp, "sk-ant-", 7) && g_provider != 0) {
                        g_provider = 0;
                        if (strchr(g_model, '/')) snprintf(g_model, sizeof(g_model), "%s", DEFAULT_MODEL);
                        save_conf();
                    }
                    snprintf(g_api_key, sizeof(g_api_key), "%s", tmp);
                    if (key_save(g_api_key) == 0) snprintf(g_status, sizeof(g_status), "API key saved (encrypted, ~/.config/rozclaude/key).");
                    else snprintf(g_status, sizeof(g_status), "API key set for now, but it could not be saved.");
                }
            }
            memset(tmp, 0, sizeof(tmp));
            ui_redraw(u);
        } else if (act == M_CLEAR) {
            if (g_busy) snprintf(g_status, sizeof(g_status), "Wait for the work to finish first.");
            else {
                hist_clear();
                msgs_clear();
                g_sel = -1; g_top = 0; g_dirty = 1;
                snprintf(g_status, sizeof(g_status), "New chat.");
            }
            g_focus_prompt = 1;
            ui_redraw(u);
        } else if (act == M_COPY) { copy_last_answer(); ui_redraw(u); }
        else if (act == M_COPY_CHAT) { copy_chat(); ui_redraw(u); }
        else if (act == M_COPY_LINE) { copy_selected_line(); ui_redraw(u); }
        else if (act == M_CODE_COPY || act == M_CODE_SAVE || act == M_CODE_OPEN) {
            code_action(act == M_CODE_COPY ? 0 : act == M_CODE_SAVE ? 1 : 2);
            ui_redraw(u);
        } else if (act == M_NOTEPAD) { open_in_notepad(); ui_redraw(u); }
        else if (act == M_LASTREP) {
            if (g_last_report[0]) open_path_in("notepad", g_last_report);
            else snprintf(g_status, sizeof(g_status), "No report in this session yet - F9 checks the logs.");
            ui_redraw(u);
        } else if (act == M_REPORTS) {
            char d[300];
            const char *home = getenv("HOME");
            snprintf(d, sizeof(d), "%s/Documents/rozClaude/x", home && *home ? home : "/home");
            mkdirs_for(d);
            d[strlen(d) - 2] = '\0';
            open_path_in("files", d);
        } else if (act == M_MODEL) {
            char tmp[sizeof(g_model)];
            snprintf(tmp, sizeof(tmp), "%s", g_model);
            if (ui_inputbox("Claude model", g_provider == 1 ? "OpenRouter: anthropic/claude-haiku-5.5 (cheap), anthropic/claude-sonnet-5.5:"
                                                            : "claude-haiku-5-5 (cheap), claude-sonnet-5-5, claude-opus-5-5:", tmp, sizeof(tmp))) {
                trim_key(tmp);
                if (tmp[0] && !strchr(tmp, '"') && !strchr(tmp, '\\')) {
                    snprintf(g_model, sizeof(g_model), "%s", tmp);
                    snprintf(g_status, sizeof(g_status), save_conf() == 0 ? "Model: %s (saved)." : "Model: %s (not saved).", g_model);
                }
            }
            ui_redraw(u);
        } else if (act == M_PROVIDER) {                  /* 1.0.1 */
            static const char *const lab[3] = { "Anthropic", "OpenRouter", "Cancel" };
            int r = ui_msgbox_ex("rozClaude - provider",
                                 "Where does your API key come from?\n\n"
                                 "Anthropic  - console.anthropic.com (key sk-ant-...)\n"
                                 "OpenRouter - openrouter.ai (key sk-or-v1-...)\n\n"
                                 "After changing it, set the key again: File > Set API Key...",
                                 UI_MB_YESNOCANCEL | UI_MB_QUESTION, lab);
            if (r == UI_YES || r == UI_NO) {
                int np = r == UI_NO;
                if (np != g_provider) {
                    g_provider = np;
                    /* মডেলের নামের ধরন মেলানো: OpenRouter-এ "anthropic/...", Anthropic-এ "/" ছাড়া */
                    if (np == 1 && !strchr(g_model, '/')) snprintf(g_model, sizeof(g_model), "%s", OR_MODEL);
                    if (np == 0 && strchr(g_model, '/')) snprintf(g_model, sizeof(g_model), "%s", DEFAULT_MODEL);
                }
                snprintf(g_status, sizeof(g_status), "Provider: %s, model %s%s", g_provider ? "OpenRouter" : "Anthropic", g_model,
                         save_conf() == 0 ? " (saved)." : " (not saved).");
            }
            ui_redraw(u);
        } else if (act == M_ASKALL) {
            g_ask_all = !g_ask_all;
            save_conf();
            snprintf(g_status, sizeof(g_status), g_ask_all ? "Every command now asks first." :
                     "Read-only commands and kmon run at once; changes still ask.");
            ui_redraw(u);
        } else if (act == M_HELP) {
            const char *av[] = { "help", "rozclaude", NULL };
            ui_launch(av, NULL);
        } else if (act == M_QUIT) {
            u->closing = 1;
        } else if (act == M_ABOUT) {
            ui_msgbox("About rozClaude", "rozClaude " APP_VERSION " for rozOS\n"
                      "Claude (Anthropic API) checks your logs, writes reports, and builds and fixes\n"
                      "programs like an agent (Settings > Permission level).\n"
                      "librozui, librozgfx, rozhttp (TLS 1.3). More: help rozclaude", UI_MB_OK | UI_MB_INFO);
            ui_redraw(u);
        }

        if (u->closing) {
            u->closing = 0;
            if (ui_msgbox("Exit", g_busy ? "Claude is still working. Close rozClaude?" : "Close rozClaude?",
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

/* rozOS — rozAI: নিজের পিসিতে AI-র সাথে কথা, জানালায় (ধাপ ৩৭গ) — Start > Tools > rozAI, `rozaichat`
 *
 * librozai দিয়ে (rozai.h) — ইঞ্জিন rozaid ("llama" প্যাকেজ), মডেল `rozai pull`। এখানে:
 *   - কথোপকথন বুদবুদে, উত্তর আসতে আসতেই দেখা যায় (আলাদা thread — জানালা আটকায় না), বাংলাও
 *   - বাঁয়ে আগের কথোপকথন (~/.local/share/rozai/chats), নতুন / মোছা
 *   - ওপরে মডেলের নাম: ক্লিকে মডেল বাছাই বা নামানো (নামাতে নামাতে অগ্রগতি)
 *   - নিচে লেখার ঘর: Enter = পাঠানো, Shift+Enter = নতুন লাইন; মাইক (whisper প্যাকেজ থাকলে) = বলে লেখা
 * নিয়ম (ধাপ ৩৭গ): কাজের জন্য বোতাম নয়, আইকন (মাউস রাখলে নাম দেখায়)। help rozai
 * ধাপ ৩৮ঘ: ফাইল জোড়া (Ctrl+O বা কাগজ-আইকন) — লেখার ফাইল (কোড, txt, md, csv …) ৪টা পর্যন্ত; পরের প্রশ্নের সাথে
 * ফাইলের লেখা মডেলের কাছে যায় (মডেলের context-এর অর্ধেক পর্যন্ত, বেশি হলে প্রথম অংশ), বুদবুদে শুধু নাম। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozai.h>
#include <rozhome.h>

#define CATALOG    "/usr/share/rozai/models.txt"
#define APP        "rozai"                       /* ধাপ ৪২al: মডেলের ফোল্ডার, rozhome.h */
#define MAXMSG     400
#define MAXCHAT    200
#define INPUT_MAX  8192
#define LH         21                     /* লাইনের উচ্চতা */
#define TOP_H      48
#define SIDE_W     230
#define IN_H       96

struct msg {
    int user;                             /* 1 = আমি, 0 = AI, 2 = ভুলের বার্তা */
    char *text;
    size_t len, cap;
    /* আঁকার cache (লেখা বা চওড়া বদলালে আবার) */
    char *disp;                           /* দেখানোর লেখা (** ছাড়া) */
    size_t wrap_len;
    int wrap_w, nlines, maxw, *ls, *ll;
    unsigned char *lk;                    /* ৩৭ঢ: লাইনের ধরন — LK_* (কোড-বাক্স) */
    char *ctx;                            /* ধাপ ৩৮ঘ: জোড়া ফাইলের লেখা (মডেলের কাছে প্রশ্নের আগে যায়, দেখায় না,
                                           * কথোপকথন ফাইলে রাখা হয় না) */
};
enum { LK_TEXT, LK_FENCE, LK_CODE, LK_END };   /* ৩৭ঢ: লেখা, ```ভাষা (মাথা), কোড, ``` (শেষ) */

static struct msg msgs[MAXMSG];
static int nmsg;
static pthread_mutex_t mu = PTHREAD_MUTEX_INITIALIZER;

enum { JOB_NONE, JOB_CHAT, JOB_INFO, JOB_USE, JOB_TRANSCRIBE };
static volatile int job, job_done, stop_gen, dirty;
static char job_arg[512], job_err[300];
static char model_name[300] = "", status_line[300] = "";
static int engine_ok = -1;                /* -1 অজানা, 0 নেই/ভুল, 1 চলছে, -2 (৩৭ঢ) মডেল বাছাইয়ের অপেক্ষা */
#define ENGINE_CHOOSE (-2)
static char input[INPUT_MAX];

/* ধাপ ৩৮ঘ: জোড়া ফাইল (পরের প্রশ্নের জন্য) */
#define MAXATT 4
static char *att_text[MAXATT], att_name[MAXATT][128];
static size_t att_len[MAXATT];
static int natt, ctx_tokens;              /* ctx_tokens: মডেলের context (rozai_info; ০ = অজানা) */

static char chat_file[512];               /* এখনকার কথোপকথনের ফাইল ("" = এখনো রাখা হয়নি) */
static char *chat_paths[MAXCHAT], *chat_titles[MAXCHAT];
static int nchats;

static pid_t rec_pid, pull_pid;
static char pull_file[300], pull_size[16];
static long pull_total;

static struct { char id[64], file[256], size[16], desc[200]; } cat[32];
static int ncat;

/* ---------- ছোট সাহায্য ---------- */

static const char *home(void)
{
    const char *h = getenv("HOME");
    return h && *h ? h : "/home";
}

static void mkdirs(const char *path)
{
    char p[512];
    size_t i;
    snprintf(p, sizeof(p), "%s", path);
    for (i = 1; p[i]; i++)
        if (p[i] == '/') { p[i] = '\0'; mkdir(p, 0755); p[i] = '/'; }
    mkdir(p, 0755);
}

static void msg_free(struct msg *m)
{
    free(m->text); free(m->disp); free(m->ls); free(m->ll); free(m->lk); free(m->ctx);   /* ৩৮ঘ: ctx */
    memset(m, 0, sizeof(*m));
}

static void msg_append(struct msg *m, const char *s, size_t n)
{
    if (m->len + n + 1 > m->cap) {
        size_t nc = (m->cap ? m->cap * 2 : 256) + n;
        char *np = (char *)realloc(m->text, nc);
        if (!np) return;
        m->text = np;
        m->cap = nc;
    }
    memcpy(m->text + m->len, s, n);
    m->len += n;
    m->text[m->len] = '\0';
}

static int msg_add(int user, const char *s)
{
    if (nmsg >= MAXMSG) {                 /* সবচেয়ে পুরোনোটা বাদ */
        msg_free(&msgs[0]);
        memmove(msgs, msgs + 1, sizeof(msgs[0]) * (MAXMSG - 1));
        memset(&msgs[MAXMSG - 1], 0, sizeof(msgs[0]));
        nmsg--;
    }
    memset(&msgs[nmsg], 0, sizeof(msgs[0]));
    msgs[nmsg].user = user;
    msg_append(&msgs[nmsg], s, strlen(s));
    return nmsg++;
}

static void clear_chat(void)
{
    int i;
    for (i = 0; i < nmsg; i++) msg_free(&msgs[i]);
    nmsg = 0;
    chat_file[0] = '\0';
}

/* ---------- তালিকা আর কথোপকথন রাখা ---------- */

static void load_catalog(void)
{
    FILE *f = fopen(CATALOG, "r");
    char line[2048];
    ncat = 0;
    while (f && ncat < 32 && fgets(line, sizeof(line), f)) {
        char url[1024];
        int pos = 0;
        if (line[0] == '#' || line[0] == '\n') continue;
        if (sscanf(line, "%63s %255s %15s %1023s %n", cat[ncat].id, cat[ncat].file, cat[ncat].size, url, &pos) < 4) continue;
        snprintf(cat[ncat].desc, sizeof(cat[ncat].desc), "%s", line + pos);
        cat[ncat].desc[strcspn(cat[ncat].desc, "\n")] = '\0';
        ncat++;
    }
    if (f) fclose(f);
}

static int downloaded(const char *file)
{
    char p[700];
    return roz_models_find(APP, file, p, sizeof(p)) != NULL;
}

/* ---------- ধাপ ৩৭ঢ: খোলার সময় মডেল লোড নয় — বসানো চ্যাট-মডেলের তালিকা, বাছলে তবেই লোড ---------- */

#define MAXCHOICE 24
static char choice_id[MAXCHOICE][256], choice_label[MAXCHOICE][320];
static int nchoice;

static void conf_model(char *out, size_t size)   /* ~/.config/rozai.conf-এর model= (শেষবার বাছা) */
{
    char p[512], line[600];
    FILE *f;
    out[0] = '\0';
    snprintf(p, sizeof(p), "%s/.config/rozai.conf", home());
    f = fopen(p, "r");
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "model=", 6)) {
            snprintf(out, size, "%s", line + 6);
            out[strcspn(out, "\r\n")] = '\0';
        }
    }
    fclose(f);
    if (out[0] == '/') {                         /* ধাপ ৪২al: নিজের ফোল্ডারের মডেল পুরো পথে লেখা: তালিকার নাম, নইলে ফাইলের নাম */
        const char *b = strrchr(out, '/') + 1;
        int k;
        for (k = 0; k < ncat; k++) if (!strcmp(cat[k].file, b)) { snprintf(out, size, "%s", cat[k].id); return; }
        memmove(out, b, strlen(b) + 1);
    }
}

static int same_model(const char *a, const char *b)   /* "x" আর "x.gguf" একই */
{
    size_t la = strlen(a), lb = strlen(b);
    if (la > 5 && !strcmp(a + la - 5, ".gguf")) la -= 5;
    if (lb > 5 && !strcmp(b + lb - 5, ".gguf")) lb -= 5;
    return la == lb && !strncmp(a, b, la);
}

static void add_choice(const char *id, const char *label, const char *last)
{
    int k, first = last[0] && same_model(id, last);
    if (nchoice >= MAXCHOICE) return;
    if (first) {                                  /* শেষবারেরটা সবার আগে */
        for (k = nchoice; k > 0; k--) {
            memcpy(choice_id[k], choice_id[k - 1], sizeof(choice_id[0]));
            memcpy(choice_label[k], choice_label[k - 1], sizeof(choice_label[0]));
        }
        k = 0;
    } else {
        k = nchoice;
    }
    snprintf(choice_id[k], sizeof(choice_id[k]), "%s", id);
    snprintf(choice_label[k], sizeof(choice_label[k]), "%s%s", label, first ? "   (last used)" : "");
    nchoice++;
}

static void build_choices(void)
{
    char last[256], l[320];
    int k, known, d;
    DIR *dir;
    struct dirent *e;
    nchoice = 0;
    load_catalog();
    conf_model(last, sizeof(last));
    for (k = 0; k < ncat; k++) {
        if (rozai_is_embed_model(cat[k].file) || !downloaded(cat[k].file)) continue;
        snprintf(l, sizeof(l), "%s  -  %s", cat[k].id, cat[k].desc);
        add_choice(cat[k].id, l, last);
    }
    for (d = 0; d < 2; d++) {                     /* তালিকার বাইরের নিজের .gguf: নিজের ফোল্ডার, তারপর সবার */
    dir = roz_models_dir(APP, d) ? opendir(roz_models_dir(APP, d)) : NULL;
    while (dir && (e = readdir(dir))) {
        size_t n = strlen(e->d_name);
        if (n < 6 || strcmp(e->d_name + n - 5, ".gguf") || rozai_is_embed_model(e->d_name)) continue;
        for (known = 0, k = 0; k < ncat; k++) if (!strcmp(cat[k].file, e->d_name)) known = 1;
        for (k = 0; k < nchoice; k++) if (!strcmp(choice_id[k], e->d_name)) known = 1;     /* দুই জায়গাতেই আছে */
        if (!known && downloaded(e->d_name)) add_choice(e->d_name, e->d_name, last);
    }
    if (dir) closedir(dir);
    }
}

/* বাছাইয়ের অবস্থা: ইঞ্জিন চালু না করে — বসানো না থাকলে / মডেল না থাকলে আগের মতো সেই বার্তা */
static void enter_choose(void)
{
    job_err[0] = '\0';
    if (access("/usr/bin/rozaid", X_OK) != 0) {
        engine_ok = 0;
        snprintf(job_err, sizeof(job_err), "the AI engine is not installed - run: rozpkg install llama");
        snprintf(model_name, sizeof(model_name), "AI engine not installed");
        return;
    }
    build_choices();
    if (!nchoice) {
        engine_ok = 0;
        snprintf(job_err, sizeof(job_err), "no model downloaded yet - run: rozai pull gemma3-4b   (rozai models = the list)");
        snprintf(model_name, sizeof(model_name), "no model yet");
        return;
    }
    engine_ok = ENGINE_CHOOSE;
    snprintf(model_name, sizeof(model_name), "Choose a model");
}

static void chats_dir(char *out, size_t size) { snprintf(out, size, "%s/.local/share/rozai/chats", home()); }

static void put_escaped(FILE *f, const char *s)
{
    for (; *s; s++) {
        if (*s == '\n') fputs("\\n", f);
        else if (*s == '\\') fputs("\\\\", f);
        else fputc(*s, f);
    }
}

static void save_chat(void)
{
    char d[512];
    FILE *f;
    int i, any = 0;
    for (i = 0; i < nmsg; i++) if (msgs[i].user == 1) any = 1;
    if (!any) return;
    if (!chat_file[0]) {
        chats_dir(d, sizeof(d));
        mkdirs(d);
        snprintf(chat_file, sizeof(chat_file), "%s/chat-%ld.txt", d, (long)time(NULL));
    }
    f = fopen(chat_file, "w");
    if (!f) return;
    pthread_mutex_lock(&mu);
    for (i = 0; i < nmsg; i++) {
        if (msgs[i].user == 2 || !msgs[i].text) continue;
        fputs(msgs[i].user ? "U\t" : "A\t", f);
        put_escaped(f, msgs[i].text);
        fputc('\n', f);
    }
    pthread_mutex_unlock(&mu);
    fclose(f);
}

static void load_chat(const char *path)
{
    FILE *f = fopen(path, "r");
    static char line[65536];
    if (!f) return;
    clear_chat();
    while (fgets(line, sizeof(line), f)) {
        char *s = line + 2, *o = line + 2;
        if ((line[0] != 'U' && line[0] != 'A') || line[1] != '\t') continue;
        line[strcspn(line, "\n")] = '\0';
        for (; *s; s++) {
            if (*s == '\\' && s[1] == 'n') { *o++ = '\n'; s++; }
            else if (*s == '\\' && s[1] == '\\') { *o++ = '\\'; s++; }
            else *o++ = *s;
        }
        *o = '\0';
        msg_add(line[0] == 'U', line + 2);
    }
    fclose(f);
    snprintf(chat_file, sizeof(chat_file), "%s", path);
}

static void scan_chats(void)
{
    char d[512], p[700], line[256];
    DIR *dir;
    struct dirent *e;
    int i, j;
    for (i = 0; i < nchats; i++) { free(chat_paths[i]); free(chat_titles[i]); }
    nchats = 0;
    chats_dir(d, sizeof(d));
    dir = opendir(d);
    while (dir && nchats < MAXCHAT && (e = readdir(dir))) {
        FILE *f;
        if (strncmp(e->d_name, "chat-", 5)) continue;
        snprintf(p, sizeof(p), "%s/%s", d, e->d_name);
        f = fopen(p, "r");
        if (!f) continue;
        line[0] = '\0';
        while (fgets(line, sizeof(line), f) && strncmp(line, "U\t", 2)) line[0] = '\0';
        fclose(f);
        if (!line[0]) continue;
        line[strcspn(line, "\n")] = '\0';
        {
            char *t = line + 2, *q;
            for (q = t; *q; q++) if (*q == '\\' && q[1] == 'n') { q[0] = ' '; q[1] = ' '; }
            chat_paths[nchats] = strdup(p);
            chat_titles[nchats] = strdup(t);
            nchats++;
        }
    }
    if (dir) closedir(dir);
    for (i = 1; i < nchats; i++)              /* নতুনটা ওপরে (নামে সময়) */
        for (j = i; j > 0 && strcmp(chat_paths[j], chat_paths[j - 1]) > 0; j--) {
            char *a = chat_paths[j], *b = chat_titles[j];
            chat_paths[j] = chat_paths[j - 1]; chat_titles[j] = chat_titles[j - 1];
            chat_paths[j - 1] = a; chat_titles[j - 1] = b;
        }
}

/* ---------- কাজের thread ---------- */

struct gen_ctx { int idx; };

static volatile int ai_thinking;          /* ৩৭ণ: ইঞ্জিন বলেছে মডেল ভাবছে (০ দৈর্ঘ্যের টুকরো) */

static int on_piece(const char *piece, int len, void *ud)
{
    struct gen_ctx *g = (struct gen_ctx *)ud;
    if (len == 0) ai_thinking = 1;
    pthread_mutex_lock(&mu);
    if (g->idx < nmsg) msg_append(&msgs[g->idx], piece, (size_t)len);
    pthread_mutex_unlock(&mu);
    dirty++;
    return stop_gen;
}

static void *worker(void *arg)
{
    int j = job;
    (void)arg;
    job_err[0] = '\0';
    if (j == JOB_INFO) {
        if (rozai_info(model_name, sizeof(model_name), &ctx_tokens) < 0) {   /* ৩৮ঘ: context-ও */
            snprintf(job_err, sizeof(job_err), "%s", rozai_error());
            snprintf(model_name, sizeof(model_name), "%s",
                     strstr(job_err, "not installed") ? "AI engine not installed" :
                     strstr(job_err, "no model") ? "no model yet" : "AI engine not ready");
            engine_ok = 0;
        } else {
            char *bar = strchr(model_name, '|');
            if (bar) { while (bar > model_name && bar[-1] == ' ') bar--; *bar = '\0'; }
            engine_ok = 1;
        }
    } else if (j == JOB_USE) {
        /* ৩৭ঢ: `rozai use`-এর আসল ভুল-বার্তা ধরা (আগে >/dev/null — লোড ব্যর্থ হলেও চুপ, ইঞ্জিনে পুরোনো মডেল থাকত);
         * তারপর সবসময় info — মাথায় যে মডেল সত্যি লোড আছে তার নাম (ইঞ্জিন না চললে এখানেই চালু হয়ে লোড) */
        char cmd[700], line[400], last[400] = "";
        FILE *pf;
        int rc = -1;
        /* ইঞ্জিন চালু (না চললে) `rozai info`-এ — একক-থ্রেডের প্রসেস থেকে fork, জানালার থ্রেড থেকে নয়
         * (QEMU-তে জানালা থেকে চালু করতে একবার ইঞ্জিন ওঠেনি) */
        snprintf(cmd, sizeof(cmd), "/bin/rozai use '%s' 2>&1 && /bin/rozai info 2>&1", job_arg);
        pf = popen(cmd, "r");
        if (pf) {
            while (fgets(line, sizeof(line), pf))
                if (!strncmp(line, "rozai: ", 7)) { snprintf(last, sizeof(last), "%s", line + 7); last[strcspn(last, "\n")] = '\0'; }
            rc = pclose(pf);
        }
        if (rc != 0 || last[0]) snprintf(job_err, sizeof(job_err), "%s", last[0] ? last : "could not switch the model");
        if (rozai_info(model_name, sizeof(model_name), &ctx_tokens) == 0) {   /* ৩৮ঘ: context-ও */
            char *bar = strchr(model_name, '|');
            if (bar) { while (bar > model_name && bar[-1] == ' ') bar--; *bar = '\0'; }
            engine_ok = 1;
        } else {
            if (!job_err[0]) snprintf(job_err, sizeof(job_err), "%s", rozai_error());
            engine_ok = 0;
        }
    } else if (j == JOB_TRANSCRIBE) {
        static char text[4096];
        if (rozai_transcribe(job_arg, text, sizeof(text)) < 0) snprintf(job_err, sizeof(job_err), "%s", rozai_error());
        else if (strlen(input) + strlen(text) + 2 < sizeof(input)) {
            if (input[0]) strcat(input, " ");
            strcat(input, text);
        }
        unlink(job_arg);
    } else if (j == JOB_CHAT) {
        rozai_msg *m;
        struct gen_ctx g;
        int i, n = 0, r;
        pthread_mutex_lock(&mu);
        m = (rozai_msg *)calloc((size_t)nmsg + 1, sizeof(*m));
        if (m)
            for (i = 0; i < nmsg - 1; i++) {      /* শেষেরটা = এখন আসা উত্তরের ঘর */
                if (msgs[i].user == 2 || !msgs[i].text) continue;
                m[n].role = msgs[i].user ? "user" : "assistant";
                if (msgs[i].ctx) {                /* ৩৮ঘ: জোড়া ফাইল আগে, তারপর প্রশ্ন */
                    size_t a = strlen(msgs[i].ctx), b = strlen(msgs[i].text);
                    char *c = (char *)malloc(a + b + 1);
                    if (c) { memcpy(c, msgs[i].ctx, a); memcpy(c + a, msgs[i].text, b + 1); }
                    m[n].content = c ? c : strdup(msgs[i].text);
                } else
                    m[n].content = strdup(msgs[i].text);
                n++;
            }
        g.idx = nmsg - 1;
        pthread_mutex_unlock(&mu);
        if (!m) snprintf(job_err, sizeof(job_err), "out of memory");
        else {
            ai_thinking = 0;
            r = rozai_chat(m, n, NULL, on_piece, &g);
            if (r < 0) snprintf(job_err, sizeof(job_err), "%s", rozai_error());
            else engine_ok = 1;
            for (i = 0; i < n; i++) free((char *)m[i].content);
            free(m);
        }
    }
    job_done = 1;
    dirty++;
    return NULL;
}

static int start_job(int j, const char *arg)
{
    pthread_t t;
    if (job != JOB_NONE) return 0;
    snprintf(job_arg, sizeof(job_arg), "%s", arg ? arg : "");
    job = j;
    job_done = 0;
    stop_gen = 0;
    if (pthread_create(&t, NULL, worker, NULL) != 0) { job = JOB_NONE; return 0; }
    pthread_detach(t);
    return 1;
}

/* কাজ শেষ হলে (UI thread-এ) */
static void finish_job(void)
{
    int j = job;
    job = JOB_NONE;
    if (j == JOB_CHAT) {
        pthread_mutex_lock(&mu);
        if (nmsg && msgs[nmsg - 1].user == 0 && msgs[nmsg - 1].len == 0 && job_err[0]) {
            msg_free(&msgs[nmsg - 1]);
            nmsg--;
        }
        pthread_mutex_unlock(&mu);
        if (job_err[0]) msg_add(2, job_err);
        save_chat();
        scan_chats();
    } else if (j == JOB_INFO && engine_ok == 0) {
        status_line[0] = '\0';                    /* কারণ মাঝখানেই দেখানো (খালি কথোপকথনে) */
        if (nmsg) snprintf(status_line, sizeof(status_line), "%s", job_err);
    } else if (j == JOB_USE && engine_ok == 0) {     /* ৩৭ঢ: লোড হলো না — আবার বাছাই, কারণ নিচে */
        char why[300];
        snprintf(why, sizeof(why), "%s", job_err);
        enter_choose();
        snprintf(status_line, sizeof(status_line), "%s", why);
    } else if (j == JOB_INFO || j == JOB_USE || j == JOB_TRANSCRIBE) {
        if (job_err[0]) snprintf(status_line, sizeof(status_line), "%s", job_err);
        else status_line[0] = '\0';
    }
}

/* ধাপ ৩৮ঘ: কত অক্ষর পর্যন্ত জোড়া যায় — মডেলের context-এর অর্ধেক (~৩ অক্ষর/টোকেন); অজানা হলে ২৪ KB */
static size_t att_limit(void)
{
    size_t lim = ctx_tokens > 0 ? (size_t)ctx_tokens * 3 / 2 : 24 * 1024;
    if (lim < 4096) lim = 4096;
    if (lim > 256 * 1024) lim = 256 * 1024;
    return lim;
}

static size_t att_total(void)
{
    size_t t = 0;
    int i;
    for (i = 0; i < natt; i++) t += att_len[i];
    return t;
}

static void att_remove(int k)
{
    if (k < 0 || k >= natt) return;
    free(att_text[k]);
    memmove(&att_text[k], &att_text[k + 1], sizeof(att_text[0]) * (size_t)(natt - k - 1));
    memmove(&att_name[k], &att_name[k + 1], sizeof(att_name[0]) * (size_t)(natt - k - 1));
    memmove(&att_len[k], &att_len[k + 1], sizeof(att_len[0]) * (size_t)(natt - k - 1));
    natt--;
}

/* ফাইল বাছাই → পড়া (শুধু লেখার ফাইল; NUL থাকলে না) */
static void attach_file(void)
{
    static char path[512];
    FILE *f;
    size_t room, n, i;
    char *buf;
    const char *b;
    long sz;
    if (natt >= MAXATT) { snprintf(status_line, sizeof(status_line), "at most %d files at a time - remove one first", MAXATT); return; }
    if (!path[0]) snprintf(path, sizeof(path), "%s/", home());
    if (!ui_filedlg("Attach a file for rozAI", path, (int)sizeof(path), 0)) return;
    room = att_limit() > att_total() ? att_limit() - att_total() : 0;
    if (room < 256) { snprintf(status_line, sizeof(status_line), "no more room - the model can only read so much at once"); return; }
    f = fopen(path, "rb");
    if (!f) { snprintf(status_line, sizeof(status_line), "cannot open %s: %s", path, strerror(errno)); return; }
    fseek(f, 0, SEEK_END);
    sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    buf = (char *)malloc(room + 1);
    if (!buf) { fclose(f); return; }
    n = fread(buf, 1, room, f);
    fclose(f);
    buf[n] = '\0';
    for (i = 0; i < n; i++)
        if (buf[i] == '\0') {
            free(buf);
            snprintf(status_line, sizeof(status_line), "only text files (code, .txt, .md, .csv ...) - this one looks like a binary file");
            return;
        }
    b = strrchr(path, '/');
    att_text[natt] = buf;
    att_len[natt] = n;
    snprintf(att_name[natt], sizeof(att_name[0]), "%s", b ? b + 1 : path);
    natt++;
    if (sz > (long)n) snprintf(status_line, sizeof(status_line), "%s is big - the model reads only the first %zu KB", b ? b + 1 : path, n / 1024);
    else status_line[0] = '\0';
}

static void send_input(void)
{
    char *s = input;
    size_t n;
    while (*s == ' ' || *s == '\n') s++;
    n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\n')) s[--n] = '\0';
    if (!*s || job != JOB_NONE) return;
    if (engine_ok == ENGINE_CHOOSE) {                /* ৩৭ঢ: আগে মডেল (লেখা থাকে) */
        snprintf(status_line, sizeof(status_line), "choose a model first - click \"Choose a model\" at the top");
        return;
    }
    pthread_mutex_lock(&mu);
    if (natt) {                                      /* ধাপ ৩৮ঘ: জোড়া ফাইল — বুদবুদে নাম, মডেলের কাছে লেখা */
        size_t need = 64, used = 0;
        char *ctx, *lab;
        int i, k;
        for (i = 0; i < natt; i++) need += att_len[i] + strlen(att_name[i]) + 64;
        ctx = (char *)malloc(need);
        lab = (char *)malloc(strlen(s) + (size_t)natt * 160 + 8);
        if (ctx && lab) {
            lab[0] = '\0';
            for (i = 0; i < natt; i++) {
                used += (size_t)snprintf(ctx + used, need - used, "File `%s`:\n```\n%s\n```\n\n", att_name[i], att_text[i]);
                sprintf(lab + strlen(lab), "[attached: %s, %zu KB]\n", att_name[i], (att_len[i] + 1023) / 1024);
            }
            strcat(lab, s);
            k = msg_add(1, lab);
            msgs[k].ctx = ctx;
            ctx = NULL;
        } else
            msg_add(1, s);
        free(ctx);
        free(lab);
        while (natt) att_remove(natt - 1);
    } else
        msg_add(1, s);
    msg_add(0, "");
    pthread_mutex_unlock(&mu);
    input[0] = '\0';
    start_job(JOB_CHAT, NULL);
}

/* ---------- মাইক আর নামানো (আলাদা প্রসেস) ---------- */

static void mic_toggle(void)
{
    if (rec_pid > 0) {                        /* থামানো → লেখায় */
        int st;
        kill(rec_pid, SIGINT);
        waitpid(rec_pid, &st, 0);
        rec_pid = 0;
        start_job(JOB_TRANSCRIBE, "/tmp/rozai-mic.wav");
        snprintf(status_line, sizeof(status_line), "turning speech into text...");
        return;
    }
    if (access("/usr/bin/whisper", X_OK) != 0) {
        snprintf(status_line, sizeof(status_line), "speaking needs the whisper package: rozpkg install whisper");
        return;
    }
    rec_pid = fork();
    if (rec_pid == 0) {
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        execl("/bin/rec", "rec", "-r", "16000", "-c", "1", "/tmp/rozai-mic.wav", (char *)NULL);
        _exit(127);
    }
    if (rec_pid < 0) rec_pid = 0;
    else snprintf(status_line, sizeof(status_line), "listening... click the microphone again when you are done");
}

static long file_size(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long)st.st_size : -1;
}

static long parse_size(const char *s)
{
    double v = atof(s);
    if (strstr(s, "GB")) return (long)(v * 1024 * 1024 * 1024);
    if (strstr(s, "MB")) return (long)(v * 1024 * 1024);
    return 0;
}

static void start_pull(int k)
{
    if (pull_pid > 0) return;
    snprintf(pull_file, sizeof(pull_file), "%s", cat[k].file);
    snprintf(pull_size, sizeof(pull_size), "%s", cat[k].size);
    pull_total = parse_size(cat[k].size);
    pull_pid = fork();
    if (pull_pid == 0) {
        int fd = open("/tmp/rozai-pull.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
        if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); }
        execl("/bin/rozai", "rozai", "pull", cat[k].id, (char *)NULL);
        _exit(127);
    }
    if (pull_pid < 0) pull_pid = 0;
}

/* ---------- লেখা ভাঙা (UTF-8 আর শব্দ মেনে) ---------- */

static int utf8_len(unsigned char c) { return c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4; }

static int width_of_f(gfx_font *f, const char *s, int n)   /* ৩৭ঢ: ফন্ট বেছে (কোডে সমান-চওড়া) */
{
    static char buf[2048];
    if (n >= (int)sizeof(buf)) n = (int)sizeof(buf) - 1;
    memcpy(buf, s, (size_t)n);
    buf[n] = '\0';
    return gfx_text_width(f, buf);
}

static int width_of(const char *s, int n) { return width_of_f(NULL, s, n); }

/* ৩৭ঢ: লাইন ``` দিয়ে শুরু (কোড-বাক্সের সীমা) */
static int is_fence(const char *line) { return line[0] == '`' && line[1] == '`' && line[2] == '`'; }

/* দেখানোর লেখা: **মোটা** চিহ্ন বাদ; ভাঙা UTF-8 আর নিয়ন্ত্রণ-অক্ষর বাদ (tab = ৪ ফাঁকা); শেষে অর্ধেক-আসা অক্ষর
 * (উত্তর আসার মাঝে একটা বাংলা অক্ষরের বাইট দুই টুকরোয় আসতে পারে) পরের টুকরো পর্যন্ত দেখানো নয় */
static char *make_disp(const char *t)
{
    size_t n = strlen(t);
    char *d = (char *)malloc(n * 4 + 1), *o = d;
    if (!d) return NULL;
    int in_code = 0, bol = 1;                     /* ৩৭ঢ: কোড-বাক্সের ভেতরে ** মোছা নয় (char **argv) */
    while (*t) {
        unsigned char c = (unsigned char)*t;
        if (bol && is_fence(t)) in_code = !in_code;
        bol = 0;
        if (!in_code && t[0] == '*' && t[1] == '*') { t += 2; continue; }
        if (c == '\n') { *o++ = *t++; bol = 1; continue; }
        if (c == '\t') { memcpy(o, "    ", 4); o += 4; t++; continue; }
        if (c < 0x20 || c == 0x7F) { t++; continue; }
        if (c < 0x80) { *o++ = *t++; continue; }
        {
            int len = utf8_len(c), k, ok = c >= 0xC2 && c <= 0xF4;
            for (k = 1; ok && k < len; k++) {
                if (!t[k]) { *o = '\0'; return d; }          /* অর্ধেক এসেছে — বাকিটা পরে */
                if (((unsigned char)t[k] & 0xC0) != 0x80) ok = 0;
            }
            if (!ok) { t++; continue; }                        /* ভাঙা বাইট */
            memcpy(o, t, (size_t)len);
            o += len;
            t += len;
        }
    }
    *o = '\0';
    return d;
}

static void wrap_msg(struct msg *m, int w)
{
    int cap = 64, pos = 0, n, kind = LK_TEXT, in_code = 0;   /* ৩৭ঢ: কোড-বাক্স */
    gfx_font *mono = gfx_font_mono();
    const char *t;
    if (m->disp && m->wrap_w == w && m->wrap_len == m->len) return;
    free(m->disp); free(m->ls); free(m->ll); free(m->lk);
    m->disp = make_disp(m->text ? m->text : "");
    m->ls = (int *)malloc(sizeof(int) * (size_t)cap);
    m->ll = (int *)malloc(sizeof(int) * (size_t)cap);
    m->lk = (unsigned char *)malloc((size_t)cap);
    m->nlines = 0;
    m->maxw = 0;
    m->wrap_w = w;
    m->wrap_len = m->len;
    if (!m->disp || !m->ls || !m->ll || !m->lk) return;
    t = m->disp;
    n = (int)strlen(t);
    while (pos <= n) {
        int start = pos, i = pos, last_sp = -1, end = -1, next = -1, wl;
        gfx_font *wf;
        if (start == 0 || t[start - 1] == '\n') {   /* ৩৭ঢ: নতুন লাইন — ``` হলে বাক্সের মাথা/শেষ */
            if (is_fence(t + start)) { kind = in_code ? LK_END : LK_FENCE; in_code = !in_code; }
            else kind = in_code ? LK_CODE : LK_TEXT;
        }
        wf = kind == LK_CODE ? mono : NULL;          /* কোড সমান-চওড়া ফন্টে, বাক্সের ভেতরের ফাঁক বাদে */
        wl = kind == LK_CODE ? w - 24 : w;
        while (i < n && t[i] != '\n') {
            int cl = utf8_len((unsigned char)t[i]);
            if (t[i] == ' ') {
                if (width_of_f(wf, t + start, i - start) > wl) break;
                last_sp = i;
            }
            i += cl;
        }
        if (i < n && t[i] != '\n') {                 /* চওড়া পেরিয়েছে */
            if (last_sp > start) { end = last_sp; next = last_sp + 1; }
            else {                                   /* এক শব্দই লম্বা — অক্ষরে ভাঙা */
                int k = start;
                while (k < i) {
                    int cl = utf8_len((unsigned char)t[k]);
                    if (k > start && width_of_f(wf, t + start, k + cl - start) > wl) break;
                    k += cl;
                }
                end = next = k;
            }
        } else if (width_of_f(wf, t + start, i - start) > wl && last_sp > start) {
            end = last_sp; next = last_sp + 1;      /* শেষ শব্দটা আঁটেনি */
        } else {
            end = i;
            next = i + 1;                            /* '\n' বা শেষ পেরিয়ে */
        }
        if (m->nlines >= cap) {
            cap *= 2;
            m->ls = (int *)realloc(m->ls, sizeof(int) * (size_t)cap);
            m->ll = (int *)realloc(m->ll, sizeof(int) * (size_t)cap);
            m->lk = (unsigned char *)realloc(m->lk, (size_t)cap);
            if (!m->ls || !m->ll || !m->lk) { m->nlines = 0; return; }
        }
        m->ls[m->nlines] = start;
        m->ll[m->nlines] = end - start;
        m->lk[m->nlines] = (unsigned char)kind;
        {
            int lw = kind == LK_CODE ? width_of_f(mono, t + start, end - start) + 24 :
                     kind == LK_TEXT ? width_of(t + start, end - start) : 260;   /* মাথায় ভাষা + কপি আইকন */
            if (lw > w) lw = w;
            if (lw > m->maxw) m->maxw = lw;
        }
        m->nlines++;
        if (next <= pos) next = pos + 1;
        pos = next;
        if (end == n) break;
    }
}

/* ৩৭ঢ: উত্তরের j-তম (০ থেকে) কোড-বাক্স ক্লিপবোর্ডে — আসল লেখা থেকে (tab, ** যেমন ছিল); শেষ না হওয়া বাক্স = শেষ পর্যন্ত */
static int copy_code_block(const char *text, int j)
{
    const char *p = text, *start = NULL;
    int idx = -1, in_code = 0;
    while (p && *p) {
        const char *eol = strchr(p, '\n');
        if (is_fence(p)) {
            if (!in_code) {
                in_code = 1;
                if (++idx == j) start = eol ? eol + 1 : p + strlen(p);
            } else {
                in_code = 0;
                if (idx == j && start) {
                    int n = p > start ? (int)(p - start) - 1 : 0;      /* ``` -এর আগের '\n' বাদ */
                    ui_clip_set(start, n);
                    return 1;
                }
            }
        }
        p = eol ? eol + 1 : NULL;
    }
    if (start) {
        size_t n = strlen(start);
        while (n && start[n - 1] == '\n') n--;
        ui_clip_set(start, (int)n);
        return 1;
    }
    return 0;
}

/* ---------- আঁকা ---------- */

static const char *tip_text;
static int tip_x, tip_y;

static int icon_btn(ui_ctx *u, int x, int y, int sz, int glyph, const char *tip, uint32_t col, int on)
{
    const struct ui_theme *t = ui_theme_get();
    int hov = ui_hover(u, x, y, sz, sz);
    if (on) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->window_bg, t->accent, 30));
    else if (hov) ug_fill_rrect(u->s, x, y, sz, sz, 8, ug_mix(t->window_bg, t->text, 12));
    ug_glyph(u->s, glyph, x + (sz - 20) / 2, y + (sz - 20) / 2, 20, col);
    if (hov && tip) { tip_text = tip; tip_x = x + sz / 2; tip_y = y + sz + 6; }
    return ui_clicked(u, x, y, sz, sz);
}

static void draw_tip(ui_ctx *u)
{
    const struct ui_theme *t = ui_theme_get();
    int w, x;
    if (!tip_text) return;
    w = gfx_text_width(NULL, tip_text) + 16;
    x = tip_x - w / 2;
    if (x + w > u->w - 4) x = u->w - 4 - w;
    if (x < 4) x = 4;
    if (tip_y + 26 > u->h) tip_y -= 60;
    ug_shadow(u->s, x, tip_y, w, 24, 6, 6, 40);
    ug_fill_rrect(u->s, x, tip_y, w, 24, 6, ug_mix(t->window_bg, t->text, 85));
    gfx_text(u->s, NULL, x + 8, tip_y + 4, tip_text, t->window_bg);
}

static void text_fit(gfx_surface *s, int x, int y, int w, const char *str, uint32_t c)
{
    char b[300];
    size_t n;
    snprintf(b, sizeof(b), "%s", str);
    n = strlen(b);
    while (n > 3 && gfx_text_width(NULL, b) > w) {
        do n--; while (n > 0 && ((unsigned char)b[n] & 0xC0) == 0x80);
        b[n] = '\0';
        if (n > 3) memcpy(b + n - 3, "...", 4);
    }
    gfx_text(s, NULL, x, y, b, c);
}

static int scroll, stick = 1, sel_chat = -1, retries;
static time_t retry_at;

static char extra_files[8][256];          /* তালিকার বাইরের নামানো .gguf (নিজের মডেল) */

/* ৩৭ঢ: বাছা মডেল লোড (আগের মতো `rozai use`; ইঞ্জিন না চললে info-তে চালু হয়ে লোড) */
static void choose_model(const char *id)
{
    if (job != JOB_NONE) return;
    snprintf(model_name, sizeof(model_name), "loading %s ...", id);
    engine_ok = -1;
    status_line[0] = '\0';
    start_job(JOB_USE, id);
}

static void model_menu(int x, int y)
{
    struct ui_menuitem it[40];
    char labels[40][160];
    int n = 0, k, id, nextra = 0, d;
    DIR *dir;
    struct dirent *e;
    load_catalog();
    for (k = 0; k < ncat && n < 36; k++) {
        if (rozai_is_embed_model(cat[k].file)) {     /* ধাপ ৩৭ঘ: খোঁজার মডেল — চ্যাটে "Use" নয় */
            if (downloaded(cat[k].file)) {
                snprintf(labels[n], sizeof(labels[n]), "%s - search model (downloaded)", cat[k].id);
                it[n].label = labels[n]; it[n].shortcut = NULL; it[n].id = -(k + 1);
                n++;
                continue;
            }
            snprintf(labels[n], sizeof(labels[n]), "Download %s (%s) - for search by meaning", cat[k].id, cat[k].size);
            it[n].label = labels[n]; it[n].shortcut = NULL;
            it[n].id = pull_pid > 0 ? -(k + 1) : k + 1;
            n++;
            continue;
        }
        if (downloaded(cat[k].file)) snprintf(labels[n], sizeof(labels[n]), "Use %s", cat[k].id);
        else snprintf(labels[n], sizeof(labels[n]), "Download %s (%s)", cat[k].id, cat[k].size);
        it[n].label = labels[n];
        it[n].shortcut = NULL;
        it[n].id = pull_pid > 0 && !downloaded(cat[k].file) ? -(k + 1) : k + 1;
        n++;
    }
    for (d = 0; d < 2; d++) {                     /* ধাপ ৪২al: নিজের ফোল্ডার, তারপর সবার */
    dir = roz_models_dir(APP, d) ? opendir(roz_models_dir(APP, d)) : NULL;
    while (dir && nextra < 8 && (e = readdir(dir))) {
        size_t l = strlen(e->d_name);
        int known = 0;
        if (l < 6 || strcmp(e->d_name + l - 5, ".gguf")) continue;
        for (k = 0; k < ncat; k++) if (!strcmp(cat[k].file, e->d_name)) known = 1;
        for (k = 0; k < nextra; k++) if (!strcmp(extra_files[k], e->d_name)) known = 1;
        if (known || rozai_is_embed_model(e->d_name)) continue;   /* ৩৭ঘ */
        snprintf(extra_files[nextra], sizeof(extra_files[nextra]), "%s", e->d_name);
        snprintf(labels[n], sizeof(labels[n]), "Use %s", e->d_name);
        it[n].label = labels[n]; it[n].shortcut = NULL; it[n].id = 500 + nextra;
        n++;
        nextra++;
    }
    if (dir) closedir(dir);
    }
    it[n].label = "-"; it[n].shortcut = NULL; it[n].id = 0; n++;
    it[n].label = "Stop the engine (free RAM)"; it[n].shortcut = NULL; it[n].id = 1000; n++;
    it[n].label = "Help"; it[n].shortcut = "F1"; it[n].id = 1001; n++;
    id = ui_popup_menu(it, n, x, y);
    if (id >= 1 && id <= ncat) {
        k = id - 1;
        if (rozai_is_embed_model(cat[k].file)) { if (!downloaded(cat[k].file)) start_pull(k); }   /* ৩৭ঘ */
        else if (downloaded(cat[k].file)) choose_model(cat[k].id);
        else start_pull(k);
    } else if (id >= 500 && id < 500 + nextra) {
        choose_model(extra_files[id - 500]);
    } else if (id == 1000) {
        rozai_stop();
        enter_choose();                           /* ৩৭ঢ: আবার বাছাই (বাছলে তবেই লোড) */
        snprintf(status_line, sizeof(status_line), "the AI engine is stopped (RAM freed)");
    } else if (id == 1001) {
        const char *av[] = { "rozhelp", "rozai", NULL };
        ui_launch(av, NULL);
    }
}

static const char *const suggestions[] = {
    "Explain how an operating system kernel works, simply.",
    "Write a C function that reverses a string.",
    "আমাকে বাংলায় একটা ছোট কবিতা লিখে দাও।",
};

int main(int argc, char **argv)
{
    ui_ctx u;
    int i;
    (void)argc; (void)argv;
    signal(SIGPIPE, SIG_IGN);
    if (gfx_init_window("rozAI", 960, 680) < 0) {
        fprintf(stderr, "rozaichat: needs the desktop (use `rozai` in a terminal)\n");
        return 1;
    }
    ui_init(&u);
    u.want_focus = 1;
    load_catalog();
    scan_chats();
    if (rozai_running()) {                       /* ৩৭ঢ: ইঞ্জিন আগে থেকেই চলছে — মডেল RAM-এ আছে, নামটা দেখানো */
        snprintf(model_name, sizeof(model_name), "connecting to the AI engine...");
        start_job(JOB_INFO, NULL);
    } else {
        enter_choose();                           /* নইলে লোড নয় — আগে বাছাই */
    }
    while (ui_run(&u)) {
        const struct ui_theme *t = ui_theme_get();
        gfx_surface *s = u.s;
        int side = u.w >= 700 ? SIDE_W : 0, cx = side, cw = u.w - side;
        int area_y = TOP_H, area_h = u.h - TOP_H - IN_H, bub_max, total = 0, y;
        uint32_t dim = t->text_dim, bg = t->window_bg;
        tip_text = NULL;
        if (job != JOB_NONE && job_done) finish_job();
        if (pull_pid > 0) {                       /* নামানো শেষ? */
            int st;
            if (waitpid(pull_pid, &st, WNOHANG) == pull_pid) {
                pull_pid = 0;
                if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
                    snprintf(status_line, sizeof(status_line), "%s downloaded", pull_file);
                    if (engine_ok != 1 && job == JOB_NONE) enter_choose();   /* ৩৭ঢ: নিজে লোড নয় — তালিকায় আসে */
                } else {
                    snprintf(status_line, sizeof(status_line), "the download failed - see /tmp/rozai-pull.log");
                }
            }
        }
        u.tick_ms = (job != JOB_NONE || pull_pid > 0 || rec_pid > 0) ? 80 : 0;
        if (engine_ok == 0 && job == JOB_NONE && retries < 3 &&
            (strstr(job_err, "while starting") || strstr(job_err, "could not run") || strstr(job_err, "did not start"))) {
            u.tick_ms = 1000;                     /* চালু হতে পারেনি — ১০ সেকেন্ড পরে আবার (৩ বার পর্যন্ত) */
            if (!retry_at) retry_at = time(NULL) + 10;
            if (time(NULL) >= retry_at) {
                retry_at = 0;
                retries++;
                snprintf(model_name, sizeof(model_name), "starting the AI engine...");
                engine_ok = -1;
                start_job(JOB_INFO, NULL);
            }
        }
        if (engine_ok == 0 && job == JOB_NONE && strstr(job_err, "not installed")) {
            u.tick_ms = 1000;                     /* টার্মিনালে বসানো হলো কিনা — হলে নিজে আবার চেষ্টা */
            struct stat st;
            static long last_sz = -1;
            int stable = 0;
            /* rozpkg পুরো বসানো শেষ করলে .ver লেখে — অর্ধেক বসানো অবস্থায় চালালে ইঞ্জিন চালু হয় না (৩৭গ);
             * নিজে কপি করা হলে: পরপর দুই সেকেন্ডে মাপ একই (ঘড়ি/সময়-অঞ্চলের ওপর নির্ভর নয়) */
            if (stat("/usr/bin/rozaid", &st) == 0 && st.st_size > 0) {
                stable = st.st_size == last_sz;
                last_sz = st.st_size;
            } else {
                last_sz = -1;
            }
            if (access("/var/lib/rozpkg/installed/llama.ver", R_OK) == 0 || stable) {
                enter_choose();                   /* ৩৭ঢ: বসানো হলো — বাছাই (নিজে লোড নয়) */
            }
        }

        gfx_clear(s, bg);
        /* --- বাঁয়ের কথোপকথন --- */
        if (side) {
            uint32_t sb = ug_mix(bg, t->text, 5);
            gfx_fill_rect(s, 0, 0, side, u.h, sb);
            gfx_text(s, NULL, 16, 15, "rozAI", t->text);
            if (icon_btn(&u, side - 46, 7, 34, UG_ADD, "New chat (Ctrl+N)", t->text, 0) && job == JOB_NONE) {
                clear_chat();
                sel_chat = -1;
                stick = 1;
            }
            gfx_text(s, NULL, 16, TOP_H + 4, "Chats", dim);
            for (i = 0; i < nchats; i++) {
                int ry = TOP_H + 28 + i * 34, hov;
                if (ry + 34 > u.h) break;
                hov = ui_hover(&u, 6, ry, side - 12, 32);
                if ((chat_file[0] && !strcmp(chat_file, chat_paths[i])) || hov)
                    ug_fill_rrect(s, 6, ry, side - 12, 32, 6, ug_mix(sb, t->text, hov ? 10 : 7));
                text_fit(s, 16, ry + 8, side - (hov ? 62 : 32), chat_titles[i], t->text);
                if (hov && icon_btn(&u, side - 44, ry + 1, 30, UG_DELETE, "Delete this chat", dim, 0)) {
                    if (!strcmp(chat_file, chat_paths[i])) clear_chat();
                    unlink(chat_paths[i]);
                    scan_chats();
                    break;
                }
                if (hov && u.pressed && job == JOB_NONE && !ui_hover(&u, side - 44, ry + 1, 30, 30)) {
                    load_chat(chat_paths[i]);
                    sel_chat = i;
                    stick = 1;
                }
            }
            gfx_fill_rect(s, side - 1, 0, 1, u.h, ug_mix(bg, t->text, 12));
        }

        /* --- ওপরের ফিতা: মডেল --- */
        {
            int mx = cx + 16, mw = gfx_text_width(NULL, model_name) + 56;
            if (mw > cw - 160) mw = cw - 160;
            if (ui_hover(&u, mx - 6, 8, mw, 32))   /* ক্লিকে মেনু (নিজেই বোঝা যায় — tooltip নয়, মেনুর পেছনে আটকে যেত) */
                ug_fill_rrect(s, mx - 6, 8, mw, 32, 8, ug_mix(bg, t->text, 8));
            ug_fill_circle(s, (float)mx + 4, 24.0f, 4.0f,
                           engine_ok == 1 ? GFX_RGB(80, 200, 120) : engine_ok == 0 ? GFX_RGB(230, 90, 80) :
                           engine_ok == ENGINE_CHOOSE ? dim : GFX_RGB(220, 180, 60));
            text_fit(s, mx + 16, 15, mw - 52, model_name, t->text);
            ug_glyph(s, UG_CHEVRON, mx + mw - 30, 14, 16, dim);
            if (ui_clicked(&u, mx - 6, 8, mw, 32)) model_menu(mx - 6, 42);
            if (icon_btn(&u, u.w - 46, 7, 34, UG_HELP, "Help (F1)", dim, 0) || u.key == GFX_KEY_F1) {
                const char *av[] = { "rozhelp", "rozai", NULL };
                ui_launch(av, NULL);
            }
            if (icon_btn(&u, u.w - 84, 7, 34, UG_COPY, "Copy the whole chat", dim, 0) && nmsg) {
                size_t total_len = 1;
                char *all;
                for (i = 0; i < nmsg; i++) total_len += (msgs[i].text ? msgs[i].len : 0) + 16;
                all = (char *)malloc(total_len);
                if (all) {
                    all[0] = '\0';
                    for (i = 0; i < nmsg; i++) {
                        if (msgs[i].user == 2 || !msgs[i].text) continue;
                        strcat(all, msgs[i].user ? "You: " : "AI: ");
                        strcat(all, msgs[i].text);
                        strcat(all, "\n\n");
                    }
                    ui_clip_set(all, (int)strlen(all));
                    free(all);
                    snprintf(status_line, sizeof(status_line), "the chat was copied");
                }
            }
            if (pull_pid > 0) {                    /* নামানোর অগ্রগতি */
                char p[600], b[120];
                long have;
                int pct = 0, bx = u.w - 300, bw = 200;
                snprintf(p, sizeof(p), "%s/%s.part", roz_models_dir(APP, geteuid() == 0), pull_file);
                have = file_size(p);
                if (have > 0 && pull_total > 0) pct = (int)(have / (pull_total / 100 + 1));
                if (pct > 100) pct = 100;
                if (bx > mx + mw + 10) {
                    snprintf(b, sizeof(b), "downloading %d%%", pct);
                    gfx_text(s, NULL, bx, 8, b, dim);
                    ug_fill_rrect(s, bx, 30, bw, 6, 3, ug_mix(bg, t->text, 15));
                    ug_fill_rrect(s, bx, 30, bw * pct / 100 + 1, 6, 3, t->accent);
                }
            }
            gfx_fill_rect(s, cx, TOP_H - 1, cw, 1, ug_mix(bg, t->text, 10));
        }

        /* --- কথোপকথন --- */
        bub_max = cw - 120;
        if (bub_max > 700) bub_max = 700;
        if (bub_max < 200) bub_max = 200;
        pthread_mutex_lock(&mu);
        for (i = 0; i < nmsg; i++) {
            wrap_msg(&msgs[i], bub_max - 28);
            total += (msgs[i].nlines ? msgs[i].nlines : 1) * LH + 24 + 18;
        }
        if (u.wheel && ui_hover(&u, cx, area_y, cw, area_h)) {
            scroll += u.wheel * 60;
            stick = 0;
        }
        if (stick || scroll > total - area_h + 20) { scroll = total - area_h + 20; stick = 1; }
        if (scroll < 0) scroll = 0;
        gfx_set_clip(s, cx, area_y, cw, area_h);
        if (nmsg == 0) {                          /* খালি: শুরু */
            int my = area_y + area_h / 2 - 110;
            gfx_surface *ic = ui_icon_image("rozai", 64);
            if (ic) gfx_blit_alpha(s, cx + cw / 2 - 32, my, ic, 0, 0, -1, -1);
            {
                const char *h1 = engine_ok == 0 ? "The AI engine is not ready" :
                                 engine_ok == ENGINE_CHOOSE ? "Choose a model to start" : "Ask anything";
                gfx_text(s, NULL, cx + (cw - gfx_text_width(NULL, h1)) / 2, my + 78, h1, t->text);
            }
            if (engine_ok == 0) {
                char hint[400];
                int hw;
                snprintf(hint, sizeof(hint), "%s", job_err[0] ? job_err : status_line);
                hw = gfx_text_width(NULL, hint);
                text_fit(s, hw < cw - 80 ? cx + (cw - hw) / 2 : cx + 40, my + 108, cw - 80, hint, dim);
                if (strstr(hint, "rozpkg install llama")) {
                    const char *cap = "Install the engine";
                    if (icon_btn(&u, cx + cw / 2 - 17, my + 140, 34, UG_DOWNLOAD, "Opens a terminal: rozpkg install llama", t->accent, 0)) {
                        const char *av[] = { "rozterm", "-e", "rozpkg update && rozpkg install llama", NULL };
                        ui_launch(av, NULL);
                    }
                    gfx_text(s, NULL, cx + (cw - gfx_text_width(NULL, cap)) / 2, my + 180, cap, t->accent);
                } else if (strstr(hint, "rozai pull")) {
                    int k;
                    for (k = 0; k < ncat && k < 3; k++) {
                        char l[200];
                        int ry = my + 140 + k * 40, w2 = cw - 160;
                        snprintf(l, sizeof(l), "%s  -  %s", cat[k].id, cat[k].desc);
                        if (ui_hover(&u, cx + 80, ry, w2, 34)) ug_fill_rrect(s, cx + 80, ry, w2, 34, 8, ug_mix(bg, t->text, 8));
                        ug_glyph(s, UG_DOWNLOAD, cx + 90, ry + 7, 20, t->accent);
                        text_fit(s, cx + 122, ry + 9, w2 - 52, l, t->text);
                        if (ui_clicked(&u, cx + 80, ry, w2, 34)) start_pull(k);
                    }
                    gfx_text(s, NULL, cx + 80, my + 270, "Click one to download it (about 5-30 minutes).", dim);
                }
            } else if (engine_ok == ENGINE_CHOOSE) {    /* ৩৭ঢ: বসানো মডেল — ক্লিকে লোড */
                int k, w2 = cw - 160 > 600 ? 600 : cw - 160, rx = cx + (cw - w2) / 2;
                for (k = 0; k < nchoice; k++) {
                    int ry = my + 110 + k * 40;
                    if (ry + 34 > area_y + area_h) break;
                    if (ui_hover(&u, rx, ry, w2, 34)) ug_fill_rrect(s, rx, ry, w2, 34, 8, ug_mix(bg, t->text, 8));
                    ug_glyph(s, UG_PLAY, rx + 10, ry + 7, 20, t->accent);
                    text_fit(s, rx + 42, ry + 9, w2 - 52, choice_label[k], t->text);
                    if (ui_clicked(&u, rx, ry, w2, 34) && job == JOB_NONE) {
                        pthread_mutex_unlock(&mu);
                        choose_model(choice_id[k]);
                        pthread_mutex_lock(&mu);
                    }
                }
            } else {
                int k;
                for (k = 0; k < 3; k++) {             /* প্রস্তাব (বিষয়বস্তু — বোতাম নয়) */
                    int ry = my + 110 + k * 42, w2 = cw - 200 > 560 ? 560 : cw - 200, rx = cx + (cw - w2) / 2;
                    int hov = ui_hover(&u, rx, ry, w2, 34);
                    ug_stroke_rrect(s, rx, ry, w2, 34, 10, ug_mix(bg, t->text, hov ? 30 : 15));
                    text_fit(s, rx + 14, ry + 9, w2 - 28, suggestions[k], hov ? t->text : dim);
                    if (ui_clicked(&u, rx, ry, w2, 34) && job == JOB_NONE) {
                        snprintf(input, sizeof(input), "%s", suggestions[k]);
                        pthread_mutex_unlock(&mu);
                        send_input();
                        pthread_mutex_lock(&mu);
                    }
                }
            }
        }
        y = area_y + 12 - scroll;
        for (i = 0; i < nmsg; i++) {
            struct msg *m = &msgs[i];
            int nl = m->nlines ? m->nlines : 1, bh = nl * LH + 24, bw = m->maxw + 28, bx, k;
            uint32_t fill, fg;
            if (bw < 60) bw = 60;
            if (m->user == 1) { bx = cx + cw - 24 - bw; fill = t->accent; fg = GFX_RGB(255, 255, 255); }
            else if (m->user == 2) { bx = cx + 24; fill = ug_mix(bg, GFX_RGB(220, 60, 50), 15); fg = GFX_RGB(220, 70, 60); }
            else { bx = cx + 24; fill = ug_mix(bg, t->text, 7); fg = t->text; }
            if (y + bh >= area_y && y <= area_y + area_h) {
                ug_fill_rrect(s, bx, y, bw, bh, 14, fill);
                if (m->user == 0 && m->len == 0) {                    /* উত্তরের অপেক্ষা: তিন বিন্দু */
                    int ph = (int)((u.now / 300) % 3);
                    for (k = 0; k < 3; k++)
                        ug_fill_circle(s, (float)(bx + 18 + k * 12), (float)(y + bh / 2), 3.5f, k == ph ? fg : ug_mix(fill, fg, 40));
                    if (ai_thinking && i == nmsg - 1)                 /* ৩৭ণ: ভাবনা দেখানো নয় — শুধু এটুকু */
                        gfx_text(s, NULL, bx + bw + 10, y + bh / 2 - 8, "thinking...", t->text_dim);
                } else if (m->disp) {
                    gfx_set_clip(s, bx + 4, y > area_y ? y : area_y, bw - 8,
                                 (y + bh < area_y + area_h ? y + bh : area_y + area_h) - (y > area_y ? y : area_y));
                    int blk = 0;                                       /* ৩৭ঢ: কোড-বাক্সের ক্রম */
                    uint32_t cbg = ug_mix(fill, GFX_RGB(0, 0, 0), 28);
                    for (k = 0; k < m->nlines; k++) {
                        char line[2048];
                        int ln = m->ll[k] < (int)sizeof(line) - 1 ? m->ll[k] : (int)sizeof(line) - 1;
                        int lk = m->lk ? m->lk[k] : LK_TEXT, ly = y + 10 + k * LH;
                        memcpy(line, m->disp + m->ls[k], (size_t)ln);
                        line[ln] = '\0';
                        if (lk == LK_FENCE) {                          /* বাক্সের মাথা: ভাষা + কপি আইকন */
                            char lang[40];
                            const char *q = line + 3;
                            int li = 0;
                            while (*q == ' ') q++;
                            while (*q && *q != ' ' && li < (int)sizeof(lang) - 1) lang[li++] = *q++;
                            lang[li] = '\0';
                            ug_fill_rrect(s, bx + 8, ly, bw - 16, LH, 6, cbg);
                            gfx_fill_rect(s, bx + 8, ly + LH / 2, bw - 16, LH - LH / 2, cbg);
                            gfx_text(s, NULL, bx + 18, ly + 2, lang[0] ? lang : "code", ug_mix(cbg, fg, 60));
                            if (icon_btn(&u, bx + bw - 38, ly - 1, 24, UG_COPY, "Copy the code", ug_mix(cbg, fg, 80), 0) &&
                                copy_code_block(m->text, blk))
                                snprintf(status_line, sizeof(status_line), "the code was copied");
                            blk++;
                        } else if (lk == LK_CODE) {                    /* কোড: সমান-চওড়া ফন্ট, গাঢ় পটভূমি */
                            gfx_fill_rect(s, bx + 8, ly, bw - 16, LH, cbg);
                            gfx_text(s, gfx_font_mono(), bx + 20, ly + 1, line, fg);
                        } else if (lk == LK_END) {                     /* বাক্সের নিচ (গোল কোণ) */
                            gfx_fill_rect(s, bx + 8, ly, bw - 16, LH / 2 - 6, cbg);
                            ug_fill_rrect(s, bx + 8, ly, bw - 16, LH / 2, 6, cbg);
                        } else {
                            gfx_text(s, NULL, bx + 14, y + 12 + k * LH, line, fg);
                        }
                    }
                    gfx_set_clip(s, cx, area_y, cw, area_h);           /* লেখা বুদবুদের বাইরে নয় */
                }
                if (m->user == 0 && m->len && ui_hover(&u, bx, y, bw + 40, bh + 18) &&
                    !(job == JOB_CHAT && i == nmsg - 1)) {
                    if (icon_btn(&u, bx, y + bh + 2, 26, UG_COPY, "Copy this answer", t->text_dim, 0)) {
                        ui_clip_set(m->text, (int)m->len);
                        snprintf(status_line, sizeof(status_line), "copied");
                    }
                }
            }
            y += bh + 18;
        }
        gfx_reset_clip(s);
        pthread_mutex_unlock(&mu);
        if (total > area_h) {
            int sc = scroll;
            if (ui_do_vscroll(&u, u.w - 10, area_y, 8, area_h, &sc, total, area_h)) { scroll = sc; stick = 0; }
        }

        /* --- নিচে লেখার ঘর --- */
        {
            int iy = u.h - IN_H + 12, ix = cx + 20, iw = cw - 40, ih = IN_H - 24, r;
            int busy = job == JOB_CHAT;
            ug_fill_rrect(s, ix, iy, iw, ih, 14, ug_mix(bg, t->text, 6));
            ug_stroke_rrect(s, ix, iy, iw, ih, 14, ug_mix(bg, t->text, 18));
            if (u.key == '\n' && !(u.mods & GFX_MOD_SHIFT)) {   /* Enter = পাঠানো */
                u.key = 0;
                send_input();
            }
            if (u.key == 'o' - 'a' + 1) {                     /* ধাপ ৩৮ঘ: Ctrl+O = ফাইল জোড়া */
                u.key = 0;
                attach_file();
            }
            if ((u.key == 'n' - 'a' + 1) && job == JOB_NONE) {  /* Ctrl+N */
                u.key = 0;
                clear_chat();
                stick = 1;
            }
            if (u.key == GFX_KEY_ESC && busy) { u.key = 0; stop_gen = 1; }
            r = ui_do_textarea(&u, ix + 10, iy + 8, iw - 152, ih - 16, input, sizeof(input));   /* ৩৮ঘ: -110 → -152 (জোড়ার আইকন) */
            if (r == 2) send_input();
            if (!input[0] && !busy)
                gfx_text(s, NULL, ix + 16, iy + 14, rec_pid > 0 ? "Listening..." : "Message rozAI   (Enter = send, Shift+Enter = new line)", dim);
            if (icon_btn(&u, ix + iw - 132, iy + (ih - 36) / 2, 36, UG_FILE_TEXT,   /* ধাপ ৩৮ঘ */
                         "Attach a text file (Ctrl+O) - rozAI reads it with your next message", natt ? t->accent : dim, natt > 0))
                attach_file();
            if (icon_btn(&u, ix + iw - 90, iy + (ih - 36) / 2, 36, UG_MIC,
                         rec_pid > 0 ? "Stop and turn into text" : "Speak (whisper package)", rec_pid > 0 ? GFX_RGB(230, 80, 70) : dim, rec_pid > 0))
                mic_toggle();
            if (busy) {
                if (icon_btn(&u, ix + iw - 48, iy + (ih - 36) / 2, 36, UG_XMARK, "Stop the answer (Esc)", t->text, 1)) stop_gen = 1;
            } else if (icon_btn(&u, ix + iw - 48, iy + (ih - 36) / 2, 36, UG_PLAY, "Send (Enter)",
                                input[0] ? t->accent : dim, 0)) {
                send_input();
            }
            {                                        /* ধাপ ৩৮ঘ: জোড়া ফাইলের চিপ (× = বাদ) */
                int i, cxp = ix + 6, cy = iy - 30;
                for (i = 0; i < natt; i++) {
                    char lab[160];
                    int w;
                    snprintf(lab, sizeof(lab), "%s  %zu KB", att_name[i], (att_len[i] + 1023) / 1024);
                    w = gfx_text_width(NULL, lab) + 56;
                    if (cxp + w > ix + iw) break;
                    ug_fill_rrect(s, cxp, cy, w, 26, 13, ug_mix(bg, t->accent, 22));
                    ug_glyph(s, UG_FILE_TEXT, cxp + 8, cy + 5, 16, t->text);
                    gfx_text(s, NULL, cxp + 28, cy + 5, lab, t->text);
                    if (icon_btn(&u, cxp + w - 24, cy + 3, 20, UG_XMARK, "Remove this file", dim, 0)) { att_remove(i); break; }
                    cxp += w + 6;
                }
            }
            if (status_line[0]) text_fit(s, ix + 8, iy - (natt ? 52 : 22), iw - 16, status_line, dim);   /* ৩৮ঘ: চিপ থাকলে ওপরে */
        }
        draw_tip(&u);
        if (u.closing) break;
    }
    if (rec_pid > 0) { kill(rec_pid, SIGINT); waitpid(rec_pid, NULL, 0); }
    stop_gen = 1;
    if (nmsg) save_chat();
    gfx_quit();
    return 0;
}

/* rozOS — librozai (ধাপ ৩৭খ): rozaid (llama.cpp-র ইঞ্জিন, প্যাকেজ "llama")-এর সাথে কথা — rozai.h দেখুন
 *
 * পথ: Unix socket ROZAI_SOCKET। প্রতিটা অনুরোধ একটা সংযোগে:
 *   অনুরোধ:  "CMD a b c LEN\n" তারপর LEN বাইট
 *     CHAT max_tokens temp×1000 seed LEN   শরীর = role\0content\0 পরপর
 *     EMBED 0 0 0 LEN                       শরীর = লেখা
 *     INFO 0 0 0 0 · LOAD 0 0 0 LEN (পথ/নাম) · QUIT 0 0 0 0
 *   উত্তর (লাইন, কিছু লাইনের পরে বাইট):
 *     "T LEN\n"+বাইট   উত্তরের টুকরো          "V DIM\n"+DIM×float   embedding
 *     "I N_CTX NAME\n"  তথ্য                   "D NTOK MS\n"         শেষ
 *     "S think\n"       ৩৭ণ: মডেল ভাবছে (ভাবনা পাঠানো হয় না) — on_piece("", 0)-এ জানানো
 *     "X বার্তা\n"       ভুল
 * সংযোগ বন্ধ করলে ইঞ্জিন উত্তর বানানো থামায় (কারও জন্য অপেক্ষা না করে)। প্রোটোকল ports/llama/rozaid.cpp-তেও। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include "rozai.h"

#define ROZAID_BIN "/usr/bin/rozaid"

static char err_buf[256];

static int fail(const char *fmt, const char *arg)
{
    snprintf(err_buf, sizeof(err_buf), fmt, arg ? arg : "");
    return -1;
}

const char *rozai_error(void) { return err_buf; }

static int try_connect(void)
{
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strncpy(a.sun_path, ROZAI_SOCKET, sizeof(a.sun_path) - 1);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void sleep_ms(long ms)
{
    struct timespec t;
    t.tv_sec = ms / 1000;
    t.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&t, NULL);
}

/* ইঞ্জিনে সংযোগ; না চললে চালু করে (start = 0 হলে নয়)
 * ৩৭গ: একবারই fork (আগে দুবার) — চালু হতে গিয়েই ইঞ্জিন বন্ধ হলে (ফাইল অর্ধেক বসানো, ভাঙা মডেল …) সাথে সাথে
 * জানা যায়, ৬০ সেকেন্ড অপেক্ষা নয়। ইঞ্জিন পরে বন্ধ হলে zombie থাকে না: পরের ডাকে তুলে নেওয়া হয়। */
static pid_t engine_pid;

static int ai_connect(int start)
{
    int fd, i;
    pid_t p;
    if (engine_pid > 0 && waitpid(engine_pid, NULL, WNOHANG) == engine_pid) engine_pid = 0;
    fd = try_connect();
    if (fd >= 0 || !start) {
        if (fd < 0) fail("the AI engine is not running", NULL);
        return fd;
    }
    if (access(ROZAID_BIN, X_OK) != 0)
        return fail("the AI engine is not installed - run: rozpkg install llama", NULL);
    p = fork();
    if (p < 0) return fail("cannot start the AI engine (fork)", NULL);
    if (p == 0) {                                /* ইঞ্জিন — নিজের session-এ, টার্মিনাল থেকে আলাদা */
        setsid();
        {
            int nul = open("/dev/null", O_RDWR);
            if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); if (nul > 2) close(nul); }
        }
        for (i = 3; i < 256; i++) close(i);      /* প্রোগ্রামের খোলা ফাইল (জানালার সংযোগ …) ইঞ্জিনে নয় */
        execl(ROZAID_BIN, "rozaid", (char *)NULL);
        _exit(127);
    }
    engine_pid = p;
    for (i = 0; i < 300; i++) {                  /* ইঞ্জিন প্রথমে socket খোলে, তারপর মডেল লোড — ৬০ সেকেন্ড */
        int st;
        sleep_ms(200);
        if ((fd = try_connect()) >= 0) return fd;
        if (waitpid(p, &st, WNOHANG) == p) {     /* চালু হতে গিয়েই বন্ধ */
            engine_pid = 0;
            if ((fd = try_connect()) >= 0) return fd;   /* আরেকটা ইঞ্জিন আগেই চলছিল */
            if (WIFEXITED(st) && WEXITSTATUS(st) == 127)
                return fail("the AI engine could not run - reinstall: rozpkg install llama", NULL);
            return fail("the AI engine stopped while starting (see /tmp/rozaid.log)", NULL);
        }
    }
    return fail("the AI engine did not start (see /tmp/rozaid.log)", NULL);
}

static int write_all(int fd, const void *buf, size_t n)
{
    const char *p = (const char *)buf;
    while (n) {
        ssize_t w = write(fd, p, n);
        if (w < 0 && errno == EINTR) continue;
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int read_all(int fd, void *buf, size_t n)
{
    char *p = (char *)buf;
    while (n) {
        ssize_t r = read(fd, p, n);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

static int read_line(int fd, char *line, size_t size)
{
    size_t n = 0;
    for (;;) {
        char c;
        ssize_t r = read(fd, &c, 1);
        if (r < 0 && errno == EINTR) continue;
        if (r <= 0) return -1;
        if (c == '\n') break;
        if (n + 1 < size) line[n++] = c;
    }
    line[n] = '\0';
    return (int)n;
}

static int send_req(int fd, const char *cmd, long a, long b, long c, const void *body, size_t len)
{
    char head[128];
    int h = snprintf(head, sizeof(head), "%s %ld %ld %ld %lu\n", cmd, a, b, c, (unsigned long)len);
    if (write_all(fd, head, (size_t)h) < 0 || (len && write_all(fd, body, len) < 0))
        return fail("lost the connection to the AI engine", NULL);
    return 0;
}

/* "X ..." লাইন হলে ভুল বসায় */
static int is_error(const char *line)
{
    if (line[0] == 'X' && line[1] == ' ') {
        fail("%s", line + 2);
        return 1;
    }
    return 0;
}

int rozai_chat(const rozai_msg *msgs, int n, const rozai_opts *opts, rozai_piece_fn on_piece, void *ud)
{
    size_t len = 0, off = 0;
    char *body, line[512], *piece = NULL;
    int fd, i, ntok = -1, stop = 0, max_tokens = 512;
    long temp = 700;
    unsigned seed = 0;
    err_buf[0] = '\0';
    signal(SIGPIPE, SIG_IGN);
    if (!msgs || n <= 0) return fail("no messages", NULL);
    if (opts) {
        if (opts->max_tokens > 0) max_tokens = opts->max_tokens;
        if (opts->temperature >= 0) temp = (long)(opts->temperature * 1000.0f + 0.5f);
        seed = opts->seed;
    }
    for (i = 0; i < n; i++)
        len += strlen(msgs[i].role ? msgs[i].role : "user") + strlen(msgs[i].content ? msgs[i].content : "") + 2;
    body = (char *)malloc(len ? len : 1);
    if (!body) return fail("out of memory", NULL);
    for (i = 0; i < n; i++) {
        const char *r = msgs[i].role ? msgs[i].role : "user", *c = msgs[i].content ? msgs[i].content : "";
        size_t rl = strlen(r) + 1, cl = strlen(c) + 1;
        memcpy(body + off, r, rl); off += rl;
        memcpy(body + off, c, cl); off += cl;
    }
    fd = ai_connect(1);
    if (fd < 0) { free(body); return -1; }
    if (send_req(fd, "CHAT", max_tokens, temp, (long)seed, body, len) < 0) { free(body); close(fd); return -1; }
    free(body);
    while (read_line(fd, line, sizeof(line)) >= 0) {
        if (line[0] == 'T' && line[1] == ' ') {
            int pl = atoi(line + 2);
            if (pl < 0 || pl > 65536) break;
            piece = (char *)realloc(piece, (size_t)pl + 1);
            if (!piece || read_all(fd, piece, (size_t)pl) < 0) break;
            piece[pl] = '\0';
            if (!stop && on_piece && on_piece(piece, pl, ud)) {
                stop = 1;                        /* সংযোগ বন্ধ করলে ইঞ্জিন থামে */
                ntok = 0;
                break;
            }
        } else if (line[0] == 'S' && line[1] == ' ') {     /* ৩৭ণ: ভাবছে — ০ দৈর্ঘ্যের টুকরো */
            if (!stop && on_piece && on_piece("", 0, ud)) { stop = 1; ntok = 0; break; }
        } else if (line[0] == 'D' && line[1] == ' ') {
            ntok = atoi(line + 2);
            break;
        } else if (is_error(line)) {
            break;
        }
    }
    if (ntok < 0 && !err_buf[0]) fail("lost the connection to the AI engine", NULL);
    free(piece);
    close(fd);
    return ntok;
}

struct ask_buf { char *p; size_t n, cap; };

static int ask_piece(const char *piece, int len, void *ud)
{
    struct ask_buf *b = (struct ask_buf *)ud;
    if (b->n + (size_t)len + 1 > b->cap) {
        size_t nc = (b->cap ? b->cap * 2 : 1024) + (size_t)len;
        char *np = (char *)realloc(b->p, nc);
        if (!np) return 1;
        b->p = np;
        b->cap = nc;
    }
    memcpy(b->p + b->n, piece, (size_t)len);
    b->n += (size_t)len;
    b->p[b->n] = '\0';
    return 0;
}

char *rozai_ask(const char *prompt)
{
    rozai_msg m;
    struct ask_buf b = { NULL, 0, 0 };
    err_buf[0] = '\0';
    m.role = "user";
    m.content = prompt ? prompt : "";
    if (rozai_chat(&m, 1, NULL, ask_piece, &b) < 0) {
        free(b.p);
        return NULL;
    }
    if (!b.p) b.p = strdup("");
    return b.p;
}

int rozai_embed(const char *text, float *out, int max)
{
    return rozai_embed_ex(text, 0, out, max);
}

/* ধাপ ৩৭ঘ: a = flags (পুরোনো ইঞ্জিন a দেখে না — তখন আগের মতো) */
int rozai_embed_ex(const char *text, int flags, float *out, int max)
{
    char line[256];
    int fd, dim = -1;
    err_buf[0] = '\0';
    signal(SIGPIPE, SIG_IGN);
    if (!text) text = "";
    fd = ai_connect(1);
    if (fd < 0) return -1;
    if (send_req(fd, "EMBED", flags & ROZAI_EMBED_SEARCH, 0, 0, text, strlen(text)) < 0) { close(fd); return -1; }
    while (read_line(fd, line, sizeof(line)) >= 0) {
        if (line[0] == 'V' && line[1] == ' ') {
            int d = atoi(line + 2), i;
            if (d <= 0 || d > 65536) break;
            for (i = 0; i < d; i++) {
                float v;
                if (read_all(fd, &v, sizeof(v)) < 0) { d = -1; break; }
                if (out && i < max) out[i] = v;
            }
            dim = d;
        } else if (line[0] == 'D' && line[1] == ' ') {
            break;
        } else if (is_error(line)) {
            dim = -1;
            break;
        }
    }
    if (dim < 0 && !err_buf[0]) fail("lost the connection to the AI engine", NULL);
    close(fd);
    return dim;
}

int rozai_info(char *model, size_t model_size, int *n_ctx)
{
    char line[600];
    int fd, ok = -1;
    err_buf[0] = '\0';
    signal(SIGPIPE, SIG_IGN);
    fd = ai_connect(1);
    if (fd < 0) return -1;
    if (send_req(fd, "INFO", 0, 0, 0, NULL, 0) < 0) { close(fd); return -1; }
    while (read_line(fd, line, sizeof(line)) >= 0) {
        if (line[0] == 'I' && line[1] == ' ') {
            char *sp = strchr(line + 2, ' ');
            if (n_ctx) *n_ctx = atoi(line + 2);
            if (model && model_size) snprintf(model, model_size, "%s", sp ? sp + 1 : "");
            ok = 0;
        } else if (line[0] == 'D' && line[1] == ' ') {
            break;
        } else if (is_error(line)) {
            ok = -1;
            break;
        }
    }
    if (ok < 0 && !err_buf[0]) fail("lost the connection to the AI engine", NULL);
    close(fd);
    return ok;
}

int rozai_load(const char *model)
{
    char line[512];
    int fd, ok = -1;
    err_buf[0] = '\0';
    signal(SIGPIPE, SIG_IGN);
    if (!model || !*model) return fail("no model given", NULL);
    fd = ai_connect(1);
    if (fd < 0) return -1;
    if (send_req(fd, "LOAD", 0, 0, 0, model, strlen(model)) < 0) { close(fd); return -1; }
    while (read_line(fd, line, sizeof(line)) >= 0) {
        if (line[0] == 'D' && line[1] == ' ') { ok = 0; break; }
        if (is_error(line)) break;
    }
    if (ok < 0 && !err_buf[0]) fail("lost the connection to the AI engine", NULL);
    close(fd);
    return ok;
}

/* ৩৭ঢ: ইঞ্জিন চলছে কিনা — সংযোগ করে দেখা (চালু করে না)। rozOS-এর Unix socket ফাইলসিস্টেমে ফাইল বানায় না,
 * তাই access("/tmp/.rozai") সবসময় "নেই" বলত — `rozai use` তখন চলমান ইঞ্জিনে নতুন মডেল লোডই করাত না */
int rozai_running(void)
{
    int fd = try_connect();
    if (fd < 0) return 0;
    close(fd);
    return 1;
}

int rozai_stop(void)
{
    int fd;
    err_buf[0] = '\0';
    signal(SIGPIPE, SIG_IGN);
    fd = ai_connect(0);
    if (fd < 0) return 0;                        /* চলছিলই না */
    send_req(fd, "QUIT", 0, 0, 0, NULL, 0);
    close(fd);
    return 0;
}

int rozai_transcribe(const char *wav_path, char *out, size_t out_size)
{
    char cmd[1200];
    FILE *f;
    size_t n = 0;
    const char *p;
    err_buf[0] = '\0';
    if (!out || !out_size) return fail("no output buffer", NULL);
    out[0] = '\0';
    if (!wav_path || access(wav_path, R_OK) != 0) return fail("cannot read %s", wav_path);
    if (access("/usr/bin/whisper", X_OK) != 0)
        return fail("speech to text needs the whisper package - run: rozpkg install whisper", NULL);
    for (p = wav_path; *p; p++)                  /* শেলে পাঠানো: ' থাকলে নয় */
        if (*p == '\'') return fail("file name with a quote is not supported", NULL);
    snprintf(cmd, sizeof(cmd), "/usr/bin/whisper --plain '%s' 2>/dev/null", wav_path);
    f = popen(cmd, "r");
    if (!f) return fail("cannot run whisper", NULL);
    while (n + 1 < out_size) {
        size_t r = fread(out + n, 1, out_size - 1 - n, f);
        if (r == 0) break;
        n += r;
    }
    out[n] = '\0';
    if (pclose(f) != 0 && n == 0) return fail("whisper could not read %s", wav_path);
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = '\0';
    return 0;
}

/* ধাপ ৩৭ঙ: rozocr চালিয়ে (rozai_transcribe-এর মতো) */
int rozai_ocr(const char *path, char *out, size_t out_size)
{
    char cmd[1200];
    FILE *f;
    size_t n = 0;
    const char *p;
    err_buf[0] = '\0';
    if (!out || !out_size) return fail("no output buffer", NULL);
    out[0] = '\0';
    if (!path || access(path, R_OK) != 0) return fail("cannot read %s", path);
    if (access("/usr/bin/rozocr", X_OK) != 0)
        return fail("reading text in pictures needs the rozocr package - run: rozpkg install rozocr", NULL);
    for (p = path; *p; p++)                      /* শেলে পাঠানো: ' থাকলে নয় */
        if (*p == '\'') return fail("file name with a quote is not supported", NULL);
    snprintf(cmd, sizeof(cmd), "/usr/bin/rozocr -q '%s' 2>/dev/null", path);
    f = popen(cmd, "r");
    if (!f) return fail("cannot run rozocr", NULL);
    while (n + 1 < out_size) {
        size_t r = fread(out + n, 1, out_size - 1 - n, f);
        if (r == 0) break;
        n += r;
    }
    out[n] = '\0';
    if (pclose(f) != 0 && n == 0) return fail("rozocr could not read %s", path);
    while (n && (out[n - 1] == '\n' || out[n - 1] == ' ')) out[--n] = '\0';
    return 0;
}

/* ধাপ ৩৭ঘ */
int rozai_is_embed_model(const char *file)
{
    const char *b, *p;
    if (!file) return 0;
    b = strrchr(file, '/');
    b = b ? b + 1 : file;
    for (p = b; *p; p++)
        if ((p[0] | 32) == 'e' && (p[1] | 32) == 'm' && (p[2] | 32) == 'b' && (p[3] | 32) == 'e' && (p[4] | 32) == 'd') return 1;
    return 0;
}

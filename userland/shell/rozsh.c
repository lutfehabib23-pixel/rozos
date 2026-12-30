/* rozOS — rozsh: rozOS-এর shell (ধাপ ৭)
 *
 * সুবিধা:
 *   - কমান্ড চালানো: PATH (ডিফল্ট /bin) থেকে খুঁজে fork + execve + wait
 *   - built-in: cd, pwd, exit, history, export, unset, env, echo, help, source (.), time,
 *     true, false, : (ধাপ ১৩), exec (ধাপ ১৪)
 *   - help [topic]: /bin/rozhelp থাকলে লিংকসহ সাহায্য-দর্শক খোলে (ধাপ ৮)
 *   - রিডাইরেকশন: < file, > file, >> file, 2> file, 2>&1; কমান্ড আলাদা করা: ;
 *   - ধাপ ১৩: পাইপ cmd1 | cmd2 | ... (কার্নেলের pipe()), শর্ত cmd1 && cmd2, cmd1 || cmd2
 *   - উদ্ধৃতি: '...', "...", \x; ভেরিয়েবল: $NAME, ${NAME}, $? (শেষ কমান্ডের ফল), $$
 *   - লাইন এডিটিং: ← → Home End Delete Backspace, ↑ ↓ ইতিহাস, Ctrl+U (লাইন মোছা),
 *     Ctrl+W (আগের শব্দ মোছা), Ctrl+L (স্ক্রিন মোছা), Ctrl+C (লাইন বাতিল), Ctrl+D (খালি লাইনে exit)
 *   - ইতিহাস ফাইল: $HOME/.rozsh_history
 *   - স্ক্রিপ্ট: rozsh <file> বা `source file`
 *
 * কনসোল "raw" — কার্নেল নিজে echo বা লাইন-এডিটিং করে না, তাই সব এখানে।
 * তীর-কী আসে ANSI escape sequence হিসেবে (কার্নেল কিবোর্ডের কী-ও সেভাবেই পাঠায়)।
 *   - ধাপ ১৪: job control-এর শুরু — প্রতিটা কমান্ড (বা পুরো পাইপ) নিজের process group-এ,
 *     টার্মিনালের foreground; Ctrl+C সেই গ্রুপকে থামায় (shell নিজে SIGINT উপেক্ষা করে)
 * এখনো নেই (পরে): পেছনে চালানো (&), Tab-সম্পূর্ণকরণ। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pwd.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <ctype.h>
#include <wchar.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <sys/utsname.h>
#include <signal.h>
#include <glob.h>                                   /* ধাপ ৪১ঝ: *.txt */
#include <rozos.h>

#define LINE_MAX_LEN 1024
#define MAX_ARGS     256          /* ধাপ ১১: ৬৪ থেকে বাড়ানো (make-এর লম্বা কমান্ড) */
#define HIST_MAX     100
#define WORD_MAX     1024
#define BLOCK_MAX    16384        /* ধাপ ৪১ট: কয়েক লাইনের for … done */

static char *history[HIST_MAX];
static int hist_count;
static int last_status;
static int last_bg_pid;       /* `$!` — সবশেষ পেছনের (&) কমান্ডের pid */
static int interactive;
static int job_control;           /* interactive shell টার্মিনালের মালিক (ধাপ ৪১ট: ওপরে আনা — cmdsub) */
static int errexit;          /* ধাপ ১১: `set -e` — কোনো কমান্ড ব্যর্থ হলে লাইনের বাকিটা/স্ক্রিপ্ট থামে */
static char hostname[65] = "rozos";
static char prev_dir[LINE_MAX_LEN] = "";

/* ---------- ইতিহাস ---------- */

static void history_path(char *out, size_t size)
{
    const char *home = getenv("HOME");
    snprintf(out, size, "%s/.rozsh_history", home && *home ? home : "/home");
}

static void history_add(const char *line, int save)
{
    if (!*line || (hist_count && !strcmp(history[hist_count - 1], line))) {
        return;
    }
    if (hist_count == HIST_MAX) {
        free(history[0]);
        memmove(history, history + 1, sizeof(history[0]) * (HIST_MAX - 1));
        hist_count--;
    }
    history[hist_count++] = strdup(line);
    if (save) {
        char path[LINE_MAX_LEN];
        int fd;
        history_path(path, sizeof(path));
        fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
        if (fd >= 0) {
            write(fd, line, strlen(line));
            write(fd, "\n", 1);
            close(fd);
        }
    }
}

static void history_load(void)
{
    char path[LINE_MAX_LEN], line[LINE_MAX_LEN];
    FILE *f;
    history_path(path, sizeof(path));
    f = fopen(path, "r");
    if (!f) {
        return;
    }
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = '\0';
        history_add(line, 0);
    }
    fclose(f);
}

/* ---------- লাইন এডিটর ---------- */

static void out(const char *s)
{
    write(1, s, strlen(s));
}

/* ধাপ ৪০ঙ: UTF-8 — কার্সর আর মোছা এক বাইট নয়, এক অক্ষর (codepoint) ধরে; কলাম wcwidth দিয়ে
 * (বাংলা অক্ষর ১, ্ ু ঁ-এর মতো চিহ্ন ০, CJK ২) — টার্মিনাল যেমন দেখায় */
static size_t u8_prev(const char *b, size_t pos)
{
    do pos--; while (pos > 0 && ((unsigned char)b[pos] & 0xC0) == 0x80);
    return pos;
}

static size_t u8_next(const char *b, size_t pos, size_t len)
{
    do pos++; while (pos < len && ((unsigned char)b[pos] & 0xC0) == 0x80);
    return pos;
}

static int u8_cols(const char *b, size_t n)
{
    int w = 0;
    size_t i = 0;
    while (i < n) {
        wchar_t wc;
        int k = mbtowc(&wc, b + i, n - i), cw;
        if (k <= 0) { w++; i++; continue; }      /* ভাঙা বাইট — টার্মিনালে এক ঘরের � */
        cw = wcwidth(wc);
        if (cw > 0) w += cw;
        i += (size_t)k;
    }
    return w;
}

static void cursor_left(int n)
{
    char tmp[32];
    if (n <= 0) return;
    snprintf(tmp, sizeof(tmp), "\x1b[%dD", n);
    out(tmp);
}

static void redraw(const char *prompt, const char *buf, size_t len, size_t pos)
{
    out("\r");
    out(prompt);
    write(1, buf, len);
    out("\x1b[K");
    if (len > pos) cursor_left(u8_cols(buf + pos, len - pos));
}

static int read_byte(void)
{
    unsigned char c;
    ssize_t n = read(0, &c, 1);
    return n == 1 ? c : -1;
}

/* ESC-এর পরের অংশ: 'A' 'B' 'C' 'D' 'H' 'F', বা "3~" ইত্যাদি → একটা কোড */
enum { K_UP = 1000, K_DOWN, K_LEFT, K_RIGHT, K_HOME, K_END, K_DEL, K_NONE };

static int read_escape(void)
{
    int c = read_byte(), num = 0;
    if (c != '[' && c != 'O') {
        return K_NONE;
    }
    for (;;) {
        c = read_byte();
        if (c < 0) return K_NONE;
        if (isdigit(c)) { num = num * 10 + (c - '0'); continue; }
        if (c == ';') continue;
        break;
    }
    switch (c) {
    case 'A': return K_UP;
    case 'B': return K_DOWN;
    case 'C': return K_RIGHT;
    case 'D': return K_LEFT;
    case 'H': return K_HOME;
    case 'F': return K_END;
    case '~':
        if (num == 1 || num == 7) return K_HOME;
        if (num == 4 || num == 8) return K_END;
        if (num == 3) return K_DEL;
        return K_NONE;
    }
    return K_NONE;
}

/* ফেরত: দৈর্ঘ্য, -1 = EOF (Ctrl+D খালি লাইনে) */
static int read_line_edit(const char *prompt, char *buf, size_t size)
{
    size_t len = 0, pos = 0;
    int hist_pos = hist_count;
    char saved[LINE_MAX_LEN] = "";

    if (!interactive) {
        if (!fgets(buf, (int)size, stdin)) return -1;
        buf[strcspn(buf, "\n")] = '\0';
        return (int)strlen(buf);
    }

    out(prompt);
    for (;;) {
        int c = read_byte();
        if (c < 0) return -1;
        if (c == 0x1B) c = read_escape();

        if (c == '\n' || c == '\r') {
            buf[len] = '\0';
            out("\n");
            return (int)len;
        } else if (c == 4) {                            /* Ctrl+D */
            if (len == 0) { out("\n"); return -1; }
            c = K_DEL;
        } else if (c == 3) {                            /* Ctrl+C */
            out("^C\n");
            len = pos = 0;
            out(prompt);
            continue;
        } else if (c == 12) {                           /* Ctrl+L */
            out("\x1b[2J\x1b[H");
            redraw(prompt, buf, len, pos);
            continue;
        } else if (c == 21) {                           /* Ctrl+U */
            memmove(buf, buf + pos, len - pos);
            len -= pos;
            pos = 0;
            redraw(prompt, buf, len, pos);
            continue;
        } else if (c == 23) {                           /* Ctrl+W */
            size_t p = pos;
            while (p > 0 && buf[p - 1] == ' ') p--;
            while (p > 0 && buf[p - 1] != ' ') p--;
            memmove(buf + p, buf + pos, len - pos);
            len -= pos - p;
            pos = p;
            redraw(prompt, buf, len, pos);
            continue;
        }

        switch (c) {
        case '\b':
        case 127:
            if (pos > 0) {
                size_t p = u8_prev(buf, pos);
                memmove(buf + p, buf + pos, len - pos);
                len -= pos - p;
                pos = p;
                redraw(prompt, buf, len, pos);
            }
            break;
        case K_DEL:
            if (pos < len) {
                size_t p = u8_next(buf, pos, len);
                memmove(buf + pos, buf + p, len - p);
                len -= p - pos;
                redraw(prompt, buf, len, pos);
            }
            break;
        case K_LEFT:
            if (pos > 0) {
                size_t p = u8_prev(buf, pos);
                cursor_left(u8_cols(buf + p, pos - p));
                pos = p;
            }
            break;
        case K_RIGHT:
            if (pos < len) {
                size_t p = u8_next(buf, pos, len);
                int n = u8_cols(buf + pos, p - pos);
                if (n > 0) {
                    char tmp[32];
                    snprintf(tmp, sizeof(tmp), "\x1b[%dC", n);
                    out(tmp);
                }
                pos = p;
            }
            break;
        case K_HOME:
        case 1:                                         /* Ctrl+A */
            pos = 0;
            redraw(prompt, buf, len, pos);
            break;
        case K_END:
        case 5:                                         /* Ctrl+E */
            pos = len;
            redraw(prompt, buf, len, pos);
            break;
        case K_UP:
        case K_DOWN:
            if (c == K_UP && hist_pos > 0) {
                if (hist_pos == hist_count) {
                    memcpy(saved, buf, len);
                    saved[len] = '\0';
                }
                hist_pos--;
            } else if (c == K_DOWN && hist_pos < hist_count) {
                hist_pos++;
            } else {
                break;
            }
            strncpy(buf, hist_pos == hist_count ? saved : history[hist_pos], size - 1);
            buf[size - 1] = '\0';
            len = pos = strlen(buf);
            redraw(prompt, buf, len, pos);
            break;
        default:
            if (((c >= 32 && c < 127) || (c >= 0x80 && c <= 0xFF)) && len + 1 < size) {   /* ৪০ঙ: UTF-8 বাইটও */
                memmove(buf + pos + 1, buf + pos, len - pos);
                buf[pos++] = (char)c;
                len++;
                if (pos == len) {
                    char ch = (char)c;
                    write(1, &ch, 1);
                } else {
                    redraw(prompt, buf, len, pos);
                }
            }
            break;
        }
    }
}

/* ধাপ ৩৮প: টার্মিনাল এখন নিজে লাইন ধরে পড়ে আর লেখা দেখায় — shell-এর নিজের লাইন-এডিটরের সময় সেটা বন্ধ
 * (raw), লেখা শেষ হলে আগের অবস্থা; তাই shell-এর চালানো প্রোগ্রাম (scanf, fgets) লেখা দেখায় */
static int read_line(const char *prompt, char *buf, size_t size)
{
    int r;
    if (!interactive) return read_line_edit(prompt, buf, size);
    rozos_tty_raw(0, 1);
    r = read_line_edit(prompt, buf, size);
    rozos_tty_raw(0, 0);
    return r;
}

/* ---------- পার্সিং ---------- */

struct redirect {
    int fd;                       /* 0, 1, 2 */
    int flags;                    /* open-এর */
    char *path;                   /* NULL হলে dup_from */
    int dup_from;
};

/* ধাপ ১৩: কমান্ডের পরে কী এল */
enum { SEP_END = 0, SEP_PIPE, SEP_AND, SEP_OR, SEP_BG };   /* SEP_BG: `cmd &` — পেছনে চালানো */
#define PIPE_MAX 16

struct command {
    char *argv[MAX_ARGS + 1];
    int argc;
    struct redirect redir[8];
    int nredir;
    int sep;                      /* ধাপ ১৩: SEP_* (; আর লাইনের শেষ = SEP_END) */
};

static char *dup_word(const char *s, size_t n)
{
    char *w = (char *)malloc(n + 1);
    if (w) {
        memcpy(w, s, n);
        w[n] = '\0';
    }
    return w;
}

/* $NAME, ${NAME}, $?, $$ — buf-এ জোড়া; *pp এগিয়ে যায় */
static void expand_var(const char **pp, char *word, size_t *wl)
{
    const char *p = *pp + 1;
    char name[128], val[32];
    const char *v = NULL;
    size_t n = 0;

    if (*p == '?') {
        snprintf(val, sizeof(val), "%d", last_status);
        v = val;
        p++;
    } else if (*p == '$') {
        snprintf(val, sizeof(val), "%d", getpid());
        v = val;
        p++;
    } else if (*p == '!') {
        snprintf(val, sizeof(val), "%d", last_bg_pid);
        v = val;
        p++;
    } else if (*p == '{') {
        p++;
        while (*p && *p != '}' && n + 1 < sizeof(name)) name[n++] = *p++;
        if (*p == '}') p++;
        name[n] = '\0';
        v = getenv(name);
    } else if (isalpha((unsigned char)*p) || *p == '_') {
        while ((isalnum((unsigned char)*p) || *p == '_') && n + 1 < sizeof(name)) name[n++] = *p++;
        name[n] = '\0';
        v = getenv(name);
    } else {
        if (*wl + 1 < WORD_MAX) word[(*wl)++] = '$';   /* একা $ */
        *pp = p;
        return;
    }
    if (v) {
        while (*v && *wl + 1 < WORD_MAX) word[(*wl)++] = *v++;
    }
    *pp = p;
}

static void run_line(const char *line);

/* ধাপ ৪১ট: $(কমান্ড) আর `কমান্ড` — কমান্ডটা নিজের সন্তান-shell-এ চালিয়ে তার আউটপুট শব্দে (শেষের newline বাদ)।
 * split = ১ (উদ্ধৃতির বাইরে) হলে ফাঁকা জায়গা/newline sm[]-এ চিহ্নিত — পরে আলাদা শব্দ (sh-এর মতো)।
 * *pp '$' বা '`'-এ; শেষে বন্ধ হওয়ার পরে। মেলানো বন্ধনী না পেলে লেখাটা যেমন আছে */
static void cmdsub(const char **pp, char *word, size_t *wl, unsigned char *sm, int *smused, int split)
{
    const char *p = *pp, *start, *end = NULL;
    char *inner, buf[4096];
    int fds[2], st = 0;
    pid_t pid;
    size_t n, i, got = 0;
    char *out;

    if (*p == '`') {
        start = p + 1;
        for (end = start; *end && *end != '`'; end++) {
            if (*end == '\\' && end[1]) end++;
        }
        if (*end != '`') end = NULL;
    } else {
        int depth = 1;
        char q = 0;
        start = p + 2;
        for (end = start; *end; end++) {
            if (q) { if (*end == q) q = 0; else if (*end == '\\' && q == '"' && end[1]) end++; continue; }
            if (*end == '\'' || *end == '"') { q = *end; continue; }
            if (*end == '\\' && end[1]) { end++; continue; }
            if (*end == '(') depth++;
            else if (*end == ')' && --depth == 0) break;
        }
        if (*end != ')') end = NULL;
    }
    if (!end) {                                  /* বন্ধ হয়নি — আক্ষরিক */
        if (*wl + 1 < WORD_MAX) word[(*wl)++] = *p;
        *pp = p + 1;
        return;
    }
    *pp = end + 1;
    n = (size_t)(end - start);
    inner = (char *)malloc(n + 1);
    out = (char *)malloc(WORD_MAX);
    if (!inner || !out || pipe(fds) < 0) { free(inner); free(out); return; }
    memcpy(inner, start, n);
    inner[n] = '\0';
    fflush(stdout);
    fflush(stderr);
    pid = fork();
    if (pid == 0) {
        close(fds[0]);
        dup2(fds[1], 1);
        close(fds[1]);
        interactive = 0;
        job_control = 0;
        run_line(inner);
        fflush(stdout);
        _exit(last_status & 255);
    }
    close(fds[1]);
    if (pid > 0) {
        ssize_t r;
        while ((r = read(fds[0], buf, sizeof(buf))) > 0) {   /* সবটা পড়া (না হলে সন্তান আটকে থাকে) */
            size_t k = (size_t)r;
            if (got + k > WORD_MAX - 1) k = WORD_MAX - 1 - got;
            memcpy(out + got, buf, k);
            got += k;
        }
        waitpid(pid, &st, 0);
        last_status = WIFEXITED(st) ? WEXITSTATUS(st) : 128 + WTERMSIG(st);
    }
    close(fds[0]);
    free(inner);
    while (got > 0 && out[got - 1] == '\n') got--;
    for (i = 0; i < got && *wl + 1 < WORD_MAX; i++) {
        char c = out[i];
        if (split && (c == ' ' || c == '\t' || c == '\n')) {
            if (!*smused) { memset(sm, 0, WORD_MAX); *smused = 1; }
            sm[*wl] = 1;
            word[(*wl)++] = ' ';
        } else {
            if (*smused) sm[*wl] = 0;
            word[(*wl)++] = c;
        }
    }
    free(out);
}

/* এক কমান্ড (পরের ';' পর্যন্ত) পার্স করে; *pp পরের কমান্ডের শুরুতে। ত্রুটি হলে -1 */
static int parse_command(const char **pp, struct command *cmd)
{
    const char *p = *pp;
    char word[WORD_MAX];

    memset(cmd, 0, sizeof(*cmd));
    for (;;) {
        size_t wl = 0;
        int quoted = 0, redir_fd = -1, redir_flags = 0;
        int globby = 0;                            /* ধাপ ৪১ঝ: উদ্ধৃতির বাইরে * ? [ আছে */
        unsigned char gm[WORD_MAX];                /* ধাপ ৪১ঝ: gm[i] = 1 — word[i] উদ্ধৃতির বাইরের glob চিহ্ন */
        int splitw = 0;                            /* ধাপ ৪১ট: উদ্ধৃতির বাইরের $(...) — ফাঁকায় ভাঙতে হবে */
        unsigned char sm[WORD_MAX];                /* ধাপ ৪১ট: sm[i] = 1 — শব্দ-ভাঙার জায়গা */

        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == ';' || *p == '\n' || *p == '#') {
            if (*p == ';' || *p == '\n') p++;      /* ধাপ ৪১ট: newline = ';' (কয়েক লাইনের for) */
            else if (*p == '#') p += strcspn(p, "\n");   /* মন্তব্য লাইনের শেষ পর্যন্ত */
            break;
        }
        /* ধাপ ১৩: | && || ; `&` একা = পেছনে চালানো */
        if (*p == '|' || p[0] == '&') {
            if (p[0] == '|' && p[1] == '|') { cmd->sep = SEP_OR; p += 2; }
            else if (p[0] == '|') { cmd->sep = SEP_PIPE; p++; }
            else if (p[1] == '&') { cmd->sep = SEP_AND; p += 2; }
            else { cmd->sep = SEP_BG; p++; }
            break;
        }

        /* রিডাইরেকশন চিহ্ন */
        if ((p[0] == '2' && p[1] == '>') || *p == '>' || *p == '<') {
            if (p[0] == '2') { redir_fd = 2; p++; }
            if (*p == '<') { redir_fd = 0; redir_flags = O_RDONLY; p++; }
            else {
                if (redir_fd < 0) redir_fd = 1;
                p++;
                if (*p == '>') { redir_flags = O_WRONLY | O_CREAT | O_APPEND; p++; }
                else redir_flags = O_WRONLY | O_CREAT | O_TRUNC;
            }
            if (*p == '&' && isdigit((unsigned char)p[1])) {        /* 2>&1 */
                if (cmd->nredir < 8) {
                    struct redirect *r = &cmd->redir[cmd->nredir++];
                    r->fd = redir_fd;
                    r->path = NULL;
                    r->dup_from = p[1] - '0';
                }
                p += 2;
                continue;
            }
            while (*p == ' ' || *p == '\t') p++;
        }

        while (*p && *p != ' ' && *p != '\t' && *p != ';' && *p != '|' && *p != '\n' &&
               *p != '&' &&
               !(*p == '>' || *p == '<') && wl + 1 < WORD_MAX) {
            if (*p == '\'') {
                quoted = 1;
                p++;
                while (*p && *p != '\'' && wl + 1 < WORD_MAX) word[wl++] = *p++;
                if (*p != '\'') { fprintf(stderr, "rozsh: missing '\n"); return -1; }
                p++;
            } else if (*p == '"') {
                quoted = 1;
                p++;
                while (*p && *p != '"' && wl + 1 < WORD_MAX) {
                    if (*p == '\\' && (p[1] == '"' || p[1] == '\\' || p[1] == '$' || p[1] == '`')) {
                        word[wl++] = p[1];
                        p += 2;
                    } else if ((*p == '$' && p[1] == '(') || *p == '`') {
                        cmdsub(&p, word, &wl, sm, &splitw, 0);   /* ধাপ ৪১ট: "…$(cmd)…" — একটাই শব্দ */
                    } else if (*p == '$') {
                        expand_var(&p, word, &wl);
                    } else {
                        word[wl++] = *p++;
                    }
                }
                if (*p != '"') { fprintf(stderr, "rozsh: missing \"\n"); return -1; }
                p++;
            } else if (*p == '\\' && p[1]) {
                word[wl++] = p[1];
                p += 2;
            } else if ((*p == '$' && p[1] == '(') || *p == '`') {
                cmdsub(&p, word, &wl, sm, &splitw, 1);   /* ধাপ ৪১ট: $(cmd) — ফাঁকায় আলাদা শব্দ */
            } else if (*p == '$') {
                expand_var(&p, word, &wl);
            } else if (*p == '~' && wl == 0 && (p[1] == '/' || p[1] == ' ' || !p[1])) {
                const char *h = getenv("HOME");
                if (!h) h = "/home";
                while (*h && wl + 1 < WORD_MAX) word[wl++] = *h++;
                p++;
            } else {
                if (*p == '*' || *p == '?' || *p == '[') {      /* ধাপ ৪১ঝ */
                    if (!globby) memset(gm, 0, sizeof(gm));
                    globby = 1;
                    gm[wl] = 1;
                }
                word[wl++] = *p++;
            }
        }
        if (wl == 0 && !quoted) {
            if (redir_fd >= 0) {
                fprintf(stderr, "rozsh: missing file name after redirection\n");
                return -1;
            }
            continue;
        }
        if (redir_fd >= 0) {
            if (cmd->nredir < 8) {
                struct redirect *r = &cmd->redir[cmd->nredir++];
                r->fd = redir_fd;
                r->flags = redir_flags;
                r->path = dup_word(word, wl);
            }
        } else if (splitw && cmd->argc < MAX_ARGS) {
            /* ধাপ ৪১ট: উদ্ধৃতির বাইরের $(...)-এর আউটপুট ফাঁকা জায়গায় আলাদা শব্দ; ফাঁকা হলে কোনো শব্দ নয় */
            size_t i = 0, s0;
            while (i < wl) {
                while (i < wl && sm[i]) i++;
                s0 = i;
                while (i < wl && !sm[i]) i++;
                if (i > s0) {
                    if (cmd->argc >= MAX_ARGS) {
                        fprintf(stderr, "rozsh: too many arguments\n");
                        return -1;
                    }
                    cmd->argv[cmd->argc++] = dup_word(word + s0, i - s0);
                }
            }
        } else if (globby && cmd->argc < MAX_ARGS) {
            /* ধাপ ৪১ঝ: *.txt — মিলে যাওয়া নামগুলো (সাজানো); কিছু না মিললে শব্দটা যেমন ছিল (sh-এর মতো)।
             * উদ্ধৃতির ভেতরের বা $VAR থেকে আসা * ? [ ] \ পাল্টানো হয় না (\ দিয়ে আটকানো) */
            char pat[WORD_MAX * 2];
            size_t i, pl = 0;
            glob_t g;
            for (i = 0; i < wl && pl + 2 < sizeof(pat); i++) {
                char c = word[i];
                if (!gm[i] && (c == '*' || c == '?' || c == '[' || c == ']' || c == '\\')) pat[pl++] = '\\';
                pat[pl++] = c;
            }
            pat[pl] = '\0';
            if (glob(pat, 0, NULL, &g) == 0 && g.gl_pathc > 0) {
                size_t k;
                for (k = 0; k < g.gl_pathc; k++) {
                    if (cmd->argc >= MAX_ARGS) {
                        globfree(&g);
                        fprintf(stderr, "rozsh: too many arguments\n");
                        return -1;
                    }
                    cmd->argv[cmd->argc++] = strdup(g.gl_pathv[k]);
                }
                globfree(&g);
            } else {
                cmd->argv[cmd->argc++] = dup_word(word, wl);
            }
        } else if (cmd->argc < MAX_ARGS) {
            cmd->argv[cmd->argc++] = dup_word(word, wl);
        } else {
            fprintf(stderr, "rozsh: too many arguments\n");
            return -1;
        }
    }
    cmd->argv[cmd->argc] = NULL;
    *pp = p;
    return 0;
}

static void free_command(struct command *cmd)
{
    int i;
    for (i = 0; i < cmd->argc; i++) free(cmd->argv[i]);
    for (i = 0; i < cmd->nredir; i++) free(cmd->redir[i].path);
}

/* fd 0/1/2 বদলানো; save != NULL হলে আগেরগুলো রেখে দেয় (built-in-এর জন্য) */
static int apply_redirects(const struct command *cmd, int *save)
{
    int i;
    if (save) {
        save[0] = save[1] = save[2] = -1;
    }
    for (i = 0; i < cmd->nredir; i++) {
        const struct redirect *r = &cmd->redir[i];
        int fd;
        if (save && save[r->fd] < 0) {
            save[r->fd] = dup(r->fd);
        }
        if (r->path) {
            fd = open(r->path, r->flags, 0644);
            if (fd < 0) {
                fprintf(stderr, "rozsh: %s: %s\n", r->path, strerror(errno));
                return -1;
            }
            if (fd != r->fd) {
                dup2(fd, r->fd);
                close(fd);
            }
        } else {
            dup2(r->dup_from, r->fd);
        }
    }
    return 0;
}

static void restore_fds(int *save)
{
    int i;
    fflush(stdout);
    fflush(stderr);
    for (i = 0; i < 3; i++) {
        if (save[i] >= 0) {
            dup2(save[i], i);
            close(save[i]);
        }
    }
}

/* ---------- built-in ---------- */

static int run_script(const char *path);
static int builtin_jobs(int argc, char **argv);   /* পেছনের কাজ (নিচে) */
static int builtin_fg(int argc, char **argv);
static int builtin_wait(int argc, char **argv);

static int builtin_cd(int argc, char **argv)
{
    char cur[LINE_MAX_LEN];
    const char *dir = argc > 1 ? argv[1] : getenv("HOME");
    if (!dir) dir = "/";
    if (!strcmp(dir, "-")) {
        if (!prev_dir[0]) { fprintf(stderr, "cd: no previous directory\n"); return 1; }
        dir = prev_dir;
        printf("%s\n", dir);
    }
    if (!getcwd(cur, sizeof(cur))) cur[0] = '\0';
    if (chdir(dir) < 0) {
        fprintf(stderr, "cd: %s: %s\n", dir, strerror(errno));
        return 1;
    }
    strcpy(prev_dir, cur);
    if (getcwd(cur, sizeof(cur))) setenv("PWD", cur, 1);
    return 0;
}

static void help_text(void)
{
    printf("rozsh - the rozOS shell\n"
           "  built-in : cd [dir|-], pwd, echo [-n], export [N=V], unset N, env, history,\n"
           "             source <file> (or . file), help, exit [code]\n"
           "  redirect : cmd < in, cmd > out, cmd >> out, cmd 2> err, cmd 2>&1\n"
           "  separate : cmd1 ; cmd2   pipe: cmd1 | cmd2   if: cmd1 && cmd2, cmd1 || cmd2\n"
           "  jobs     : cmd &  (run in the background), jobs, fg [%%n], wait [%%n], $!\n"
           "  variables: $NAME ${NAME} $? $$   quotes: '' \"\" \\\n"
           "  keys     : arrows, Home/End, Delete, Up/Down = history, Ctrl+U/W/L/C, Ctrl+D = exit\n"
           "  programs : ls /bin   (edit = text editor, kmon = kernel monitor, systest = tests)\n"
           "  time cmd : how long a command took\n");
}

/* ধাপ ৮: পূর্ণ সাহায্য /bin/rozhelp-এ (লিংক বেছে Enter); না থাকলে ছোট তালিকা */
static int help(int argc, char **argv)
{
    struct stat st;
    if (stat("/bin/rozhelp", &st) == 0) {             /* কনসোল না হলে rozhelp সাধারণ লেখা ছাপে */
        char *args[4];
        int status;
        pid_t pid;
        args[0] = "rozhelp";
        args[1] = argc > 1 ? argv[1] : NULL;
        args[2] = argc > 2 ? argv[2] : NULL;          /* ধাপ ৪০ড: help -b usb */
        args[3] = NULL;
        fflush(stdout);
        pid = fork();
        if (pid == 0) {
            execv("/bin/rozhelp", args);
            _exit(127);
        }
        if (pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) != 127) {
            return WEXITSTATUS(status);
        }
    }
    help_text();
    return 0;
}

/* ফেরত: -1 = built-in নয়; নইলে status */
static int run_builtin(int argc, char **argv)
{
    const char *c = argv[0];
    int i;

    if (!strcmp(c, "cd")) return builtin_cd(argc, argv);
    if (!strcmp(c, "jobs")) return builtin_jobs(argc, argv);          /* পেছনের কাজ */
    if (!strcmp(c, "fg")) return builtin_fg(argc, argv);
    if (!strcmp(c, "wait")) return builtin_wait(argc, argv);
    if (!strcmp(c, "set")) {
        /* ধাপ ১১: set -e / set +e (make-এর রেসিপির জন্য) */
        for (i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-e")) errexit = 1;
            else if (!strcmp(argv[i], "+e")) errexit = 0;
            else { fprintf(stderr, "set: only -e and +e are supported\n"); return 2; }
        }
        return 0;
    }
    if (!strcmp(c, "true") || !strcmp(c, ":")) return 0;      /* ধাপ ১৩ */
    if (!strcmp(c, "exec")) {                                   /* ধাপ ১৪: shell-এর জায়গায় প্রোগ্রাম */
        if (argc < 2) return 0;
        fflush(stdout);
        execvp(argv[1], argv + 1);
        fprintf(stderr, "rozsh: exec: %s: %s\n", argv[1], strerror(errno));
        return 127;
    }
    if (!strcmp(c, "false")) return 1;
    if (!strcmp(c, "pwd")) {
        char buf[LINE_MAX_LEN];
        if (!getcwd(buf, sizeof(buf))) { perror("pwd"); return 1; }
        printf("%s\n", buf);
        return 0;
    }
    if (!strcmp(c, "exit")) {
        fflush(stdout);
        exit(argc > 1 ? atoi(argv[1]) : last_status);
    }
    if (!strcmp(c, "echo")) {
        int nl = 1, start = 1;
        if (argc > 1 && !strcmp(argv[1], "-n")) { nl = 0; start = 2; }
        for (i = start; i < argc; i++) printf("%s%s", argv[i], i + 1 < argc ? " " : "");
        if (nl) printf("\n");
        return 0;
    }
    if (!strcmp(c, "history")) {
        for (i = 0; i < hist_count; i++) printf("%4d  %s\n", i + 1, history[i]);
        return 0;
    }
    if (!strcmp(c, "export")) {
        extern char **environ;
        if (argc == 1) {
            for (i = 0; environ && environ[i]; i++) printf("export %s\n", environ[i]);
            return 0;
        }
        for (i = 1; i < argc; i++) {
            char *eq = strchr(argv[i], '=');
            if (eq) {
                *eq = '\0';
                setenv(argv[i], eq + 1, 1);
                *eq = '=';
            } else if (!getenv(argv[i])) {
                setenv(argv[i], "", 1);
            }
        }
        return 0;
    }
    if (!strcmp(c, "unset")) {
        for (i = 1; i < argc; i++) unsetenv(argv[i]);
        return 0;
    }
    if (!strcmp(c, "env")) {
        extern char **environ;
        for (i = 0; environ && environ[i]; i++) printf("%s\n", environ[i]);
        return 0;
    }
    if (!strcmp(c, "help")) {
        return help(argc, argv);
    }
    if (!strcmp(c, "source") || !strcmp(c, ".")) {
        if (argc < 2) { fprintf(stderr, "%s: file name needed\n", c); return 1; }
        return run_script(argv[1]);
    }
    return -1;
}

/* ---------- ধাপ ১৪: foreground কাজ ---------- */


/* সন্তানে: নিজের গ্রুপ, Ctrl+C আবার ডিফল্ট (shell-এর SIG_IGN উত্তরাধিকার নয়) */
static void child_job_setup(pid_t pgid)
{
    if (job_control) setpgid(0, pgid);
    signal(SIGINT, SIG_DFL);
    signal(SIGQUIT, SIG_DFL);
}

static void job_foreground(pid_t pgid)
{
    if (job_control) {
        setpgid(pgid, pgid);
        tcsetpgrp(0, pgid);
    }
}

static void job_done(void)
{
    if (job_control) tcsetpgrp(0, getpgrp());
}

/* ---------- পেছনের কাজ (`cmd &`, jobs, fg, wait) ---------- */
#define JOBS_MAX 32
struct job {
    int id;                       /* 0 = খালি */
    pid_t pgid, pids[PIPE_MAX];
    int n, left, status;
    char text[96];
};
static struct job jobs[JOBS_MAX];

static struct job *job_add(pid_t *pids, int n, struct command *cmds)
{
    int i, k, id = 1;
    struct job *j = NULL;
    for (i = 0; i < JOBS_MAX; i++) if (jobs[i].id >= id) id = jobs[i].id + 1;
    for (i = 0; i < JOBS_MAX && !j; i++) if (!jobs[i].id) j = &jobs[i];
    if (!j) return NULL;
    memset(j, 0, sizeof(*j));
    j->id = id;
    j->pgid = pids[0];
    j->n = j->left = n;
    for (i = 0; i < n; i++) j->pids[i] = pids[i];
    for (i = 0; i < n; i++) {
        for (k = 0; k < cmds[i].argc; k++) {
            size_t l = strlen(j->text);
            snprintf(j->text + l, sizeof(j->text) - l, "%s%s", l ? " " : "", cmds[i].argv[k]);
        }
        if (i < n - 1) strncat(j->text, " |", sizeof(j->text) - strlen(j->text) - 1);
    }
    return j;
}

static const char *job_state(const struct job *j, char *buf, size_t size)
{
    if (j->left) return "Running";
    if (WIFSIGNALED(j->status)) snprintf(buf, size, "Killed (signal %d)", WTERMSIG(j->status));
    else if (WEXITSTATUS(j->status)) snprintf(buf, size, "Exit %d", WEXITSTATUS(j->status));
    else return "Done";
    return buf;
}

/* শেষ হওয়া পেছনের প্রসেস তুলে নেওয়া (WNOHANG); report = শেষ হওয়া কাজ ছাপানো আর তালিকা থেকে সরানো */
static void jobs_reap(int report)
{
    int i, k, st;
    char b[40];
    for (i = 0; i < JOBS_MAX; i++) {
        struct job *j = &jobs[i];
        if (!j->id) continue;
        for (k = 0; k < j->n; k++) {
            if (j->pids[k] > 0 && waitpid(j->pids[k], &st, WNOHANG) == j->pids[k]) {
                j->pids[k] = -j->pids[k];
                j->left--;
                if (k == j->n - 1) j->status = st;      /* শেষ কমান্ডের ফল (sh-এর মতো) */
            }
        }
        if (report && !j->left) {
            printf("[%d]+  %-18s %s\n", j->id, job_state(j, b, sizeof(b)), j->text);
            j->id = 0;
        }
    }
}

static struct job *job_find(int argc, char **argv)
{
    int i, want = -1;
    struct job *best = NULL;
    if (argc > 1) want = atoi(argv[1][0] == '%' ? argv[1] + 1 : argv[1]);
    for (i = 0; i < JOBS_MAX; i++) {
        if (!jobs[i].id) continue;
        if (want >= 0 ? jobs[i].id == want : (!best || jobs[i].id > best->id)) best = &jobs[i];
    }
    return best;
}

/* job-এর বাকি প্রসেসগুলোর জন্য অপেক্ষা (সামনে আনা অবস্থায়); ফল = শেষ কমান্ডের status */
static int job_wait(struct job *j)
{
    int k, st, r;
    for (k = 0; k < j->n; k++) {
        if (j->pids[k] <= 0) continue;
        while ((r = waitpid(j->pids[k], &st, 0)) < 0 && errno == EINTR) {}
        if (r == j->pids[k]) {
            if (k == j->n - 1) j->status = st;
            j->pids[k] = -j->pids[k];
            j->left--;
        }
    }
    j->left = 0;
    if (WIFSIGNALED(j->status)) {
        if (WTERMSIG(j->status) == SIGINT) fprintf(stderr, "^C\n");
        return 128 + WTERMSIG(j->status);
    }
    return WEXITSTATUS(j->status);
}

static int builtin_jobs(int argc, char **argv)
{
    int i;
    char b[40];
    (void)argc; (void)argv;
    jobs_reap(0);
    for (i = 0; i < JOBS_MAX; i++) {
        if (!jobs[i].id) continue;
        printf("[%d]  %-6d %-18s %s\n", jobs[i].id, (int)jobs[i].pgid, job_state(&jobs[i], b, sizeof(b)), jobs[i].text);
        if (!jobs[i].left) jobs[i].id = 0;       /* শেষ হওয়াটা একবার দেখিয়ে সরানো */
    }
    return 0;
}

static int builtin_fg(int argc, char **argv)
{
    struct job *j;
    int r;
    jobs_reap(0);
    j = job_find(argc, argv);
    if (!j) { fprintf(stderr, "fg: no such job\n"); return 1; }
    printf("%s\n", j->text);
    fflush(stdout);
    job_foreground(j->pgid);                       /* Ctrl+C এখন এই কাজে যায় */
    r = job_wait(j);
    job_done();
    j->id = 0;
    return r;
}

static int builtin_wait(int argc, char **argv)
{
    int i, r = 0;
    struct job *one = argc > 1 ? job_find(argc, argv) : NULL;
    if (argc > 1 && !one) { fprintf(stderr, "wait: no such job\n"); return 127; }
    for (i = 0; i < JOBS_MAX; i++) {
        if (!jobs[i].id || (one && &jobs[i] != one)) continue;
        r = job_wait(&jobs[i]);
        jobs[i].id = 0;
    }
    return r;
}

/* ---------- চালানো ---------- */

/* ধাপ ৪০ধ: `NAME=মান কমান্ড` — শুধু ওই কমান্ডের পরিবেশে (sh-এর মতো)। argv-এর শুরুর NAME=মান শব্দগুলো
 * সরিয়ে আলাদা রাখে; পরে কোনো কমান্ড না থাকলে (একা `X=1`) কিছুই ছোঁয় না — আগের মতো। */
#define ASSIGN_MAX 16
struct envsave {
    int n;
    char *word[ASSIGN_MAX];           /* "NAME=মান" (argv থেকে সরানো; free করতে হয়) */
    char *old[ASSIGN_MAX];            /* আগের মান (strdup), বা NULL = ছিল না */
};

static int is_assignment(const char *w)
{
    const char *q = w;
    if (!((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') || *q == '_')) return 0;
    for (q++; *q && *q != '='; q++)
        if (!((*q >= 'A' && *q <= 'Z') || (*q >= 'a' && *q <= 'z') || (*q >= '0' && *q <= '9') || *q == '_')) return 0;
    return *q == '=';
}

static void take_assignments(struct command *cmd, struct envsave *es)
{
    int k = 0, i;
    es->n = 0;
    while (k < cmd->argc && k < ASSIGN_MAX && is_assignment(cmd->argv[k])) k++;
    if (k == 0 || k == cmd->argc) return;     /* কোনোটা নয়, বা পরে কমান্ড নেই */
    for (i = 0; i < k; i++) { es->word[i] = cmd->argv[i]; es->old[i] = NULL; }
    for (i = 0; i + k <= cmd->argc; i++) cmd->argv[i] = cmd->argv[i + k];   /* শেষের NULL-সহ */
    cmd->argc -= k;
    es->n = k;
}

/* বসানো; save = 1 হলে আগের মান রাখা (সামনের কমান্ড — পরে env_pop) */
static void env_push(struct envsave *es, int save)
{
    int i;
    for (i = 0; i < es->n; i++) {
        char *eq = strchr(es->word[i], '=');
        *eq = '\0';
        if (save) {
            const char *v = getenv(es->word[i]);
            es->old[i] = v ? strdup(v) : NULL;
        }
        setenv(es->word[i], eq + 1, 1);
        *eq = '=';
    }
}

static void env_pop(struct envsave *es)
{
    int i;
    for (i = es->n - 1; i >= 0; i--) {         /* উল্টো ক্রমে: একই নাম দুবার থাকলেও আসলটা ফেরে */
        char *eq = strchr(es->word[i], '=');
        *eq = '\0';
        if (es->old[i]) setenv(es->word[i], es->old[i], 1);
        else unsetenv(es->word[i]);
        *eq = '=';
        free(es->old[i]);
        free(es->word[i]);
    }
    es->n = 0;
}


static int run_external(struct command *cmd)
{
    int status;
    pid_t pid;

    fflush(stdout);
    pid = fork();
    if (pid < 0) {
        fprintf(stderr, "rozsh: fork: %s\n", strerror(errno));
        return 1;
    }
    if (pid == 0) {
        child_job_setup(0);
        if (apply_redirects(cmd, NULL) < 0) _exit(1);
        execvp(cmd->argv[0], cmd->argv);
        if (errno == ENOENT) fprintf(stderr, "rozsh: %s: command not found\n", cmd->argv[0]);
        else fprintf(stderr, "rozsh: %s: %s\n", cmd->argv[0], strerror(errno));
        _exit(errno == ENOENT ? 127 : 126);
    }
    job_foreground(pid);
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) { job_done(); return 1; }
    }
    job_done();
    if (WIFSIGNALED(status) && WTERMSIG(status) == SIGINT) {
        fprintf(stderr, "^C\n");                /* ধাপ ১৪: Ctrl+C দিয়ে থামানো */
        return 128 + SIGINT;
    }
    if (WIFSIGNALED(status)) {
        int sig = WTERMSIG(status);
        fprintf(stderr, "%s%s (signal %d)\n", cmd->argv[0],
                sig == 11 ? ": segmentation fault" : sig == 4 ? ": illegal instruction" :
                sig == 8 ? ": arithmetic error" : sig == 9 ? ": killed" : ": terminated", sig);
        return 128 + sig;
    }
    return WEXITSTATUS(status);
}

/* ধাপ ১৩: cmd[0] | cmd[1] | ... — প্রতিটা আলাদা প্রসেস (built-in হলেও, সন্তান প্রসেসে),
 * মাঝে pipe; ফল = শেষ কমান্ডের status (sh-এর মতো) */
static int run_pipeline(struct command *cmds, int n, int bg)
{
    pid_t pids[PIPE_MAX];
    int i, in_fd = -1, status = 0, result = 0;

    fflush(stdout);
    fflush(stderr);
    for (i = 0; i < n; i++) {
        int fds[2] = { -1, -1 };
        if (i < n - 1 && pipe(fds) < 0) {
            fprintf(stderr, "rozsh: pipe: %s\n", strerror(errno));
            if (in_fd >= 0) close(in_fd);
            n = i;
            result = 1;
            break;
        }
        pids[i] = fork();
        if (pids[i] < 0) {
            fprintf(stderr, "rozsh: fork: %s\n", strerror(errno));
            if (fds[0] >= 0) { close(fds[0]); close(fds[1]); }
            if (in_fd >= 0) close(in_fd);
            n = i;
            result = 1;
            break;
        }
        if (pids[i] == 0) {
            int r;
            child_job_setup(i == 0 ? 0 : pids[0]);
            if (bg && i == 0 && interactive) {   /* পেছনের কাজ কিবোর্ডের অক্ষর নেবে না (`<` দিলে সেটা) */
                int nul = open("/dev/null", O_RDONLY);
                if (nul >= 0) { dup2(nul, 0); close(nul); }
            }
            if (in_fd >= 0) { dup2(in_fd, 0); close(in_fd); }
            if (fds[1] >= 0) { dup2(fds[1], 1); close(fds[1]); close(fds[0]); }
            if (apply_redirects(&cmds[i], NULL) < 0) _exit(1);
            if (cmds[i].argc == 0) _exit(0);
            {                                    /* ধাপ ৪০ধ: `NAME=মান কমান্ড` — এই সন্তানেই */
                struct envsave es;
                take_assignments(&cmds[i], &es);
                env_push(&es, 0);
            }
            r = run_builtin(cmds[i].argc, cmds[i].argv);
            if (r >= 0) {
                fflush(stdout);
                fflush(stderr);
                _exit(r);
            }
            execvp(cmds[i].argv[0], cmds[i].argv);
            if (errno == ENOENT) fprintf(stderr, "rozsh: %s: command not found\n", cmds[i].argv[0]);
            else fprintf(stderr, "rozsh: %s: %s\n", cmds[i].argv[0], strerror(errno));
            _exit(errno == ENOENT ? 127 : 126);
        }
        if (job_control) setpgid(pids[i], pids[0]);
        if (i == 0 && !bg) job_foreground(pids[0]);
        if (in_fd >= 0) close(in_fd);
        if (fds[1] >= 0) close(fds[1]);
        in_fd = fds[0];
    }
    if (bg && n > 0) {                             /* `&`: অপেক্ষা নয় — job তালিকায় */
        struct job *j = job_add(pids, n, cmds);
        last_bg_pid = pids[n - 1];
        if (j && interactive) printf("[%d] %d\n", j->id, (int)pids[n - 1]);
        else if (!j) fprintf(stderr, "rozsh: too many jobs (max %d) - not tracked\n", JOBS_MAX);
        return result;
    }
    for (i = 0; i < n; i++) {
        while (waitpid(pids[i], &status, 0) < 0) {
            if (errno != EINTR) break;
        }
        if (i == n - 1 && !result) {
            if (WIFSIGNALED(status)) {
                int sig = WTERMSIG(status);
                if (sig == SIGINT) fprintf(stderr, "^C\n");
                else if (sig != 13) fprintf(stderr, "%s: terminated (signal %d)\n", cmds[i].argv[0] ? cmds[i].argv[0] : "?", sig);
                result = 128 + sig;
            } else {
                result = WEXITSTATUS(status);
            }
        }
    }
    job_done();
    return result;
}

/* ---------- ধাপ ৪১ট: for NAME in শব্দ...; do কমান্ড...; done ---------- */

/* কমান্ডের শুরুতে থাকা for (+১) আর done (−১) গোনা (উদ্ধৃতি আর মন্তব্য বাদ)। stop = ১ হলে গণনা শূন্যে নামার
 * done-এর ঠিকানা ফেরত (না পেলে NULL) */
static const char *kw_scan(const char *s, int *depth, int stop)
{
    int start = 1;
    char q = 0;
    while (*s) {
        char c = *s;
        if (q) {
            if (c == q) q = 0;
            else if (c == '\\' && q == '"' && s[1]) s++;
            s++;
            continue;
        }
        if (c == '\'' || c == '"') { q = c; start = 0; s++; continue; }
        if (c == '\\' && s[1]) { s += 2; start = 0; continue; }
        if (c == ';' || c == '|' || c == '&' || c == '\n') { start = 1; s++; continue; }
        if (c == ' ' || c == '\t') { s++; continue; }
        if (c == '#' && start) { s += strcspn(s, "\n"); continue; }
        {
            const char *w = s;
            size_t n = strcspn(s, " \t;|&\n'\"");
            if (start) {
                if (n == 3 && !strncmp(w, "for", 3)) (*depth)++;
                else if (n == 4 && !strncmp(w, "done", 4)) {
                    (*depth)--;
                    if (stop && *depth == 0) return w;
                }
            }
            start = n == 2 && !strncmp(w, "do", 2);   /* do-র পরে নতুন কমান্ড */
            s += n ? n : 1;
        }
    }
    return NULL;
}

/* লাইনে খোলা for (done এখনো আসেনি) — পরের লাইন জোড়া লাগবে */
static int block_open(const char *s)
{
    int d = 0;
    (void)kw_scan(s, &d, 0);
    return d > 0;
}

/* q = "for ..."-এর শুরু; *end = done-এর পরে। dry = ১ হলে শুধু শেষ খোঁজা (&&/||-এ বাদ পড়া)। ভুল লেখা হলে -1 */
static int run_for(const char *q, const char **end, int dry)
{
    char name[128], *list = NULL, *body = NULL;
    const char *p = q + 3, *ls, *le, *bs, *done;
    size_t n = 0;
    int depth = 1;
    struct command c;

    while (*p == ' ' || *p == '\t') p++;
    while ((isalnum((unsigned char)*p) || *p == '_') && n + 1 < sizeof(name)) name[n++] = *p++;
    name[n] = '\0';
    if (!n || isdigit((unsigned char)name[0])) {
        fprintf(stderr, "rozsh: for: a variable name is needed (for NAME in ...; do ...; done)\n");
        return -1;
    }
    while (*p == ' ' || *p == '\t') p++;
    if (strncmp(p, "in", 2) || (p[2] && !strchr(" \t;\n", p[2]))) {
        fprintf(stderr, "rozsh: for: 'in' is missing (for %s in ...; do ...; done)\n", name);
        return -1;
    }
    ls = p + 2;
    for (le = ls; *le && *le != ';' && *le != '\n'; le++) {
        if (*le == '\'' || *le == '"') { char qq = *le++; while (*le && *le != qq) le++; if (!*le) break; }
    }
    p = le;
    while (*p == ' ' || *p == '\t' || *p == ';' || *p == '\n') p++;
    if (strncmp(p, "do", 2) || (p[2] && !strchr(" \t;\n", p[2]))) {
        fprintf(stderr, "rozsh: for: 'do' is missing\n");
        return -1;
    }
    bs = p + 2;
    done = kw_scan(bs, &depth, 1);
    if (!done) {
        fprintf(stderr, "rozsh: for: 'done' is missing\n");
        return -1;
    }
    *end = done + 4;
    if (dry) return 0;
    list = (char *)malloc((size_t)(le - ls) + 1);
    body = (char *)malloc((size_t)(done - bs) + 1);
    if (!list || !body) { free(list); free(body); return -1; }
    memcpy(list, ls, (size_t)(le - ls));
    list[le - ls] = '\0';
    memcpy(body, bs, (size_t)(done - bs));
    body[done - bs] = '\0';
    {
        const char *lp = list;
        if (parse_command(&lp, &c) < 0) { free(list); free(body); return -1; }   /* $VAR, *, $(...) খোলা */
    }
    last_status = 0;
    for (n = 0; n < (size_t)c.argc; n++) {
        setenv(name, c.argv[n], 1);
        run_line(body);
        if (errexit && last_status != 0) break;
    }
    free_command(&c);
    free(list);
    free(body);
    return 0;
}

static void run_line(const char *line)
{
    const char *p = line;
    int skip = 0;                 /* ধাপ ১৩: && / || — পরের অংশ বাদ */
    while (*p) {
        struct command cmd;
        struct envsave es;                       /* ধাপ ৪০ধ */
        {                                        /* ধাপ ৪১ট: for লুপ */
            const char *q = p, *end;
            while (*q == ' ' || *q == '\t' || *q == '\n' || *q == ';') q++;
            if (!strncmp(q, "for", 3) && (q[3] == ' ' || q[3] == '\t')) {
                if (run_for(q, &end, skip) < 0) {
                    last_status = 2;
                    return;
                }
                p = end;
                while (*p == ' ' || *p == '\t') p++;
                if (p[0] == '&' && p[1] == '&') { skip = last_status != 0 || skip; p += 2; }
                else if (p[0] == '|' && p[1] == '|') { skip = last_status == 0 && !skip; p += 2; }
                else {
                    if (*p == ';' || *p == '\n') p++;
                    skip = 0;
                }
                if (errexit && last_status != 0 && !skip) return;
                continue;
            }
        }
        if (parse_command(&p, &cmd) < 0) {
            last_status = 2;
            return;
        }
        /* ধাপ ১৩: পাইপ — পুরো a | b | c একসাথে তুলে চালানো */
        if (cmd.sep == SEP_PIPE) {
            struct command cmds[PIPE_MAX];
            int n = 0, i, bad = 0;
            cmds[n++] = cmd;
            while (cmds[n - 1].sep == SEP_PIPE) {
                if (n == PIPE_MAX) {
                    fprintf(stderr, "rozsh: too many commands in a pipe (max %d)\n", PIPE_MAX);
                    bad = 1;
                    break;
                }
                if (!*p || parse_command(&p, &cmds[n]) < 0) {
                    if (!*p) fprintf(stderr, "rozsh: missing command after |\n");
                    bad = 1;
                    break;
                }
                if (cmds[n].argc == 0 && cmds[n].nredir == 0) {
                    fprintf(stderr, "rozsh: missing command after |\n");
                    free_command(&cmds[n]);
                    bad = 1;
                    break;
                }
                n++;
            }
            if (bad) {
                for (i = 0; i < n; i++) free_command(&cmds[i]);
                last_status = 2;
                return;
            }
            if (!skip) last_status = run_pipeline(cmds, n, cmds[n - 1].sep == SEP_BG);
            cmd.sep = cmds[n - 1].sep;
            for (i = 0; i < n; i++) free_command(&cmds[i]);
            skip = (cmd.sep == SEP_AND && last_status != 0) || (cmd.sep == SEP_OR && last_status == 0);
            if (errexit && last_status != 0 && cmd.sep == SEP_END) return;
            continue;
        }
        if (skip) {
            free_command(&cmd);
            skip = (cmd.sep == SEP_AND && last_status != 0) || (cmd.sep == SEP_OR && last_status == 0);
            continue;
        }
        if (cmd.sep == SEP_BG && (cmd.argc > 0 || cmd.nredir)) {   /* `cmd &` — built-in হলেও সন্তানে */
            last_status = run_pipeline(&cmd, 1, 1);
            free_command(&cmd);
            continue;
        }
        if (cmd.argc > 0 && cmd.nredir == 0) {
            /* ধাপ ৪১ঝ: শুধু `X=1` (বা `A=1 B=2`) — চলক বসানো (আগে "X=1: not found")। rozsh-এ চলক = environment */
            int i, all = 1;
            for (i = 0; i < cmd.argc && all; i++) all = is_assignment(cmd.argv[i]);
            if (all) {
                for (i = 0; i < cmd.argc; i++) {
                    char *eq = strchr(cmd.argv[i], '=');
                    *eq = '\0';
                    setenv(cmd.argv[i], eq + 1, 1);
                    *eq = '=';
                }
                last_status = 0;
                free_command(&cmd);
                skip = (cmd.sep == SEP_OR);
                continue;
            }
        }
        take_assignments(&cmd, &es);             /* ধাপ ৪০ধ: `NAME=মান কমান্ড` — কমান্ড শেষে আগের মান ফেরে */
        env_push(&es, 1);
        if (cmd.argc > 1 && !strcmp(cmd.argv[0], "time")) {
            /* time cmd args...: কমান্ড চালিয়ে সময় দেখানো */
            long t0 = rozos_now_ms(), dt;
            int i;
            free(cmd.argv[0]);
            for (i = 0; i < cmd.argc; i++) cmd.argv[i] = cmd.argv[i + 1];
            cmd.argc--;
            {
                int save[3], r;
                if (apply_redirects(&cmd, save) == 0) {
                    r = run_builtin(cmd.argc, cmd.argv);
                    restore_fds(save);
                    if (r < 0) r = run_external(&cmd);
                    last_status = r;
                } else {
                    restore_fds(save);
                    last_status = 1;
                }
            }
            dt = rozos_now_ms() - t0;
            fprintf(stderr, "real %ld.%03lds\n", dt / 1000, dt % 1000);
            env_pop(&es);
            free_command(&cmd);
            continue;
        }
        if (cmd.argc > 0) {
            int save[3], r;
            if (apply_redirects(&cmd, save) == 0) {
                r = run_builtin(cmd.argc, cmd.argv);
                restore_fds(save);
                if (r < 0) {
                    r = run_external(&cmd);
                }
                last_status = r;
            } else {
                restore_fds(save);
                last_status = 1;
            }
        } else if (cmd.nredir) {
            /* শুধু "> file": ফাইল তৈরি/খালি */
            int save[3];
            last_status = apply_redirects(&cmd, save) < 0;
            restore_fds(save);
        }
        env_pop(&es);
        free_command(&cmd);
        skip = (cmd.sep == SEP_AND && last_status != 0) || (cmd.sep == SEP_OR && last_status == 0);
        /* set -e: && / ||-এর বাঁ দিকের ব্যর্থতায় থামে না (sh-এর মতো) */
        if (errexit && last_status != 0 && cmd.sep != SEP_AND && cmd.sep != SEP_OR) return;
    }
}

static int run_script(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[LINE_MAX_LEN];
    if (!f) {
        fprintf(stderr, "rozsh: %s: %s\n", path, strerror(errno));
        return 1;
    }
    while (fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\n")] = '\0';
        if (block_open(line)) {                  /* ধাপ ৪১ট: done পর্যন্ত লাইনগুলো একসাথে */
            char *blk = (char *)malloc(BLOCK_MAX);
            size_t bl;
            if (!blk) break;
            snprintf(blk, BLOCK_MAX, "%s", line);
            bl = strlen(blk);
            while (block_open(blk) && fgets(line, sizeof(line), f)) {
                line[strcspn(line, "\n")] = '\0';
                if (bl + strlen(line) + 2 >= BLOCK_MAX) break;
                blk[bl++] = '\n';
                strcpy(blk + bl, line);
                bl += strlen(line);
            }
            run_line(blk);
            free(blk);
        } else {
            run_line(line);
        }
        if (errexit && last_status != 0) break;
    }
    fclose(f);
    return last_status;
}

static void make_prompt(char *buf, size_t size)
{
    char cwd[LINE_MAX_LEN];
    const char *home = getenv("HOME"), *shown = cwd;
    char tmp[LINE_MAX_LEN];
    static char who[32];
    if (!getcwd(cwd, sizeof(cwd))) strcpy(cwd, "?");
    if (home && *home && strcmp(home, "/") && !strncmp(cwd, home, strlen(home)) &&
        (cwd[strlen(home)] == '/' || cwd[strlen(home)] == '\0')) {
        snprintf(tmp, sizeof(tmp), "~%s", cwd + strlen(home));
        shown = tmp;
    }
    if (!who[0]) {                               /* ধাপ ৪২ণ: আগে সবসময় "root" */
        struct passwd *pw = getpwuid(geteuid());
        if (pw) snprintf(who, sizeof(who), "%s", pw->pw_name);
        else snprintf(who, sizeof(who), "%u", (unsigned)geteuid());
    }
    snprintf(buf, size, "\x1b[92m%s@%s\x1b[0m:\x1b[94m%s\x1b[0m%s ", who, hostname, shown,
             last_status ? "\x1b[91m$\x1b[0m" : "$");
}

/* ধাপ ৪২ত: PATH না থাকলে — ~/bin নিজের home-এর */
static void default_path(void)
{
    const char *h = getenv("HOME");
    char p[LINE_MAX_LEN];
    if (getenv("PATH")) return;
    snprintf(p, sizeof(p), "/bin:/usr/bin:/usr/local/bin:%s/bin", h && *h ? h : "/home");
    setenv("PATH", p, 1);
}

int main(int argc, char **argv)
{
    char line[LINE_MAX_LEN], prompt[LINE_MAX_LEN + 64];
    struct utsname u;
    int login = argc > 1 && !strcmp(argv[1], "-l");

    if (argc > 2 && !strcmp(argv[1], "-c")) {
        /* ধাপ ১১: rozsh -c "command; command" — system() আর make এভাবে চালায় */
        interactive = 0;
        default_path();
        run_line(argv[2]);
        return last_status;
    }
    if (argc > 1 && !login) {
        interactive = 0;
        return run_script(argv[1]);
    }
    interactive = isatty(0);
    if (interactive) {
        /* ধাপ ১৪: নিজের গ্রুপ, টার্মিনালের foreground; Ctrl+C-তে shell মরে না
         * (বাইটটা read_line পায় আর লাইন বাতিল করে) */
        signal(SIGINT, SIG_IGN);
        signal(SIGQUIT, SIG_IGN);
        setpgid(0, 0);
        job_control = tcsetpgrp(0, getpgrp()) == 0;
    }
    if (uname(&u) == 0 && u.nodename[0]) {
        strncpy(hostname, u.nodename, sizeof(hostname) - 1);
    }
    default_path();
    if (!getenv("HOME")) setenv("HOME", "/home", 1);
    if (interactive) {
        history_load();
        printf("\nrozsh on %s %s - type 'help' for commands, 'ls /bin' for programs\n",
               u.sysname, u.release);
    }
    if (login) {
        struct stat st;
        char rc[LINE_MAX_LEN];
        snprintf(rc, sizeof(rc), "%s/.rozshrc", getenv("HOME"));
        if (stat(rc, &st) == 0) run_script(rc);
    }
    for (;;) {
        int n;
        if (interactive) jobs_reap(1);           /* শেষ হওয়া পেছনের কাজ: "[1]+ Done ..." */
        make_prompt(prompt, sizeof(prompt));
        n = read_line(prompt, line, sizeof(line));   /* ৩৮প: টার্মিনাল raw শুধু লেখার সময় */
        if (n < 0) break;
        if (n == 0) continue;
        if (interactive) history_add(line, 1);
        if (block_open(line)) {                  /* ধাপ ৪১ট: for … — done না আসা পর্যন্ত "> " দিয়ে আরও লাইন */
            char *blk = (char *)malloc(BLOCK_MAX);
            size_t bl;
            int ok = 1;
            if (!blk) continue;
            snprintf(blk, BLOCK_MAX, "%s", line);
            bl = strlen(blk);
            while (block_open(blk)) {
                n = read_line("> ", line, sizeof(line));
                if (n < 0) { ok = 0; break; }   /* Ctrl+D / Ctrl+C — বাতিল */
                if (bl + (size_t)n + 2 >= BLOCK_MAX) { ok = 0; break; }
                blk[bl++] = '\n';
                memcpy(blk + bl, line, (size_t)n + 1);
                bl += (size_t)n;
            }
            if (ok) run_line(blk);
            free(blk);
            continue;
        }
        run_line(line);
    }
    return last_status;
}

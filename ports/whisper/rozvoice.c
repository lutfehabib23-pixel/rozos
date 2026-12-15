/* rozOS — rozvoice: কথা থেকে লেখা (whisper ধাপ খ) — whisper প্যাকেজের জানালা
 *
 *   rozvoice              জানালা: রেকর্ডিং বা যেকোনো শব্দ/ভিডিও ফাইল বেছে "Transcribe"
 *   rozvoice FILE         ফাইলটা বেছে নিয়ে সাথে সাথে শুরু (Sound recorder-এর "Transcribe",
 *                         Files-এর ডান-ক্লিক "Transcribe to text")
 *
 * ভেতরে /usr/bin/whisper চালায় (--progress), তার লেখা pipe দিয়ে পড়ে (O_NONBLOCK, ধাপ ৩৬ঢ):
 * "progress = N%" অগ্রগতির দাগে, বাকি লেখা ফলের ঘরে (বাংলা দেখা যায় — টার্মিনালে যায় না)।
 * ভাষা Auto / বাংলা / English, মডেল (বসানোগুলো), .srt, ইংরেজিতে অনুবাদ, সময় দেখানো।
 * ফল: Copy, Save as..., rozWord-এ খোলা, ফোল্ডার খোলা। জানালায় ফাইল টেনে আনলেও চলে।
 * Stop = পুরো process group-এ SIGTERM (whisper আর তার whisper-cli দুটোই থামে)।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <dirent.h>
#include <time.h>
#include <errno.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <rozgfx.h>
#include <rozui.h>

#define RECDIR   "/home/Recordings"
#define MODELDIR "/usr/share/whisper/models"
#define MAXF     300
#define RESULT_MAX (256 * 1024)

/* ---------- ফাইলের তালিকা ---------- */
static char *fnames[MAXF];
static long fmtime[MAXF];
static int nf, fsel = -1, ftop;
static char cur_path[600];                 /* বাছাই করা ফাইল */

static int is_media(const char *n)
{
    static const char *const ext[] = { ".wav", ".mp3", ".flac", ".ogg", ".opus", ".m4a", ".aac", ".wma",
                                       ".mp4", ".mkv", ".webm", ".avi", ".mov", ".m4v", ".3gp", NULL };
    const char *d = strrchr(n, '.');
    int i;
    if (!d) return 0;
    for (i = 0; ext[i]; i++) if (!strcasecmp(d, ext[i])) return 1;
    return 0;
}

static void load_files(void)
{
    DIR *d = opendir(RECDIR);
    struct dirent *e;
    int i, j;
    for (i = 0; i < nf; i++) free(fnames[i]);
    nf = 0;
    if (!d) return;
    while ((e = readdir(d)) && nf < MAXF) {
        char p[700];
        struct stat st;
        if (e->d_name[0] == '.' || !is_media(e->d_name)) continue;
        snprintf(p, sizeof(p), RECDIR "/%s", e->d_name);
        if (stat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        fnames[nf] = strdup(e->d_name);
        fmtime[nf] = (long)st.st_mtime;
        if (fnames[nf]) nf++;
    }
    closedir(d);
    for (i = 1; i < nf; i++)                   /* নতুনটা ওপরে */
        for (j = i; j > 0 && fmtime[j] > fmtime[j - 1]; j--) {
            char *t = fnames[j]; long m = fmtime[j];
            fnames[j] = fnames[j - 1]; fmtime[j] = fmtime[j - 1];
            fnames[j - 1] = t; fmtime[j - 1] = m;
        }
}

/* ---------- মডেল ---------- */
static const char *const mnames[] = { "turbo", "small", "base", "tiny" };
static const char *const mfiles[] = { "large-v3-turbo", "small", "base", "tiny" };
static int have_model[4], any_model;

static void scan_models(void)
{
    static const char *const q[] = { "-q5_1", "-q5_0", "-q8_0", "" };
    int i, k;
    any_model = 0;
    for (i = 0; i < 4; i++) {
        have_model[i] = 0;
        for (k = 0; k < 4 && !have_model[i]; k++) {
            char p[300];
            snprintf(p, sizeof(p), MODELDIR "/ggml-%s%s.bin", mfiles[i], q[k]);
            if (access(p, R_OK) == 0) have_model[i] = 1;
        }
        any_model |= have_model[i];
    }
}

/* ---------- whisper চালানো ---------- */
static pid_t wpid = -1;
static int wfd = -1, percent, running, finished, failed, stopped;
static long t_start, t_used;
static int w_reaped, w_status;             /* প্রধান লুপের waitpid(-1) whisper-কে আগে তুলে নিলে */
static char lbuf[4096];
static int llen;
static char *result;                       /* ফলের লেখা (ui_do_textarea) */
static char status_msg[300], wrote_txt[700];

static long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void result_add(const char *line)
{
    size_t l = strlen(result), n = strlen(line);
    if (l + n + 2 >= RESULT_MAX) return;
    memcpy(result + l, line, n);
    result[l + n] = '\n';
    result[l + n + 1] = 0;
}

static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }

static void handle_line(char *s)
{
    char *p;
    while (*s == ' ') s++;
    if (!*s) return;
    if ((p = strstr(s, "progress ="))) {
        percent = atoi(p + 10);
        snprintf(status_msg, sizeof(status_msg), "Working... %d%%", percent);
        return;
    }
    if (starts(s, "read_audio_data:")) { snprintf(status_msg, sizeof(status_msg), "Loading the model and the sound..."); return; }
    if (starts(s, "whisper: reading the sound")) { snprintf(status_msg, sizeof(status_msg), "Reading the sound (ffmpeg)..."); return; }
    if (starts(s, "whisper: wrote ")) { snprintf(wrote_txt, sizeof(wrote_txt), "%s", s + 15); return; }
    if (starts(s, "whisper: Hindi")) return;
    if (starts(s, "whisper:") || starts(s, "whisper_") || starts(s, "output_") || starts(s, "main:") ||
        starts(s, "system_info") || starts(s, "ggml_") || starts(s, "error:")) {
        if (starts(s, "whisper:") || starts(s, "error:")) snprintf(status_msg, sizeof(status_msg), "%s", s);
        return;
    }
    result_add(s);
}

static void read_pipe(void)
{
    for (;;) {
        ssize_t n = read(wfd, lbuf + llen, sizeof(lbuf) - 1 - (size_t)llen);
        int i, st;
        if (n > 0) {
            llen += (int)n;
            lbuf[llen] = 0;
            for (;;) {                             /* "\n" বা "\r"-এ ভাঙা (অগ্রগতি "\r" দিয়ে আসতে পারে) */
                for (i = 0; i < llen && lbuf[i] != '\n' && lbuf[i] != '\r'; i++) { }
                if (i >= llen) break;
                lbuf[i] = 0;
                handle_line(lbuf);
                memmove(lbuf, lbuf + i + 1, (size_t)(llen - i - 1));
                llen -= i + 1;
                lbuf[llen] = 0;
            }
            if (llen >= (int)sizeof(lbuf) - 1) { lbuf[llen] = 0; handle_line(lbuf); llen = 0; }
            continue;
        }
        if (n < 0 && errno == EAGAIN) return;
        /* শেষ (n == 0) বা ভুল */
        if (llen) { lbuf[llen] = 0; handle_line(lbuf); llen = 0; }
        close(wfd);
        wfd = -1;
        if (w_reaped) st = w_status;
        else if (waitpid(wpid, &st, 0) != wpid) st = 1 << 8;
        failed = !(WIFEXITED(st) && WEXITSTATUS(st) == 0);
        w_reaped = 0;
        wpid = -1;
        running = 0;
        finished = 1;
        t_used = now_ms() - t_start;
        if (stopped) snprintf(status_msg, sizeof(status_msg), "Stopped");
        else if (failed) {
            if (!status_msg[0] || starts(status_msg, "Working") || starts(status_msg, "Loading"))
                snprintf(status_msg, sizeof(status_msg), "whisper could not finish (try another model, or help whisper)");
        } else {
            percent = 100;
            if (!result[0] && wrote_txt[0]) {        /* লেখা না এলে whisper-এর .txt থেকে */
                FILE *f = fopen(wrote_txt, "r");
                if (f) { size_t r = fread(result, 1, RESULT_MAX - 1, f); result[r] = 0; fclose(f); }
            }
            snprintf(status_msg, sizeof(status_msg), "Done in %ld.%ld s%s", t_used / 1000, (t_used % 1000) / 100,
                     result[0] ? "" : " - no speech found");
        }
        return;
    }
}

static void start_whisper(int lang, int model, int srt, int translate, int times)
{
    const char *av[24];
    int k = 0, pfd[2];
    static const char *const langs[] = { "auto", "bn", "en" };
    if (!cur_path[0] || running) return;
    av[k++] = "/usr/bin/whisper";
    av[k++] = "--progress";
    av[k++] = "-l"; av[k++] = langs[lang];
    if (model > 0) { av[k++] = "-m"; av[k++] = mnames[model - 1]; }
    if (srt) av[k++] = "--srt";
    if (translate) av[k++] = "--translate";
    if (!times) av[k++] = "--plain";
    av[k++] = cur_path;
    av[k] = NULL;
    if (pipe(pfd) < 0) { snprintf(status_msg, sizeof(status_msg), "Cannot start whisper (pipe)"); return; }
    wpid = fork();
    if (wpid < 0) { close(pfd[0]); close(pfd[1]); snprintf(status_msg, sizeof(status_msg), "Cannot start whisper"); return; }
    if (wpid == 0) {
        setpgid(0, 0);                             /* Stop-এ পুরো দলকে থামানো যায় */
        dup2(pfd[1], 1);
        dup2(pfd[1], 2);
        close(pfd[0]);
        close(pfd[1]);
        execv(av[0], (char *const *)av);
        _exit(127);
    }
    setpgid(wpid, wpid);
    close(pfd[1]);
    wfd = pfd[0];
    fcntl(wfd, F_SETFL, fcntl(wfd, F_GETFL) | O_NONBLOCK);
    result[0] = 0;
    llen = 0;
    percent = 0;
    running = 1;
    finished = failed = stopped = 0;
    wrote_txt[0] = 0;
    w_reaped = 0;
    t_start = now_ms();
    snprintf(status_msg, sizeof(status_msg), "Starting...");
}

static void stop_whisper(void)
{
    if (!running || wpid <= 0) return;
    stopped = 1;
    kill(-wpid, SIGTERM);
    snprintf(status_msg, sizeof(status_msg), "Stopping...");
}

/* ---------- আঁকা ---------- */
static void card(gfx_surface *s, const struct ui_theme *T, int x, int y, int w, int h)
{
    int r = T->radius > 0 ? T->radius + 2 : 0;
    gfx_fill_round_rect(s, x, y, w, h, r, T->face);
    gfx_round_rect(s, x, y, w, h, r, T->line);
}

/* আধুনিক বড় বোতাম (accent রং) — ক্লিক হলে 1 */
static int big_button(ui_ctx *u, const struct ui_theme *T, int x, int y, int w, int h, const char *label, int enabled, uint32_t col)
{
    int hov = enabled && ui_hover(u, x, y, w, h), r = T->radius > 0 ? h / 2 : 3;
    uint32_t c = !enabled ? T->face_down : col;
    gfx_fill_round_rect(u->s, x, y, w, h, r, c);
    if (hov) gfx_round_rect(u->s, x, y, w, h, r, T->text);
    ui_label_center(u->s, x, y, w, h, label, enabled ? GFX_RGB(255, 255, 255) : T->text_dim);
    return enabled && ui_clicked(u, x, y, w, h);
}

static void progress_bar(gfx_surface *s, const struct ui_theme *T, int x, int y, int w, int h, int pc, int busy, long t)
{
    int r = h / 2, fill;
    gfx_fill_round_rect(s, x, y, w, h, r, T->field);
    if (pc > 0) {
        fill = (w * pc) / 100;
        if (fill < h) fill = h;
        gfx_fill_round_rect(s, x, y, fill, h, r, T->accent);
    } else if (busy) {                             /* মডেল লোড হচ্ছে — চলমান একটা দাগ */
        int seg = w / 5, pos = (int)((t / 12) % (w + seg)) - seg;
        int a = pos < 0 ? 0 : pos, b = pos + seg > w ? w : pos + seg;
        if (b > a) gfx_fill_round_rect(s, x + a, y, b - a, h, r, T->accent);
    }
}

static const char *base_name(const char *p)
{
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

static void launch2(const char *prog, const char *arg)
{
    const char *av[3];
    av[0] = prog; av[1] = arg; av[2] = NULL;
    ui_launch(av, NULL);
}

static void choose(const char *path)
{
    int i;
    snprintf(cur_path, sizeof(cur_path), "%s", path);
    if (!strncmp(path, RECDIR "/", sizeof(RECDIR)))      /* তালিকায় থাকলে সেটা দাগানো */
        for (i = 0; i < nf; i++) if (!strcmp(path + sizeof(RECDIR), fnames[i])) { fsel = i; break; }
    finished = 0;
    status_msg[0] = 0;
    percent = 0;
}

static int save_result(const char *path)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(result, f);
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    int lang = 0, model = 0, srt = 0, translate = 0, times = 0, autostart = 0;
    static const char *const lang_names[] = { "Auto", "Bangla (\xe0\xa6\xac\xe0\xa6\xbe\xe0\xa6\x82\xe0\xa6\xb2\xe0\xa6\xbe)", "English" };
    gfx_font *big;

    result = calloc(1, RESULT_MAX);
    if (!result) return 1;
    if (gfx_init_window("rozVoice - speech to text", 860, 600) < 0) {
        fprintf(stderr, "rozvoice: needs the desktop (in a terminal: whisper FILE)\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    big = gfx_font_system(0, 22);
    load_files();
    scan_models();
    if (argc > 1 && argv[1][0]) {
        char p[600];
        if (argv[1][0] != '/') {
            char cwd[400] = "";
            if (!getcwd(cwd, sizeof(cwd))) cwd[0] = 0;
            snprintf(p, sizeof(p), "%s/%s", cwd, argv[1]);
        } else snprintf(p, sizeof(p), "%s", argv[1]);
        choose(p);
        autostart = any_model;
    }
    {                                              /* বাংলা রেকর্ডিং বেশি — conf-এ lang=bn থাকলে সেটা */
        char cp[300], line[200];
        const char *h = getenv("HOME");
        FILE *f;
        snprintf(cp, sizeof(cp), "%s/.config/whisper.conf", h && h[0] ? h : "/home");
        if ((f = fopen(cp, "r"))) {
            while (fgets(line, sizeof(line), f)) {
                if (!strncmp(line, "lang=bn", 7)) lang = 1;
                else if (!strncmp(line, "lang=en", 7)) lang = 2;
            }
            fclose(f);
        }
    }

    while (ui_run(u)) {
        const struct ui_theme *T = ui_theme_get();
        gfx_surface *s = u->s;
        int W = u->w, H = u->h, LW = 270, gx = 16, x, y, i;
        char line[700];

        if (running) read_pipe();
        if (u->closing) {
            if (running) stop_whisper();
            ui_quit(u);
        }
        if (u->drop) {                             /* টেনে আনা ফাইল */
            char **list;
            int n = ui_drop_files(&list);
            if (n > 0 && !running) {
                choose(list[0]);
                if (any_model) autostart = 1;
            }
            if (n > 0) ui_drop_free(list, n);
        }
        if (autostart && !running) { autostart = 0; start_whisper(lang, model, srt, translate, times); }

        gfx_clear(s, T->window_bg);
        /* ---- মাথা ---- */
        ui_draw_icon(s, gx, 14, 40, "rozvoice", 'y');
        gfx_text(s, big ? big : NULL, gx + 54, 14, "Speech to text", T->text);
        gfx_text(s, NULL, gx + 54, 40, "whisper on your computer - no internet needed. Bangla, English and more.", T->text_dim);

        /* ---- বাঁয়ে: রেকর্ডিং ---- */
        y = 72;
        card(s, T, gx, y, LW, H - y - 16);
        gfx_text(s, NULL, gx + 14, y + 12, "Recordings", T->text);
        {
            const char *items[MAXF];
            int r;
            for (i = 0; i < nf; i++) items[i] = fnames[i];
            r = ui_do_list(u, gx + 10, y + 36, LW - 20, H - y - 16 - 36 - 96, items, nf, &fsel, &ftop);
            if (r && fsel >= 0 && fsel < nf && !running) {
                snprintf(line, sizeof(line), RECDIR "/%s", fnames[fsel]);
                choose(line);
                if (r == 2 && any_model) autostart = 1;
            }
        }
        if (!nf) gfx_text(s, NULL, gx + 20, y + 46, "No recordings yet", T->text_dim);
        if (ui_do_button(u, gx + 10, H - 16 - 84, LW - 20, 30, "Choose a file...") && !running) {
            char p[600];
            snprintf(p, sizeof(p), "%s", cur_path[0] ? cur_path : "/home");
            if (ui_filedlg("Choose a sound or video file", p, sizeof(p), 0)) choose(p);
        }
        if (ui_do_button(u, gx + 10, H - 16 - 46, (LW - 30) / 2, 30, "Refresh")) { load_files(); scan_models(); }
        if (ui_do_button(u, gx + 20 + (LW - 30) / 2, H - 16 - 46, (LW - 30) / 2, 30, "Recorder")) launch2("/bin/rozrec", NULL);

        /* ---- ডানে: বিকল্প ---- */
        x = gx + LW + 14;
        {
            int CW = W - x - gx, cy = 72;
            card(s, T, x, cy, CW, 150);
            gfx_text(s, NULL, x + 14, cy + 12, "File:", T->text_dim);
            if (cur_path[0]) {
                snprintf(line, sizeof(line), "%s", base_name(cur_path));
                gfx_text(s, NULL, x + 56, cy + 12, line, T->text);
            } else gfx_text(s, NULL, x + 56, cy + 12, "choose a recording on the left, or drop a file here", T->text_dim);

            gfx_text(s, NULL, x + 14, cy + 42, "Language", T->text_dim);
            for (i = 0; i < 3; i++) ui_do_radio(u, x + 100 + i * 150, cy + 40, lang_names[i], &lang, i);

            gfx_text(s, NULL, x + 14, cy + 70, "Model", T->text_dim);
            ui_do_radio(u, x + 100, cy + 68, "Best", &model, 0);
            {
                int mx = x + 170;
                for (i = 0; i < 4; i++) {
                    if (!have_model[i]) continue;
                    ui_do_radio(u, mx, cy + 68, mnames[i], &model, i + 1);
                    mx += 90;
                }
                if (!any_model) gfx_text(s, NULL, mx, cy + 70, "no model - rozpkg install whisper-model-turbo", GFX_RGB(230, 120, 60));
            }
            ui_do_check(u, x + 14, cy + 100, "Subtitles (.srt)", &srt);
            ui_do_check(u, x + 174, cy + 100, "Translate to English", &translate);
            ui_do_check(u, x + 374, cy + 100, "Show times", &times);
            gfx_text(s, NULL, x + 14, cy + 126,
                     lang == 1 ? "Bangla: turbo writes Bangla best; small may use Hindi spelling." : "Best = the biggest model you installed.",
                     T->text_dim);

            /* ---- শুরু / থামা + অগ্রগতি ---- */
            cy += 164;
            if (running) {
                if (big_button(u, T, x, cy, 150, 38, "Stop", 1, GFX_RGB(200, 60, 55))) stop_whisper();
            } else if (big_button(u, T, x, cy, 150, 38, "Transcribe", cur_path[0] && any_model, T->accent)) {
                start_whisper(lang, model, srt, translate, times);
            }
            if (u->key == '\r' && !running && cur_path[0] && any_model && u->focus == 0) {
                u->key = 0;
                start_whisper(lang, model, srt, translate, times);
            }
            progress_bar(s, T, x + 166, cy + 13, CW - 166 - 70, 12, percent, running, now_ms());
            if (running) {
                long t = (now_ms() - t_start) / 1000;
                snprintf(line, sizeof(line), "%ld:%02ld", t / 60, t % 60);
                gfx_text(s, NULL, x + CW - 60, cy + 10, line, T->text_dim);
            } else if (finished && !failed && !stopped) gfx_text(s, NULL, x + CW - 60, cy + 10, "100%", T->text_dim);
            if (status_msg[0]) gfx_text(s, NULL, x + 166, cy + 28, status_msg, failed ? GFX_RGB(230, 110, 90) : T->text_dim);

            /* ---- ফল ---- */
            cy += 56;
            {
                int th = H - cy - 16 - 46;
                card(s, T, x, cy, CW, th + 46);
                gfx_text(s, NULL, x + 14, cy + 10, "Text", T->text);
                if (th > 60) ui_do_textarea(u, x + 10, cy + 32, CW - 20, th - 22, result, RESULT_MAX);
                {
                    int by = cy + th + 14 - 6, bx = x + 10, has = result[0] != 0;
                    if (ui_do_button(u, bx, by, 90, 28, "Copy") && has) {
                        ui_clip_set(result, (int)strlen(result));
                        snprintf(status_msg, sizeof(status_msg), "Copied - paste it anywhere (Ctrl+V)");
                    }
                    bx += 98;
                    if (ui_do_button(u, bx, by, 110, 28, "Save as...") && has) {
                        char p[700];
                        const char *d;
                        snprintf(p, sizeof(p), "%s", cur_path[0] ? cur_path : "/home/text.wav");
                        d = strrchr(p, '.');
                        if (d && !strchr(d, '/')) p[d - p] = 0;
                        strncat(p, ".txt", sizeof(p) - strlen(p) - 1);
                        if (ui_filedlg("Save the text", p, sizeof(p), 1)) {
                            if (save_result(p) == 0) snprintf(status_msg, sizeof(status_msg), "Saved: %s", p);
                            else snprintf(status_msg, sizeof(status_msg), "Cannot save %s", p);
                        }
                    }
                    bx += 118;
                    if (access("/usr/bin/rozword", X_OK) == 0) {
                        if (ui_do_button(u, bx, by, 140, 28, "Open in rozWord") && has) {
                            char p[100];
                            snprintf(p, sizeof(p), "/tmp/rozvoice-%d.txt", (int)getpid());
                            if (save_result(p) == 0) launch2("/usr/bin/rozword", p);
                        }
                        bx += 148;
                    }
                    if (ui_do_button(u, bx, by, 120, 28, "Open folder") && cur_path[0]) {
                        char d[600];
                        char *sl;
                        snprintf(d, sizeof(d), "%s", cur_path);
                        sl = strrchr(d, '/');
                        if (sl && sl != d) *sl = 0;
                        launch2("/bin/files", d);
                    }
                }
            }
        }
        if (u->key == 27 && !running) ui_quit(u);
        {                                          /* খোলা প্রোগ্রামগুলোর (rozword, files) — whisper-এরটা রেখে দেওয়া */
            pid_t z;
            int st;
            while ((z = waitpid(-1, &st, WNOHANG)) > 0)
                if (z == wpid) { w_reaped = 1; w_status = st; }
        }
        u->tick_ms = running ? 100 : 0;
    }
    if (running) stop_whisper();
    if (big) gfx_font_free(big);
    gfx_quit();
    return 0;
}

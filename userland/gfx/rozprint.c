/*
 * rozprint — "Print" অ্যাপ (ধাপ ৩৮ব)
 *
 * ছবি বাছাই করে (বা Files থেকে টেনে এনে) প্রিন্ট: ওপরে/নিচে লেখা (বাংলাও), ৯০° ঘোরানো,
 * গাঢ়ত্ব আর উজ্জ্বলতা, লেখার মাপ, কপি সংখ্যা, প্রিন্টার বাছাই/যোগ। বাঁয়ে বড় প্রিভিউ — কাগজে ঠিক
 * যে ডটগুলো ছাপা হবে সেগুলোই (১-বিট)।
 *
 * নিজে কিছু আঁকে না বা প্রিন্টারের সাথে কথা বলে না — সব `print` প্রোগ্রামের কাজ (এক জায়গায় নিয়ম):
 *   প্রিভিউ:  print -p P [opts] -o /tmp/.rozprint-PID.png ...
 *   ছাপা:     print -p P [opts] ...   → stdout/stderr-এর লাইন = অগ্রগতি ("Connecting…", "40%", …)
 *   তালিকা:   print --list / --add NAME escpos-bt ADDRESS / --default NAME / --remove NAME
 * ড্রাইভার ভিত্তিক — নতুন প্রিন্টার (আসল প্রিন্টার) এলে শুধু ড্রাইভার যোগ হবে, অ্যাপ একই থাকবে।
 * `rozprint PICTURE` = সেই ছবি নিয়ে খোলে। help rozprint
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <rozgfx.h>
#include <rozui.h>
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define PRINT   "/bin/print"
#define MAXPR   32
#define TXTSZ   2000
#define RPANEL  300

static char picture[512], above[TXTSZ], below[TXTSZ];
static int rot, bright, dark, tsize = 24, copies = 1;
static char prn[MAXPR][64];
static int nprn, cur = -1;                       /* cur = -1: print-এর নিজের default */
static char tmp_a[64], tmp_b[64], tmp_png[64], job_a[64], job_b[64];   /* প্রিভিউ আর ছাপার আলাদা */
static char status[300], pr_last[300];        /* pr_last = ছাপার শেষ বার্তা (না হলে কারণটা) */
static int pct = -1;

/* প্রিভিউ */
static gfx_surface *pv;
static pid_t pv_pid;
static int pv_dirty = 1, pv_scroll;
static long pv_changed;
static char pv_err[300];
static int pv_errfd = -1;

/* ছাপা */
static pid_t pr_pid;
static int pr_fd = -1;
static char pr_buf[512];
static int pr_n;

/* ---------- print চালানো ---------- */
static int run_capture(char *const argv[], char *out, int size)   /* অপেক্ষা করে; ফেরত exit code */
{
    int fd[2], n = 0, st = 0;
    pid_t p;
    if (pipe(fd) < 0) return -1;
    p = fork();
    if (p == 0) {
        dup2(fd[1], 1); dup2(fd[1], 2); close(fd[0]); close(fd[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(fd[1]);
    if (out && size > 0) out[0] = 0;
    for (;;) {
        char tmp[256];
        int r = (int)read(fd[0], tmp, sizeof tmp);
        if (r <= 0) break;
        if (out && n < size - 1) {
            int k = r < size - 1 - n ? r : size - 1 - n;
            memcpy(out + n, tmp, (size_t)k);
            n += k; out[n] = 0;
        }
    }
    close(fd[0]);
    if (p < 0) return -1;
    if (waitpid(p, &st, 0) != p || !WIFEXITED(st)) return -1;
    return WEXITSTATUS(st);
}

static void load_printers(void)
{
    char out[4096], *l, *save = NULL, old[64] = "";
    char *av[] = { PRINT, "--list", NULL };
    int i;
    if (cur >= 0) snprintf(old, sizeof old, "%s", prn[cur]);
    nprn = 0; cur = -1;
    if (run_capture(av, out, sizeof out) != 0) return;
    for (l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char name[64];
        if ((l[0] != '*' && l[0] != ' ') || l[1] != ' ' || nprn >= MAXPR) continue;
        if (sscanf(l + 2, "%63s", name) != 1) continue;
        snprintf(prn[nprn], sizeof prn[0], "%s", name);
        if (l[0] == '*' && !old[0]) cur = nprn;
        nprn++;
    }
    for (i = 0; old[0] && i < nprn; i++) if (!strcmp(prn[i], old)) cur = i;
}

static int write_text(const char *path, const char *t)
{
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(t, f);
    return fclose(f);
}

static int has_text(const char *t)
{
    for (; *t; t++) if (!isspace((unsigned char)*t)) return 1;
    return 0;
}

/* print-এর arguments (প্রিভিউ = out PNG) — ফেরত সংখ্যা */
static int build_args(char **av, char nums[][16], const char *png)
{
    const char *fa = png ? tmp_a : job_a, *fb = png ? tmp_b : job_b;
    int n = 0;
    av[n++] = PRINT;
    if (cur >= 0) { av[n++] = "-p"; av[n++] = prn[cur]; }
    snprintf(nums[0], 16, "%d", tsize); av[n++] = "-s"; av[n++] = nums[0];
    if (dark > 0) { snprintf(nums[1], 16, "%d", dark); av[n++] = "-d"; av[n++] = nums[1]; }
    if (bright) { snprintf(nums[2], 16, "%d", bright); av[n++] = "-b"; av[n++] = nums[2]; }
    if (rot) av[n++] = "--rotate";
    if (!png && copies > 1) { snprintf(nums[3], 16, "%d", copies); av[n++] = "-c"; av[n++] = nums[3]; }
    if (png) { av[n++] = "-o"; av[n++] = (char *)png; }
    if (has_text(above) && write_text(fa, above) == 0) av[n++] = (char *)fa;
    if (picture[0]) av[n++] = picture;
    if (has_text(below) && write_text(fb, below) == 0) av[n++] = (char *)fb;
    av[n] = NULL;
    return n;
}

static int nothing(void) { return !picture[0] && !has_text(above) && !has_text(below); }

static void preview_start(void)
{
    char *av[24], nums[4][16];
    int fd[2];
    if (pv_pid > 0) return;                       /* আগেরটা শেষ হলে আবার */
    pv_dirty = 0;
    pv_err[0] = 0;
    if (nothing()) { if (pv) { gfx_surface_free(pv); pv = NULL; } return; }
    build_args(av, nums, tmp_png);
    unlink(tmp_png);
    if (pipe(fd) < 0) return;
    pv_pid = fork();
    if (pv_pid == 0) {
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) dup2(nul, 1);
        dup2(fd[1], 2); close(fd[0]); close(fd[1]);
        execv(PRINT, av);
        fprintf(stderr, "cannot run print\n");
        _exit(127);
    }
    close(fd[1]);
    if (pv_pid < 0) { close(fd[0]); pv_pid = 0; return; }
    fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
    pv_errfd = fd[0];
}

static void preview_poll(void)
{
    int st = 0;
    if (pv_errfd >= 0) {
        int l = (int)strlen(pv_err), r;
        r = (int)read(pv_errfd, pv_err + l, sizeof pv_err - 1 - (size_t)l);
        if (r > 0) pv_err[l + r] = 0;
    }
    if (pv_pid <= 0 || waitpid(pv_pid, &st, WNOHANG) != pv_pid) return;
    pv_pid = 0;
    if (pv_errfd >= 0) {
        int l = (int)strlen(pv_err), r = (int)read(pv_errfd, pv_err + l, sizeof pv_err - 1 - (size_t)l);
        if (r > 0) pv_err[l + r] = 0;
        close(pv_errfd); pv_errfd = -1;
    }
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) {
        gfx_surface *n = gfx_load_image(tmp_png);
        if (n) { if (pv) gfx_surface_free(pv); pv = n; pv_err[0] = 0; }
    } else if (pv) { gfx_surface_free(pv); pv = NULL; }
    unlink(tmp_png);
    pv_err[strcspn(pv_err, "\n")] = 0;
}

static void changed(long now) { pv_dirty = 1; pv_changed = now; }

static void print_start(void)
{
    char *av[24], nums[4][16];
    int fd[2];
    if (pr_pid > 0 || nothing()) return;
    build_args(av, nums, NULL);
    if (pipe(fd) < 0) { snprintf(status, sizeof status, "Cannot start: %s", strerror(errno)); return; }
    pr_pid = fork();
    if (pr_pid == 0) {
        dup2(fd[1], 1); dup2(fd[1], 2); close(fd[0]); close(fd[1]);
        execv(PRINT, av);
        printf("print: cannot run %s\n", PRINT);
        _exit(127);
    }
    close(fd[1]);
    if (pr_pid < 0) { close(fd[0]); pr_pid = 0; snprintf(status, sizeof status, "Cannot start print"); return; }
    fcntl(fd[0], F_SETFL, fcntl(fd[0], F_GETFL) | O_NONBLOCK);
    pr_fd = fd[0]; pr_n = 0;
    pct = 0;
    pr_last[0] = 0;
    snprintf(status, sizeof status, "Starting...");
}

static void print_line(char *l)
{
    int v;
    char *p = l;
    while (*p == ' ') p++;
    if (!*p) return;
    if (!strncmp(p, "print: ", 7)) p += 7;
    if (sscanf(p, "%d%%", &v) == 1 && strchr(p, '%')) { pct = v; snprintf(status, sizeof status, "Sending... %d%%", v); return; }
    if (strncmp(p, "not printed", 11)) snprintf(pr_last, sizeof pr_last, "%s", p);
    snprintf(status, sizeof status, "%s", p);
}

static void print_poll(void)
{
    int st = 0;
    if (pr_fd >= 0) {
        for (;;) {
            int r = (int)read(pr_fd, pr_buf + pr_n, sizeof pr_buf - 1 - (size_t)pr_n);
            char *nl;
            if (r <= 0) break;
            pr_n += r; pr_buf[pr_n] = 0;
            while ((nl = strchr(pr_buf, '\n')) != NULL) {
                *nl = 0;
                print_line(pr_buf);
                memmove(pr_buf, nl + 1, strlen(nl + 1) + 1);
                pr_n = (int)strlen(pr_buf);
            }
            if (pr_n >= (int)sizeof pr_buf - 1) { print_line(pr_buf); pr_n = 0; pr_buf[0] = 0; }
        }
    }
    if (pr_pid <= 0 || waitpid(pr_pid, &st, WNOHANG) != pr_pid) return;
    pr_pid = 0;
    unlink(job_a); unlink(job_b);
    if (pr_fd >= 0) {
        char tmp[512];
        int r = (int)read(pr_fd, tmp, sizeof tmp - 1);
        if (r > 0) { tmp[r] = 0; snprintf(pr_buf + pr_n, sizeof pr_buf - (size_t)pr_n, "%s", tmp); }
        if (pr_buf[0]) { char *s = pr_buf, *nl; while ((nl = strchr(s, '\n'))) { *nl = 0; print_line(s); s = nl + 1; } print_line(s); }
        close(pr_fd); pr_fd = -1;
    }
    if (WIFEXITED(st) && WEXITSTATUS(st) == 0) { pct = 100; snprintf(status, sizeof status, "Printed"); }
    else {
        pct = -1;
        if (pr_last[0] && strncmp(pr_last, "Connecting", 10)) snprintf(status, sizeof status, "Not printed: %s", pr_last);
        else snprintf(status, sizeof status, "Not printed - is the printer on and paired?");
    }
}

/* ---------- প্রিন্টার মেনু ---------- */
static void add_bluetooth(ui_ctx *u)
{
    char out[8192], *l, *save = NULL, addr[MAXPR][32], name[MAXPR][64], nm[64], msg[300], cmd_out[400];
    struct ui_menuitem it[MAXPR];
    char *av[] = { "/bin/bt", "devices", NULL };
    int n = 0, i, pick;
    if (run_capture(av, out, sizeof out) < 0) { ui_msgbox("Print", "Bluetooth is not running.", UI_MB_OK | UI_MB_WARN); return; }
    for (l = strtok_r(out, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        char a[32], type[16], rssi[8], kind[32], state[16];
        int off = 0;
        if (n >= MAXPR || sscanf(l, "%31s %15s %7s %31s %15s %n", a, type, rssi, kind, state, &off) < 5) continue;
        if (strlen(a) != 17 || a[2] != ':' || strcmp(type, "classic")) continue;
        if (strcmp(state, "paired") && strcmp(state, "connected")) continue;
        snprintf(addr[n], sizeof addr[0], "%s", a);
        snprintf(name[n], sizeof name[0], "%s", l + off);
        it[n].label = name[n]; it[n].shortcut = NULL; it[n].id = n + 1;
        n++;
    }
    if (!n) {
        ui_msgbox("Add a Bluetooth printer",
                  "No paired Bluetooth printer.\n\nTurn the printer on, then pair it once in a terminal:\n"
                  "  bt scan\n  bt pair NAME      (PIN 0000 if it asks)\n\nOr in Settings > Bluetooth.", UI_MB_OK | UI_MB_INFO);
        return;
    }
    pick = ui_popup_menu(it, n, u->mx, u->my);
    if (pick <= 0) return;
    i = pick - 1;
    snprintf(nm, sizeof nm, "%s", name[i]);
    for (l = nm; *l; l++) if (*l == ' ' || *l == '\t' || *l == '=' || *l == '#') *l = '-';
    if (!ui_inputbox("Add a Bluetooth printer", "A name for this printer:", nm, sizeof nm) || !nm[0]) return;
    for (l = nm; *l; l++) if (*l == ' ' || *l == '\t' || *l == '=' || *l == '#') *l = '-';
    {
        char *a2[] = { PRINT, "--add", nm, "escpos-bt", addr[i], NULL };
        if (run_capture(a2, cmd_out, sizeof cmd_out) != 0) {
            snprintf(msg, sizeof msg, "Could not add the printer:\n%s", cmd_out);
            ui_msgbox("Print", msg, UI_MB_OK | UI_MB_ERROR);
            return;
        }
    }
    load_printers();
    for (i = 0; i < nprn; i++) if (!strcmp(prn[i], nm)) cur = i;
}

static void printer_menu(ui_ctx *u, int x, int y)
{
    struct ui_menuitem it[MAXPR + 6];
    static char lab[MAXPR][80];
    int n = 0, i, pick;
    for (i = 0; i < nprn; i++) {
        snprintf(lab[i], sizeof lab[0], "%s%s", i == cur ? "> " : "   ", prn[i]);
        it[n].label = lab[i]; it[n].shortcut = NULL; it[n].id = i + 1; n++;
    }
    if (nprn) { it[n].label = "-"; it[n].shortcut = NULL; it[n].id = 0; n++; }
    it[n].label = "Add a Bluetooth printer..."; it[n].shortcut = NULL; it[n].id = 100; n++;
    it[n].label = "Make this the default printer"; it[n].shortcut = NULL; it[n].id = cur >= 0 ? 101 : -101; n++;
    it[n].label = "Remove this printer"; it[n].shortcut = NULL; it[n].id = cur >= 0 ? 102 : -102; n++;
    pick = ui_popup_menu(it, n, x, y);
    if (pick >= 1 && pick <= nprn) { cur = pick - 1; changed(u->now); return; }
    if (pick == 100) { add_bluetooth(u); changed(u->now); return; }
    if (pick == 101 && cur >= 0) {
        char *av[] = { PRINT, "--default", prn[cur], NULL };
        run_capture(av, NULL, 0);
        snprintf(status, sizeof status, "%s is now the default printer", prn[cur]);
        return;
    }
    if (pick == 102 && cur >= 0) {
        char q[200];
        snprintf(q, sizeof q, "Remove the printer \"%s\" from the list?", prn[cur]);
        if (ui_msgbox("Print", q, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
            char *av[] = { PRINT, "--remove", prn[cur], NULL };
            run_capture(av, NULL, 0);
            cur = -1;
            load_printers();
            changed(u->now);
        }
    }
}

/* ---------- আঁকা ---------- */
static void draw_preview(ui_ctx *u, int x, int y, int w, int h)
{
    const struct ui_theme *T = ui_theme_get();
    gfx_surface *s = u->s;
    int pw, ph, px, total, maxs;
    ui_sunken(s, x, y, w, h, T->line);
    gfx_fill_rect(s, x + 2, y + 2, w - 4, h - 4, 0xFF5A5F66);
    pw = w - 60;
    if (pw > 384 * 2) pw = 384 * 2;
    if (pw < 100) pw = w - 8;
    px = x + (w - pw) / 2;
    if (!pv) {
        gfx_fill_rect(s, px, y + 16, pw, h - 32, 0xFFFDFDFB);
        if (pv_pid > 0) ui_label_center(s, px, y + 16, pw, h - 32, "Making the preview...", 0xFF707070);
        else if (pv_err[0]) ui_label_center(s, px, y + 16, pw, h - 32, pv_err, 0xFFB03030);
        else ui_label_center(s, px, y + 16, pw, h - 32, "Choose a picture or write some text", 0xFF808080);
        return;
    }
    ph = (int)((long)pv->h * pw / (pv->w > 0 ? pv->w : 1));
    total = ph + 48;
    maxs = total - (h - 4) > 0 ? total - (h - 4) : 0;
    if (ui_hover(u, x, y, w, h) && u->wheel) pv_scroll += u->wheel * 60;
    if (pv_scroll > maxs) pv_scroll = maxs;
    if (pv_scroll < 0) pv_scroll = 0;
    s->clip_x = x + 2; s->clip_y = y + 2; s->clip_w = w - 4; s->clip_h = h - 4;
    gfx_fill_rect(s, px + 4, y + 12 - pv_scroll + 4, pw, ph + 24, 0xFF3A3E44);       /* ছায়া */
    gfx_fill_rect(s, px, y + 12 - pv_scroll, pw, ph + 24, 0xFFFDFDFB);              /* কাগজ */
    gfx_blit_scaled(s, px, y + 24 - pv_scroll, pw, ph, pv);
    s->clip_x = 0; s->clip_y = 0; s->clip_w = s->w; s->clip_h = s->h;
    if (maxs > 0) ui_do_vscroll(u, x + w - 18, y + 2, 16, h - 4, &pv_scroll, total, h - 4);
}

int main(int argc, char **argv)
{
    ui_ctx U, *u = &U;
    const struct ui_theme *T;
    char lab[160];

    snprintf(tmp_a, sizeof tmp_a, "/tmp/.rozprint-%d-a.txt", (int)getpid());
    snprintf(tmp_b, sizeof tmp_b, "/tmp/.rozprint-%d-b.txt", (int)getpid());
    snprintf(tmp_png, sizeof tmp_png, "/tmp/.rozprint-%d.png", (int)getpid());
    snprintf(job_a, sizeof job_a, "/tmp/.rozprint-%d-ja.txt", (int)getpid());
    snprintf(job_b, sizeof job_b, "/tmp/.rozprint-%d-jb.txt", (int)getpid());
    if (argc > 1 && argv[1][0] != '-') snprintf(picture, sizeof picture, "%s", argv[1]);
    if (gfx_init_window("Print", 900, 640) != 0) { fprintf(stderr, "rozprint: needs the desktop\n"); return 1; }
    ui_init(u);
    load_printers();
    while (ui_run(u)) {
        int W = u->w, H = u->h, rx = W - RPANEL, y, bw;
        T = ui_theme_get();
        u->tick_ms = (pv_pid > 0 || pr_pid > 0 || pv_dirty) ? 100 : 0;
        preview_poll();
        print_poll();
        if (pv_dirty && u->now - pv_changed > 350) preview_start();
        gfx_clear(u->s, T->window_bg);

        /* টেনে আনা ছবি */
        if (u->drop) {
            char **list = NULL;
            int n = ui_drop_files(&list);
            if (n > 0) { snprintf(picture, sizeof picture, "%s", list[0]); rot = 0; pv_scroll = 0; changed(u->now); }
            if (list) ui_drop_free(list, n);
        }

        draw_preview(u, 10, 10, rx - 20, H - 20);

        /* ডান পাশ */
        y = 12;
        bw = RPANEL - 16;
        ui_label(u->s, rx, y, "Picture", T->text_dim);
        y += 20;
        if (ui_do_tool(u, rx, y, 92, 30, "image-file", 'i', "Choose")) {
            char p[512];
            snprintf(p, sizeof p, "%s", picture[0] ? picture : roz_home("Pictures"));
            if (access(p, F_OK) != 0) snprintf(p, sizeof p, "%s", roz_home(""));
            if (ui_filedlg("Choose a picture", p, sizeof p, 0)) {
                snprintf(picture, sizeof picture, "%s", p);
                rot = 0; pv_scroll = 0; changed(u->now);
            }
        }
        if (ui_do_tool(u, rx + 96, y, 92, 30, NULL, 'r', "Rotate")) { rot = !rot; changed(u->now); }
        if (picture[0] && ui_do_tool(u, rx + 192, y, 92, 30, "delete", 'm', "Remove")) { picture[0] = 0; rot = 0; changed(u->now); }
        y += 34;
        {
            const char *b = strrchr(picture, '/');
            snprintf(lab, sizeof lab, "%s%s", picture[0] ? (b ? b + 1 : picture) : "(no picture - drop one here)", rot ? "  (turned)" : "");
            ui_label(u->s, rx, y, lab, picture[0] ? T->text : T->text_dim);
        }
        y += 24;

        ui_label(u->s, rx, y, "Text above", T->text_dim);
        y += 18;
        if (ui_do_textarea(u, rx, y, bw, 52, above, sizeof above)) changed(u->now);
        y += 58;
        ui_label(u->s, rx, y, "Text below", T->text_dim);
        y += 18;
        if (ui_do_textarea(u, rx, y, bw, 52, below, sizeof below)) changed(u->now);
        y += 60;

        snprintf(lab, sizeof lab, "Text size: %d", tsize);
        ui_label(u->s, rx, y, lab, T->text);
        y += 18;
        if (ui_do_slider(u, rx, y, bw, &tsize, 12, 72)) changed(u->now);
        y += 26;
        snprintf(lab, sizeof lab, "Brightness: %+d", bright);
        ui_label(u->s, rx, y, lab, T->text);
        y += 18;
        if (ui_do_slider(u, rx, y, bw, &bright, -100, 100)) changed(u->now);
        y += 26;
        if (dark > 0) snprintf(lab, sizeof lab, "Darkness: %d", dark);
        else snprintf(lab, sizeof lab, "Darkness: the printer's");
        ui_label(u->s, rx, y, lab, T->text);
        y += 18;
        ui_do_slider(u, rx, y, bw, &dark, 0, 40);          /* শুধু ছাপায় — প্রিভিউ বদলায় না */
        y += 30;

        ui_label(u->s, rx, y + 6, "Printer", T->text_dim);
        if (ui_do_tool(u, rx + 70, y, bw - 70, 30, "rozprint", 'p', cur >= 0 ? prn[cur] : "Default printer"))
            printer_menu(u, rx + 70, y + 30);
        y += 38;
        ui_label(u->s, rx, y + 6, "Copies", T->text_dim);
        if (ui_do_button(u, rx + 70, y, 30, 28, "-") && copies > 1) copies--;
        snprintf(lab, sizeof lab, "%d", copies);
        ui_label_center(u->s, rx + 102, y, 36, 28, lab, T->text);
        if (ui_do_button(u, rx + 140, y, 30, 28, "+") && copies < 50) copies++;
        y += 40;

        if (pr_pid > 0) {
            ui_button(u->s, rx, y, bw, 40, "Printing...", UI_DISABLED);
            if (ui_do_button(u, rx, y + 46, bw, 26, "Stop")) { kill(pr_pid, SIGTERM); snprintf(status, sizeof status, "Stopped"); }
        } else if (ui_do_tool(u, rx, y, bw, 40, "rozprint", 'p', "Print") || u->key == 16) {                 /* Ctrl+P */
            if (nothing()) snprintf(status, sizeof status, "Nothing to print - choose a picture or write some text");
            else print_start();
        }
        y += 78;
        if (pct >= 0 && pr_pid > 0) { ui_progress(u->s, rx, y, bw, 10, pct); y += 16; }
        if (status[0]) {
            char line[60];
            const char *p = status;
            int k;
            for (k = 0; k < 3 && *p; k++) {                     /* লম্বা বার্তা ৩ লাইনে */
                int n = (int)strlen(p);
                if (n > 40) { n = 40; while (n > 20 && p[n] != ' ') n--; }
                snprintf(line, sizeof line, "%.*s", n, p);
                ui_label(u->s, rx, y, line, !strncmp(status, "Not printed", 11) ? 0xFFC03030 : T->text);
                p += n; while (*p == ' ') p++;
                y += 18;
            }
        }
        if (u->key == GFX_KEY_ESC && pr_pid <= 0) ui_quit(u);
    }
    if (pv_pid > 0) { kill(pv_pid, SIGTERM); waitpid(pv_pid, NULL, 0); }
    unlink(tmp_a); unlink(tmp_b); unlink(tmp_png);
    if (pr_pid <= 0) { unlink(job_a); unlink(job_b); }   /* ছাপা চললে print নিজে পড়ে নিয়েছে/নেবে */
    return 0;
}

/* rozOS — Install rozOS: rozinstall-এর জানালা (ধাপ ৩০খ)
 *
 *   rozinstall-gui        (Start > System > Install rozOS)
 *
 * ধাপে ধাপে: ১ ডিস্ক বাছাই → ২ নতুন/Upgrade আর root-এর মাপ → ৩ সতর্কতা + ডিস্কের নাম টাইপ →
 * ৪ অগ্রগতি → ৫ শেষ (Restart now)। আসল কাজ করে টার্মিনালের `rozinstall` — এটা তাকে
 *   rozinstall --disk NAME --fresh|--upgrade --confirm X [--root-mib N] --machine
 * দিয়ে চালায় আর তার "@stage / @pct / @done / @error" সারি পড়ে। তাই দুটোর কাজ হুবহু এক।
 * ধাপ ৩৬ছ: "@all" (পুরো কাজের %) দিয়ে একটাই বড় অগ্রগতির দাগ — ধাপ বদলালেও শূন্যে ফেরে না;
 * "@info" (কত MiB/ফাইল, কত লেখা বাকি), চলার সময়, % সংখ্যা; % না জানা ধাপে নড়তে থাকা দাগ;
 * "@bios ok|no" — শেষে বলা হয় BIOS-এও চলবে কিনা। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <sys/wait.h>
#include <rozos.h>
#include <rozui.h>
#include <rozgfx.h>

#define WIN_W 720
#define WIN_H 520
#define MAXD  64
#define GIB   (1024ull * 1024ull * 1024ull)
#define MIB   (1024ull * 1024ull)

static struct rozos_diskinfo dk[MAXD];
static int ndk;

struct cand {                         /* তালিকার একটা ডিস্ক */
    int idx;                          /* dk[]-তে */
    int ok;                           /* বসানো যায় */
    int has_rozos;
    char why[80];                     /* না গেলে কেন */
    char line[200];
};
static struct cand cd[MAXD];
static const char *cd_lines[MAXD];
static int ncd, sel = -1, top;

static int step;                      /* 0 ডিস্ক, 1 অপশন, 2 নিশ্চিত, 3 চলছে, 4 শেষ */
static int mode_fresh = 1;            /* 1 নতুন, 0 Upgrade */
static int root_gib = 100, root_max = 100;
static char confirm[32];
static char status[160] = "";

/* চলমান rozinstall */
static pid_t child = -1;
static int child_fd = -1;
static char inbuf[1024];
static int inlen;
static char stage_text[160] = "Starting...";
static int pct = -1, failed, done_ok;
static char err_text[200];
static int all_pct = -1;              /* ধাপ ৩৬ছ: পুরো কাজের % */
static char info_text[160];
static long start_ms;
static int bios_state = -1;           /* -1 জানা নেই, 0 না, 1 হ্যাঁ */
static char log_buf[16][160];
static const char *log_lines[16];
static int nlog, log_sel = -1, log_top;

static void size_str(unsigned long long b, char *out, size_t n)
{
    if (b >= GIB) snprintf(out, n, "%llu.%llu GiB", b / GIB, (b % GIB) * 10 / GIB);
    else snprintf(out, n, "%llu MiB", b / MIB);
}

/* এই ডিস্কের কোনো partition "/" বা "/boot"-এ mount আছে কিনা */
static int runs_from(const char *disk)
{
    static char buf[8192];
    char *line, *save = NULL;
    long n = rozos_mounts(buf, sizeof(buf) - 1);
    size_t dl = strlen(disk);
    if (n < 0) return 0;
    buf[n] = '\0';
    for (line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
        char src[64], path[128];
        if (sscanf(line, "%63s %127s", src, path) != 2) continue;
        if (strncmp(src, disk, dl) || (src[dl] && (src[dl] < '0' || src[dl] > '9'))) continue;
        if (!strcmp(path, "/") || !strcmp(path, "/boot")) return 1;
    }
    return 0;
}

static void load(void)
{
    int i, j;
    long n = rozos_diskctl(ROZOS_DISK_LIST, NULL, dk, sizeof(dk));
    ndk = n > 0 ? (int)n : 0;
    ncd = 0;
    sel = -1;
    top = 0;
    if (n < 0) snprintf(status, sizeof(status), "This kernel cannot list disks (needs rozOS 0.31 or newer).");
    for (i = 0; i < ndk && ncd < MAXD; i++) {
        struct rozos_diskinfo *d = &dk[i];
        struct cand *c;
        char sz[32], what[120];
        int np = 0, b = 0, r = 0;
        if (d->part_number || d->offline) continue;
        c = &cd[ncd];
        memset(c, 0, sizeof(*c));
        c->idx = i;
        what[0] = '\0';
        for (j = 0; j < ndk; j++) {
            if (strcmp(dk[j].parent, d->name) || dk[j].offline) continue;
            if (!strcmp(dk[j].part_label, "rozOS boot")) b = 1;
            if (!strcmp(dk[j].part_label, "rozOS root")) r = 1;
            if (np++ < 3) {
                size_t l = strlen(what);
                snprintf(what + l, sizeof(what) - l, "%s%s", np > 1 ? ", " : "",
                         dk[j].part_label[0] ? dk[j].part_label : dk[j].part_type);
            }
        }
        if (!np) snprintf(what, sizeof(what), "empty");
        c->has_rozos = b && r;
        c->ok = 1;
        if (runs_from(d->name)) { c->ok = 0; snprintf(c->why, sizeof(c->why), "rozOS runs from this disk now"); }
        else if (d->sector_size != 512) { c->ok = 0; snprintf(c->why, sizeof(c->why), "not a 512-byte sector disk"); }
        else if (d->sector_count * 512ull < 2 * GIB) { c->ok = 0; snprintf(c->why, sizeof(c->why), "smaller than 2 GiB"); }
        size_str(d->sector_count * d->sector_size, sz, sizeof(sz));
        if (c->ok)
            snprintf(c->line, sizeof(c->line), "%-6s %-22.22s %10s  %-3s  %s%s", d->name,
                     d->model[0] ? d->model : "-", sz, d->removable ? "USB" : "", what, c->has_rozos ? "  [rozOS]" : "");
        else                                           /* কেন নয় — আগে, যাতে চোখে পড়ে */
            snprintf(c->line, sizeof(c->line), "%-6s %-22.22s %10s  %-3s  (cannot: %s)", d->name,
                     d->model[0] ? d->model : "-", sz, d->removable ? "USB" : "", c->why);
        cd_lines[ncd] = c->line;
        ncd++;
    }
    if (ncd && n >= 0) snprintf(status, sizeof(status), "%d disk(s). Choose the disk for rozOS.", ncd);
}

static struct rozos_diskinfo *cur_disk(void) { return sel >= 0 && sel < ncd ? &dk[cd[sel].idx] : NULL; }

static void log_add(const char *t)
{
    int i;
    if (nlog == 16) {
        for (i = 1; i < 16; i++) memcpy(log_buf[i - 1], log_buf[i], sizeof(log_buf[0]));
        nlog--;
    }
    snprintf(log_buf[nlog], sizeof(log_buf[0]), "%s", t);
    nlog++;
    for (i = 0; i < nlog; i++) log_lines[i] = log_buf[i];
}

static void start_install(void)
{
    struct rozos_diskinfo *d = cur_disk();
    int p[2];
    char rootmib[32];
    const char *argv[12];
    int a = 0;
    if (!d) return;
    if (pipe(p) < 0) { failed = 1; snprintf(err_text, sizeof(err_text), "pipe: %s", strerror(errno)); return; }
    snprintf(rootmib, sizeof(rootmib), "%llu", (unsigned long long)root_gib * 1024ull);
    argv[a++] = "rozinstall";
    argv[a++] = "--disk"; argv[a++] = d->name;
    argv[a++] = mode_fresh ? "--fresh" : "--upgrade";
    argv[a++] = "--confirm"; argv[a++] = confirm;
    if (mode_fresh) { argv[a++] = "--root-mib"; argv[a++] = rootmib; }
    argv[a++] = "--machine";
    argv[a] = NULL;
    child = fork();
    if (child < 0) { failed = 1; snprintf(err_text, sizeof(err_text), "fork: %s", strerror(errno)); return; }
    if (child == 0) {
        int nul = open("/dev/null", O_RDONLY);
        if (nul >= 0) { dup2(nul, 0); close(nul); }
        dup2(p[1], 1);
        dup2(p[1], 2);
        close(p[0]);
        close(p[1]);
        execv("/bin/rozinstall", (char *const *)argv);
        printf("@error cannot start /bin/rozinstall\n");
        _exit(127);
    }
    close(p[1]);
    child_fd = p[0];
    fcntl(child_fd, F_SETFL, fcntl(child_fd, F_GETFL) | O_NONBLOCK);
    nlog = 0;
    pct = -1;
    all_pct = 0;
    info_text[0] = '\0';
    bios_state = -1;
    start_ms = gfx_ticks_ms();
    failed = done_ok = 0;
    err_text[0] = '\0';
    snprintf(stage_text, sizeof(stage_text), "Starting...");
}

static void handle_line(char *l)
{
    if (!strncmp(l, "@stage ", 7)) {
        snprintf(stage_text, sizeof(stage_text), "%s", l + 7);
        log_add(l + 7);
        pct = -1;
    } else if (!strncmp(l, "@pct ", 5)) {
        pct = atoi(l + 5);
    } else if (!strncmp(l, "@all ", 5)) {                 /* ধাপ ৩৬ছ */
        int a = atoi(l + 5);
        if (a > all_pct) all_pct = a > 100 ? 100 : a;
    } else if (!strncmp(l, "@info ", 6)) {
        snprintf(info_text, sizeof(info_text), "%s", l + 6);
    } else if (!strncmp(l, "@bios ", 6)) {
        bios_state = !strcmp(l + 6, "ok");
    } else if (!strcmp(l, "@done")) {
        done_ok = 1;
        all_pct = 100;
    } else if (!strncmp(l, "@error ", 7)) {
        failed = 1;
        snprintf(err_text, sizeof(err_text), "%s", l + 7);
        log_add(l + 7);
    }
}

static void poll_child(void)
{
    int st;
    if (child_fd >= 0) {
        for (;;) {
            ssize_t r = read(child_fd, inbuf + inlen, sizeof(inbuf) - 1 - (size_t)inlen);
            char *nl;
            if (r <= 0) {
                if (r == 0) { close(child_fd); child_fd = -1; }
                break;
            }
            inlen += (int)r;
            inbuf[inlen] = '\0';
            while ((nl = strchr(inbuf, '\n')) != NULL) {
                char *cr;
                *nl = '\0';
                cr = strrchr(inbuf, '\r');                /* "\r  copying …" সারির শেষটুকু */
                handle_line(cr ? cr + 1 : inbuf);
                memmove(inbuf, nl + 1, (size_t)(inlen - (nl + 1 - inbuf)) + 1);
                inlen -= (int)(nl + 1 - inbuf);
            }
            if (inlen >= (int)sizeof(inbuf) - 1) inlen = 0;
        }
    }
    if (child > 0 && waitpid(child, &st, WNOHANG) == child) {
        child = -1;
        if (child_fd >= 0) {                              /* শেষের লেখা */
            ssize_t r;
            while ((r = read(child_fd, inbuf + inlen, sizeof(inbuf) - 1 - (size_t)inlen)) > 0) {
                char *nl;
                inlen += (int)r;
                inbuf[inlen] = '\0';
                while ((nl = strchr(inbuf, '\n')) != NULL) {
                    char *cr;
                    *nl = '\0';
                    cr = strrchr(inbuf, '\r');
                    handle_line(cr ? cr + 1 : inbuf);
                    memmove(inbuf, nl + 1, (size_t)(inlen - (nl + 1 - inbuf)) + 1);
                    inlen -= (int)(nl + 1 - inbuf);
                }
            }
            close(child_fd);
            child_fd = -1;
        }
        if (!done_ok && !failed) {
            failed = 1;
            snprintf(err_text, sizeof(err_text), "the installer stopped (exit %d)", WIFEXITED(st) ? WEXITSTATUS(st) : -1);
        }
        step = 4;
    }
}

int main(void)
{
    ui_ctx ui, *u = &ui;
    if (gfx_init_window("Install rozOS", WIN_W, WIN_H) < 0) {
        fprintf(stderr, "rozinstall-gui: needs the desktop - in a terminal use: rozinstall\n");
        return 1;
    }
    ui_init(u);
    ui_ask_before_close(u, 1);
    load();

    while (ui_run(u)) {
        gfx_surface *s = u->s;
        const struct ui_theme *t = ui_theme_get();
        int W = u->w, H = u->h, m = 16, by = H - 24 - 44;
        struct rozos_diskinfo *d = cur_disk();
        char buf[200];

        if (step == 3) poll_child();
        u->tick_ms = step == 3 ? 200 : 0;

        gfx_clear(s, t->window_bg);
        ui_draw_icon(s, m, 12, 32, "rozinstall", 's');
        gfx_text(s, NULL, m + 44, 14, "Install rozOS", t->text);
        gfx_text(s, NULL, m + 44, 32, step == 0 ? "Step 1 of 4: choose a disk" :
                                      step == 1 ? "Step 2 of 4: what to do" :
                                      step == 2 ? "Step 3 of 4: confirm" :
                                      step == 3 ? "Step 4 of 4: installing" : "Finished", t->text_dim);

        if (step == 0) {
            ui_label(s, m, 64, "rozOS will get a whole disk (an external USB hard disk, or a second SSD).", t->text);
            ui_label(s, m, 82, "It starts with UEFI or BIOS. Unplug other disks you do not want to touch.", t->text_dim);
            ui_do_list(u, m, 108, W - 2 * m, by - 108 - 12, cd_lines, ncd, &sel, &top);
            if (ui_do_button(u, m, by, 110, 30, "Refresh")) load();
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) {
                if (!d) snprintf(status, sizeof(status), "Choose a disk first.");
                else if (!cd[sel].ok) snprintf(status, sizeof(status), "Cannot use %s: %s.", d->name, cd[sel].why);
                else {
                    unsigned long long total = d->sector_count * 512ull;
                    root_max = (int)((total - 300 * MIB) / GIB);
                    if (root_max < 1) root_max = 1;
                    root_gib = root_max < 100 ? root_max : 100;
                    mode_fresh = cd[sel].has_rozos ? 0 : 1;
                    confirm[0] = '\0';
                    status[0] = '\0';
                    step = 1;
                }
                ui_redraw(u);
            }
        } else if (step == 1 && d) {
            unsigned long long total = d->sector_count * 512ull, rootb, datab;
            char s1[32], s2[32], s3[32];
            int y = 70;
            size_str(total, s1, sizeof(s1));
            snprintf(buf, sizeof(buf), "Disk: /dev/%s  %s  %s", d->name, d->model, s1);
            ui_label(s, m, y, buf, t->text);
            y += 30;
            if (cd[sel].has_rozos) {
                ui_do_radio(u, m, y, "Upgrade - new system files; /home, your settings and packages stay", &mode_fresh, 0);
                ui_do_radio(u, m, y + 24, "Erase the whole disk and install fresh", &mode_fresh, 1);
                y += 60;
            } else {
                ui_label(s, m, y, "A fresh install: the whole disk is erased and divided like this:", t->text);
                y += 26;
            }
            if (mode_fresh) {
                ui_groupbox(s, m, y, W - 2 * m, 150, "Partitions");
                ui_label(s, m + 12, y + 24, "Size of rozOS root (GiB):", t->text);
                ui_do_slider(u, m + 220, y + 22, W - 2 * m - 300, &root_gib, root_max < 4 ? 1 : 4, root_max);
                snprintf(buf, sizeof(buf), "%d", root_gib);
                ui_label(s, W - m - 60, y + 24, buf, t->text);
                rootb = (unsigned long long)root_gib * GIB;
                if (rootb > total - 300 * MIB) rootb = total - 300 * MIB;
                datab = total - 257 * MIB - rootb;
                if (datab < GIB) { rootb += datab; datab = 0; }
                size_str(rootb, s2, sizeof(s2));
                size_str(datab, s3, sizeof(s3));
                snprintf(buf, sizeof(buf), "%s1  rozOS boot   FAT32   256 MiB   Limine (UEFI + BIOS), kernel", d->name);
                ui_label(s, m + 12, y + 56, buf, t->text);
                snprintf(buf, sizeof(buf), "%s2  rozOS root   ext2    %s   rozOS itself", d->name, s2);
                ui_label(s, m + 12, y + 78, buf, t->text);
                if (datab) snprintf(buf, sizeof(buf), "%s3  rozOS data   exFAT   %s   your files - Windows can use it too", d->name, s3);
                else snprintf(buf, sizeof(buf), "(no data partition - the disk is small)");
                ui_label(s, m + 12, y + 100, buf, datab ? t->text : t->text_dim);
                ui_label(s, m + 12, y + 124, "100 GiB is a good size for rozOS; the rest is for your files.", t->text_dim);
            }
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = 0; ui_redraw(u); }
            if (ui_do_button(u, W - m - 110, by, 110, 30, "Next >")) { step = 2; confirm[0] = '\0'; ui_redraw(u); }
        } else if (step == 2 && d) {
            const char *want = mode_fresh ? d->name : "upgrade";
            int y = 74;
            if (mode_fresh) {
                snprintf(buf, sizeof(buf), "EVERYTHING on /dev/%s (%s) will be ERASED.", d->name, d->model);
                ui_label(s, m, y, buf, GFX_RED);
                ui_label(s, m, y + 22, "Files on it cannot be brought back. Other disks are not touched.", t->text);
                snprintf(buf, sizeof(buf), "Type %s to continue:", d->name);
            } else {
                snprintf(buf, sizeof(buf), "Upgrade rozOS on /dev/%s: system files are replaced.", d->name);
                ui_label(s, m, y, buf, GFX_YELLOW);
                ui_label(s, m, y + 22, "/home, your settings and installed packages stay.", t->text);
                snprintf(buf, sizeof(buf), "Type upgrade to continue:");
            }
            ui_label(s, m, y + 64, buf, t->text);
            ui_do_textbox(u, m, y + 86, 240, confirm, sizeof(confirm));
            if (ui_do_button(u, m, by, 110, 30, "< Back")) { step = 1; ui_redraw(u); }
            if (ui_do_button(u, W - m - 130, by, 130, 30, mode_fresh ? "Erase + install" : "Upgrade")) {
                if (strcmp(confirm, want)) snprintf(status, sizeof(status), "Type %s exactly (it is a safety check).", want);
                else {
                    status[0] = '\0';
                    step = 3;
                    start_install();
                    if (failed) step = 4;
                }
                ui_redraw(u);
            }
        } else if (step == 3 || step == 4) {
            int y = 74;
            if (step == 3) {
                /* ধাপ ৩৬ছ: পুরো কাজের দাগ + %; নিচে এই ধাপের তথ্য; % না জানা ধাপে নড়া দাগ */
                unsigned long el = (gfx_ticks_ms() - start_ms) / 1000;
                int ap = all_pct < 0 ? 0 : all_pct;
                ui_label(s, m, y, stage_text, t->text);
                ui_progress(s, m, y + 24, W - 2 * m - 56, 22, ap);
                snprintf(buf, sizeof(buf), "%3d%%", ap);
                gfx_text(s, NULL, W - m - 48, y + 27, buf, t->text);
                if (pct < 0) {                           /* চলছে — বোঝাতে একটা ছোট খণ্ড ডানে-বাঁয়ে */
                    int bw = W - 2 * m - 56, seg = bw / 6, ph = (int)((gfx_ticks_ms() / 12) % (long)(2 * (bw - seg)));
                    int sx = ph < bw - seg ? ph : 2 * (bw - seg) - ph;
                    gfx_fill_rect(s, m, y + 50, bw, 4, t->line);
                    gfx_fill_rect(s, m + sx, y + 50, seg, 4, t->accent);
                } else {
                    gfx_fill_rect(s, m, y + 50, W - 2 * m - 56, 4, t->line);
                    gfx_fill_rect(s, m, y + 50, (W - 2 * m - 56) * pct / 100, 4, t->accent);
                }
                snprintf(buf, sizeof(buf), "%s%s%lu:%02lu elapsed  -  do not unplug the disk", info_text[0] ? info_text : "",
                         info_text[0] ? "  -  " : "", el / 60, el % 60);
                ui_label(s, m, y + 60, buf, t->text_dim);
            } else if (done_ok) {
                snprintf(buf, sizeof(buf), "rozOS is installed on /dev/%s.", d ? d->name : "?");
                ui_label(s, m, y, buf, GFX_GREEN);
                ui_label(s, m, y + 22, bios_state == 1 ?
                         "Restart, press the boot-menu key (F12 on most boards) and choose this disk" :
                         "Restart, press the boot-menu key (F12 on most boards) and choose this disk (UEFI).", t->text);
                if (bios_state == 1) ui_label(s, m, y + 62, "(its UEFI entry - or on an older BIOS computer, the disk itself).", t->text_dim);
                ui_label(s, m, y + 42, "help rozinstall - what is where, upgrading, problems.", t->text_dim);
            } else {
                ui_label(s, m, y, "The installation did not finish:", GFX_RED);
                ui_label(s, m, y + 22, err_text, t->text);
            }
            ui_do_list(u, m, y + 80, W - 2 * m, by - (y + 80) - 12, log_lines, nlog, &log_sel, &log_top);
            if (step == 4) {
                if (done_ok && ui_do_button(u, m, by, 130, 30, "Restart now")) {
                    const char *rb[] = { "reboot", NULL };
                    ui_launch(rb, NULL);
                }
                if (ui_do_button(u, W - m - 110, by, 110, 30, "Close")) ui_quit(u);
            }
        }
        ui_statusbar(s, 0, H - 24, W, 24, status);

        if (u->closing) {
            u->closing = 0;
            if (step == 3) ui_msgbox("Install rozOS", "Please wait until the installation is finished.", UI_MB_OK | UI_MB_WARN);
            else ui_quit(u);
            ui_redraw(u);
        }
    }
    gfx_quit();
    return 0;
}

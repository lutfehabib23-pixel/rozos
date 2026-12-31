/* rozOS — rozconsent: "এই কাজটা করতে দেবেন?" — অনুমতির জানালা (ধাপ ৪২ধ; Windows-এর UAC-এর মতো)
 *
 * rozauthd (root) চালায়, যে প্রোগ্রাম চাইছে সে নয়। কার্নেলের আলাদা পর্দায় (FBIO_ROZ_SECURE, fbdev.c) আঁকে: যতক্ষণ খোলা,
 * বাকি কোনো প্রোগ্রাম পর্দা দেখে না, ওপরে আঁকে না, কী বা মাউস পায় না। এই প্রোগ্রাম মরলে কার্নেল সব নিজে ফেরায়।
 *
 *   rozconsent --ask ADMIN USER ASKER FILE ARGV...   stdin/stdout = rozauthd-এর সাথে (নিচে tell/pw_check)
 *        ADMIN "-" = USER নিজে Administrator, শুধু Yes / No; নইলে ADMIN-এর পাসওয়ার্ড ("admin" = আলাদা admin পাসওয়ার্ড)
 *   rozconsent --test [password]    দেখার জন্য: কিছুই করে না, উত্তরটা শুধু ছাপে
 *   rozconsent --say TEXT           সাধারণ ছোট উইন্ডোতে একটা কথা (runas -g জানালা না পেলে)
 *
 * লেখা (কী চাওয়া হচ্ছে) এই প্রোগ্রাম নিজে কমান্ড দেখে বানায়, চাওয়া-জনের কথা নয়। ডিফল্ট No; ৬০ সেকেন্ডে উত্তর না এলে No।
 * static: লাইব্রেরি নষ্ট হলেও চলে। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <fcntl.h>
#include <signal.h>
#include <pwd.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/fb.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozauth.h>

#define WAIT_S 60
#define TRIES  3

static int testing;
static gfx_surface *bg;                          /* পেছনের ডেস্কটপ, আবছা; NULL = এখনো নেই */

static const char *base_name(const char *p) { const char *b = strrchr(p, '/'); return b && b[1] ? b + 1 : p; }

/* rozbtd.app → "Bluetooth service (...)": ফাইলটা root-এর, তাই নামটা বিশ্বাসযোগ্য */
static const char *service_name(const char *file)
{
    static char l[200];
    char p[300];
    FILE *f;
    if (strchr(file, '/')) return file;
    snprintf(p, sizeof(p), "/usr/share/autostart/%.100s", file);
    if ((f = fopen(p, "r"))) {
        while (fgets(l, sizeof(l), f)) if (!strncmp(l, "name:", 5)) {
            fclose(f);
            l[strcspn(l, "\r\n(")] = 0;
            for (file = l + 5; *file == ' '; file++) { }
            return file;
        }
        fclose(f);
    }
    return file;
}

/* ---------- কী চাওয়া হচ্ছে, সহজ কথায় ---------- */
static void describe(const char *file, char **a, int n, char *o, size_t z)
{
    const char *b = base_name(file), *a1 = n > 1 ? a[1] : "", *a2 = n > 2 ? a[2] : "", *a3 = n > 3 ? a[3] : "", *a4 = n > 4 ? a[4] : "";
    int sys = !strncmp(file, "/bin/", 5) || !strncmp(file, "/usr/bin/", 9);
    snprintf(o, z, "Run %.80s with full access to this PC", b);
    if (!sys) return;
    if (!strcmp(b, "firewall")) {
        if (!strcmp(a1, "off")) snprintf(o, z, "Turn the firewall off");
        else if (!strcmp(a1, "on")) snprintf(o, z, "Turn the firewall on");
        else if (!strcmp(a1, "allow")) snprintf(o, z, "Let others reach %.8s port %.20s of this PC%s", a2, a3, !strcmp(a4, "lan") ? " (local network only)" : "");
        else if (!strcmp(a1, "deny")) snprintf(o, z, "Close %.8s port %.20s to others", a2, a3);
        else if (!strcmp(a1, "block")) snprintf(o, z, "Block %.80s from the network", base_name(a2));
        else if (!strcmp(a1, "unblock")) snprintf(o, z, "Let %.80s use the network again", base_name(a2));
        else if (!strcmp(a1, "app") && !strcmp(a3, "remove")) snprintf(o, z, "Remove the firewall rules of %.80s", base_name(a2));
        else if (!strcmp(a1, "app") && !strcmp(a4, "deny")) snprintf(o, z, "Block %.80s in the firewall", base_name(a2));
        else if (!strcmp(a1, "app")) snprintf(o, z, !strcmp(a3, "out") ? "Let %.80s go out to the network" : !strcmp(a4, "lan") ?
                                                "Let others on the local network reach %.80s" : "Let others reach %.80s over the network", base_name(a2));
        else snprintf(o, z, "Change the firewall");
    } else if (!strcmp(b, "rozpkg")) {
        if (!strcmp(a1, "remove")) snprintf(o, z, "Remove a program: %.80s%s", a2, n > 3 ? " and others" : "");
        else if (!strcmp(a1, "repo")) snprintf(o, z, "Get programs from another place: %.120s", a2);
        else if (!strcmp(a1, "install") || !strcmp(a1, "reinstall")) snprintf(o, z, "Install a program that rozOS has not signed: %.60s%s", a2, n > 3 ? " and others" : "");
        else if (!strcmp(a1, "update")) snprintf(o, z, "Read the program list of a place that is not rozOS");
        else if (!strcmp(a1, "upgrade")) snprintf(o, z, "Install new versions that rozOS has not signed");
        else snprintf(o, z, "Change the installed programs");
    } else if (!strcmp(b, "rozinstall-gui") || !strcmp(b, "rozinstall") || !strcmp(b, "kinstall")) snprintf(o, z, "Install rozOS on a disk (this can erase disks)");
    else if (!strcmp(b, "rozupdate") && !strcmp(a1, "--rollback")) snprintf(o, z, "Go back to the previous rozOS at the next start");
    else if (!strcmp(b, "settings") && !strcmp(a1, "--service")) snprintf(o, z, "Turn this %s for all users: %.80s", !strcmp(a3, "on") ? "on" : "off", service_name(a2));
    else if (!strcmp(b, "rozterm") && n > 1) snprintf(o, z, "Run %.120s with full access to this PC", base_name(a[n - 1]));
    else if (!strcmp(b, "rozterm")) snprintf(o, z, "Open a terminal with full access to this PC");
}

/* টার্মিনাল বা শেল দিয়ে চালানো হলে আসল প্রোগ্রামটা (পথের জায়গা buf); নিজে লেখা কমান্ড (sh -c ...) হলে "" */
static const char *real_program(const char *file, char **a, int n, char *buf, size_t z)
{
    static const char *const via[] = { "sh", "rozsh", "tcc", "lua", "luagame", "make", "python3", NULL };
    const char *b = base_name(file);
    int i;
    if (!strcmp(b, "rozterm")) {
        for (i = 1; i + 1 < n; i++) if (!strcmp(a[i], "-e")) {
            snprintf(buf, z, "%.*s", (int)strcspn(a[i + 1], " "), a[i + 1]);
            if (buf[0] != '/' && !strchr(a[i + 1], ';')) {      /* শুধু নাম: PATH-এর */
                snprintf(buf, z, "/bin/%.*s", (int)strcspn(a[i + 1], " "), a[i + 1]);
                if (access(buf, F_OK) < 0) snprintf(buf, z, "/usr/bin/%.*s", (int)strcspn(a[i + 1], " "), a[i + 1]);
            }
            return buf;
        }
        return file;
    }
    for (i = 0; via[i]; i++) if (!strcmp(b, via[i]) && n > 1) {
        snprintf(buf, z, "%s", a[1][0] == '/' ? a[1] : "");
        return buf;
    }
    return file;
}

/* rozOS-এর নিজের নয়, বা অন্য কেউ বদলাতে পারে */
static int outside(const char *file)
{
    struct stat st;
    if (strncmp(file, "/bin/", 5) && strncmp(file, "/usr/", 5)) return 1;
    return stat(file, &st) < 0 || st.st_uid != 0 || (st.st_mode & 022);
}

/* ---------- rozauthd-এর সাথে ---------- */
static void tell(const char *s) { if (!testing && write(1, s, strlen(s)) < 0) { } }
static int pw_check(const char *pw)              /* 1 = ঠিক, 0 = ভুল, -1 = সার্ভিস নেই */
{
    char l[RA_PW + 4], c = 0;
    int r;
    if (testing) return pw[0] != 0;
    r = snprintf(l, sizeof(l), "P%s\n", pw);
    r = write(1, l, (size_t)r) == r && read(0, &c, 1) == 1 ? c == '1' : -1;
    ra_wipe(l, sizeof(l));
    return r;
}

/* ---------- আঁকা ---------- */
/* লুকানো কপি থেকে ডেস্কটপের ছবি, এক-তৃতীয়াংশ আলোয়। আসল ভিডিও মেমোরি পড়া হয় না (খুব ধীর) */
static void grab_desktop(int fd)
{
    struct rozos_fb_info fi;
    uint32_t *row;
    int x, y;
    if (ioctl(fd, FBIO_ROZ_GETINFO, &fi) < 0 || !(bg = gfx_surface_new((int)fi.width, (int)fi.height))) return;
    if (!(row = (uint32_t *)malloc(fi.pitch))) return;
    lseek(fd, 0, SEEK_SET);
    for (y = 0; y < bg->h && read(fd, row, fi.pitch) == (ssize_t)fi.pitch; y++)
        for (x = 0; x < bg->w; x++) {
            uint32_t v = row[x];
            bg->px[y * bg->stride + x] = GFX_RGB(((v >> fi.red_shift) & 255) / 3, ((v >> fi.green_shift) & 255) / 3, ((v >> fi.blue_shift) & 255) / 3);
        }
    free(row);
}

static void pointer(gfx_surface *s, int x, int y)
{
    int i;
    for (i = 0; i < 17; i++) {
        int w = i < 12 ? i : 17 - i;
        gfx_hline(s, x, y + i, w + 1, GFX_RGB(0, 0, 0));
        if (w > 1) gfx_hline(s, x + 1, y + i, w - 1, GFX_RGB(255, 255, 255));
    }
}

/* চওড়া অনুযায়ী লাইনে ভেঙে; max লাইনের বেশি হলে কত অক্ষর বাকি তা বলে (লম্বা কমান্ডের শেষে কিছু লুকানো যায় না)। ফেরত নতুন y */
static int para(gfx_surface *s, int x, int y, int w, const char *t, uint32_t c, int max)
{
    char l[400];
    while (*t && max-- > 0) {
        size_t n = 0, sp = 0;
        while (t[n] && n < sizeof(l) - 40) {
            size_t k = n + 1;
            while (((unsigned char)t[k] & 0xC0) == 0x80 && k < sizeof(l) - 40) k++;
            memcpy(l, t, k); l[k] = 0;
            if (gfx_text_width(NULL, l) > (max ? w : w - 130)) break;
            if (t[n] == ' ') sp = n;
            n = k;
        }
        if (!n) n = 1;
        if (t[n] && sp > n / 2) n = sp;
        memcpy(l, t, n); l[n] = 0;
        t += n;
        while (*t == ' ') t++;
        if (!max && *t) snprintf(l + n, sizeof(l) - n, " ... (+%d letters)", (int)strlen(t));
        ui_label(s, x, y, l, c);
        y += 20;
    }
    return y;
}

/* 'Y', 'N', 'T' (সময় শেষ), 'E' (জানালা হলো না) */
static int ask(const char *admin, const char *user, const char *who, const char *file, char **argv, int n)
{
    int fd = open("/dev/fb0", O_RDWR | O_CLOEXEC), pwmode = strcmp(admin, "-") != 0, i, tries = 0, ans = 0, first = 1, moved = 0, body = 150;
    static char cmd[8192], prog[PATH_MAX];
    int alien;
    char what[300], l[420], pw[RA_PW + 1] = "", bad[80] = "";
    size_t k = 0;
    long t0, last;
    ui_ctx u;
    if (fd < 0 || ioctl(fd, FBIO_ROZ_SECURE, 1) < 0) return 'E';
    gfx_input_keyboard_only(1);
    if (gfx_init_fullscreen() < 0) return 'E';
    describe(file, argv, n, what, sizeof(what));
    k = (size_t)snprintf(cmd, sizeof(cmd), "%s", file);
    for (i = 1; i < n && k < sizeof(cmd) - 1; i++) k += (size_t)snprintf(cmd + k, sizeof(cmd) - k, " %s", argv[i]);
    for (i = 0; cmd[i]; i++) if ((unsigned char)cmd[i] < 32 || cmd[i] == 127) cmd[i] = '?';
    alien = outside(real_program(file, argv, n, prog, sizeof(prog)));
    ui_init(&u);
    u.tick_ms = 50;
    /* ডেস্কটপ লুকানো কপিতে নিজেকে এঁকে নিক; না আঁকলেও (আটকে থাকা) জানালা আসে, পেছনটা ফাঁকা */
    for (i = 0; i < 35 && ioctl(fd, FBIO_ROZ_PENDING, 0) == 1; i++) usleep(20000);
    t0 = last = gfx_ticks_ms();
    while (!ans && ui_run(&u)) {
        const struct ui_theme *T = ui_theme_get();
        int W = 580, H = body + (pwmode ? 138 : 62), x = (u.w - W) / 2, y = (u.h - H) / 2, yy, left, ready, go = 0;
        long now = gfx_ticks_ms();
        if (u.had_input) last = now;
        if (pwmode && pw[0] && last > t0) t0 = last;         /* পাসওয়ার্ড লেখার মাঝে সময় শেষ নয় */
        left = WAIT_S - (int)((now - t0) / 1000);
        if (left <= 0) { ans = 'T'; break; }
        ready = now - t0 > 500 || !first;                    /* যে ক্লিক বা Enter অন্য কিছুর জন্য ছিল তা যেন উত্তর না হয় */
        if (ready) { first = 0; u.tick_ms = 250; }
        if (!bg && ioctl(fd, FBIO_ROZ_PENDING, 0) == 0) grab_desktop(fd);
        if (bg) gfx_blit(u.s, 0, 0, bg, 0, 0, u.w, u.h);
        else gfx_clear(u.s, GFX_RGB(16, 18, 24));
        ug_shadow(u.s, x, y, W, H, 10, 24, 160);
        ug_fill_rrect(u.s, x, y, W, H, 10, T->window_bg);
        ug_stroke_rrect(u.s, x, y, W, H, 10, T->accent);
        ug_glyph(u.s, UG_LOCK, x + 22, y + 20, 32, T->accent);
        ui_label(u.s, x + 70, y + 18, testing ? "This is only a test - nothing will be changed" : "Do you want to allow this?", T->text_dim);
        yy = para(u.s, x + 70, y + 40, W - 92, what, T->text, 2) + 14;
        ui_label(u.s, x + 22, yy, "Command", T->text_dim);
        yy = para(u.s, x + 112, yy, W - 134, cmd, T->text, 3) + 4;
        ui_label(u.s, x + 22, yy, "Asked by", T->text_dim);
        yy = para(u.s, x + 112, yy, W - 134, who, T->text, 1) + 4;
        ui_label(u.s, x + 22, yy, "User", T->text_dim);
        snprintf(l, sizeof(l), "%s (%s)", user, pwmode ? "Standard" : "Administrator");
        ui_label(u.s, x + 112, yy, l, T->text);
        yy += 28;
        if (alien) {
            ui_label(u.s, x + 22, yy, "This is not a part of rozOS. With full access it can change or delete", GFX_RGB(240, 150, 90));
            ui_label(u.s, x + 22, yy + 18, "anything on this PC. Say Yes only if you know where it comes from.", GFX_RGB(240, 150, 90));
            yy += 44;
        }
        if (yy - y != body) {                    /* লেখা যতটা, জানালা ততটা উঁচু: এই ফ্রেম দেখানো হয় না, পরেরটা ঠিক মাপে */
            body = yy - y;
            u.skip_present = 1;
            ui_redraw(&u);
            continue;
        }
        if (pwmode) {
            yy = y + H - 124;
            if (!strcmp(admin, RA_ADMIN)) snprintf(l, sizeof(l), "To allow it, type the admin password of this PC:");
            else snprintf(l, sizeof(l), "To allow it, type the password of %s (Administrator):", admin);
            ui_label(u.s, x + 22, yy, l, T->text);
            if (!moved) { ui_focus_next(&u); moved = 1; }
            if (ui_do_password(&u, x + 22, yy + 22, W - 44, pw, (int)sizeof(pw)) == 2) go = pw[0] != 0;
            if (bad[0]) ui_label(u.s, x + 22, yy + 50, bad, GFX_RGB(240, 110, 100));
        }
        snprintf(l, sizeof(l), "No answer in %d s means No", left);
        ui_label(u.s, x + 22, y + H - 38, l, T->text_dim);
        if (ui_do_button(&u, x + W - 232, y + H - 46, 100, 30, "Yes")) go = 1;
        if (ui_do_button(&u, x + W - 122, y + H - 46, 100, 30, "No") && ready) ans = 'N';
        ug_stroke_rrect(u.s, x + W - 125, y + H - 49, 106, 36, 6, T->accent);              /* ডিফল্ট */
        if (u.key == GFX_KEY_ESC || (!pwmode && (u.key == '\n' || u.key == '\r' || u.key == 'n' || u.key == 'N'))) { if (ready) ans = 'N'; }
        if (go && ready && !ans) {
            if (!pwmode) ans = 'Y';
            else if (!pw[0]) snprintf(bad, sizeof(bad), "Type the password first.");
            else {
                snprintf(bad, sizeof(bad), "Checking...");
                ui_label(u.s, x + 22, y + H - 74, bad, T->text_dim);
                gfx_present();
                i = pw_check(pw);
                ra_wipe(pw, sizeof(pw));
                if (i == 1) ans = 'Y';
                else if (i < 0 || ++tries >= TRIES) ans = 'N';
                else {
                    snprintf(bad, sizeof(bad), "Wrong password. %d more %s.", TRIES - tries, TRIES - tries == 1 ? "try" : "tries");
                    t0 = last = gfx_ticks_ms();
                    ui_focus_next(&u);
                    ui_redraw(&u);
                }
            }
        }
        if (u.mx || u.my) pointer(u.s, u.mx, u.my);
    }
    ra_wipe(pw, sizeof(pw));
    return ans ? ans : 'N';
}

int main(int argc, char **argv)
{
    int a;
    if (argc == 3 && !strcmp(argv[1], "--say")) {
        ui_msgbox_window("rozOS", argv[2], UI_MB_OK | UI_MB_INFO);
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "--test")) {
        static char *t[] = { (char *)(uintptr_t)"firewall", (char *)(uintptr_t)"off", NULL };
        struct passwd *p = getpwuid(getuid());
        if (geteuid() != 0) {                    /* root-এর জানালা; বাকিরা সত্যিকার পথেই দেখে */
            printf("rozconsent: as an ordinary user try the real one: runas -g true\n");
            return 1;
        }
        testing = 1;
        a = ask(argc > 2 ? RA_ADMIN : "-", p ? p->pw_name : "root", "rozconsent --test", "/bin/firewall", t, 2);
        printf(a == 'E' ? "rozconsent: the window needs the desktop (start it in a terminal window)\n" :
               "The answer was %s. Nothing was changed.\n", a == 'Y' ? "Yes" : a == 'T' ? "No (nobody answered)" : "No");
        return a == 'Y' ? 0 : 1;
    }
    if (argc < 7 || strcmp(argv[1], "--ask") || geteuid() != 0) {
        fprintf(stderr, "usage: rozconsent --test [password]   (help user)\n");
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    a = ask(argv[2], argv[3], argv[4], argv[5], argv + 6, argc - 6);
    if (a == 'Y' && strcmp(argv[2], "-")) return 0;          /* পাসওয়ার্ড ঠিক: rozauthd জানেই */
    tell(a == 'Y' ? "Y\n" : a == 'T' ? "T\n" : a == 'E' ? "E\n" : "N\n");
    return 0;                                    /* শেষ হলেই কার্নেল পর্দা, কীবোর্ড ফেরায় */
}

/* rozOS — rozsetup: নিজের অ্যাকাউন্ট বানানো, আর এতদিনের ফাইল তাতে আনা (ধাপ ৪২ফ; Windows-এর প্রথম সেটআপের মতো)
 *
 *   rozsetup           জানালা (Start > System > Set up my account)
 *   rozsetup --first   ডেস্কটপ খুললে (/usr/share/autostart): ইনস্টল করা ডিস্কে, লগইন বন্ধ থাকলে, একবারই; নইলে চুপচাপ শেষ
 *   rozsetup --test    জানালা, কিন্তু কিছুই করে না
 *
 * "Set up and restart": rozauthd অ্যাকাউন্ট বানায়, লগইন পর্দা আর নিজে নিজে ঢোকা চালু করে; ফাইল সরানোর অনুরোধ
 * /var/lib/rozmove/ask-এ, কাজটা পরের চালুর শুরুতে rozmove করে (তখন কোনো ফাইল খোলা নেই)। static: rozwm-এর মতো। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <pwd.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <rozos.h>
#include <rozui.h>
#include <rozglyph.h>
#include <rozauth.h>

#define DIR_ "/var/lib/rozmove"
#define W 640
#define H 560

static struct ra_acct who[32];
static int nwho, any_admin, testing;
static char owner[64];

static int installed(void)                       /* "/" ডিস্কে (live ISO বা পেন ড্রাইভে নয়: সেখানে ফেরার পথ নেই) */
{
    static char b[8192];
    char dev[64], mp[256], fs[32], *p, *q;
    long n = rozos_mounts(b, sizeof(b) - 1);
    b[n > 0 ? n : 0] = 0;
    for (p = strtok_r(b, "\n", &q); p; p = strtok_r(NULL, "\n", &q))
        if (sscanf(p, "%63s %255s %31s", dev, mp, fs) == 3 && !strcmp(mp, "/")) return !strncmp(fs, "ext", 3);
    return 0;
}

static int write_file(const char *p, const char *t)
{
    int fd = open(p, O_WRONLY | O_CREAT | O_TRUNC, 0600), r;
    if (fd < 0) return -errno;
    r = write(fd, t, strlen(t)) == (ssize_t)strlen(t) && fsync(fd) == 0 ? 0 : -EIO;
    close(fd);
    return r;
}

static int load(void)
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    const char *p = list;
    struct ra_acct a;
    FILE *f;
    int r = ra_call(NULL, RA_LIST, 0, none, list, sizeof(list));
    if (r < 0) return r;
    while (nwho < 32 && ra_next(&p, &a)) {
        if (!strcmp(a.name, RA_ADMIN)) { any_admin |= a.haspw; continue; }
        any_admin |= a.admin;
        who[nwho++] = a;
    }
    if ((f = fopen(DIR_ "/owner", "r"))) { if (fgets(owner, sizeof(owner), f)) owner[strcspn(owner, "\r\n")] = 0; fclose(f); }
    return 0;
}

/* "Taimur Rahman" → "taimur"; ইংরেজি অক্ষর না থাকলে খালি */
static void suggest(const char *full, char *o)
{
    int n = 0;
    for (; *full && n < RA_NAME; full++) {
        char c = *full >= 'A' && *full <= 'Z' ? (char)(*full + 32) : *full;
        if (c == ' ' && n) break;
        if ((c >= 'a' && c <= 'z') || (n && c >= '0' && c <= '9')) o[n++] = c;
    }
    o[n] = 0;
}

static int apply(const char *name, const char *full, const char *pw, const char *adminpw, int admin, int make, int move, int autol)
{
    const char *s[RA_NSTR] = { 0 };
    char t[80];
    int r;
    if (testing) return 0;
    s[RA_USER] = name;
    if (make) {
        s[RA_USERPW] = pw; s[RA_FULL] = full; s[RA_ADMINPW] = adminpw;
        if ((r = ra_call(NULL, RA_ADD, admin ? RA_F_ADMIN : 0, s, NULL, 0)) < 0) return r;
        s[RA_USERPW] = s[RA_FULL] = s[RA_ADMINPW] = NULL;
    }
    if (move) {
        mkdir("/var/lib", 0755);
        mkdir(DIR_, 0755);
        snprintf(t, sizeof(t), "%s\n", name);
        if ((r = write_file(DIR_ "/ask", t)) < 0) return r;
    }
    if ((r = ra_call(NULL, RA_SCREEN, RA_F_ADMIN, s, NULL, 0)) < 0 ||
        (s[RA_USER] = autol ? name : "", r = ra_call(NULL, RA_AUTO, 0, s, NULL, 0)) < 0) {
        if (move) unlink(DIR_ "/ask");           /* লগইন চালু না হলে ফাইলও যেখানে আছে সেখানেই */
        return r;
    }
    sync();
    return 0;
}

static void done_asking(void) { mkdir("/var/lib", 0755); mkdir(DIR_, 0755); write_file(DIR_ "/asked", "1\n"); }

int main(int argc, char **argv)
{
    int first = argc == 2 && !strcmp(argv[1], "--first"), sel = 0, admin = 0, move = 1, autol = 1, r, i, focus = 1, need, isnew, done = 0;
    char full[121] = "", name[RA_NAME + 1] = "", sug[RA_NAME + 1] = "", pw[RA_PW + 1] = "", pw2[RA_PW + 1] = "", ad[RA_PW + 1] = "", ad2[RA_PW + 1] = "", l[300], err[200] = "";
    const char *raised = getenv("ROZ_RAISED_FOR");
    struct stat st;
    ui_ctx u;
    testing = argc == 2 && !strcmp(argv[1], "--test");
    if (argc > 1 && !first && !testing) { fprintf(stderr, "usage: rozsetup [--test]   (help rozsetup)\n"); return 2; }
    if (first) {
        FILE *f = fopen("/etc/rozos.conf", "r");
        if (geteuid() != 0 || stat("/etc/rozos-install", &st) < 0 || stat(DIR_ "/asked", &st) == 0 || !installed()) return 0;
        while (f && fgets(l, sizeof(l), f)) if (!strncmp(l, "login=on", 8)) return 0;
        if (f) fclose(f);
        sleep(2);                                /* ডেস্কটপ আগে দাঁড়াক */
    } else if (geteuid() != 0) {
        fprintf(stderr, "rozsetup: needs full access: runas -g rozsetup\n");
        return 1;
    }
    if (!testing && !installed()) {
        ui_msgbox_window("Set up my account", "This rozOS runs from an ISO or a pen drive.\nInstall it on a disk first, then set up your account.", UI_MB_OK | UI_MB_INFO);
        return 1;
    }
    if ((r = load()) < 0) {
        if (!first) ui_msgbox_window("Set up my account", ra_strerror(r), UI_MB_OK | UI_MB_ERROR);
        return 1;
    }
    if (!testing) {                              /* একসাথে একটাই (--first আর Start মেনু); fd খোলা থাকে, শেষে নিজে ছাড়ে */
        int lk;
        mkdir("/var/lib", 0755); mkdir(DIR_, 0755);
        lk = open(DIR_ "/lock", O_RDWR | O_CREAT | O_CLOEXEC, 0600);
        if (lk >= 0 && flock(lk, LOCK_EX | LOCK_NB) < 0 && errno == EWOULDBLOCK) {
            if (!first) ui_msgbox_window("Set up my account", "This window is already open.", UI_MB_OK | UI_MB_INFO);
            return 1;
        }
    }
    sel = nwho;                                  /* শেষেরটা = নতুন অ্যাকাউন্ট */
    if (nwho) sel = 0;
    if (raised) for (i = 0; i < nwho; i++) { struct passwd *p = getpwnam(who[i].name); if (p && p->pw_uid == (uid_t)atol(raised)) sel = i; }
    if (owner[0]) { move = 0; for (i = 0; i < nwho; i++) if (!strcmp(who[i].name, owner)) sel = i; }
    if (gfx_init_window("Set up my account", W, H) < 0) { perror("rozsetup"); return 1; }
    ui_init(&u);
    while (ui_run(&u)) {
        const struct ui_theme *T = ui_theme_get();
        int y = 18, go = 0;
        gfx_clear(u.s, T->window_bg);
        ui_label(u.s, 24, y, testing ? "Only a test: nothing will be changed." : owner[0] ? "This PC already has an account with your files. You can change it or add one." : raised ? "You already sign in with an account. Your older files can move into it now." : "Until now everything on this PC runs with full power over the system.", T->text);
        ui_label(u.s, 24, y + 20, "With your own account a bad program or a mistake cannot break rozOS.", T->text_dim);
        y += 54;
        for (i = 0; nwho && i <= nwho && i < 6; i++) {
            int k = i == nwho || (i == 5 && nwho > 5) ? nwho : i, was = sel;
            if (k < nwho) snprintf(l, sizeof(l), "Use %s (%s)", who[k].name, who[k].admin ? "Administrator" : "Standard");
            else snprintf(l, sizeof(l), "Make a new account");
            ui_do_radio(&u, 24 + (i % 2) * 300, y + (i / 2) * 26, l, &sel, k);
            if (sel != was) { focus = sel == nwho; ui_redraw(&u); }
        }
        if (nwho) y += ((nwho < 5 ? nwho : 5) / 2 + 1) * 26 + 10;
        isnew = sel == nwho;
        need = isnew && !admin && !any_admin;
        if (isnew) {
            ui_label(u.s, 24, y + 4, "Your name", T->text);
            if (focus) { ui_focus_next(&u); focus = 0; }
            if (ui_do_textbox(&u, 190, y, 240, full, (int)sizeof(full)) == 1 && !strcmp(name, sug)) { suggest(full, sug); strcpy(name, sug); }
            y += 32;
            ui_label(u.s, 24, y + 4, "User name", T->text);
            ui_do_textbox(&u, 190, y, 240, name, (int)sizeof(name));
            ui_label(u.s, 442, y + 4, "a-z 0-9 _ -", T->text_dim);
            y += 32;
            ui_label(u.s, 24, y + 4, "Password", T->text);
            ui_do_password(&u, 190, y, 240, pw, (int)sizeof(pw));
            y += 32;
            ui_label(u.s, 24, y + 4, "Password again", T->text);
            ui_do_password(&u, 190, y, 240, pw2, (int)sizeof(pw2));
            y += 40;
            ui_do_radio(&u, 24, y, "Standard (recommended): updates and signed programs, no system changes", &admin, 0);
            ui_do_radio(&u, 24, y + 26, "Administrator: may do everything after saying Yes", &admin, 1);
            y += 60;
            if (need) {
                ui_label(u.s, 24, y, "Admin password, asked only for big changes (firewall, disks). Not the same as yours:", T->text_dim);
                ui_do_password(&u, 190, y + 22, 170, ad, (int)sizeof(ad));
                ui_label(u.s, 370, y + 26, "again", T->text);
                ui_do_password(&u, 416, y + 22, 170, ad2, (int)sizeof(ad2));
                y += 60;
            }
        }
        if (owner[0]) {
            snprintf(l, sizeof(l), "The files of this PC are already in /home/%s.", owner);
            ui_label(u.s, 24, y, l, T->text_dim);
        } else ui_do_check(&u, 24, y, "Move the files I have now (Desktop, Documents, settings ...) into this account", &move);
        ui_do_check(&u, 24, y + 26, "Sign in by itself when the computer starts", &autol);
        y += 56;
        if (move && !owner[0]) ui_label(u.s, 24, y, "The files move at the restart. Nothing is deleted. Copy important files to a pen drive first.", T->text_dim);
        if (err[0]) ui_label(u.s, 24, H - 76, err, GFX_RGB(240, 110, 100));
        else if (isnew && !admin && !pw[0]) ui_label(u.s, 24, H - 76, "Without a password whoever uses this PC can open your files.", T->text_dim);
        if (ui_do_button(&u, W - 316, H - 46, 180, 30, "Set up and restart")) go = 1;
        if (ui_do_button(&u, W - 124, H - 46, 100, 30, "Not now")) break;
        if (!go) continue;
        err[0] = 0;
        if (isnew) {
            for (i = 0; i < nwho; i++) if (!strcmp(who[i].name, name)) snprintf(err, sizeof(err), "There is already an account %s: choose it above.", name);
            if (!name[0]) snprintf(err, sizeof(err), "Type a user name.");
            else if (strcmp(pw, pw2)) snprintf(err, sizeof(err), "The two passwords are not the same.");
            else if (admin && !pw[0]) snprintf(err, sizeof(err), "An Administrator needs a password.");
            else if (need && !ad[0]) snprintf(err, sizeof(err), "Choose an admin password: somebody must be able to change the system.");
            else if (need && strcmp(ad, ad2)) snprintf(err, sizeof(err), "The two admin passwords are not the same.");
        }
        if (err[0]) { ui_redraw(&u); continue; }
        if (ui_msgbox("Set up my account", "The PC restarts now. Save your work in the other windows first.\n\nGo on?", UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) { ui_redraw(&u); continue; }
        r = apply(isnew ? name : who[sel].name, full, pw, need ? ad : "", admin, isnew, move && !owner[0], autol);
        if (r < 0) { snprintf(err, sizeof(err), "%.190s", ra_strerror(r)); ui_redraw(&u); continue; }
        done = 1;
        break;
    }
    gfx_quit();
    ra_wipe(pw, sizeof(pw)); ra_wipe(pw2, sizeof(pw2)); ra_wipe(ad, sizeof(ad)); ra_wipe(ad2, sizeof(ad2));
    if (testing) return 0;
    if (first || done) done_asking();
    if (done) execl("/bin/textmode", "textmode", "-r", (char *)NULL);       /* জানালাগুলো আগে সেভ করতে বলে */
    return 0;
}

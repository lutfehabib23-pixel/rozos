/* rozOS — rozaccounts: এই PC-র সব অ্যাকাউন্ট (ধাপ ৪২aa; Windows-এর Other users / netplwiz-এর মতো; help rozaccounts)
 *
 * root হয়ে চলে, অনুমতির জানালা পেরিয়ে: Settings > Accounts > Manage accounts, Start > System > Manage accounts, বা
 * `runas -g rozaccounts`। যোগ, মোছা, Standard/Administrator, দেখানোর নাম, পাসওয়ার্ড, আলাদা admin পাসওয়ার্ড, লগইন পর্দা, নিজে নিজে ঢোকা।
 * কাজ সব rozauthd-এর (rozauth.h); এখানে শুধু জানালা। ছবি এখানে শুধু মোছা যায়, বাছা নয়: root অন্যের ছবির ফাইল খোলে না। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pwd.h>
#include <rozos.h>
#include <rozui.h>
#include <rozauth.h>
#include <rozface.h>

#define W 740
#define H 540
#define LW 230                                   /* বাঁয়ের তালিকা */
#define ROW 46
#define MAXA 32
#define RED GFX_RGB(240, 110, 100)

enum { V_ONE, V_ADD, V_PW };                     /* ডানে: একজন, নতুন, পাসওয়ার্ড */

static struct ra_acct who[MAXA];
static gfx_surface *pic[MAXA];
static int nwho, adminpw, sel, view, focus, login_on, bad;
static char autol[64], msg[220], pwfor[RA_NAME + 1];
static char full[121], name[RA_NAME + 1], sug[RA_NAME + 1], pw[RA_PW + 1], pw2[RA_PW + 1], ad[RA_PW + 1], ad2[RA_PW + 1];

static void conf(const char *key, char *out, size_t n)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char l[300];
    size_t k = strlen(key);
    out[0] = 0;
    while (f && fgets(l, sizeof(l), f)) if (!strncmp(l, key, k) && l[k] == '=') { l[strcspn(l, "\r\n")] = 0; snprintf(out, n, "%s", l + k + 1); }
    if (f) fclose(f);
}

static void forget(void)
{
    ra_wipe(pw, sizeof(pw)); ra_wipe(pw2, sizeof(pw2)); ra_wipe(ad, sizeof(ad)); ra_wipe(ad2, sizeof(ad2));
}

/* keep = এই নামটা বাছা থাকুক */
static int load(const char *keep)
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    const char *p = list;
    struct ra_acct a;
    char k[RA_NAME + 1], v[16];
    int i, r = ra_call(NULL, RA_LIST, 0, none, list, sizeof(list));
    if (r < 0) return r;
    snprintf(k, sizeof(k), "%s", keep ? keep : "");
    for (i = 0; i < nwho; i++) if (pic[i]) { gfx_surface_free(pic[i]); pic[i] = NULL; }
    nwho = adminpw = 0;
    while (nwho < MAXA && ra_next(&p, &a)) {
        if (!strcmp(a.name, RA_ADMIN)) { adminpw = a.haspw; continue; }
        pic[nwho] = roz_face_load(a.name);
        who[nwho++] = a;
    }
    if (sel >= nwho) sel = nwho ? nwho - 1 : 0;
    for (i = 0; i < nwho; i++) if (!strcmp(who[i].name, k)) sel = i;
    conf("login", v, sizeof(v));
    login_on = !strcmp(v, "on");
    conf("autologin", autol, sizeof(autol));
    return 0;
}

static void go_view(ui_ctx *u, int v)
{
    view = v;
    focus = 1;
    forget();
    if (v == V_ADD) full[0] = name[0] = sug[0] = 0;
    if (v == V_ONE) snprintf(full, sizeof(full), "%s", nwho ? who[sel].full : "");
    ui_redraw(u);
}

/* একটা কাজ, তারপর তালিকা নতুন করে; ok = কাজ হলে যা লেখা হবে */
static int act(ui_ctx *u, int op, unsigned fl, const char *user, const char *userpw, const char *fname, const char *apw, const char *ok)
{
    const char *s[RA_NSTR] = { 0 };
    char k[RA_NAME + 1], t[200];
    int r;
    snprintf(k, sizeof(k), "%s", user && user[0] && strcmp(user, RA_ADMIN) ? user : nwho ? who[sel].name : "");
    snprintf(t, sizeof(t), "%s", ok);            /* ok-এর নাম who[]-এর ভেতরের হতে পারে */
    s[RA_USER] = user; s[RA_USERPW] = userpw; s[RA_FULL] = fname; s[RA_ADMINPW] = apw;
    r = ra_call(NULL, op, fl, s, NULL, 0);
    bad = r < 0;
    snprintf(msg, sizeof(msg), "%s", r < 0 ? ra_strerror(r) : t);
    if (r == 1000) snprintf(msg, sizeof(msg), "The account is made, with the folder kept from before");
    if (r == 1001) snprintf(msg, sizeof(msg), "The account is deleted, but some of its files could not be");
    if (load(k) < 0) { bad = 1; snprintf(msg, sizeof(msg), "%s", ra_strerror(RA_ENOSERVICE)); }
    if (view == V_ONE) snprintf(full, sizeof(full), "%s", nwho ? who[sel].full : "");
    ui_redraw(u);
    return r;
}

static void say(const char *t) { bad = 1; snprintf(msg, sizeof(msg), "%s", t); }

/* rozsetup-এর মতো: "Taimur Rahman" থেকে "taimur" */
static void suggest(const char *f, char *o)
{
    int n = 0;
    for (; *f && n < RA_NAME; f++) {
        char c = *f >= 'A' && *f <= 'Z' ? (char)(*f + 32) : *f;
        if (c == ' ' && n) break;
        if ((c >= 'a' && c <= 'z') || (n && c >= '0' && c <= '9')) o[n++] = c;
    }
    o[n] = 0;
}

static int any_admin(void)
{
    int i;
    for (i = 0; i < nwho; i++) if (who[i].admin) return 1;
    return adminpw;
}

static void view_add(ui_ctx *u, int x, int y)
{
    const struct ui_theme *T = ui_theme_get();
    static int admin;
    int need = !admin && !any_admin(), go = 0;
    char l[120];
    ui_label(u->s, x, y, "New account", T->text);
    y += 32;
    ui_label(u->s, x, y + 4, "Name to show", T->text);
    if (focus) { ui_focus_next(u); focus = admin = 0; }
    if (ui_do_textbox(u, x + 120, y, 240, full, (int)sizeof(full)) == 1 && !strcmp(name, sug)) { suggest(full, sug); strcpy(name, sug); }
    y += 32;
    ui_label(u->s, x, y + 4, "User name", T->text);
    ui_do_textbox(u, x + 120, y, 240, name, (int)sizeof(name));
    ui_label(u->s, x + 370, y + 4, "a-z 0-9 _ -", T->text_dim);
    y += 32;
    ui_label(u->s, x, y + 4, "Password", T->text);
    ui_do_password(u, x + 120, y, 240, pw, (int)sizeof(pw));
    y += 32;
    ui_label(u->s, x, y + 4, "Password again", T->text);
    ui_do_password(u, x + 120, y, 240, pw2, (int)sizeof(pw2));
    y += 38;
    ui_do_radio(u, x, y, "Standard (recommended): updates, signed programs", &admin, 0);
    ui_do_radio(u, x, y + 26, "Administrator: may do everything after saying Yes", &admin, 1);
    y += 60;
    if (need) {
        ui_label(u->s, x, y, "There is no Administrator yet, so choose an admin password too:", T->text_dim);
        ui_do_password(u, x + 120, y + 22, 150, ad, (int)sizeof(ad));
        ui_label(u->s, x + 280, y + 26, "again", T->text);
        ui_do_password(u, x + 324, y + 22, 150, ad2, (int)sizeof(ad2));
        y += 58;
    } else if (!admin && !pw[0]) {
        ui_label(u->s, x, y, "Without a password whoever uses this PC can open these files.", T->text_dim);
        y += 26;
    }
    if (ui_do_button(u, x + 120, y, 120, 30, "Make account")) go = 1;
    if (ui_do_button(u, x + 250, y, 110, 30, "Cancel") || u->key == GFX_KEY_ESC) { u->key = 0; msg[0] = 0; go_view(u, V_ONE); return; }
    if (!go) return;
    ui_redraw(u);
    if (!name[0]) { say("Type a user name."); return; }
    if (strcmp(pw, pw2)) { say("The two passwords are not the same."); return; }
    if (admin && !pw[0]) { say("An Administrator needs a password."); return; }
    if (need && !ad[0]) { say("Choose an admin password: somebody must be able to change the system."); return; }
    if (need && strcmp(ad, ad2)) { say("The two admin passwords are not the same."); return; }
    snprintf(l, sizeof(l), "%s is added%s", name, login_on ? "" : ". Turn the login screen on to use it");
    if (act(u, RA_ADD, admin ? RA_F_ADMIN : 0, name, pw, full, need ? ad : "", l) >= 0) go_view(u, V_ONE);
}

static void view_pw(ui_ctx *u, int x, int y)
{
    const struct ui_theme *T = ui_theme_get();
    int go = 0, adm = !strcmp(pwfor, RA_ADMIN);
    char l[160];
    if (adm) snprintf(l, sizeof(l), "New admin password, asked for big changes only");
    else snprintf(l, sizeof(l), "New password for %s", pwfor);
    ui_label(u->s, x, y, l, T->text);
    y += 32;
    if (focus) { ui_focus_next(u); focus = 0; }
    ui_label(u->s, x, y + 4, "New password", T->text);
    if (ui_do_password(u, x + 120, y, 240, pw, (int)sizeof(pw)) == 2) go = 1;
    y += 32;
    ui_label(u->s, x, y + 4, "The same again", T->text);
    if (ui_do_password(u, x + 120, y, 240, pw2, (int)sizeof(pw2)) == 2) go = 1;
    y += 42;
    if (ui_do_button(u, x + 120, y, 110, 30, "Set")) go = 1;
    if (ui_do_button(u, x + 240, y, 110, 30, "Cancel") || u->key == GFX_KEY_ESC) { u->key = 0; msg[0] = 0; go_view(u, V_ONE); return; }
    if (!go) return;
    ui_redraw(u);
    focus = 1;
    if (!pw[0]) { say("Type a password."); return; }
    if (strcmp(pw, pw2)) { say("The two passwords are not the same."); return; }
    snprintf(l, sizeof(l), adm ? "The admin password is set" : "The password of %s is changed", pwfor);
    if (act(u, RA_PASSWD, 0, pwfor, pw, NULL, NULL, l) >= 0) go_view(u, V_ONE);
}

static void delete_one(ui_ctx *u, const struct ra_acct *a)
{
    static const char *const lab[] = { "Keep files", "Delete files", "Cancel" };
    char t[300], n[RA_NAME + 1];
    int r;
    strcpy(n, a->name);
    snprintf(t, sizeof(t), "Delete the account %s?\n\nKeep files: the folder /home/%s stays; a new account\nwith the same name gets it back.\nDelete files: the folder goes too. This cannot be undone.", n, n);
    r = ui_msgbox_ex("Delete account", t, UI_MB_YESNOCANCEL | UI_MB_WARN, lab);
    ui_redraw(u);
    if (r != UI_YES && r != UI_NO) return;
    if (r == UI_NO) {
        snprintf(t, sizeof(t), "Everything in /home/%s is deleted for ever.\n\nAre you sure?", n);
        if (ui_msgbox("Delete account and files", t, UI_MB_YESNO | UI_MB_WARN) != UI_YES) return;
    }
    snprintf(t, sizeof(t), r == UI_NO ? "%s and its files are deleted" : "%s is deleted; its files stay in /home", n);
    act(u, RA_DEL, r == UI_NO ? RA_F_FILES : 0, n, NULL, NULL, NULL, t);
}

static void view_one(ui_ctx *u, int x, int y, gfx_font *big)
{
    const struct ui_theme *T = ui_theme_get();
    struct ra_acct a;
    char l[200];
    int i, r, t;
    if (!nwho) {
        ui_label(u->s, x, y, "There are no accounts yet: everything runs as root.", T->text);
        ui_label(u->s, x, y + 24, "Start > System > Set up my account also moves your files.", T->text_dim);
        return;
    }
    a = who[sel];
    roz_face_draw(u->s, x + 36, y + 36, 36, a.name, pic[sel], big);
    ui_label(u->s, x + 90, y + 10, a.full[0] ? a.full : a.name, T->text);
    snprintf(l, sizeof(l), "%s, %s", a.name, a.haspw ? "has a password" : "no password");
    ui_label(u->s, x + 90, y + 32, l, T->text_dim);
    if (pic[sel] && ui_do_button(u, x + 340, y + 22, 130, 28, "Remove picture")) act(u, RA_FACE, 0, a.name, NULL, "", NULL, "The picture is removed");
    y += 92;
    ui_label(u->s, x, y + 4, "Name to show", T->text);
    r = ui_do_textbox(u, x + 120, y, 240, full, (int)sizeof(full));
    if ((ui_do_button(u, x + 370, y - 2, 80, 28, "Save") || r == 2) && strcmp(full, a.full)) act(u, RA_SHOWN, 0, a.name, NULL, full, NULL, "The name is changed");
    y += 40;
    t = a.admin;
    ui_do_radio(u, x, y, "Standard", &t, 0);
    ui_do_radio(u, x + 120, y, "Administrator", &t, 1);
    if (t != a.admin) act(u, RA_TYPE, t ? RA_F_ADMIN : 0, a.name, NULL, NULL, NULL, t ? "Administrator now (from the next sign-in)" : "Standard now (from the next sign-in)");
    y += 34;
    i = !strcmp(autol, a.name);
    if (ui_do_check(u, x, y, "Signs in by itself when the computer starts", &i)) act(u, RA_AUTO, 0, i ? a.name : "", NULL, NULL, NULL, i ? "Signs in by itself from the next start" : "The login screen asks from the next start");
    y += 36;
    if (ui_do_button(u, x, y, 130, 28, "Set password...")) { strcpy(pwfor, a.name); msg[0] = 0; go_view(u, V_PW); return; }
    if (a.haspw && !a.admin && ui_do_button(u, x + 140, y, 150, 28, "Remove password") &&
        ui_msgbox("Remove password", "Without a password whoever uses this PC can open these files.\n\nGo on?", UI_MB_YESNO | UI_MB_WARN) == UI_YES)
        act(u, RA_PASSWD, 0, a.name, "", NULL, NULL, "The account has no password now");
    if (ui_do_button(u, x + 340, y, 130, 28, "Delete account...")) delete_one(u, &a);
}

int main(int argc, char **argv)
{
    const char *raised = getenv("ROZ_RAISED_FOR");
    gfx_font *big;
    int i, r, top = 0;
    ui_ctx u;
    (void)argv;
    if (argc > 1) { fprintf(stderr, "usage: rozaccounts   (help rozaccounts)\n"); return 2; }
    if (geteuid() != 0) { fprintf(stderr, "rozaccounts: needs full access: runas -g rozaccounts\n"); return 1; }
    if ((r = load(NULL)) < 0) { ui_msgbox_window("Manage accounts", ra_strerror(r), UI_MB_OK | UI_MB_ERROR); return 1; }
    if (raised) for (i = 0; i < nwho; i++) { struct passwd *p = getpwnam(who[i].name); if (p && p->pw_uid == (uid_t)atol(raised)) sel = i; }
    if (gfx_init_window("Manage accounts", W, H) < 0) { perror("rozaccounts"); return 1; }
    ui_init(&u);
    big = gfx_font_system(0, 36);
    snprintf(full, sizeof(full), "%s", nwho ? who[sel].full : "");
    while (ui_run(&u)) {
        const struct ui_theme *T = ui_theme_get();
        int x = LW + 20, lh = u.h - 26 - 56, rows = lh / ROW, sy = u.h - 26 - 112;
        gfx_clear(u.s, T->window_bg);
        ui_panel(u.s, 0, 0, LW, u.h - 26, T->face, 1);
        /* ---------- বাঁয়ে সবাই ---------- */
        if (nwho > rows) ui_do_vscroll(&u, LW - 20, 6, 16, lh - 6, &top, nwho, rows);
        else top = 0;
        if (nwho > rows && u.wheel && ui_hover(&u, 0, 0, LW, lh)) top += u.wheel;
        if (top > nwho - rows) top = nwho - rows;
        if (top < 0) top = 0;
        for (i = top; i < nwho && i < top + rows; i++) {
            int ry = 8 + (i - top) * ROW, rw = LW - 16 - (nwho > rows ? 16 : 0), on = view == V_ONE && i == sel;
            if (on) gfx_fill_rect(u.s, 8, ry, rw, ROW - 4, T->select);
            else if (ui_hover(&u, 8, ry, rw, ROW - 4)) gfx_fill_rect(u.s, 8, ry, rw, ROW - 4, T->face_hover);
            roz_face_draw(u.s, 30, ry + 21, 16, who[i].name, pic[i], NULL);
            gfx_set_clip(u.s, 8, ry, rw - 4, ROW - 4);
            ui_label(u.s, 54, ry + 4, who[i].full[0] ? who[i].full : who[i].name, on ? GFX_WHITE : T->text);
            ui_label(u.s, 54, ry + 22, who[i].admin ? "Administrator" : "Standard", on ? GFX_WHITE : T->text_dim);
            gfx_reset_clip(u.s);
            if (ui_clicked(&u, 8, ry, rw, ROW - 4)) { sel = i; msg[0] = 0; go_view(&u, V_ONE); }
        }
        if (ui_do_button(&u, 12, u.h - 26 - 44, LW - 24, 32, "Add account...")) { msg[0] = 0; go_view(&u, V_ADD); }
        /* ---------- ডানে ---------- */
        if (view == V_ADD) view_add(&u, x, 18);
        else if (view == V_PW) view_pw(&u, x, 18);
        else {
            view_one(&u, x, 18, big);
            /* ---------- নিচে: পুরো PC-র ---------- */
            ui_separator(u.s, x, sy - 12, u.w - x - 14);
            i = login_on;
            if (ui_do_check(&u, x, sy, "Show the login screen when rozOS starts", &i)) {
                if (i || ui_msgbox("Login screen", "Without the login screen the desktop runs as root, for everybody:\nno passwords, no lock, and the files of all accounts are open.\n\nTurn it off from the next start?", UI_MB_YESNO | UI_MB_WARN) == UI_YES)
                    act(&u, RA_SCREEN, i ? RA_F_ADMIN : 0, NULL, NULL, NULL, NULL, i ? "The login screen comes from the next start" : "No login screen from the next start");
                ui_redraw(&u);
            }
            ui_label(u.s, x, sy + 42, adminpw ? "Separate admin password: set" : "Separate admin password: not set", T->text);
            if (ui_do_button(&u, x + 230, sy + 36, 110, 28, adminpw ? "Change..." : "Choose...")) { strcpy(pwfor, RA_ADMIN); msg[0] = 0; go_view(&u, V_PW); }
            if (adminpw && ui_do_button(&u, x + 350, sy + 36, 110, 28, "Remove") &&
                ui_msgbox("Admin password", "Big changes then need the password of an Administrator.\n\nRemove the separate admin password?", UI_MB_YESNO | UI_MB_QUESTION) == UI_YES)
                act(&u, RA_PASSWD, 0, RA_ADMIN, "", NULL, NULL, "The separate admin password is removed");
        }
        if (msg[0]) ui_label(u.s, x, u.h - 26 - 32, msg, bad ? RED : T->text);
        ui_statusbar(u.s, 0, u.h - 26, u.w, 26, login_on ? "Login screen: on" : "Login screen: off (the desktop runs as root)");
        if (u.key == GFX_KEY_ESC && view == V_ONE) ui_quit(&u);
    }
    gfx_quit();
    forget();
    return 0;
}

/* rozOS — user: অ্যাকাউন্ট দেখা, যোগ, মোছা, পাসওয়ার্ড, ধরন (ধাপ ৪২ণ)
 *   user [list]
 *   user add NAME [--admin] [--full "NAME"] [--no-password]
 *   user del NAME [--files]
 *   user password [NAME | admin] [--none]
 *   user type NAME admin|standard
 *   user name NAME "SHOWN NAME"    দেখানোর নাম (ধাপ ৪২aa; "" = শুধু NAME)
 *   user autologin on [NAME]|off   চালু হলে নিজে নিজে ঢোকা (ধাপ ৪২ফ)
 *   user login on|off          rozOS চালু হলে লগইন পর্দা (ধাপ ৪২প)
 * সব কাজ rozauthd করে; root না হলে Administrator-এর পাসওয়ার্ড চায় (নিজের পাসওয়ার্ড বদলাতে নিজেরটাই)। */

#include <rozauth.h>

static char list[RA_MAX];
static const char *s[RA_NSTR];
static char auth[RA_NAME + 1], authpw[RA_PW + 1], pw[RA_PW + 1], adminpw[RA_PW + 1];

static int usage(void)
{
    fprintf(stderr, "usage: user [list]\n"
                    "       user add NAME [--admin] [--full \"FULL NAME\"] [--no-password]\n"
                    "       user del NAME [--files]\n"
                    "       user password [NAME | admin] [--none]\n"
                    "       user type NAME admin|standard\n"
                    "       user name NAME \"NAME TO SHOW\"\n"
                    "       user login on|off\n"
                    "       user autologin on [NAME] | off         (help user)\n");
    return 1;
}
static int done(int r)
{
    ra_wipe(authpw, sizeof(authpw)); ra_wipe(pw, sizeof(pw)); ra_wipe(adminpw, sizeof(adminpw));
    if (r < 0) fprintf(stderr, "user: %s\n", ra_strerror(r));
    return r < 0;
}

/* নতুন পাসওয়ার্ড, টার্মিনালে দুবার; 0 = মিলেছে */
static int new_pw(const char *what, char out[RA_PW + 1])
{
    char prompt[80], again[RA_PW + 1];
    int r = 0;
    snprintf(prompt, sizeof(prompt), "New password for %s: ", what);
    ra_getpass(prompt, out);
    if (isatty(0) && out[0]) {
        ra_getpass("The same again: ", again);
        r = strcmp(out, again);
        ra_wipe(again, sizeof(again));
        if (r) fprintf(stderr, "user: the two passwords are not the same\n");
    }
    return r ? -1 : 0;
}

static void conf_get(const char *key, char *out, size_t n)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char l[200];
    size_t k = strlen(key);
    out[0] = 0;
    while (f && fgets(l, sizeof(l), f)) if (!strncmp(l, key, k) && l[k] == '=') { l[strcspn(l, "\r\n")] = 0; snprintf(out, n, "%s", l + k + 1); }
    if (f) fclose(f);
}

static int login_on(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char l[200];
    int on = 0;
    while (f && fgets(l, sizeof(l), f)) if (!strncmp(l, "login=", 6)) on = !strncmp(l + 6, "on", 2);
    if (f) fclose(f);
    return on;
}

static int show(void)
{
    const char *p = list;
    struct ra_acct a;
    int n = 0, adminpw_set = 0;
    while (ra_next(&p, &a)) {
        if (!strcmp(a.name, RA_ADMIN)) { adminpw_set = a.haspw; continue; }
        if (!n++) printf("%-20s  %-13s  %-8s  %s\n", "NAME", "TYPE", "PASSWORD", "FULL NAME");
        printf("%-20s  %-13s  %-8s  %s\n", a.name, a.admin ? "Administrator" : "Standard", a.haspw ? "yes" : "none", a.full);
    }
    if (!n) printf("No accounts yet: everything runs as root. Make one with: user add NAME\n");
    if (n) printf("Login screen when rozOS starts: %s\n", login_on() ? "on" : "off (turn it on: user login on)");
    if (n && login_on()) {
        char au[64];
        conf_get("autologin", au, sizeof(au));
        if (au[0]) printf("Signs in by itself at the start: %s\n", au);
    }
    if (adminpw_set) printf("A separate admin password is set (change it: user password admin).\n");
    return 0;
}

static int add(int argc, char **argv)
{
    int i, admin = 0, nopw = 0, r, any = 0;
    const char *full = "", *p = list;
    struct ra_acct a;
    for (i = 3; i < argc; i++) {
        if (!strcmp(argv[i], "--admin")) admin = 1;
        else if (!strcmp(argv[i], "--no-password")) nopw = 1;
        else if (!strcmp(argv[i], "--full") && i + 1 < argc) full = argv[++i];
        else return usage();
    }
    if (admin && nopw) return done(RA_EADMINPW);
    if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
    if (!nopw && new_pw(argv[2], pw) < 0) return 1;
    if (admin && !pw[0]) return done(RA_EADMINPW);
    if (!pw[0]) fprintf(stderr, "No password: whoever uses this PC can open the files of %s.\n", argv[2]);
    while (ra_next(&p, &a)) if (!strcmp(a.name, RA_ADMIN) ? a.haspw : a.admin) any = 1;
    if (!admin && !any) {                        /* প্রথম অ্যাকাউন্ট Standard: বড় বদলের জন্য আলাদা admin পাসওয়ার্ড */
        fprintf(stderr, "There is no Administrator yet, so choose an admin password. It is asked for big changes only.\n");
        if (new_pw("admin", adminpw) < 0) return 1;
        if (!adminpw[0]) return done(RA_ENEEDADMIN);
    }
    s[RA_USERPW] = pw; s[RA_FULL] = full; s[RA_ADMINPW] = adminpw;
    r = ra_call(NULL, RA_ADD, admin ? RA_F_ADMIN : 0, s, NULL, 0);
    if (r >= 0) printf("%s is now %s account; its files are in /home/%s%s\n", argv[2], admin ? "an Administrator" : "a Standard", argv[2],
                       r == 1000 ? " (the folder kept from before)" : "");
    return done(r);
}

static int del(int argc, char **argv)
{
    int files = argc == 4 && !strcmp(argv[3], "--files"), r;
    char yes[16] = "";
    struct ra_acct a;
    if (argc > 3 + files) return usage();
    if (!ra_find(list, argv[2], &a) || !strcmp(argv[2], RA_ADMIN)) return done(RA_ENOUSER);
    if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
    if (files && isatty(0)) {
        fprintf(stderr, "Delete %s AND everything in /home/%s? This cannot be undone. Type yes: ", argv[2], argv[2]);
        fflush(stderr);
        if (!fgets(yes, sizeof(yes), stdin) || strncmp(yes, "yes", 3)) { fprintf(stderr, "Nothing was deleted.\n"); return 1; }
    }
    r = ra_call(NULL, RA_DEL, files ? RA_F_FILES : 0, s, NULL, 0);
    if (r == 1001) printf("%s is deleted, but some files in /home/%s could not be.\n", argv[2], argv[2]);
    else if (r >= 0) printf("%s is deleted%s%s\n", argv[2], files ? " with its files" : "; its files stay in /home/", files ? "" : argv[2]);
    return done(r);
}

static int password(int argc, char **argv)
{
    static char me[RA_NAME + 1];
    int none = 0, i, r, self;
    const char *n = NULL;
    struct passwd *p = getpwuid(geteuid());
    struct ra_acct a;
    if (p) snprintf(me, sizeof(me), "%s", p->pw_name);
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--none")) none = 1;
        else if (!n) n = argv[i];
        else return usage();
    }
    if (!n) n = me;
    if (!strcmp(n, "root") || !strcmp(n, RA_ADMIN)) n = RA_ADMIN;
    if (!ra_find(list, n, &a)) return done(RA_ENOUSER);
    self = geteuid() != 0 && !strcmp(n, me);
    if (self) {
        strcpy(auth, me);
        if (a.haspw) ra_getpass("Your password now: ", authpw);
    } else if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
    if (!none && new_pw(n, pw) < 0) return 1;
    if (!none && !pw[0]) { fprintf(stderr, "user: nothing typed, nothing changed (--none removes the password)\n"); return 1; }
    s[RA_USER] = n; s[RA_USERPW] = pw;
    r = ra_call(NULL, RA_PASSWD, 0, s, NULL, 0);
    if (r >= 0) printf(none ? "%s has no password now.\n" : "The password of %s is changed.\n", n);
    return done(r);
}

int main(int argc, char **argv)
{
    const char *c = argc > 1 ? argv[1] : "list";
    int r;
    if (argc > 1 && (!strcmp(c, "--help") || !strcmp(c, "-h"))) return usage();
    if ((r = ra_call(NULL, RA_LIST, 0, s, list, sizeof(list))) < 0) return done(r);
    s[RA_AUTH] = auth;
    s[RA_AUTHPW] = authpw;
    if (argc > 2) s[RA_USER] = argv[2];
    if (!strcmp(c, "list") && argc <= 2) return show();
    if (!strcmp(c, "add") && argc > 2) return add(argc, argv);
    if (!strcmp(c, "del") && argc > 2) return del(argc, argv);
    if (!strcmp(c, "password")) return password(argc, argv);
    if (!strcmp(c, "type") && argc == 4 && (!strcmp(argv[3], "admin") || !strcmp(argv[3], "standard"))) {
        int admin = argv[3][0] == 'a';
        if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
        r = ra_call(NULL, RA_TYPE, admin ? RA_F_ADMIN : 0, s, NULL, 0);
        if (r >= 0) printf("%s is %s now (from the next sign-in).\n", argv[2], admin ? "an Administrator" : "a Standard user");
        return done(r);
    }
    if (!strcmp(c, "name") && argc == 4) {       /* ধাপ ৪২aa: নিজেরটা পাসওয়ার্ড ছাড়া */
        struct passwd *me = getpwuid(getuid());
        if (!(me && !strcmp(me->pw_name, argv[2])) && (r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
        s[RA_FULL] = argv[3];
        r = ra_call(NULL, RA_SHOWN, 0, s, NULL, 0);
        if (r >= 0) printf("%s is shown as \"%s\" now.\n", argv[2], argv[3][0] ? argv[3] : argv[2]);
        return done(r);
    }
    if (!strcmp(c, "autologin") && argc >= 3 && argc <= 4 && (!strcmp(argv[2], "on") || (!strcmp(argv[2], "off") && argc == 3))) {
        struct passwd *me = getpwuid(getuid());
        const char *who = argc == 4 ? argv[3] : me && me->pw_uid ? me->pw_name : NULL;
        if (argv[2][1] == 'f') who = "";
        if (!who) { fprintf(stderr, "user: whose account? user autologin on NAME\n"); return 2; }
        if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
        s[RA_USER] = who;
        r = ra_call(NULL, RA_AUTO, 0, s, NULL, 0);
        if (r >= 0 && who[0]) printf("%s signs in by itself when the computer starts%s.\n", who, login_on() ? "" : " (once the login screen is on: user login on)");
        else if (r >= 0) printf("Nobody signs in by itself: the login screen asks.\n");
        return done(r);
    }
    if (!strcmp(c, "login") && argc == 3 && (!strcmp(argv[2], "on") || !strcmp(argv[2], "off"))) {
        int on = argv[2][1] == 'n';
        s[RA_USER] = NULL;
        if ((r = ra_ask_admin(NULL, auth, authpw)) < 0) return done(r);
        r = ra_call(NULL, RA_SCREEN, on ? RA_F_ADMIN : 0, s, NULL, 0);
        if (r >= 0 && on) printf("rozOS shows the login screen from the next start. Text mode asks for a name too.\n"
                                 "If you cannot sign in: choose \"root, no login\" in the boot menu, then: user login off\n");
        else if (r >= 0) printf("No login screen from the next start: the desktop runs as root, as before.\n");
        return done(r);
    }
    return usage();
}

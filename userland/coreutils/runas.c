/* rozOS — runas COMMAND [ARGUMENTS]: একটা কমান্ড পুরো ক্ষমতায় (root) চালানো (ধাপ ৪২ণ)
 *   runas -g COMMAND         পাসওয়ার্ড টার্মিনালে নয়, পুরো পর্দার অনুমতির জানালায় (ধাপ ৪২ধ; Files, Start মেনু, Settings এটা ডাকে)
 *   runas -a NAME COMMAND    NAME = কোন Administrator-এর পাসওয়ার্ড ("admin" = আলাদা admin পাসওয়ার্ড)
 * ক্ষমতা দেয় rozauthd; এই প্রোগ্রাম শুধু পাসওয়ার্ড চায় আর শেষ পর্যন্ত অপেক্ষা করে। */

#include <rozauth.h>

/* জানালা দেখানো গেল না: টার্মিনাল না থাকলে (মেনু থেকে) কারণটা ছোট একটা উইন্ডোতে। "No" চাপা হলে কিছু বলার নেই */
static int say(int r)
{
    if (isatty(2)) fprintf(stderr, "runas: %s\n", ra_strerror(r));
    else if (r != RA_ENO) execl("/bin/rozconsent", "rozconsent", "--say", ra_strerror(r), (char *)NULL);
    return 125;
}

/* ধাপ ৪২ak: ISO-র "live" ইউজার (পাসওয়ার্ড ছাড়া Administrator): ডেস্কটপ থাকলে জানালায় Yes, টেক্সট মোডে সরাসরি। 1 = সে-ই */
static int live_me(void)
{
    static char list[RA_MAX];
    const char *const none[RA_NSTR] = { 0 };
    struct passwd *me = getpwuid(geteuid());
    struct ra_acct a;
    return access("/etc/rozos-live", F_OK) == 0 && me && !strcmp(me->pw_name, "live") && ra_call(NULL, RA_LIST, 0, none, list, sizeof(list)) >= 0 &&
           ra_find(list, "live", &a) && a.admin && !a.haspw;
}

int main(int argc, char **argv)
{
    const char *want = NULL, *s[RA_NSTR] = { 0 };
    char auth[RA_NAME + 1], pw[RA_PW + 1];
    int io[3] = { 0, 1, 2 }, i = 1, r, status = 0, dialog = 0, live;
    if (argc > 2 && !strcmp(argv[1], "-a")) { want = argv[2]; i = 3; }
    else if (argc > 1 && !strcmp(argv[1], "-g")) { dialog = 1; i = 2; }
    if (i >= argc || argv[i][0] == '-') {
        fprintf(stderr, "usage: runas [-a ADMINISTRATOR | -g] COMMAND [ARGUMENTS]   (help user)\n");
        return 1;
    }
    if (geteuid() == 0) {                        /* আগেই root */
        execvp(argv[i], argv + i);
        fprintf(stderr, "runas: %s: %s\n", argv[i], strerror(errno));
        return errno == ENOENT ? 127 : 126;
    }
    live = !want && live_me();
    if (live && ra_desk_uid() == (long)geteuid()) dialog = 1;
    if (dialog) {
        r = ra_dialog(NULL, argv + i, io, &status);
        return r < 0 ? say(r) : status;
    }
    if (live) { strcpy(auth, "live"); pw[0] = 0; r = 0; }
    else r = ra_ask_admin(want, auth, pw);
    if (r == 0) {
        s[RA_AUTH] = auth;
        s[RA_AUTHPW] = pw;
        s[RA_TERM] = getenv("TERM");
        r = ra_run(NULL, RA_RUN, s, argv + i, io, &status);
    }
    ra_wipe(pw, sizeof(pw));
    if (r < 0) {
        fprintf(stderr, "runas: %s\n", ra_strerror(r));
        return 125;
    }
    return status;
}

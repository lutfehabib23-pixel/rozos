/* rozOS — login [NAME]: টার্মিনালে একজন ইউজার হয়ে ঢোকা (ধাপ ৪২ণ)। exit দিলে আগের জায়গায় ফেরা।
 * পাসওয়ার্ড দেখা আর ইউজার বদলানো দুটোই rozauthd-এর কাজ। */

#include <rozauth.h>

int main(int argc, char **argv)
{
    static char list[RA_MAX];
    const char *s[RA_NSTR] = { 0 };
    char name[64], pw[RA_PW + 1];
    int io[3] = { 0, 1, 2 }, r, status = 0, i;
    struct ra_acct a;
    if (argc > 2 || (argc == 2 && argv[1][0] == '-')) {
        fprintf(stderr, "usage: login [NAME]   (help user)\n");
        return 1;
    }
    for (i = 0; i < 3; i++) {
        if (argc == 2) snprintf(name, sizeof(name), "%s", argv[1]);
        else {
            fprintf(stderr, "User name: ");
            fflush(stderr);
            if (!fgets(name, sizeof(name), stdin)) return 1;
            name[strcspn(name, "\r\n")] = 0;
            if (!name[0]) { i--; continue; }
        }
        if ((r = ra_call(NULL, RA_LIST, 0, s, list, sizeof(list))) < 0) break;
        pw[0] = 0;
        if (!ra_find(list, name, &a) || a.haspw) ra_getpass("Password: ", pw);   /* নাম ভুল হলেও একই প্রশ্ন */
        s[RA_USER] = name;
        s[RA_USERPW] = pw;
        s[RA_TERM] = getenv("TERM");
        r = strlen(name) > RA_NAME ? RA_EWRONG : ra_run(NULL, RA_LOGIN, s, NULL, io, &status);
        ra_wipe(pw, sizeof(pw));
        if (r == 0) return status;
        if (r != RA_EWRONG) break;
        fprintf(stderr, "The user name or password is wrong.\n");
    }
    if (r != RA_EWRONG) fprintf(stderr, "login: %s\n", ra_strerror(r));
    return 1;
}

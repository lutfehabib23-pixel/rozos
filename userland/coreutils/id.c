/* rozOS — id [-u | -g | -G] [-n] [-r] [user]: কে আমি, কোন কোন গ্রুপে (ধাপ ৪২ড)
 *   id           uid=0(root) gid=0(root) groups=0(root)
 *   -u -g -G     শুধু uid, gid, বা সব গ্রুপ;  -n নম্বরের বদলে নাম;  -r কার্যকর (e) নয়, আসল id */

#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <pwd.h>
#include <grp.h>

#define MAXG 33                                  /* কার্নেলের ৩২ + নিজের gid */

static const char *uname_of(uid_t u) { struct passwd *p = getpwuid(u); return p ? p->pw_name : NULL; }
static const char *gname_of(gid_t g) { struct group *p = getgrgid(g); return p ? p->gr_name : NULL; }

static void full(const char *label, unsigned id, const char *name)
{
    printf("%s%u", label, id);
    if (name) printf("(%s)", name);
}

static int one(unsigned id, const char *name, int want_name, const char *end)
{
    if (want_name && name) printf("%s%s", name, end);
    else printf("%u%s", id, end);
    if (want_name && !name) {
        fprintf(stderr, "id: no name for id %u\n", id);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    int c, what = 0, names = 0, real = 0, n, i, k, r = 0;
    uid_t uid, euid;
    gid_t gid, egid, g[MAXG];
    while ((c = getopt(argc, argv, "ugGnr")) != -1) {
        if (c == 'n') names = 1;
        else if (c == 'r') real = 1;
        else if ((c == 'u' || c == 'g' || c == 'G') && (!what || what == c)) what = c;
        else goto usage;
    }
    if (argc - optind > 1 || (!what && (names || real))) goto usage;
    if (optind < argc) {
        struct passwd *p = getpwnam(argv[optind]);
        if (!p) {
            fprintf(stderr, "id: %s: no such user\n", argv[optind]);
            return 1;
        }
        uid = euid = p->pw_uid;
        gid = egid = p->pw_gid;
        n = MAXG;
        if (getgrouplist(argv[optind], gid, g, &n) < 0) n = MAXG;
    } else {
        uid = getuid(); euid = geteuid();
        gid = getgid(); egid = getegid();
        g[0] = egid;
        n = getgroups(MAXG - 1, g + 1);
        n = n < 0 ? 1 : n + 1;
        for (i = k = 1; i < n; i++) if (g[i] != egid) g[k++] = g[i];   /* নিজের gid দুবার নয় */
        n = k;
    }
    if (what == 'u') return one(real ? uid : euid, uname_of(real ? uid : euid), names, "\n");
    if (what == 'g') return one(real ? gid : egid, gname_of(real ? gid : egid), names, "\n");
    if (what == 'G') {
        for (i = 0; i < n; i++) r |= one(g[i], gname_of(g[i]), names, i + 1 < n ? " " : "\n");
        return r;
    }
    full("uid=", uid, uname_of(uid));
    full(" gid=", gid, gname_of(gid));
    if (euid != uid) full(" euid=", euid, uname_of(euid));
    if (egid != gid) full(" egid=", egid, gname_of(egid));
    for (i = 0; i < n; i++) full(i ? "," : " groups=", g[i], gname_of(g[i]));
    printf("\n");
    return 0;
usage:
    fprintf(stderr, "usage: id [-u | -g | -G] [-n] [-r] [user]\n");
    return 2;
}

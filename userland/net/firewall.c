/* rozOS — firewall: বাইরে থেকে আসা সংযোগের নিয়ম (ধাপ ৩৯ঠ; কার্নেলের অংশ kernel/net/firewall.c)
 *
 *   firewall [status]                     অবস্থা, অনুমতির তালিকা, আটকানোর গণনা, শেষ কয়টা আটকানো
 *   firewall on | off                     চালু / বন্ধ
 *   firewall allow tcp|udp PORT[-PORT] [lan]   বাইরে থেকে ওই পোর্টে আসতে দেওয়া (lan: শুধু LAN থেকে)
 *   firewall deny tcp|udp PORT[-PORT]     অনুমতি সরানো
 *   firewall ping lan|all|off             বাইরে থেকে ping-এর উত্তর
 *   firewall reset                        ডিফল্ট নিয়ম (on, ping lan, rozDroplet 47474 শুধু LAN থেকে)
 *   firewall load                         /etc/firewall.conf আবার পড়ে বসানো
 *   firewall check tcp|udp PORT ADDR | check ping ADDR    নিয়ম অনুযায়ী কী হতো
 * ধাপ ৪০প — প্রোগ্রামের নিয়ম (PROGRAM = পুরো পথ, বা PATH-এ খোঁজা নাম):
 *   firewall app                          প্রোগ্রামের নিয়মের তালিকা (কতবার আটকানো সহ)
 *   firewall app PROGRAM out allow|deny|default [in allow|lan|deny|default]
 *   firewall app PROGRAM in allow|lan|deny|default
 *   firewall app PROGRAM remove           এই প্রোগ্রামের নিয়ম মোছা
 *   firewall block PROGRAM | unblock PROGRAM    = app PROGRAM out deny | out default
 *   firewall check out|in PROGRAM tcp|udp PORT ADDR
 * ধাপ ৪০ব — "অনুমতি দেবেন?" জানালা (fwask):
 *   firewall ask in on|off                বাইরে থেকে কেউ এলে জিজ্ঞাসা (ডিফল্ট on)
 *   firewall ask out on|off               নতুন প্রোগ্রাম বাইরে গেলে জিজ্ঞাসা (ডিফল্ট off)
 * প্রতিটা বদল /etc/firewall.conf-এ লেখা — রিবুটের পরে init সেটা পড়ে বসায়। ফাইল না থাকলে কার্নেলের ডিফল্ট। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>

#define DEV  "/dev/firewall"
#define CONF "/etc/firewall.conf"
#define MAXR 32
#define MAXA 32                              /* ধাপ ৪০প: প্রোগ্রামের নিয়ম (কার্নেলের FW_MAXAPP) */
#define BUFSZ 8192

static int on = 1;
static char ping[8] = "lan";
static char rules[MAXR][48];
static int nrule;
static char apps[MAXA][200];                 /* ধাপ ৪০প: "app PATH out M in M" */
static int napp;
static int ask_in = 1, ask_out = 0;          /* ধাপ ৪০ব */

static void defaults(void)
{
    on = 1;
    strcpy(ping, "lan");
    nrule = 2;
    napp = 0;                                /* ধাপ ৪০প */
    ask_in = 1; ask_out = 0;                 /* ধাপ ৪০ব */
    strcpy(rules[0], "allow tcp 47474 lan");
    strcpy(rules[1], "allow udp 47474 lan");
}

/* conf পড়া; না থাকলে ডিফল্ট। 1 = ফাইল ছিল */
static int load_conf(void)
{
    FILE *f = fopen(CONF, "r");
    char l[128];
    if (!f) { defaults(); return 0; }
    on = 1; strcpy(ping, "lan"); nrule = 0; napp = 0; ask_in = 1; ask_out = 0;
    while (fgets(l, sizeof(l), f)) {
        char *h = strchr(l, '#');
        if (h) *h = 0;
        l[strcspn(l, "\r\n")] = 0;
        if (!strcmp(l, "on")) on = 1;
        else if (!strcmp(l, "off")) on = 0;
        else if (!strncmp(l, "ping ", 5)) snprintf(ping, sizeof(ping), "%s", l + 5);
        else if (!strncmp(l, "allow ", 6) && nrule < MAXR) snprintf(rules[nrule++], sizeof(rules[0]), "%s", l);
        else if (!strncmp(l, "app ", 4) && napp < MAXA) snprintf(apps[napp++], sizeof(apps[0]), "%s", l);   /* ধাপ ৪০প */
        else if (!strcmp(l, "ask in on")) ask_in = 1;          /* ধাপ ৪০ব */
        else if (!strcmp(l, "ask in off")) ask_in = 0;
        else if (!strcmp(l, "ask out on")) ask_out = 1;
        else if (!strcmp(l, "ask out off")) ask_out = 0;
    }
    fclose(f);
    return 1;
}

static int conf_text(char *b, size_t n)
{
    size_t k = 0;
    int i;
    k += (size_t)snprintf(b + k, n - k, "%s\nping %s\n", on ? "on" : "off", ping);
    for (i = 0; i < nrule && k < n; i++) k += (size_t)snprintf(b + k, n - k, "%s\n", rules[i]);
    for (i = 0; i < napp && k < n; i++) k += (size_t)snprintf(b + k, n - k, "%s\n", apps[i]);   /* ধাপ ৪০প */
    if (k < n) k += (size_t)snprintf(b + k, n - k, "ask in %s\nask out %s\n", ask_in ? "on" : "off", ask_out ? "on" : "off");   /* ৪০ব */
    return (int)(k < n ? k : n);
}

/* কার্নেলে লেখা; 0 = ঠিক */
static int dev_write(const char *s)
{
    int fd = open(DEV, O_WRONLY), r;
    if (fd < 0) { fprintf(stderr, "firewall: %s: %s\n", DEV, strerror(errno)); return -1; }
    r = (int)write(fd, s, strlen(s));
    close(fd);
    return r < 0 ? -1 : 0;
}

/* পুরো নিয়ম কার্নেলে বসানো ("clear" + conf-এর লেখা) */
static int apply(void)
{
    static char b[BUFSZ];
    strcpy(b, "clear\n");
    conf_text(b + 6, sizeof(b) - 6);
    return dev_write(b);
}

static int save_conf(void)
{
    static char b[BUFSZ];
    FILE *f = fopen(CONF ".new", "w");
    if (!f) { fprintf(stderr, "firewall: cannot write %s: %s\n", CONF, strerror(errno)); return -1; }
    fprintf(f, "# rozOS firewall - written by `firewall` (help firewall)\n");
    conf_text(b, sizeof(b));
    fputs(b, f);
    if (fclose(f) != 0 || rename(CONF ".new", CONF) != 0) {
        fprintf(stderr, "firewall: cannot write %s: %s\n", CONF, strerror(errno));
        return -1;
    }
    return 0;
}

static int show(const char *only)
{
    static char b[BUFSZ];
    int fd = open(DEV, O_RDONLY), n, k = 0;
    if (fd < 0) { fprintf(stderr, "firewall: %s: %s\n", DEV, strerror(errno)); return 1; }
    while ((n = (int)read(fd, b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
    close(fd);
    b[k] = 0;
    if (only) {                              /* একটা লাইন ("check:") */
        char *p = strstr(b, only);
        if (p) { p[strcspn(p, "\n")] = 0; printf("%s\n", p); }
        return 0;
    }
    fputs(b, stdout);
    if (access(CONF, F_OK) != 0) printf("(no %s - default rules)\n", CONF);
    return 0;
}

/* "PORT" বা "LO-HI" — ঠিক হলে 1 */
static int port_ok(const char *s, unsigned *lo, unsigned *hi)
{
    char *e;
    unsigned long a = strtoul(s, &e, 10), b = a;
    if (e == s) return 0;
    if (*e == '-') { const char *t = e + 1; b = strtoul(t, &e, 10); if (e == t) return 0; }
    if (*e || a == 0 || b < a || b > 65535) return 0;
    *lo = (unsigned)a; *hi = (unsigned)b;
    return 1;
}

static void usage(void)
{
    fprintf(stderr, "usage: firewall [status] | on | off | allow tcp|udp PORT[-PORT] [lan] | deny tcp|udp PORT[-PORT]\n"
                    "       | ping lan|all|off | reset | load | check tcp|udp PORT ADDR | check ping ADDR\n"
                    "       | app [PROGRAM [out allow|deny|default] [in allow|lan|deny|default] | PROGRAM remove]\n"
                    "       | block PROGRAM | unblock PROGRAM | check out|in PROGRAM tcp|udp PORT ADDR\n"
                    "       | ask in|out on|off\n");
}

/* ধাপ ৪০প: প্রোগ্রামের পুরো পথ — '/' দিয়ে শুরু হলে যেমন আছে, নইলে PATH-এ খোঁজা। 0 = পাওয়া গেছে */
static int prog_path(const char *name, char *out, size_t n)
{
    const char *path = getenv("PATH"), *p;
    if (name[0] == '/') {
        if (strlen(name) >= 127 || strchr(name, ' ')) return -1;
        snprintf(out, n, "%s", name);
        return 0;
    }
    if (!path || !path[0]) path = "/bin:/usr/bin";
    for (p = path; *p; ) {
        size_t l = strcspn(p, ":");
        snprintf(out, n, "%.*s/%s", (int)l, p, name);
        if (l && strlen(out) < 127 && access(out, X_OK) == 0) return 0;
        p += l;
        if (*p == ':') p++;
    }
    return -1;
}

/* apps[]-এ PATH-এর লাইন; না থাকলে -1 */
static int app_find(const char *path)
{
    int i;
    for (i = 0; i < napp; i++) {
        char pth[160];
        if (sscanf(apps[i], "app %159s", pth) == 1 && !strcmp(pth, path)) return i;
    }
    return -1;
}

/* PATH-এ নেই (প্রোগ্রাম মোছা হয়েছে) — আগের নিয়মের পথ নাম দিয়ে (…/NAME); 1 = পাওয়া গেছে */
static int rule_by_name(const char *name, char *out, size_t n)
{
    int i;
    if (strchr(name, '/')) return 0;
    for (i = 0; i < napp; i++) {
        char pth[160];
        const char *b;
        if (sscanf(apps[i], "app %159s", pth) != 1) continue;
        b = strrchr(pth, '/');
        if (b && !strcmp(b + 1, name)) { snprintf(out, n, "%s", pth); return 1; }
    }
    return 0;
}

static int mode_ok(const char *m, int in)
{
    return !strcmp(m, "allow") || !strcmp(m, "deny") || !strcmp(m, "default") || (in && !strcmp(m, "lan"));
}

/* "app PATH out M in M" বসানো (দুটোই default হলে মোছা); out/in NULL = আগেরটাই। 0 = ঠিক */
static int app_set(const char *path, const char *out, const char *in)
{
    char o[16] = "default", i2[16] = "default";
    int k = app_find(path);
    if (k >= 0) sscanf(apps[k], "app %*s out %15s in %15s", o, i2);
    if (out) snprintf(o, sizeof(o), "%s", out);
    if (in) snprintf(i2, sizeof(i2), "%s", in);
    if (!strcmp(o, "default") && !strcmp(i2, "default")) {
        if (k >= 0) { memmove(apps[k], apps[k + 1], (size_t)(napp - k - 1) * sizeof(apps[0])); napp--; }
        return 0;
    }
    if (k < 0) {
        if (napp >= MAXA) { fprintf(stderr, "firewall: too many program rules (%d)\n", MAXA); return -1; }
        k = napp++;
    }
    snprintf(apps[k], sizeof(apps[0]), "app %s out %s in %s", path, o, i2);
    return 0;
}

/* কার্নেলের "app ..." লাইনগুলো (আটকানোর গণনা সহ) */
static int show_apps(void)
{
    static char b[BUFSZ];
    int fd = open(DEV, O_RDONLY), n, k = 0, any = 0;
    char *p, *e;
    if (fd < 0) { fprintf(stderr, "firewall: %s: %s\n", DEV, strerror(errno)); return 1; }
    while ((n = (int)read(fd, b + k, sizeof(b) - 1 - (size_t)k)) > 0) k += n;
    close(fd);
    b[k] = 0;
    for (p = b; p && *p; p = e ? e + 1 : NULL) {
        char pth[160], o[16], i2[16];
        unsigned long long bo = 0, bi = 0;
        e = strchr(p, '\n');
        if (strncmp(p, "app ", 4)) continue;
        if (sscanf(p, "app %159s out %15s in %15s blocked %llu %llu", pth, o, i2, &bo, &bi) < 3) continue;
        printf("%s%s\n    going out: %s   coming in: %s   blocked: %llu out, %llu in\n", pth,
               strstr(p, " temp") && strstr(p, " temp") < (e ? e : p + strlen(p)) ? "   (until restart)" : "", o, i2, bo, bi);
        any = 1;
    }
    if (!any) printf("no program rules - every program may go out; coming in follows the port rules\n");
    return 0;
}

int main(int argc, char **argv)
{
    int was_on, i;
    char old_ping[8], old_rules[MAXR][48];
    static char old_apps[MAXA][200];         /* ধাপ ৪০প */
    int old_n, old_na, old_ai, old_ao;
    char post[240] = "";                     /* ধাপ ৪০ব: apply-এর পরে কার্নেলে আরেক লাইন ("এই চালুর জন্য" নিয়ম বদলাতে) */
    const char *c = argc > 1 ? argv[1] : "status";

    if (!strcmp(c, "status")) return show(NULL);
    if (!strcmp(c, "check")) {
        char b[160];
        if (argc < 4) { usage(); return 2; }
        if (!strcmp(argv[2], "out") || !strcmp(argv[2], "in")) {   /* ধাপ ৪০প: check out|in PROGRAM tcp|udp PORT ADDR */
            char pth[160];
            if (argc < 7 || prog_path(argv[3], pth, sizeof(pth)) < 0) { usage(); return 2; }
            snprintf(b, sizeof(b), "check %s %s %s %s %s\n", argv[2], pth, argv[4], argv[5], argv[6]);
        } else if (!strcmp(argv[2], "ping")) snprintf(b, sizeof(b), "check ping %s\n", argv[3]);
        else if (argc >= 5) snprintf(b, sizeof(b), "check %s %s %s\n", argv[2], argv[3], argv[4]);
        else { usage(); return 2; }
        if (dev_write(b) < 0) { fprintf(stderr, "firewall: bad check\n"); return 2; }
        return show("check:");
    }
    if (!strcmp(c, "app") && argc == 2) return show_apps();   /* ধাপ ৪০প */
    if (!strcmp(c, "load")) {
        static char b[BUFSZ + 16];
        if (!load_conf()) { printf("no %s - the kernel's default rules stay\n", CONF); return 0; }
        strcpy(b, "boot\nclear\n");
        conf_text(b + strlen(b), sizeof(b) - strlen(b));
        return dev_write(b) < 0 ? 1 : 0;
    }

    load_conf();
    was_on = on; old_n = nrule;
    memcpy(old_ping, ping, sizeof(ping));
    memcpy(old_rules, rules, sizeof(rules));
    old_na = napp;                           /* ধাপ ৪০প */
    old_ai = ask_in; old_ao = ask_out;       /* ধাপ ৪০ব */
    memcpy(old_apps, apps, sizeof(apps));

    if (!strcmp(c, "on")) on = 1;
    else if (!strcmp(c, "off")) on = 0;
    else if (!strcmp(c, "reset")) defaults();
    else if (!strcmp(c, "ping")) {
        if (argc < 3 || (strcmp(argv[2], "lan") && strcmp(argv[2], "all") && strcmp(argv[2], "off"))) { usage(); return 2; }
        snprintf(ping, sizeof(ping), "%s", argv[2]);
    } else if (!strcmp(c, "allow") || !strcmp(c, "deny")) {
        unsigned lo, hi;
        int lan = argc > 4 && !strcmp(argv[4], "lan");
        if (argc < 4 || (strcmp(argv[2], "tcp") && strcmp(argv[2], "udp")) || !port_ok(argv[3], &lo, &hi) ||
            (argc > 4 && !lan)) { usage(); return 2; }
        for (i = 0; i < nrule; i++) {        /* একই পোর্ট-সীমার আগের নিয়ম সরানো */
            char pr[8], ps[24];
            unsigned a, b;
            if (sscanf(rules[i], "allow %7s %23s", pr, ps) == 2 && !strcmp(pr, argv[2]) && port_ok(ps, &a, &b) &&
                a == lo && b == hi) {
                memmove(rules[i], rules[i + 1], (size_t)(nrule - i - 1) * sizeof(rules[0]));
                nrule--; i--;
            }
        }
        if (c[0] == 'a') {
            if (nrule >= MAXR) { fprintf(stderr, "firewall: too many rules (%d)\n", MAXR); return 1; }
            if (lo == hi) snprintf(rules[nrule++], sizeof(rules[0]), "allow %s %u%s", argv[2], lo, lan ? " lan" : "");
            else snprintf(rules[nrule++], sizeof(rules[0]), "allow %s %u-%u%s", argv[2], lo, hi, lan ? " lan" : "");
        }
    } else if (!strcmp(c, "ask")) {          /* ধাপ ৪০ব: ask in|out on|off */
        int v;
        if (argc < 4 || (strcmp(argv[2], "in") && strcmp(argv[2], "out")) || (strcmp(argv[3], "on") && strcmp(argv[3], "off"))) {
            usage();
            return 2;
        }
        v = !strcmp(argv[3], "on");
        if (argv[2][0] == 'i') ask_in = v; else ask_out = v;
    } else if (!strcmp(c, "app") || !strcmp(c, "block") || !strcmp(c, "unblock")) {   /* ধাপ ৪০প */
        char pth[160];
        const char *out = NULL, *in = NULL;
        int rm = 0;
        if (argc < 3) { usage(); return 2; }
        if (prog_path(argv[2], pth, sizeof(pth)) < 0 && !rule_by_name(argv[2], pth, sizeof(pth))) {
            fprintf(stderr, "firewall: %s: no such program (give the full path, e.g. /usr/bin/NAME)\n", argv[2]);
            return 2;
        }
        if (c[0] == 'b') out = "deny";
        else if (c[0] == 'u') out = "default";
        else {
            if (argc < 4) { usage(); return 2; }
            for (i = 3; i < argc; i++) {
                if (!strcmp(argv[i], "remove")) rm = 1;
                else if (!strcmp(argv[i], "out") && i + 1 < argc && mode_ok(argv[i + 1], 0)) out = argv[++i];
                else if (!strcmp(argv[i], "in") && i + 1 < argc && mode_ok(argv[i + 1], 1)) in = argv[++i];
                else { usage(); return 2; }
            }
        }
        if (rm) { out = "default"; in = "default"; }
        if (app_set(pth, out, in) < 0) return 1;
        {   /* clear "এই চালুর জন্য" নিয়ম রাখে — তাই এই প্রোগ্রামের ফল সরাসরিও লেখা (স্থায়ী, বা মোছা) */
            int k2 = app_find(pth);
            if (k2 >= 0) snprintf(post, sizeof(post), "%s\n", apps[k2]);
            else snprintf(post, sizeof(post), "app %s remove\n", pth);
        }
    } else {
        usage();
        return 2;
    }

    if (apply() < 0) {                       /* কার্নেল মানেনি — আগের অবস্থা ফেরানো, conf অপরিবর্তিত */
        on = was_on; nrule = old_n;
        memcpy(ping, old_ping, sizeof(ping));
        memcpy(rules, old_rules, sizeof(rules));
        napp = old_na;                       /* ধাপ ৪০প */
        ask_in = old_ai; ask_out = old_ao;   /* ধাপ ৪০ব */
        memcpy(apps, old_apps, sizeof(apps));
        apply();
        fprintf(stderr, "firewall: the kernel did not accept the rule\n");
        return 1;
    }
    if (post[0]) dev_write(post);            /* ধাপ ৪০ব */
    if (save_conf() < 0) return 1;
    return show(NULL);
}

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

static int on = 1;
static char ping[8] = "lan";
static char rules[MAXR][48];
static int nrule;

static void defaults(void)
{
    on = 1;
    strcpy(ping, "lan");
    nrule = 2;
    strcpy(rules[0], "allow tcp 47474 lan");
    strcpy(rules[1], "allow udp 47474 lan");
}

/* conf পড়া; না থাকলে ডিফল্ট। 1 = ফাইল ছিল */
static int load_conf(void)
{
    FILE *f = fopen(CONF, "r");
    char l[128];
    if (!f) { defaults(); return 0; }
    on = 1; strcpy(ping, "lan"); nrule = 0;
    while (fgets(l, sizeof(l), f)) {
        char *h = strchr(l, '#');
        if (h) *h = 0;
        l[strcspn(l, "\r\n")] = 0;
        if (!strcmp(l, "on")) on = 1;
        else if (!strcmp(l, "off")) on = 0;
        else if (!strncmp(l, "ping ", 5)) snprintf(ping, sizeof(ping), "%s", l + 5);
        else if (!strncmp(l, "allow ", 6) && nrule < MAXR) snprintf(rules[nrule++], sizeof(rules[0]), "%s", l);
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
    char b[2048];
    strcpy(b, "clear\n");
    conf_text(b + 6, sizeof(b) - 6);
    return dev_write(b);
}

static int save_conf(void)
{
    char b[2048];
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
    char b[4096];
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
                    "       | ping lan|all|off | reset | load | check tcp|udp PORT ADDR | check ping ADDR\n");
}

int main(int argc, char **argv)
{
    int was_on, i;
    char old_ping[8], old_rules[MAXR][48];
    int old_n;
    const char *c = argc > 1 ? argv[1] : "status";

    if (!strcmp(c, "status")) return show(NULL);
    if (!strcmp(c, "check")) {
        char b[160];
        if (argc < 4) { usage(); return 2; }
        if (!strcmp(argv[2], "ping")) snprintf(b, sizeof(b), "check ping %s\n", argv[3]);
        else if (argc >= 5) snprintf(b, sizeof(b), "check %s %s %s\n", argv[2], argv[3], argv[4]);
        else { usage(); return 2; }
        if (dev_write(b) < 0) { fprintf(stderr, "firewall: bad check\n"); return 2; }
        return show("check:");
    }
    if (!strcmp(c, "load")) {
        char b[2100];
        if (!load_conf()) { printf("no %s - the kernel's default rules stay\n", CONF); return 0; }
        strcpy(b, "boot\nclear\n");
        conf_text(b + strlen(b), sizeof(b) - strlen(b));
        return dev_write(b) < 0 ? 1 : 0;
    }

    load_conf();
    was_on = on; old_n = nrule;
    memcpy(old_ping, ping, sizeof(ping));
    memcpy(old_rules, rules, sizeof(rules));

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
    } else {
        usage();
        return 2;
    }

    if (apply() < 0) {                       /* কার্নেল মানেনি — আগের অবস্থা ফেরানো, conf অপরিবর্তিত */
        on = was_on; nrule = old_n;
        memcpy(ping, old_ping, sizeof(ping));
        memcpy(rules, old_rules, sizeof(rules));
        apply();
        fprintf(stderr, "firewall: the kernel did not accept the rule\n");
        return 1;
    }
    if (save_conf() < 0) return 1;
    return show(NULL);
}

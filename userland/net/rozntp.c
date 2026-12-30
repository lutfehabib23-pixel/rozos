/*
 * rozntp — ইন্টারনেট থেকে ঠিক সময় (SNTP, UDP 123) — ধাপ ২৮ক
 *
 * কেন: পিসির ঘড়ি (RTC) Windows সাধারণত স্থানীয় সময়ে রাখে, rozOS ধরে UTC — তাই ঢাকায়
 * ২৩:৪২-কে rozOS ০৫:৪২ দেখাত (৬ ঘণ্টা দুবার)। নেট পেলে এই প্রোগ্রাম ঠিক সময় বসায়,
 * আর ঘড়ির ভুল দেখে /etc/rozos.conf-এ rtc=local / rtc=utc লিখে রাখে, যাতে নেট ছাড়াও
 * পরের বুটে init ঠিক করে নেয়।
 *
 *   rozntp            সময় এনে বসানো, কী হলো বলা
 *   rozntp -n         শুধু দেখা (বসানো নয়)
 *   rozntp -b         বুটে init চালায়: নেট আসা পর্যন্ত ৯০ s চেষ্টা, চুপচাপ
 *   rozntp SERVER     নিজের সার্ভার
 * ফল /tmp/.rozntp-এ (Settings > Date & Time দেখায়)।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <rozauth.h>

#define CONF "/etc/rozos.conf"
#define NTP_UNIX_DIFF 2208988800ULL

static const char *servers[] = { "time.google.com", "pool.ntp.org", "time.cloudflare.com", "bd.pool.ntp.org", NULL };

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static long long mono_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* /etc/rozos.conf থেকে key-এর মান */
static int conf_get(const char *key, char *out, size_t size)
{
    FILE *f = fopen(CONF, "r");
    char line[256];
    size_t kl = strlen(key);
    int found = 0;
    if (!f) return 0;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            char *v = line + kl + 1;
            v[strcspn(v, "\r\n")] = 0;
            snprintf(out, size, "%s", v);
            found = 1;
        }
    }
    fclose(f);
    return found;
}

/* key=value বসানো/বদলানো, বাকি লাইন অক্ষত */
static int conf_set(const char *key, const char *value)
{
    FILE *f = fopen(CONF, "r");
    char *buf = NULL, line[256];
    size_t len = 0, cap = 0, kl = strlen(key);
    int done = 0;
    if (f) {
        while (fgets(line, sizeof(line), f)) {
            size_t l;
            char tmp[300];
            if (!strncmp(line, key, kl) && line[kl] == '=') {
                snprintf(tmp, sizeof(tmp), "%s=%s\n", key, value);
                done = 1;
            } else {
                snprintf(tmp, sizeof(tmp), "%s", line);
            }
            l = strlen(tmp);
            if (len + l + 1 > cap) {
                cap = (len + l + 1) * 2;
                buf = realloc(buf, cap);
                if (!buf) { fclose(f); return -1; }
            }
            memcpy(buf + len, tmp, l);
            len += l;
        }
        fclose(f);
    }
    f = fopen(CONF, "w");
    if (!f) { free(buf); return -1; }
    if (len) fwrite(buf, 1, len, f);
    if (!done) {
        if (!strcmp(key, "rtc"))
            fprintf(f, "# rtc: local = the PC clock keeps local time (Windows), utc = it keeps UTC (set by rozntp)\n");
        fprintf(f, "%s=%s\n", key, value);
    }
    fclose(f);
    free(buf);
    sync();
    return 0;
}

static long utc_offset_sec(void)
{
    char v[32];
    int hh = 0, mm = 0, sign = 1;
    const char *p = v;
    if (!conf_get("utc_offset", v, sizeof(v))) return 0;
    if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
    sscanf(p, "%d:%d", &hh, &mm);
    return sign * (hh * 3600L + mm * 60L);
}

/* এক সার্ভার থেকে সময় (UNIX মিলিসেকেন্ড); 0 = পাওয়া গেল না */
static long long ask(const char *name)
{
    struct addrinfo hints, *res = NULL;
    struct sockaddr_in sa;
    unsigned char pkt[48];
    struct timeval tv = { 3, 0 };
    long long t0, t1, sec, frac;
    int s, n;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(name, "123", &hints, &res) != 0 || !res) return 0;
    memcpy(&sa, res->ai_addr, sizeof(sa));
    freeaddrinfo(res);
    s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) return 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x23;                               /* LI 0, version 4, mode 3 (client) */
    t0 = mono_ms();
    if (sendto(s, pkt, sizeof(pkt), 0, (struct sockaddr *)&sa, sizeof(sa)) != (int)sizeof(pkt)) {
        close(s);
        return 0;
    }
    n = (int)recv(s, pkt, sizeof(pkt), 0);
    t1 = mono_ms();
    close(s);
    if (n < 48 || (pkt[0] & 7) != 4 || pkt[1] == 0) return 0;   /* mode 4 = server; stratum 0 = KoD */
    sec = ((long long)pkt[40] << 24) | (pkt[41] << 16) | (pkt[42] << 8) | pkt[43];
    frac = ((long long)pkt[44] << 24) | (pkt[45] << 16) | (pkt[46] << 8) | pkt[47];
    if (sec < (long long)NTP_UNIX_DIFF) return 0;
    return (sec - (long long)NTP_UNIX_DIFF) * 1000 + (frac * 1000 >> 32) + (t1 - t0) / 2;
}

static void fmt_local(long long ms, long off, char *out, size_t size)
{
    time_t t = (time_t)(ms / 1000) + off;
    struct tm tm;
    gmtime_r(&t, &tm);
    strftime(out, size, "%Y-%m-%d %H:%M:%S", &tm);
}

int main(int argc, char **argv)
{
    int boot = 0, dry = 0, i, tries = 0;
    const char *own = NULL, *used = NULL;
    long long t = 0, before, diff;
    long off = utc_offset_sec();
    char rtc[16] = "utc", when[40];
    FILE *st;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-b")) boot = 1;
        else if (!strcmp(argv[i], "-n")) dry = 1;
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) {
            printf("usage: rozntp [-n] [-b] [SERVER]\n  set the clock from the internet (SNTP)\n"
                   "  -n  only show, do not set    -b  at boot: keep trying for 90 s, quiet\n");
            return 0;
        } else own = argv[i];
    }
    if (geteuid() != 0 && !dry && !boot) {       /* ধাপ ৪২দ: ঘড়ি বদলায় root সার্ভিস, তার নিজের সার্ভার থেকে */
        char *av[] = { "clock-now", NULL };
        const int io[3] = { 0, 1, 2 };
        int status = 0, r;
        if (own) { fprintf(stderr, "rozntp: only an administrator can choose the time server (runas rozntp %s)\n", own); return 1; }
        r = ra_task(av, io, &status);
        if (r < 0) fprintf(stderr, "rozntp: %s\n", ra_strerror(r));
        return r < 0 ? 1 : status;
    }
    for (;;) {
        if (own) { t = ask(own); used = own; }
        else for (i = 0; servers[i] && !t; i++) { t = ask(servers[i]); used = servers[i]; }
        if (t || !boot || ++tries >= 18) break;
        sleep(5);                                /* বুটে নেট (DHCP) আসতে সময় লাগে */
    }
    if (!t) {
        st = fopen("/tmp/.rozntp", "w");
        if (st) { fprintf(st, "fail\n"); fclose(st); }
        if (!boot) fprintf(stderr, "rozntp: no answer from a time server (is the network up? try `ping 8.8.8.8`)\n");
        return 1;
    }
    before = now_ms();
    diff = t - before;                           /* + = আমাদের ঘড়ি পিছিয়ে ছিল */
    conf_get("rtc", rtc, sizeof(rtc));
    if (!dry) {
        struct timespec ts;
        ts.tv_sec = (time_t)(t / 1000);
        ts.tv_nsec = (long)(t % 1000) * 1000000L;
        if (clock_settime(CLOCK_REALTIME, &ts) < 0) {
            fprintf(stderr, "rozntp: cannot set the clock: %s\n", strerror(errno));
            return 1;
        }
        /* ঘড়ি ঠিক utc_offset পরিমাণ ভুল ছিল → PC-র RTC-র ধরন উল্টো ধরা হয়েছিল; মনে রাখা */
        if (off) {
            long long d = diff / 1000;
            if (llabs(d + off) < 900 && strcmp(rtc, "local") != 0) {
                conf_set("rtc", "local");
                if (!boot) printf("rozntp: the PC clock keeps local time (Windows) - saved rtc=local in %s\n", CONF);
            } else if (llabs(d - off) < 900 && !strcmp(rtc, "local")) {
                conf_set("rtc", "utc");
                if (!boot) printf("rozntp: the PC clock keeps UTC - saved rtc=utc in %s\n", CONF);
            }
        }
    }
    fmt_local(t, off, when, sizeof(when));
    st = fopen("/tmp/.rozntp", "w");
    if (st) { fprintf(st, "ok %s %lld %lld\n", used, t / 1000, diff / 1000); fclose(st); }
    if (!boot) printf("rozntp: %s (local, utc_offset %+ld:%02ld) from %s - the clock was off by %lld s%s\n",
                      when, off / 3600, labs(off % 3600) / 60, used, diff / 1000, dry ? " (not set: -n)" : "");
    return 0;
}

/* rozOS — rozsetup.h: ইনস্টলের সময় প্রথম অ্যাকাউন্ট — rozinstall আর তার জানালার যৌথ অংশ (ধাপ ৪২ai; help rozinstall)
 * নোট (0.42.36-phase42ak): এখানে আর প্যাচের কোডে "ধাপ ৪২ai/৪২ak/৪২al" = আমাদের ধাপ 42ak (প্যাচ 40a/40b/40c); আমাদের আসল 42ai = gcc-র x bit
 * কাজ আর নিয়ম rozauthd --setup-এ; এখানে শুধু তাকে তথ্য দেওয়া (stdin-এ ৬ লাইন) আর কারণ ফেরত আনা। */
#ifndef ROZSETUP_H
#define ROZSETUP_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>

#define RS_MAX 1024

/* dir = নতুন সিস্টেমের "/" ("-" = শুধু যাচাই), t = ৬ লাইন; 0 = ঠিক, -1 = err-এ কারণ */
static inline int rs_run(const char *dir, const char *t, char *err, size_t en)
{
    int in[2], out[2], st = -1;
    size_t n = 0;
    ssize_t k;
    void (*old)(int);
    pid_t c;
    snprintf(err, en, "the account service (rozauthd) did not answer");
    if (pipe(in) < 0) return -1;
    if (pipe(out) < 0) { close(in[0]); close(in[1]); return -1; }
    c = fork();
    if (c == 0) {
        dup2(in[0], 0); dup2(out[1], 1);
        close(in[0]); close(in[1]); close(out[0]); close(out[1]);
        execl("/bin/rozauthd", "rozauthd", "--setup", dir, (char *)NULL);
        _exit(127);
    }
    close(in[0]); close(out[1]);
    old = signal(SIGPIPE, SIG_IGN);              /* rozauthd আগেই থেমে গেলে নিজে না মরা */
    if (c > 0 && write(in[1], t, strlen(t)) < 0) { }
    close(in[1]);
    signal(SIGPIPE, old);
    while (c > 0 && n + 1 < en && (k = read(out[0], err + n, en - 1 - n)) > 0) n += (size_t)k;
    close(out[0]);
    if (n) { err[n] = 0; err[strcspn(err, "\n")] = 0; }
    if (c < 0 || waitpid(c, &st, 0) != c) return -1;
    return WIFEXITED(st) && WEXITSTATUS(st) == 0 ? 0 : -1;
}

/* এই সংস্করণে লগইন পর্দা আর প্রথম-সেটআপ আছে কিনা (0.42.21 থেকে) */
static inline int rs_version_ok(const char *v)
{
    int a, b, c;
    return sscanf(v, "%d.%d.%d", &a, &b, &c) == 3 && a * 1000000 + b * 1000 + c >= 42021;
}

/* চলমান সিস্টেমের অ্যাকাউন্ট ("karim, asha") — তার কপি বসালে এরাও সাথে যায়; কয়জন */
static inline int rs_accounts(char *out, size_t n)
{
    FILE *f = fopen("/etc/passwd", "r");
    char l[512], name[64];
    unsigned uid;
    size_t k = 0;
    int c = 0;
    if (n) out[0] = 0;
    while (f && fgets(l, sizeof(l), f))
        if (sscanf(l, "%63[^:]:%*[^:]:%u", name, &uid) == 2 && uid >= 1000 && uid <= 59999) {
            if (k + strlen(name) + 3 < n) k += (size_t)snprintf(out + k, n - k, "%s%s", c ? ", " : "", name);
            c++;
        }
    if (f) fclose(f);
    return c;
}

/* "/dev/bootinitrd" ISO-র পুরো সিস্টেম (লাইভ), নাকি ডিস্কের ছোট rescue: rozinstall-এর একই নিয়ম (২৪ MiB) */
static inline int rs_from_boot_image(void)
{
    static char b[65536];
    int fd = open("/dev/bootinitrd", O_RDONLY);
    off_t end;
    unsigned long long n = 0;
    ssize_t r;
    if (fd < 0) return 0;
    end = lseek(fd, 0, SEEK_END);
    if (end > 0) n = (unsigned long long)end;
    else { lseek(fd, 0, SEEK_SET); while (n < (24ull << 20) && (r = read(fd, b, sizeof(b))) > 0) n += (unsigned long long)r; }
    close(fd);
    return n >= (24ull << 20);
}
#endif

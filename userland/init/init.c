/* rozOS — /bin/init (pid 1, ধাপ ৭)
 *
 * কার্নেল বুট শেষে এটা চালায়। কাজ: কনসোলে shell (/bin/rozsh) চালানো, shell শেষ হলে
 * আবার চালানো, আর মাঝে যে কোনো সন্তান শেষ হলে তাকে wait করে সরানো।
 * init কখনো শেষ হয় না (হলে কার্নেল kmon-কে কনসোল দেয়)।
 * ধাপ ৬-এর টেস্টগুলো এখন /bin/systest।
 * ধাপ ১৩: /etc/console-font থাকলে (এক লাইনে ফন্টের নাম, যেমন rozos-mono-16) shell-এর
 * আগে setfont দিয়ে সেটা বসায়।
 * ধাপ ১৪: ডেস্কটপ — /etc/rozos.conf-এ mode=desktop (ডিফল্ট) হলে আর কার্নেলের কমান্ড
 * লাইনে "text" না থাকলে (init তখন argv[1] = "text" পায়) প্রথমে rozwm -t -k চালায়
 * (কিবোর্ড ডেস্কটপের, serial-এ আলাদা shell — make run-serial-এও কাজ চলে)। rozwm
 * থেকে Text mode বাছলে (বা `textmode`) বা rozwm কোনো কারণে শেষ হলে আগের মতো টেক্সট
 * কনসোলে shell। টেক্সট মোড থেকে আবার ডেস্কটপ: `desktop`।
 * ধাপ ৩৬ড: ISO ফাইল থেকে আপডেটের দ্বিতীয় ধাপ — /.rozupgrade/.ROZUPGRADE-READY থাকলে (rozinstall
 * --iso FILE --self সব লিখে শেষে বানায়) সবার আগে নতুন ফাইলগুলো জায়গায় সরায় (একই ভাগে rename —
 * দ্রুত); /home আর নিজের সেটিং (persistence-এর তালিকা) থাকলে বদলায় না; /dev /tmp /mnt /boot /proc
 * বাদ। মাঝপথে বিদ্যুৎ গেলে পরের চালুতে বাকিটা (চিহ্ন শেষে মোছে)। তারপর নতুন /bin/init চালায়।
 * ধাপ ৩৯ছ: আগের সংস্করণে ফেরা — আপডেট বসানোর সময় বদলানো/বাদ পড়া পুরোনো ফাইল মোছা নয়, /.rozprevious-এ
 * সরানো (একই ভাগে rename); নতুন আসা ফাইলের তালিকা .added। তারপর "trial": প্রতি চালুতে গোনা বাড়ে, ৬০ s চললে
 * মোছে; ২ বার চালু হয়েও টিকল না → তৃতীয় চালুতে নিজে আগের সংস্করণে ফেরে (আগের kernel-ও) আর রিস্টার্ট।
 * হাতে: বুট মেনুর "rozOS previous version" (kernel "rollback" দেখে /.rozprevious/bin/init চালায়) বা
 * `rozupdate --rollback` (চিহ্ন .ROLLBACK-NOW, পরের চালুতে)। rozinstall জায়গা না পেলে .NO-PREVIOUS — রাখা নয়। */

#include <stdio.h>
#include <unistd.h>
#include <sys/wait.h>
#include <errno.h>
#include <string.h>
#include <time.h>
#include <sys/time.h>                                  /* ধাপ ৪১জ: settimeofday (সময়-অঞ্চল) */
#include <stdlib.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <sys/reboot.h>                      /* ধাপ ৩৯ছ: ফেরার পরে আগের kernel-এ রিস্টার্ট */
#include <sys/utsname.h>
#include <sys/socket.h>                      /* ধাপ ৪২দ */
#include <sys/un.h>
#include <rozwm_proto.h>

#define SHELL "/bin/rozsh"
#define ROZLOGIN_OFF 3                           /* rozlogin-এর exit code: লগইন পর্দা বন্ধ করা হয়েছে */

static char *const shell_envp[] = { "PATH=/bin:/usr/bin:/usr/local/bin:/home/bin", "HOME=/home", "TERM=rozos",
                                    "USER=root", "SHELL=/bin/rozsh", NULL };

/* ধাপ ১৪: /etc/rozos.conf-এর mode= (না থাকলে desktop) */
static int conf_wants_desktop(void)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[128];
    int desktop = 1;
    if (!f) return 1;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, "mode=", 5)) desktop = strncmp(line + 5, "text", 4) != 0;
    }
    fclose(f);
    return desktop;
}

/* ধাপ ২৮ক: /etc/rozos.conf-এর একটা মান (না থাকলে def) */
static void conf_value(const char *key, char *out, size_t size, const char *def)
{
    FILE *f = fopen("/etc/rozos.conf", "r");
    char line[160];
    size_t kl = strlen(key);
    snprintf(out, size, "%s", def);
    if (!f) return;
    while (fgets(line, sizeof(line), f)) {
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, size, "%s", line + kl + 1);
        }
    }
    fclose(f);
}

/* ধাপ ২৮ক: পিসির ঘড়ি (RTC) স্থানীয় সময়ে থাকলে (Windows) — rtc=local — কার্নেলের ঘড়ি
 * থেকে utc_offset বাদ, তবেই সত্যিকার UTC। তারপর পেছনে rozntp (নেট পেলে ঠিক সময়, আর
 * rtc= নিজে ঠিক করে রাখে)। ntp=off দিলে নেট থেকে নয়। */
static void setup_clock(void)
{
    char v[32], ntp[16];
    struct stat st;
    {                                            /* ধাপ ৪১জ: কার্নেলকে সময়-অঞ্চল জানানো (FAT/exFAT-এ স্থানীয় সময়) */
        char o[32];
        int hh = 0, mm = 0, sign = 1;
        const char *p = o;
        struct timezone tz;
        conf_value("utc_offset", o, sizeof(o), "+00:00");
        if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
        sscanf(p, "%d:%d", &hh, &mm);
        tz.tz_minuteswest = -sign * (hh * 60 + mm);
        tz.tz_dsttime = 0;
        settimeofday(NULL, &tz);
    }
    conf_value("rtc", v, sizeof(v), "utc");
    if (!strcmp(v, "local")) {
        char o[32];
        int hh = 0, mm = 0, sign = 1;
        const char *p = o;
        struct timespec ts;
        conf_value("utc_offset", o, sizeof(o), "+00:00");
        if (*p == '-') { sign = -1; p++; } else if (*p == '+') p++;
        sscanf(p, "%d:%d", &hh, &mm);
        if (clock_gettime(CLOCK_REALTIME, &ts) == 0) {
            ts.tv_sec -= sign * (hh * 3600L + mm * 60L);
            clock_settime(CLOCK_REALTIME, &ts);
        }
    }
    conf_value("ntp", ntp, sizeof(ntp), "on");
    if (strcmp(ntp, "off") != 0 && stat("/bin/rozntp", &st) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            static char *const argv[] = { "rozntp", "-b", NULL };
            int fd = open("/dev/null", O_RDWR);
            if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
            execve("/bin/rozntp", argv, shell_envp);
            _exit(127);
        }
    }
}

/* ধাপ ৩৯ঠ: ফায়ারওয়ালের নিয়ম (/etc/firewall.conf, `firewall` লেখে) কার্নেলে বসানো। ফাইল না থাকলে কার্নেলের
 * ডিফল্টই থাকে। "boot" লাইন: cmdline-এ nofirewall থাকলে conf-এর "on" কার্নেল মানবে না। */
static void setup_firewall(void)
{
    static char b[9000];                     /* ধাপ ৪০প: ২২০০ → ৯০০০ (প্রোগ্রামের নিয়ম) */
    int fd, n, k;
    FILE *f = fopen("/etc/firewall.conf", "r");
    if (!f) return;
    strcpy(b, "boot\nclear\n");
    k = (int)strlen(b);
    while (k < (int)sizeof(b) - 1 && (n = (int)fread(b + k, 1, sizeof(b) - 1 - (size_t)k, f)) > 0) k += n;
    fclose(f);
    b[k] = 0;
    fd = open("/dev/firewall", O_WRONLY);
    if (fd < 0) return;
    if (write(fd, b, (size_t)k) < 0) printf("init: /etc/firewall.conf has a line the kernel does not know (help firewall)\n");
    close(fd);
}

/* ধাপ ৪২ণ: rozauthd (অ্যাকাউন্ট আর পাসওয়ার্ডের root সার্ভিস) — ডেস্কটপ বা shell-এর আগে; থেমে গেলে আবার */
static pid_t authd = -1;
static long authd_t0;
static int authd_fails;

static void start_authd(void)
{
    static char *const argv[] = { "rozauthd", NULL };
    if (access("/bin/rozauthd", X_OK) < 0) return;
    authd_t0 = (long)time(NULL);
    authd = fork();
    if (authd == 0) {
        setsid();
        execve("/bin/rozauthd", argv, shell_envp);
        _exit(127);
    }
}

/* wait()-এ পাওয়া সন্তান rozauthd হলে আবার চালানো (পরপর ৫ বার সাথে সাথে থামলে আর নয়) */
static void authd_ended(pid_t pid)
{
    if (pid <= 0 || pid != authd) return;
    authd = -1;
    if ((long)time(NULL) - authd_t0 > 10) authd_fails = 0;
    if (++authd_fails > 5) {
        fprintf(stderr, "init: rozauthd keeps stopping - no login or runas until the next start\n");
        return;
    }
    if (authd_fails > 1) sleep(1);
    start_authd();
}

/* ---------- ধাপ ৪২দ: পেছনের root সার্ভিস (WiFi, Bluetooth, আপডেট) ----------
 * আগে ডেস্কটপ (rozwm) এগুলো চালাত, তাই ডেস্কটপের ইউজারের ক্ষমতায় চলত। এখন /usr/share/autostart/NAME.app-এর
 * "service:" লাইনের কমান্ড init-এর একটা সন্তান (`init --services`) root হয়ে চালায়, ডেস্কটপের আগে থেকেই। ক্র্যাশ করলে
 * আবার চালায় (একটু একটু বেশি থেমে); নিজে 0 দিয়ে শেষ হলে (bt stop) আর নয়।
 * Settings > Startup apps-এ বন্ধ করাগুলো SVC_OFF-এ (প্রতি লাইনে একটা .app); বদলালে এক সেকেন্ডে থামে বা চালু হয়। */
#define SVC_DIR "/usr/share/autostart"
#define SVC_OFF "/etc/autostart-disabled"
#define MAXSVC  16
struct svc { char app[64], cmd[160]; pid_t pid; int off, done, fails; long t0, next; };
static int copy_file(const char *from, const char *to);
static struct svc sv[MAXSVC];
static int nsv;

static long mono_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (long)t.tv_sec;
}

static void svc_scan(void)
{
    DIR *d = opendir(SVC_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)) && nsv < MAXSVC) {
        char p[330], line[256];
        size_t l = strlen(e->d_name);
        FILE *f;
        if (l < 5 || l >= sizeof(sv[0].app) || strcmp(e->d_name + l - 4, ".app")) continue;
        snprintf(p, sizeof(p), SVC_DIR "/%s", e->d_name);
        if (!(f = fopen(p, "r"))) continue;
        while (fgets(line, sizeof(line), f)) {
            char *v = line + 8;
            if (strncmp(line, "service:", 8)) continue;
            v[strcspn(v, "\r\n")] = 0;
            while (*v == ' ') v++;
            if (!*v || strlen(v) >= sizeof(sv[0].cmd)) continue;
            strcpy(sv[nsv].app, e->d_name);
            strcpy(sv[nsv].cmd, v);
            sv[nsv++].pid = -1;
            break;
        }
        fclose(f);
    }
    if (d) closedir(d);
}

static void svc_read_off(void)
{
    char line[128];
    FILE *f = fopen(SVC_OFF, "r");
    int i;
    for (i = 0; i < nsv; i++) sv[i].off = 0;
    while (f && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n ")] = 0;
        for (i = 0; i < nsv; i++) if (!strcmp(sv[i].app, line)) sv[i].off = 1;
    }
    if (f) fclose(f);
}

static void svc_start(struct svc *s)
{
    s->t0 = mono_s();
    s->pid = fork();
    if (s->pid == 0) {
        char *av[12], *t, *save = NULL, path[100];
        int n = 0, fd = open("/dev/null", O_RDWR);
        setsid();
        if (fd >= 0) { dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd); }
        for (t = strtok_r(s->cmd, " ", &save); t && n < 11; t = strtok_r(NULL, " ", &save)) av[n++] = t;
        av[n] = NULL;
        snprintf(path, sizeof(path), "%s%s", av[0][0] == '/' ? "" : "/bin/", av[0]);
        execve(path, av, shell_envp);
        _exit(127);
    }
}

static int desktop_runs(void)
{
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0), ok;
    if (fd < 0) return 0;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    strcpy(a.sun_path, ROZWM_SOCKET);
    ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(fd);
    return ok;
}

static int services_main(int wait_desktop)
{
    struct stat st;
    long mt = -1, sz = -1;
    int i, status;
    pid_t p;
    svc_scan();
    if (!nsv) return 0;                          /* rescue: কোনো সার্ভিস নেই */
    if (stat(SVC_OFF, &st) < 0) copy_file("/home/.config/autostart-disabled", SVC_OFF);   /* প্রথমবার: আগের পছন্দ */
    while (wait_desktop && !desktop_runs()) sleep(2);   /* বুট মেনুর Text mode (মেরামত): `desktop` দিলে তবেই, আগের মতো */
    for (;;) {
        long m = 0, z = 0, now = mono_s();
        while ((p = waitpid(-1, &status, WNOHANG)) > 0)
            for (i = 0; i < nsv; i++) if (sv[i].pid == p) {
                static const int again[] = { 1, 2, 5, 10, 30 };
                sv[i].pid = -1;
                sv[i].done = WIFEXITED(status) && WEXITSTATUS(status) == 0;
                if (now - sv[i].t0 > 60) sv[i].fails = 0;
                sv[i].next = now + again[sv[i].fails];
                if (sv[i].fails < 4) sv[i].fails++;
            }
        if (stat(SVC_OFF, &st) == 0) { m = (long)st.st_mtime; z = (long)st.st_size + 1; }
        if (m != mt || z != sz) { mt = m; sz = z; svc_read_off(); }
        for (i = 0; i < nsv; i++) {
            if (sv[i].off) {
                if (sv[i].pid > 0) kill(sv[i].pid, SIGTERM);
                sv[i].done = sv[i].fails = 0;
                sv[i].next = 0;
            } else if (sv[i].pid <= 0 && !sv[i].done && now >= sv[i].next) svc_start(&sv[i]);
        }
        sleep(1);
    }
}

static pid_t svcd = -1;
static int svcd_wait;

/* ধাপ ৪২ধ-২: ওপরের ফিতার ফোল্ডার — আগে যে প্রোগ্রাম প্রথমে বানাত সে-ই অনুমতি ঠিক করত (rozDroplet, Mail: 0755 = শুধু root)।
 * এখন সবার আগে init বানায়: সবাই লেখে, মোছে শুধু নিজেরটা */
static void panel_dir(void)
{
    struct stat st;
    mkdir("/tmp/.rozpanel", 0755);
    if (lstat("/tmp/.rozpanel", &st) < 0 || !S_ISDIR(st.st_mode)) return;
    if (st.st_uid && chown("/tmp/.rozpanel", 0, 0) < 0) return;
    chmod("/tmp/.rozpanel", 01777);
}

static void start_services(int wait_desktop)
{
    svcd_wait = wait_desktop;
    svcd = fork();
    if (svcd == 0) {
        char *av[] = { "init", "--services", wait_desktop ? "wait" : NULL, NULL };
        setsid();
        execve("/bin/init", av, shell_envp);
        _exit(0);
    }
}

/* wait()-এ পাওয়া সন্তান: init-এর নিজের সার্ভিস হলে আবার চালানো */
static void child_ended(pid_t pid, int status)
{
    authd_ended(pid);
    if (pid > 0 && pid == svcd) {
        svcd = -1;
        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) return;
        sleep(1);
        start_services(svcd_wait);
    }
}

/* ---------- ধাপ ৪২প: লগইন ----------
 * /etc/rozos.conf-এ login=on (`user login on`) হলে ডেস্কটপের জায়গায় rozlogin (লগইন পর্দা, তারপর ওই ইউজারের ডেস্কটপ), আর টেক্সট
 * কনসোল ও serial-এ খোলা root shell-এর বদলে login। বুট শব্দ rootmode = এসব বাদ, আগের মতো root। */
static int rootmode;
static volatile sig_atomic_t want_desktop;       /* টেক্সট মোডে কেউ `desktop` দিয়েছে (rozauthd SIGUSR1 পাঠায়) */
static void on_usr1(int s) { (void)s; want_desktop = 1; }

static int login_on(void)
{
    char v[16];
    if (rootmode || access("/bin/rozlogin", X_OK) < 0 || access("/bin/login", X_OK) < 0) return 0;
    conf_value("login", v, sizeof(v), "off");
    return !strcmp(v, "on");
}

/* ধাপ ৪২ফ: পুরোনো ফাইল একজনের ফোল্ডারে সরানো থাকলে, root ডেস্কটপ বা shell চলেছে মনে রাখা: পরের লগইনের আগে rozmove root-এর
 * বানানো ফাইলের মালিকানা তাকে ফেরায় */
#define MOVE_DIR "/var/lib/rozmove"
static void root_used(void)
{
    int fd;
    if (access(MOVE_DIR "/owner", F_OK) < 0) return;
    fd = open(MOVE_DIR "/root-used", O_WRONLY | O_CREAT, 0600);
    if (fd >= 0) close(fd);
}

/* চালুর শুরুতে, কোনো প্রোগ্রাম চলার আগে: rozsetup চেয়েছে (ask), মাঝপথে থেমেছিল (list), বা root-used */
static void move_files(void)
{
    static char *const argv[] = { "rozmove", NULL };
    pid_t pid, w;
    int st;
    if (access("/bin/rozmove", X_OK) < 0) return;
    if (access(MOVE_DIR "/ask", F_OK) < 0 && access(MOVE_DIR "/list", F_OK) < 0 &&
        (access(MOVE_DIR "/root-used", F_OK) < 0 || !login_on())) return;
    if ((pid = fork()) == 0) {
        execve("/bin/rozmove", argv, shell_envp);
        _exit(127);
    }
    while (pid > 0 && (w = wait(&st)) != pid && (w > 0 || errno == EINTR)) { }
}

/* ধাপ ৪২ak: ISO থেকে RAM-এ বা নতুন পেন ড্রাইভে চললে (কার্নেল /etc/rozos-live-এ "new" লেখে) ডেস্কটপ root নয়: পাসওয়ার্ড ছাড়া "live"
 * নিজে নিজে ঢোকে। টেক্সট মোড আর rootmode আগের মতো root; rescue-তে rozauthd নেই। */
#define LIVE_MARK "/etc/rozos-live"
static void live_user(int text)
{
    static char *const argv[] = { "rozauthd", "--live", NULL };
    char b[8] = "";
    pid_t pid, w;
    int fd, st;
    if (rootmode || text || !conf_wants_desktop() || access("/bin/rozauthd", X_OK) < 0 || access("/bin/rozlogin", X_OK) < 0) return;
    if ((fd = open(LIVE_MARK, O_RDONLY)) < 0) return;
    st = (int)read(fd, b, sizeof(b) - 1);
    close(fd);
    if (st < 3 || strncmp(b, "new", 3)) return;
    if ((pid = fork()) == 0) {
        execve("/bin/rozauthd", argv, shell_envp);
        _exit(127);
    }
    while (pid > 0 && (w = wait(&st)) != pid && (w > 0 || errno == EINTR)) { }
}

/* ধাপ ৪২ac: সিস্টেমের সাথে আসা GCC আর binutils — rozinstall/disk-update ফাইলগুলো /var/cache/rozpkg-এ রাখে, প্রথম চালুতে
 * এখানে বসে (ইন্টারনেট ছাড়া)। বসানো থাকলে rozpkg সাথে সাথে চুপচাপ শেষ করে; লাইভ ISO-তে ফাইল নেই, তাই কিছুই হয় না। */
static void bundled_packages(void)
{
    static char *const argv[] = { "rozpkg", "bundled", "--offline", NULL };
    pid_t pid, w;
    int st;
    if (access("/bin/rozpkg", X_OK) < 0 || access("/usr/share/rozos/bundled.txt", R_OK) < 0) return;
    if ((pid = fork()) == 0) {
        execve("/bin/rozpkg", argv, shell_envp);
        _exit(127);
    }
    while (pid > 0 && (w = wait(&st)) != pid && (w > 0 || errno == EINTR)) { }
}

static void exec_login(void)
{
    static char *const argv[] = { "login", NULL }, *const live[] = { "login", "live", NULL };
    char v[32];
    conf_value("autologin", v, sizeof(v), "");   /* ধাপ ৪২ak: live ISO-তে নাম টাইপ করতে হয় না */
    execve("/bin/login", !strcmp(v, "live") && access(LIVE_MARK, F_OK) == 0 ? live : argv, shell_envp);
}

/* serial-এ shell (ডেস্কটপ চলার সময়) */
static pid_t start_serial_shell(void)
{
    static char *const argv[] = { "rozsh", "-l", NULL };
    pid_t pid = fork();
    if (pid == 0) {
        int fd = open("/dev/serial0", O_RDWR);
        if (fd < 0) _exit(1);
        setsid();
        dup2(fd, 0);
        dup2(fd, 1);
        dup2(fd, 2);
        if (fd > 2) close(fd);
        chdir("/home");
        if (login_on()) {
            sleep(1);                            /* বারবার ভুল নামে ঘুরতে থাকলে একটু বিরতি */
            printf("\ninit: the desktop is on the screen; this is the serial line - sign in\n");
            fflush(stdout);
            exec_login();
            _exit(127);
        }
        printf("\ninit: the desktop is on the screen (make run); this is a shell on the serial line\n");
        execve(SHELL, argv, shell_envp);
        _exit(127);
    }
    return pid;
}

/* ডেস্কটপ চালানো, শেষ পর্যন্ত অপেক্ষা; ফেরত rozwm-এর exit কোড (−1 = চালানো গেল না) */
static int run_desktop(void)
{
    struct stat st;
    pid_t wm, ser, pid;
    static int started;
    int status = 0, lg = login_on(), first = !started;
    started = 1;
    if (!lg) root_used();
    if (stat("/bin/rozwm", &st) < 0 || stat("/dev/fb0", &st) < 0) return -1;
    if (lg) printf("init: starting the login screen (rozlogin)\n");
    else printf("init: starting the desktop (rozwm) - Start > Text mode, or `textmode`, for the text console\n");
    ser = start_serial_shell();
    wm = fork();
    if (wm == 0) {
        static char *const argv[] = { "rozwm", "-t", "-k", NULL };
        static char *const largb[] = { "rozlogin", "--boot", NULL }, *const largn[] = { "rozlogin", NULL };
        char *const *largv = first ? largb : largn;                /* ধাপ ৪২ফ: নিজে নিজে ঢোকা শুধু চালুর সময় */
        chdir(lg ? "/" : "/home");
        if (lg) execve("/bin/rozlogin", largv, shell_envp);
        else execve("/bin/rozwm", argv, shell_envp);
        _exit(127);
    }
    if (wm < 0) return -1;
    for (;;) {
        pid = wait(&status);
        if (pid == wm) break;
        child_ended(pid, status);                      /* ধাপ ৪২ণ, ৪২দ */
        if (pid == ser) ser = start_serial_shell();    /* serial shell শেষ হলে নতুন */
        if (pid < 0 && errno != EINTR) break;
    }
    want_desktop = 0;
    if (ser > 0) {                                     /* টেক্সট মোডে serial কনসোলের shell-এ যায় */
        kill(-ser, SIGHUP);
        kill(ser, SIGKILL);
    }
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return 128 + WTERMSIG(status);
}

static pid_t start_shell(void)
{
    static char *const argv[] = { "rozsh", "-l", NULL };
    /* ধাপ ১২: PATH-এ নিজের প্রোগ্রামের জায়গাও (/usr/local/bin, ~/bin = /home/bin) */
    static char *const envp[] = { "PATH=/bin:/usr/bin:/usr/local/bin:/home/bin", "HOME=/home", "TERM=rozos", "USER=root",
                                  "SHELL=/bin/rozsh", NULL };
    pid_t pid;
    if (!login_on()) root_used();
    pid = fork();
    if (pid == 0) {
        if (login_on()) {                        /* ধাপ ৪২প */
            printf("\nWelcome to rozOS. Sign in (`desktop` then goes back to the login screen):\n");
            fflush(stdout);
            chdir("/");
            exec_login();
            _exit(127);
        }
        chdir("/home");
        execve(SHELL, argv, envp);
        fprintf(stderr, "init: cannot run %s: %s\n", SHELL, strerror(errno));
        _exit(127);
    }
    return pid;
}

/* ধাপ ১৩ */
static void apply_console_font(void)
{
    FILE *f = fopen("/etc/console-font", "r");
    char name[128];
    pid_t pid;
    int st;
    if (!f) return;
    if (!fgets(name, sizeof(name), f)) name[0] = '\0';
    fclose(f);
    name[strcspn(name, "\r\n \t")] = '\0';
    if (!name[0] || name[0] == '#') return;
    pid = fork();
    if (pid == 0) {
        char *const argv[] = { "setfont", "-q", name, NULL };
        execv("/bin/setfont", argv);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, &st, 0);
}

/* ================= ধাপ ৩৬ড: ISO থেকে আপডেট বসানো ================= */
#define UPG_DIR   "/.rozupgrade"
#define UPG_READY UPG_DIR "/.ROZUPGRADE-READY"
static long upg_moved, upg_kept, upg_bad;
static long upg_rderr;                            /* ধাপ ৪২aq: পড়া যায়নি এমন ফোল্ডার/নাম (তালিকা অর্ধেক) */

/* rozinstall-এর keep_path / কার্নেলের persist_keep-এর একই তালিকা */
static int upg_keep(const char *p)
{
    static const char *const keep[] = {
        "/etc/rozos.conf", "/etc/rozpkg.conf", "/etc/hosts", "/etc/resolv.conf", "/etc/passwd",
        "/etc/group", "/etc/shadow", "/etc/console-font", NULL
    };
    int i;
    if (!strncmp(p, "/home/", 6)) return 1;
    for (i = 0; keep[i]; i++) if (!strcmp(p, keep[i])) return 1;
    return 0;
}

/* ================= ধাপ ৩৯ছ: আগের সংস্করণ রাখা ================= */
#define PREV_DIR     "/.rozprevious"
#define PREV_INFO    PREV_DIR "/.ROZPREVIOUS"     /* ১ম লাইন আগের সংস্করণ (uname -r), ২য় আপডেটের বিবরণ */
#define PREV_ADDED   PREV_DIR "/.added"           /* আপডেটে নতুন আসা ফাইল — ফেরার সময় মোছা */
#define PREV_TRIAL   PREV_DIR "/.TRIAL"           /* আপডেটের পরে চালুর চেষ্টা (৬০ s টিকলে মোছে) */
#define PREV_NOW     PREV_DIR "/.ROLLBACK-NOW"    /* rozupdate --rollback: পরের চালুতে ফেরা */
#define PREV_APPLYING PREV_DIR "/.APPLYING"       /* ৩৯ঞ: আপডেট বসানো চলছে — মাঝে বিদ্যুৎ গেলে পরের চালুতে রেখে বাকিটা */
#define PREV_ROLLING PREV_DIR "/.ROLLING"         /* ৩৯ঞ: ফেরা চলছে — মাঝে থামলে পরের চালুতে শেষ করা */
#define PREV_OLD     "/.rozprevious-old"          /* ৩৯ঞ: মোছার আগে এক rename-এ এখানে; বুটে থাকলে মোছা */
#define UPG_NOPREV   UPG_DIR "/.NO-PREVIOUS"      /* rozinstall: জায়গা কম — আগেরটা রাখা নয় */
#define UPG_STARTED  UPG_DIR "/.STARTED"          /* ৪২aq: আগেরটা না রেখে বসানো শুরু হয়ে গেছে (আর থামা যায় না) */
#define RB_DIR       "/var/lib/rozupdate"
#define RB_FAILED    RB_DIR "/failed-build"       /* rozupdate এই build আর দেখায় না */
#define RB_MSG       RB_DIR "/rolled-back"        /* ডেস্কটপে একবার জানানো (rozupdate --daemon) */
#define TRIAL_OK_S   60
static int prev_on;
static FILE *prev_added;
static long prev_saved, prev_new;

static void mkdir_parents(const char *path)
{
    char p[1100];
    char *s;
    snprintf(p, sizeof(p), "%s", path);
    for (s = p + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(p, 0755); *s = '/'; }
}

/* ফোল্ডারসহ মোছা (নাম আগে পড়ে নিয়ে — readdir চলাকালীন মোছা নয়) */
static void rm_tree(const char *p)
{
    struct stat st;
    if (lstat(p, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(p);
        struct dirent *e;
        char **names = NULL;
        int n = 0, cap = 0, i;
        if (d) {
            while ((e = readdir(d))) {
                if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
                if (n == cap) {
                    char **nn = realloc(names, sizeof(char *) * (size_t)(cap ? cap * 2 : 64));
                    if (!nn) break;
                    names = nn;
                    cap = cap ? cap * 2 : 64;
                }
                if (!(names[n] = strdup(e->d_name))) break;
                n++;
            }
            closedir(d);
        }
        for (i = 0; i < n; i++) {
            char c[1100];
            snprintf(c, sizeof(c), "%s/%s", p, names[i]);
            free(names[i]);
            rm_tree(c);
        }
        free(names);
        rmdir(p);
    } else {
        unlink(p);
    }
}

static int copy_file(const char *from, const char *to)
{
    char buf[65536];
    int in = open(from, O_RDONLY), out;
    ssize_t r;
    if (in < 0) return -1;
    out = open(to, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (out < 0) { close(in); return -1; }
    while ((r = read(in, buf, sizeof(buf))) > 0)
        if (write(out, buf, (size_t)r) != r) { r = -1; break; }
    close(in);
    if (close(out) != 0) r = -1;
    return r < 0 ? -1 : 0;
}

/* আপডেটে বদলাতে যাওয়া পুরোনো ফাইল → /.rozprevious/<পথ>; না থাকলে "নতুন" তালিকায় */
static void prev_save(const char *to)
{
    struct stat st;
    char dst[1100];
    if (!prev_on) return;
    if (lstat(to, &st) != 0) {
        if (prev_added) fprintf(prev_added, "%s\n", to);
        prev_new++;
        return;
    }
    if (S_ISDIR(st.st_mode)) return;
    snprintf(dst, sizeof(dst), PREV_DIR "%s", to);
    mkdir_parents(dst);
    if (rename(to, dst) == 0) prev_saved++;
}

/* ধাপ ৪২aq: base<rel>-এর সব ফোল্ডার পুরো পড়া যায়? 0 = হ্যাঁ, নইলে errno (প্রথমটা জানিয়ে)। upg/restore শুরুর আগে:
 * readdir মাঝপথে থামলে আগে অর্ধেক ফাইল বসত (বা ফিরত), আর বাকিটা মোছা হতো */
static int upg_skip(const char *n)                    /* staging-এর ওপরের স্তরে যা বসে না */
{
    static const char *const no[] = { ".ROZUPGRADE-READY", ".NO-PREVIOUS", ".STARTED", "dev", "tmp", "mnt", "boot", "proc", NULL };
    int i;
    for (i = 0; no[i]; i++) if (!strcmp(n, no[i])) return 1;
    return 0;
}

static int tree_err(const char *base, const char *rel)
{
    char p[1100];
    struct dirent *e;
    struct stat st;
    int err = 0;
    DIR *d;
    snprintf(p, sizeof(p), "%s%s", base, rel);
    if (!(d = opendir(p))) err = errno;
    while (d && !err) {
        char r[1024];
        errno = 0;
        if (!(e = readdir(d))) { err = errno; snprintf(p, sizeof(p), "all of %s%s", base, rel); break; }
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!rel[0] && (upg_skip(e->d_name) || (e->d_name[0] == '.' && !strcmp(base, PREV_DIR)))) continue;
        snprintf(r, sizeof(r), "%s/%s", rel, e->d_name);
        snprintf(p, sizeof(p), "%s%s", base, r);
        if (lstat(p, &st) != 0) { err = errno; break; }
        if (S_ISDIR(st.st_mode) && (err = tree_err(base, r))) { closedir(d); return err; }   /* ভেতরে জানানো হয়েছে */
    }
    if (d) closedir(d);
    if (err) printf("init: cannot read %s: %s\n", p, strerror(err));
    return err;
}

/* rel = "" বা "/usr/bin" — staging-এর এই ফোল্ডারের সব কিছু "/"-এ */
static void upg_dir(const char *rel)
{
    char src[1024], **names = NULL;
    int n = 0, cap = 0, i;
    DIR *d;
    struct dirent *e;
    snprintf(src, sizeof(src), UPG_DIR "%s", rel);
    if (!(d = opendir(src))) { upg_rderr++; return; }
    while ((errno = 0, e = readdir(d))) {        /* আগে নামগুলো — সরাতে সরাতে readdir নয় */
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!rel[0] && upg_skip(e->d_name)) continue;
        if (n == cap) {
            char **nn = realloc(names, sizeof(char *) * (size_t)(cap ? cap * 2 : 64));
            if (!nn) { errno = ENOMEM; break; }
            names = nn;
            cap = cap ? cap * 2 : 64;
        }
        if (!(names[n] = strdup(e->d_name))) break;
        n++;
    }
    if (errno) { printf("init: cannot read all of %s: %s\n", src, strerror(errno)); upg_rderr++; }   /* ধাপ ৪২aq */
    closedir(d);
    for (i = 0; i < n; i++) {
        char r[1024], from[1100], to[1100];
        struct stat st, dt;
        snprintf(r, sizeof(r), "%s/%s", rel, names[i]);
        snprintf(from, sizeof(from), UPG_DIR "%s", r);
        snprintf(to, sizeof(to), "%s", r);
        free(names[i]);
        if (lstat(from, &st) != 0) { upg_rderr++; continue; }
        if (S_ISDIR(st.st_mode)) {
            if (lstat(to, &dt) != 0) mkdir(to, st.st_mode & 07777 ? st.st_mode & 07777 : 0755);
            upg_dir(r);
            rmdir(from);
            continue;
        }
        if (upg_keep(r) && lstat(to, &dt) == 0) {    /* নিজের সেটিং — থাকে */
            unlink(from);
            upg_kept++;
            continue;
        }
        prev_save(to);                                /* ধাপ ৩৯ছ: পুরোনোটা /.rozprevious-এ (বা "নতুন" তালিকায়) */
        if (rename(from, to) != 0) {                  /* আগেরটা সরিয়ে আবার চেষ্টা */
            unlink(to);
            if (rename(from, to) != 0) { upg_bad++; continue; }
        }
        if (++upg_moved % 500 == 0) { printf("\rinit: installing the update: %ld files", upg_moved); fflush(stdout); }
    }
    free(names);
}

/* বাদ দেওয়া ফোল্ডার (dev tmp mnt boot proc) staging থেকে মোছা — নইলে /.rozupgrade থেকে যায় */
static void upg_rm(const char *p)
{
    struct stat st;
    if (lstat(p, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        for (;;) {
            DIR *d = opendir(p);
            struct dirent *e;
            char c[1100] = "";
            if (!d) break;
            while ((e = readdir(d)))
                if (strcmp(e->d_name, ".") && strcmp(e->d_name, "..")) { snprintf(c, sizeof(c), "%s/%s", p, e->d_name); break; }
            closedir(d);
            if (!c[0]) break;
            upg_rm(c);
            if (lstat(c, &st) == 0) break;
        }
        rmdir(p);
    } else {
        unlink(p);
    }
}

/* ================= ধাপ ৩৬ঢ: আপডেটের পরে বাদ পড়া পুরোনো ফাইল মোছা =================
 * files.list.old (আপডেটের আগের সিস্টেমের তালিকা — rozinstall / init / কার্নেল রেখে যায়) আছে মানে
 * সদ্য আপডেট হয়েছে। আগের তালিকায় ছিল কিন্তু নতুন files.list-এ নেই এমন ফাইল আর obsolete.list-এর
 * ফাইল মোছা হয়। কখনো নয়: /home, নিজের সেটিং (upg_keep), /var, rozpkg প্যাকেজের ফাইল, ফোল্ডার। */
#define FL_NEW "/usr/share/rozinstall/files.list"
#define FL_OLD "/usr/share/rozinstall/files.list.old"
#define FL_OBS "/usr/share/rozinstall/obsolete.list"

struct strlist { char **v; int n, cap; };

static int sl_cmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int sl_err;                               /* ধাপ ৪২aq: কোনো তালিকা পুরো পড়া যায়নি — তাহলে কিছু মোছা নয় */

static void sl_add(struct strlist *l, const char *s)
{
    if (l->n == l->cap) {
        char **nv = realloc(l->v, sizeof(char *) * (size_t)(l->cap ? l->cap * 2 : 1024));
        if (!nv) { sl_err = 1; return; }
        l->v = nv;
        l->cap = l->cap ? l->cap * 2 : 1024;
    }
    if ((l->v[l->n] = strdup(s))) l->n++;
    else sl_err = 1;
}

/* ফাইলের প্রতি লাইন "/পথ" আকারে ("./x" বা "x" হলে "/x"); '#' আর ফাঁকা লাইন বাদ */
static void sl_load(struct strlist *l, const char *path)
{
    char line[1100], p[1100];
    FILE *f = fopen(path, "r");
    if (!f) { if (errno != ENOENT) sl_err = 1; return; }
    while (fgets(line, sizeof(line), f)) {
        char *s = line;
        line[strcspn(line, "\r\n")] = 0;
        if (!s[0] || s[0] == '#') continue;
        if (s[0] == '.' && s[1] == '/') s++;
        if (s[0] == '/') snprintf(p, sizeof(p), "%s", s);
        else snprintf(p, sizeof(p), "/%s", s);
        sl_add(l, p);
    }
    if (ferror(f)) sl_err = 1;
    fclose(f);
}

static int sl_has(const struct strlist *l, const char *s)
{
    return l->n && bsearch(&s, l->v, (size_t)l->n, sizeof(char *), sl_cmp) != NULL;
}

static void sl_free(struct strlist *l)
{
    int i;
    for (i = 0; i < l->n; i++) free(l->v[i]);
    free(l->v);
    l->v = NULL; l->n = l->cap = 0;
}

static int obs_protected(const char *p)
{
    static const char *const pre[] = { "/home/", "/var/", "/dev/", "/proc/", "/tmp/", "/mnt/", "/boot/",
                                       "/.rozupgrade/", "/.rozprevious/", NULL };   /* ৩৯ছ */
    int i;
    if (upg_keep(p)) return 1;
    for (i = 0; pre[i]; i++) if (!strncmp(p, pre[i], strlen(pre[i]))) return 1;
    return !strcmp(p, FL_NEW) || !strcmp(p, FL_OLD) || !strcmp(p, FL_OBS);
}

static void obsolete_cleanup(void)
{
    struct strlist now = {0}, pkg = {0}, gone = {0};
    DIR *d;
    struct dirent *e;
    long removed = 0;
    int i, use_old;
    if (access(FL_OLD, F_OK) != 0) return;           /* আপডেট হয়নি */
    sl_load(&now, FL_NEW);
    use_old = now.n >= 100;                          /* নতুন তালিকা না থাকলে/ভাঙা হলে পুরোনোটা মেলানো নয় */
    if (now.n) qsort(now.v, (size_t)now.n, sizeof(char *), sl_cmp);
    if ((d = opendir("/var/lib/rozpkg/installed"))) {
        while ((errno = 0, e = readdir(d))) {
            size_t L = strlen(e->d_name);
            char lp[600];
            if (L < 6 || strcmp(e->d_name + L - 5, ".list")) continue;
            snprintf(lp, sizeof(lp), "/var/lib/rozpkg/installed/%s", e->d_name);
            sl_load(&pkg, lp);
        }
        if (errno) sl_err = 1;
        closedir(d);
        if (pkg.n) qsort(pkg.v, (size_t)pkg.n, sizeof(char *), sl_cmp);
    } else if (errno != ENOENT) sl_err = 1;
    if (use_old) sl_load(&gone, FL_OLD);
    sl_load(&gone, FL_OBS);
    if (sl_err) {                                    /* ধাপ ৪২aq: অর্ধেক তালিকায় দরকারি ফাইলও "বাদ পড়া" মনে হতো */
        printf("init: a list of system files cannot be read - no old files removed (next start tries again)\n");
        fflush(stdout);
        sl_free(&now); sl_free(&pkg); sl_free(&gone);
        return;
    }
    for (i = 0; i < gone.n; i++) {
        const char *p = gone.v[i];
        struct stat st;
        if (sl_has(&now, p) || sl_has(&pkg, p) || obs_protected(p)) continue;
        if (lstat(p, &st) != 0 || !S_ISREG(st.st_mode)) continue;
        if (access(PREV_INFO, F_OK) == 0) {          /* ধাপ ৩৯ছ: মোছা নয় — আগের সংস্করণের সাথে রাখা */
            char d[1100];
            snprintf(d, sizeof(d), PREV_DIR "%s", p);
            mkdir_parents(d);
            if (rename(p, d) == 0) { removed++; continue; }
        }
        if (unlink(p) == 0) removed++;
    }
    sl_free(&now); sl_free(&pkg); sl_free(&gone);
    unlink(FL_OLD);
    sync();
    if (removed) { printf("init: removed %ld old system files that the new version no longer has\n", removed); fflush(stdout); }
}

/* ৩৯ঞ: /.rozprevious সরানো — আগে এক rename-এ /.rozprevious-old (মাঝে থামলে আধা-মোছা ফোল্ডার আসলটার সাথে মেশে না) */
static void prev_drop(void)
{
    rm_tree(PREV_OLD);
    if (rename(PREV_DIR, PREV_OLD) == 0) rm_tree(PREV_OLD);
    else rm_tree(PREV_DIR);
}

/* ৩৯ঞ: /.rozprevious-এ এই একই আপডেটের বসানো মাঝপথে থেমেছিল কিনা (.APPLYING-এ আপডেটের বিবরণ) */
static int same_update(const char *what)
{
    char b[200] = "";
    FILE *f = fopen(PREV_APPLYING, "r");
    if (!f) return 0;
    if (fgets(b, sizeof(b), f)) b[strcspn(b, "\n")] = 0;
    fclose(f);
    return !strcmp(b, what);
}

static void rollback_now(const char *why, int restart, int text);
static int kernel_back(void);
static int rb_disk_err;                          /* ধাপ ৪২aq: ফেরার কারণ ডিস্ক, build নয় — rozupdate এই build আবার দেখাবে */

/* ধাপ ৪২aq: staging পড়া যায় না, কিছু বসানোর আগেই — আপডেট বাদ, আগের kernel আবার (rozinstall নতুনটা /boot-এ রেখেছিল) */
static void refuse_update(int err)
{
    struct utsname u;
    char rel[100] = "";
    FILE *f;
    int k = 1;
    printf("init: the update cannot be read (%s) - NOTHING was installed, rozOS stays as it was\n"
           "init: check the disk (help logs), then update again\n", strerror(err));
    fflush(stdout);
    if ((f = fopen("/boot/kernels/previous", "r"))) {
        if (fgets(rel, sizeof(rel), f)) rel[strcspn(rel, "\n")] = 0;
        fclose(f);
    }
    if (access("/boot/rozos-previous.elf", F_OK) == 0) k = kernel_back();   /* READY মোছার আগে: মাঝে থামলে আবার এখানেই */
    else if (access(UPG_NOPREV, F_OK) == 0) printf("init: the new kernel stays (the previous one was not kept: no room)\n");
    mkdir("/var/lib", 0755);
    mkdir(RB_DIR, 0755);
    if ((f = fopen(RB_MSG, "w"))) {
        fprintf(f, "%s\nthe update could not be read from the disk - nothing was installed\n", rel[0] ? rel : uname(&u) == 0 ? u.release : "?");
        fclose(f);
    }
    unlink(UPG_READY);
    sync();
    rm_tree(UPG_DIR);                                /* জায়গা খালি; যা পড়া যায় না তা থাকে */
    sync();
    if (k == 0) {
        printf("init: restarting with the previous kernel\n");
        fflush(stdout);
        sleep(2);
        reboot(RB_AUTOBOOT);
    }
}

static void apply_upgrade(char **argv)
{
    int resumed = 0, err;                            /* ৩৯ঞ */
    char what[200] = "";
    FILE *f;
    if (access(UPG_READY, F_OK) != 0) return;        /* চিহ্ন নেই = আপডেট নেই বা অর্ধেক কপি (বসানো নয়) */
    if ((f = fopen(UPG_READY, "r"))) {
        if (fgets(what, sizeof(what), f)) what[strcspn(what, "\n")] = 0;
        fclose(f);
    }
    printf("\ninit: installing the update%s%s - do not switch off\n", what[0] ? ": " : "", what);
    fflush(stdout);
    if ((err = tree_err(UPG_DIR, "")) != 0) {        /* ধাপ ৪২aq: আগে পুরোটা পড়া যায় কিনা */
        if (access(PREV_INFO, F_OK) == 0 && same_update(what)) {   /* আগের চালুতে অর্ধেক বসেছে */
            rb_disk_err = 1;
            rollback_now("the rest of the update could not be read from the disk", 1, 0);
            return;
        }
        if (access(UPG_STARTED, F_OK) != 0) { refuse_update(err); return; }
        printf("init: a part was installed before and no previous version is kept - installing what can be read\n");
    }
    if (access(UPG_NOPREV, F_OK) == 0) {             /* ধাপ ৩৯ছ: জায়গা কম — আগেরটা রাখা নয় (পুরোনো রাখাটাও আর মেলে না) */
        prev_drop();                                 /* ৩৯ঞ: চিহ্ন (UPG_NOPREV) শেষে মোছে — মাঝে থামলেও আবার একই */
        printf("init: not enough room to keep the previous version - this update cannot be undone\n");
        if ((f = fopen(UPG_STARTED, "w"))) { fclose(f); sync(); }   /* ৪২aq */
    } else if (access(PREV_INFO, F_OK) == 0 && same_update(what)) {
        /* ৩৯ঞ: আগের চালুতে বসানোর মাঝে থেমেছিল — যা রাখা হয়েছে তা রেখে বাকিটা (আগে সব মুছে নতুন করত:
         * ততক্ষণে বদলানো পুরোনো ফাইল হারাত, আর পুরো ফেরা যেত না) */
        resumed = 1;
        prev_added = fopen(PREV_ADDED, "a");
        prev_on = 1;
        printf("init: going on with the update that stopped half way - the previous version stays kept\n");
    } else {
        struct utsname u;
        FILE *pi;
        prev_drop();                                 /* শুধু শেষ একটা সংস্করণ */
        if (mkdir(PREV_DIR, 0700) == 0 && (pi = fopen(PREV_INFO, "w"))) {
            fprintf(pi, "%s\n%s\n", uname(&u) == 0 ? u.release : "?", what);
            fclose(pi);
            if ((pi = fopen(PREV_APPLYING, "w"))) { fprintf(pi, "%s\n", what); fclose(pi); }   /* ৩৯ঞ: কোন আপডেট */
            sync();
            prev_added = fopen(PREV_ADDED, "w");
            prev_on = 1;
        }
    }
    if (resumed && access(FL_OLD, F_OK) == 0) {
        /* ৩৯ঞ: আগের তালিকা আগেই সরানো (আর PREV-এ কপি) — আবার rename করলে নতুনটা দিয়ে চাপা পড়ত */
    } else if (rename(FL_NEW, FL_OLD) != 0) {        /* ধাপ ৩৬ঢ: আগের ফাইল-তালিকা — obsolete_cleanup মেলায় */
        FILE *o = fopen(FL_OLD, "w");                /* না থাকলে খালি = পুরোনো সংস্করণ (শুধু obsolete.list) */
        if (o) fclose(o);
    } else if (prev_on) {                            /* ৩৯ছ: ফেরার সময় আগের তালিকাও ফিরবে */
        char d[300];
        snprintf(d, sizeof(d), PREV_DIR "%s", FL_NEW);
        mkdir_parents(d);
        copy_file(FL_OLD, d);
    }
    upg_dir("");
    if (upg_rderr && prev_on) {                      /* ধাপ ৪২aq: মাঝে পড়ার ভুল — আধা-নতুন সিস্টেম নয়, আগেরটায় ফেরা */
        if (prev_added) fclose(prev_added);
        prev_added = NULL;
        rb_disk_err = 1;
        rollback_now("the update could not be read completely from the disk", 1, 0);
        return;
    }
    if (prev_on) {                                   /* ৩৯ছ: শেষ — এবার "trial" (init-এর trial_boot গোনে) */
        FILE *tf;
        if (prev_added) fclose(prev_added);
        prev_added = NULL;
        if ((tf = fopen(PREV_TRIAL, "w"))) { fputs("0\n", tf); fclose(tf); }
        sync();
        printf("\rinit: the previous version is kept (%ld files, %ld new) - it can be undone\n", prev_saved, prev_new);
    }
    unlink(UPG_NOPREV);                              /* ৩৯ঞ: এখানে (আগে শুরুতেই মুছত) */
    unlink(UPG_STARTED);                             /* ৪২aq */
    unlink(UPG_READY);
    if (prev_on) { sync(); unlink(PREV_APPLYING); }  /* ৩৯ঞ: READY-র পরে — মাঝে থামলেও "নতুন আপডেট" ভেবে ব্যাকআপ মোছা নয় */
    {
        static const char *const skip[] = { "dev", "tmp", "mnt", "boot", "proc", NULL };
        int i;
        for (i = 0; skip[i]; i++) {
            char p[64];
            snprintf(p, sizeof(p), UPG_DIR "/%s", skip[i]);
            upg_rm(p);
        }
    }
    if (upg_rderr)                                   /* ৪২aq: আগেরটা রাখা নেই, তাই ফেরা যায় না */
        printf("init: THE UPDATE IS NOT COMPLETE - a part of it cannot be read from the disk\n"
               "init: check the disk (help logs), then install the update again\n");
    if (!upg_bad) rmdir(UPG_DIR);                    /* না-সরানো ফাইল থাকলে ফোল্ডারও থাকে */
    sync();
    printf("\rinit: update %s: %ld files new, %ld of your settings kept%s\n", upg_rderr ? "installed in part" : "installed", upg_moved, upg_kept,
           upg_bad ? " - some files could not be replaced" : "");
    if (upg_bad) printf("init: %ld files could not be replaced (they stay in " UPG_DIR ")\n", upg_bad);
    fflush(stdout);
    execv("/bin/init", argv);                        /* নতুন init দিয়ে আবার শুরু */
    printf("init: cannot start the new /bin/init - going on with the old one\n");
}

/* ================= ধাপ ৩৯ছ: আগের সংস্করণে ফেরা ================= */
static long restored, restore_bad;
static long restore_rderr;                       /* ধাপ ৪২aq */

/* /.rozprevious<rel>-এর সব কিছু "/"-এ ফেরানো (upg_dir-এর মতো) */
static void restore_dir(const char *rel)
{
    char src[1100], **names = NULL;
    int n = 0, cap = 0, i;
    DIR *d;
    struct dirent *e;
    snprintf(src, sizeof(src), PREV_DIR "%s", rel);
    if (!(d = opendir(src))) { restore_rderr++; return; }
    while ((errno = 0, e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!rel[0] && e->d_name[0] == '.') continue;          /* .ROZPREVIOUS, .added, .TRIAL ... */
        if (n == cap) {
            char **nn = realloc(names, sizeof(char *) * (size_t)(cap ? cap * 2 : 64));
            if (!nn) { errno = ENOMEM; break; }
            names = nn;
            cap = cap ? cap * 2 : 64;
        }
        if (!(names[n] = strdup(e->d_name))) break;
        n++;
    }
    if (errno) { printf("init: cannot read all of %s: %s\n", src, strerror(errno)); restore_rderr++; }   /* ধাপ ৪২aq */
    closedir(d);
    for (i = 0; i < n; i++) {
        char r[1100], from[1200];
        struct stat st, dt;
        snprintf(r, sizeof(r), "%s/%s", rel, names[i]);
        snprintf(from, sizeof(from), PREV_DIR "%s", r);
        free(names[i]);
        if (lstat(from, &st) != 0) { restore_rderr++; continue; }
        if (S_ISDIR(st.st_mode)) {
            if (lstat(r, &dt) != 0) mkdir(r, 0755);
            restore_dir(r);
            continue;
        }
        if (rename(from, r) != 0) {
            unlink(r);
            if (rename(from, r) != 0) { restore_bad++; continue; }
        }
        if (++restored % 500 == 0) { printf("\rinit: going back: %ld files", restored); fflush(stdout); }
    }
    free(names);
}

/* কোন build ব্যর্থ হলো: /boot/rozos-factory.elf-এর "ROZOS-BUILD:<id>:" (kinstall-এর মতো) */
static long boot_build(const char *path)
{
    static char buf[65536];
    const char *key = "ROZOS-BUILD:";
    size_t kl = strlen(key), have = 0;
    long id = 0;
    int fd = open(path, O_RDONLY);
    ssize_t r;
    if (fd < 0) return 0;
    while (!id && (r = read(fd, buf + have, sizeof(buf) - 1 - have)) > 0) {
        size_t i, end = have + (size_t)r;
        buf[end] = 0;
        for (i = 0; i + kl + 1 < end; i++)
            if (!memcmp(buf + i, key, kl) && buf[i + kl] >= '0' && buf[i + kl] <= '9') { id = strtol(buf + i + kl, NULL, 10); break; }
        have = end > 64 ? 64 : end;                  /* শেষের কিছু বাইট রেখে (মাঝে কাটা পড়লে) */
        memmove(buf, buf + end - have, have);
    }
    close(fd);
    return id;
}

/* /boot-এ আগের kernel আর rescue initrd আবার ডিফল্ট; 0 = হয়েছে (ধাপ ৪২aq: rollback_now থেকে আলাদা করা) */
static int kernel_back(void)
{
    if (access("/boot/rozos-previous.elf", F_OK) == 0) {
        if (copy_file("/boot/rozos-previous.elf", "/boot/rozos-factory.elf") == 0 &&
            (access("/boot/initrd-previous.tar", F_OK) != 0 || copy_file("/boot/initrd-previous.tar", "/boot/initrd.tar") == 0)) {
            pid_t pid;
            unlink("/boot/rozos-previous.elf");
            unlink("/boot/initrd-previous.tar");
            unlink("/boot/kernels/previous");
            pid = fork();
            if (pid == 0) {                           /* মেনু নতুন করে (previous-এর লাইন বাদ) */
                int nul = open("/dev/null", O_WRONLY);
                char *const kargv[] = { "kinstall", "-m", NULL };
                if (nul >= 0) { dup2(nul, 1); close(nul); }
                execv("/bin/kinstall", kargv);
                _exit(127);
            }
            if (pid > 0) waitpid(pid, NULL, 0);
            return 0;
        } else {
            printf("init: could not put the previous kernel back - choose it in the boot menu\n");
        }
    }
    return -1;
}

static void rollback_now(const char *why, int restart, int text)
{
    char oldrel[100] = "?", line[1100];
    FILE *f;
    int half = 0;
    long failed = rb_disk_err ? 0 : boot_build("/boot/rozos-factory.elf");
    if ((f = fopen(PREV_INFO, "r"))) {
        if (fgets(oldrel, sizeof(oldrel), f)) oldrel[strcspn(oldrel, "\n")] = 0;
        fclose(f);
    }
    restore_bad = restore_rderr = 0;
    printf("\ninit: going back to the previous rozOS (%s): %s - do not switch off\n", oldrel, why);
    fflush(stdout);
    if ((f = fopen(PREV_ROLLING, "w"))) { fprintf(f, "%s\n", why); fclose(f); sync(); }   /* ৩৯ঞ: মাঝে থামলে পরের চালুতে শেষ */
    if (access(PREV_APPLYING, F_OK) == 0 && access(UPG_READY, F_OK) == 0) {   /* ধাপ ৪২aq: staging-এর একাংশ আগেই সরানো — */
        unlink(UPG_READY);                            /* ফেরার পরে বাকি অর্ধেক আবার "আপডেট" হয়ে বসত */
        sync();
        half = 1;
    }
    if ((f = fopen(PREV_ADDED, "r"))) {               /* ১. আপডেটে নতুন আসা ফাইল মোছা */
        while (fgets(line, sizeof(line), f)) {
            line[strcspn(line, "\n")] = 0;
            if (line[0] == '/' && !obs_protected(line)) unlink(line);
        }
        fclose(f);
    }
    restore_dir("");                                 /* ২. পুরোনো ফাইল জায়গায় */
    unlink(FL_OLD);
    kernel_back();                                   /* ৩. আগের kernel আবার ডিফল্ট (factory) */
    mkdir("/var/lib", 0755);
    mkdir(RB_DIR, 0755);
    if (failed > 0 && (f = fopen(RB_FAILED, "w"))) { fprintf(f, "%ld\n", failed); fclose(f); }   /* ৪. আর দেখানো নয় */
    if ((f = fopen(RB_MSG, "w"))) { fprintf(f, "%s\n%s\n", oldrel, why); fclose(f); }
    if (restore_rderr || restore_bad) {              /* ধাপ ৪২aq: যা ফেরানো গেল না তা মোছা নয়; চিহ্নগুলো যায়, নইলে প্রতি চালুতে আবার */
        sync();
        unlink(PREV_INFO); unlink(PREV_ADDED); unlink(PREV_TRIAL); unlink(PREV_NOW); unlink(PREV_APPLYING);
        unlink(PREV_ROLLING);
        printf("\rinit: NOT COMPLETE - what could not be put back stays in " PREV_DIR " (help logs)\n");
    } else
    prev_drop();                                     /* ৩৯ঞ: এক rename-এ সরিয়ে মোছা (ROLLING, ROLLBACK-NOW সহ) */
    if (half) rm_tree(UPG_DIR);
    sync();
    printf("\rinit: rozOS went back to %s (%ld files)%s\n", oldrel, restored,
           restore_bad || restore_rderr ? " - some files could not be put back" : "");
    fflush(stdout);
    if (restart) {                                   /* নতুন kernel চলছে — আগের kernel দিয়ে আবার চালু */
        printf("init: restarting with the previous kernel\n");
        fflush(stdout);
        sleep(2);
        reboot(RB_AUTOBOOT);
    }
    {
        char *const a_text[] = { "/bin/init", "text", NULL }, *const a_desk[] = { "/bin/init", NULL };
        execv("/bin/init", text ? a_text : a_desk);   /* ফেরানো init দিয়ে আবার শুরু */
    }
    printf("init: cannot start the previous /bin/init\n");
}

/* আপডেটের পরের চালু: গোনা; ২ বার টিকল না → ফেরা; ৬০ s টিকলে সফল (চিহ্ন মোছা) */
static void trial_boot(void)
{
    char b[32] = "";
    long n = 0;
    FILE *f;
    pid_t pid;
    if (access(PREV_TRIAL, F_OK) != 0) return;
    if ((f = fopen(PREV_TRIAL, "r"))) {
        if (fgets(b, sizeof(b), f)) n = strtol(b, NULL, 10);
        fclose(f);
    }
    if (n >= 2) {
        rollback_now("the new version did not start properly twice", 1, 0);
        return;
    }
    if ((f = fopen(PREV_TRIAL, "w"))) { fprintf(f, "%ld\n", n + 1); fclose(f); }
    sync();
    printf("init: start %ld after the update - if rozOS does not keep running, it goes back by itself\n", n + 1);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {                                  /* init-এর wait লুপ এটাকে সরায় */
        sleep(TRIAL_OK_S);
        if (access(PREV_TRIAL, F_OK) == 0) { unlink(PREV_TRIAL); sync(); }
        _exit(0);
    }
}

int main(int argc, char **argv)
{
    int fails = 0, i;

    if (argc > 1 && !strcmp(argv[1], "--services") && getuid() == 0 && getppid() == 1)
        return services_main(argc > 2);          /* ধাপ ৪২দ */
    if (getpid() != 1) {
        fprintf(stderr, "init: must run as pid 1 (started by the kernel)\n");
        return 1;
    }
    {   /* ধাপ ৩৯ছ: বুট মেনুর "previous version" (kernel "rollback") বা rozupdate --rollback */
        int menu = argc > 1 && !strcmp(argv[1], "rollback");
        int rolling = access(PREV_ROLLING, F_OK) == 0;   /* ৩৯ঞ: আগের চালুতে ফেরার মাঝে থেমেছিল */
        rm_tree(PREV_OLD);                           /* ৩৯ঞ: আগের মোছা মাঝপথে থেমেছিল */
        if (menu || rolling || access(PREV_NOW, F_OK) == 0) {
            if (access(PREV_INFO, F_OK) == 0 && !rolling && tree_err(PREV_DIR, "") != 0) {   /* ধাপ ৪২aq: নিজে চাওয়া ফেরা: পুরোটা না পারলে শুরুই নয় */
                unlink(PREV_NOW);
                sync();
                printf("init: the previous version cannot be read completely - NOT going back, rozOS stays as it is (help logs)\n");
            } else if (access(PREV_INFO, F_OK) == 0) /* ৩৯ঞ: চিহ্ন শেষে prev_drop-এ মোছে (আগে শুরুতেই) */
                rollback_now(rolling ? "finishing going back after the power went off" :
                             menu ? "chosen in the boot menu" : "asked for (rozupdate --rollback)", !menu, 0);
            else {
                unlink(PREV_NOW);
                printf("init: no previous version is kept - starting normally\n");
            }
        }
    }
    apply_upgrade(argv);                         /* ধাপ ৩৬ড: সবার আগে */
    obsolete_cleanup();                          /* ধাপ ৩৬ঢ: আপডেটের পরে বাদ পড়া পুরোনো ফাইল */
    trial_boot();                                /* ধাপ ৩৯ছ: আপডেটের পরের চালু গোনা */
    apply_console_font();
    setup_firewall();                            /* ধাপ ৩৯ঠ: নেটের কাজ শুরুর আগে */
    setup_clock();                               /* ধাপ ২৮ক */
    for (i = 1; i < argc; i++) if (!strcmp(argv[i], "rootmode")) rootmode = 1;
    live_user(argc > 1 && !strcmp(argv[1], "text"));    /* ধাপ ৪২ak: move_files-এর আগে (তারই জন্য /home গোছায়) */
    move_files();                                /* ধাপ ৪২ফ: সবার আগে, কেউ ফাইল খোলার আগে */
    bundled_packages();                          /* ধাপ ৪২ac: GCC আর binutils, প্রথম চালুতে একবার */
    start_authd();                               /* ধাপ ৪২ণ */
    panel_dir();                                 /* ধাপ ৪২ধ-২: সার্ভিস আর প্যাকেজের আগে */
    start_services(argc > 1 && !strcmp(argv[1], "text"));   /* ধাপ ৪২দ */
    {   /* ধাপ ৪২প (SA_RESTART ছাড়া: নিচের wait() জাগতে হবে) */
        struct sigaction sa;
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = on_usr1;
        sigaction(SIGUSR1, &sa, NULL);
        if (rootmode) printf("init: root, no login (chosen in the boot menu)\n");
    }
    if (!(argc > 1 && !strcmp(argv[1], "text")) && conf_wants_desktop()) want_desktop = 1;
    else printf("init: starting %s\n", login_on() ? "/bin/login" : SHELL);
    for (;;) {
        int status = 0;
        pid_t shell, pid;
        long t0;
        while (want_desktop) {                   /* বুটে, আর টেক্সট মোড থেকে `desktop` দিলে */
            int r;
            want_desktop = 0;
            r = run_desktop();
            if (r == ROZLOGIN_OFF) { want_desktop = 1; continue; }     /* মাঝে `user login off`: এবার root ডেস্কটপ */
            if (r > 0) printf("\ninit: the desktop ended (code %d) - text console\n", r);
            printf("init: starting %s\n", login_on() ? "/bin/login" : SHELL);
        }
        shell = start_shell();

        if (shell < 0) {
            fprintf(stderr, "init: fork failed: %s\n", strerror(errno));
            sleep(1);
            continue;
        }
        t0 = (long)time(NULL);
        do {
            pid = wait(&status);                 /* অন্য সন্তান এলে শুধু সরানো */
            child_ended(pid, status);            /* ধাপ ৪২ণ, ৪২দ */
            if (want_desktop && pid != shell) kill(shell, SIGKILL);    /* ৪২প: login মরলে rozauthd তার shell-কে SIGHUP দেয় */
        } while ((pid > 0 && pid != shell) || (pid < 0 && errno == EINTR));

        if (want_desktop) continue;              /* ধাপ ৪২প: shell নিজে শেষ হয়নি, ডেস্কটপে ফেরা */
        if (WIFEXITED(status) && WEXITSTATUS(status) == 127) {
            fails++;
        } else {
            fails = 0;
        }
        if (fails >= 3) {
            fprintf(stderr, "init: %s keeps failing - giving up (kmon takes the console)\n", SHELL);
            return 1;
        }
        printf("\ninit: shell exited (%s %d) - starting a new one\n",
               WIFEXITED(status) ? "code" : "signal",
               WIFEXITED(status) ? WEXITSTATUS(status) : WTERMSIG(status));
        if ((long)time(NULL) == t0) {
            sleep(1);                            /* খুব দ্রুত বারবার শেষ হলে একটু থামা */
        }
    }
}

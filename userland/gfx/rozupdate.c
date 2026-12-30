/* rozOS — rozupdate: নতুন rozOS এলে নিজে থেকে খোঁজা, নামানো আর বসানো (ধাপ ৩৮চ)
 *
 *   rozupdate --daemon     ডেস্কটপ চালু হলে (/usr/share/autostart/rozupdate.app): ১ মিনিট পরে, তারপর প্রতি ৬ ঘণ্টায়
 *   rozupdate --now        এখনই খোঁজা, ফল জানালায় (Start > System > Check for rozOS updates)
 *   rozupdate --check      টার্মিনালে: এখনকার আর সর্বশেষ সংস্করণ
 *   rozupdate --off | --on স্বয়ংক্রিয় খোঁজা বন্ধ / চালু (/etc/rozupdate.conf-এ auto=)
 *
 * কোথা থেকে: /etc/rozupdate.conf-এর url= (না থাকলে GitHub release "os-update" — tools/publish-update.sh তোলে)।
 * latest.txt: version=, build=, sha256=, size=, url= (ISO), notes=। build = কার্নেলের বিল্ড নম্বর (uname -v-এর
 * "#25 ...") — এর চেয়ে বড় হলে তবেই নতুন (নিজে বানানো বা পুরনো ISO-তে "নামানো" নয়)।
 * নামানো পেছনে ~/.cache/rozupdate/-এ (থেমে গেলে যেখানে থেমেছিল সেখান থেকে — HTTP Range), শেষে sha256 মেলানো।
 * তারপর জিজ্ঞাসা "New update found for rozOS, install?" — Yes = rozinstall-gui --update ISO (ধাপ ৩৬ড-এর নিজেকে
 * আপডেট: নতুন সিস্টেম পাশে কপি, চালুর সময় বসে; /home আর সেটিং থাকে) → শেষে "Restart your PC"; রিস্টার্ট না করলে
 * পরের বার চালুর সময় বসে। Later = এই চালুতে আর জিজ্ঞেস নয়।
 * শুধু Install করা ডিস্কে (/etc/rozos-install আর /boot/limine.conf); ISO লেখা "live" পেন ড্রাইভে শুধু জানায়। help rozupdate
 * ধাপ ৩৯খ: latest.txt-এর পাশে latest.txt.sig (Ed25519, tools/publish-update.sh বানায়) — rozOS-এর নিজের রিপোতে না থাকলে
 * বা না মিললে আপডেট দেখায় না (ISO-র sha256 latest.txt-এ, তাই ISO-ও নিশ্চিত); অন্য url=-এ শুধু সতর্কবার্তা।
 * ধাপ ৩৯ছ: `rozupdate --rollback` — আগের সংস্করণে ফেরা (init পরের চালুতে করে; /.rozprevious থাকলে)। init নিজে
 * ফিরলে ব্যর্থ build /var/lib/rozupdate/failed-build-এ — সেটা আর দেখানো হয় না (নতুনতর হলে হয়); আর ডেস্কটপ
 * চালু হলে একবার জানানো (rolled-back)।
 * ধাপ ৪১ক: ডেস্কটপের উপরের বারে অবস্থা — STATUS_FILE-এ "অবস্থা pid মোট-বাইট পথ" লেখে (checking, none, failed, found,
 * downloading, progress, verifying, ready, available, nospace, hide); rozwm "rozOS"-এর পাশে লেখা, ঘোরা ডট আর মিলিয়ে
 * যাওয়া আঁকে, progress-এ .part ফাইলের মাপ দেখে শতাংশ। ডেমন এখন নেট চালু হওয়ার সাথে সাথে খোঁজে (আগে ৬০ s পরে)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/resource.h>                    /* ধাপ ৪০য: setpriority */
#include <fcntl.h>
#include <errno.h>
#include <signal.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/utsname.h>
#include <sys/socket.h>                      /* ধাপ ৩৮ড: ডেস্কটপ চালু আছে কিনা */
#include <sys/un.h>
#include <rozwm_proto.h>
#include <rozui.h>
#include <rozhttp.h>
#include <rozsign.h>                        /* ধাপ ৩৯খ: latest.txt-এর Ed25519 স্বাক্ষর */
#include <rozos.h>                          /* ধাপ ৪১ক: rozos_netinfo (নেট চালু হয়েছে কিনা) */
#include <rozhome.h>                         /* ধাপ ৪২ত: নিজের home আর সেটিং */

#define CONF       "/etc/rozupdate.conf"
#define DEF_URL    "https://github.com/lutfehabib23-pixel/rozos-packages/releases/download/os-update/latest.txt"
#define CACHE_DIR  ".cache/rozupdate"               /* ধাপ ৪২ত: নিজের home-এ */
#define ISO_FILE   roz_home(CACHE_DIR "/rozos-update.iso")
#define PART_FILE  roz_home(CACHE_DIR "/rozos-update.iso.part")
#define STATUS_FILE "/tmp/.rozupdate-status"    /* ধাপ ৪১ক: rozwm-এর উপরের বার পড়ে */
#define LOCK_FILE  "/tmp/rozupdate.lock"           /* পেছনের একটাই --daemon */
#define WORK_LOCK  "/tmp/rozupdate-work.lock"      /* খোঁজা/নামানো চলছে (--daemon বা --now) */
#define ASKED_FILE "/tmp/rozupdate-asked"          /* এই চালুতে Later বলা বিল্ড (রিস্টার্টে মোছে) */
#define TOLD_FILE  roz_home(CACHE_DIR "/told")                /* live পেন ড্রাইভে একবার জানানো বিল্ড */
#define PREV_INFO  "/.rozprevious/.ROZPREVIOUS"     /* ধাপ ৩৯ছ: আগের সংস্করণ রাখা আছে (init রাখে) */
#define PREV_NOW   "/.rozprevious/.ROLLBACK-NOW"    /* ৩৯ছ: পরের চালুতে init ফেরাবে */
#define FAILED_FILE "/var/lib/rozupdate/failed-build"   /* ৩৯ছ: চালু হয়নি বলে ফেরা হয়েছিল — আর দেখানো নয় */
#define ROLLED_FILE "/var/lib/rozupdate/rolled-back"    /* ৩৯ছ: ডেস্কটপে একবার জানানো */

struct latest {
    char version[64], sha[65], url[512], notes[300];
    long build;
    long long size;
};

static char conf_url[512] = DEF_URL;
static int conf_auto = 1;

static void conf_load(void)
{
    FILE *f = fopen(CONF, "r");
    char l[600];
    while (f && fgets(l, sizeof(l), f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (!strncmp(l, "url=", 4) && l[4]) snprintf(conf_url, sizeof(conf_url), "%s", l + 4);
        else if (!strncmp(l, "auto=", 5)) conf_auto = atoi(l + 5) != 0;
    }
    if (f) fclose(f);
}

static int conf_save(void)
{
    FILE *f = fopen(CONF, "w");
    if (!f) return -1;
    fprintf(f, "# rozupdate (help rozupdate)\nurl=%s\nauto=%d\n", conf_url, conf_auto);
    fclose(f);
    return 0;
}

/* চলমান কার্নেলের বিল্ড নম্বর: uname -v = "#25 gcc 2026-..." (নিজে বানানো "3.2" হলে প্রথম সংখ্যা) */
static long local_build(char *ver, size_t vn)
{
    struct utsname u;
    if (uname(&u) != 0) return 0;
    if (ver) snprintf(ver, vn, "%s", u.release);
    return strtol(u.version[0] == '#' ? u.version + 1 : u.version, NULL, 10);
}

static int installed(void)
{
    return access("/etc/rozos-install", F_OK) == 0 && access("/boot/limine.conf", F_OK) == 0;
}

/* ধাপ ৩৯খ: পুরো ফাইল স্মৃতিতে (ছোট ফাইল — latest.txt/.sig); n = পড়া বাইট, -1 = পড়া গেল না */
static long read_small(const char *path, char *buf, long cap)
{
    int fd = open(path, O_RDONLY);
    long n = 0, k;
    if (fd < 0) return -1;
    while (n < cap && (k = read(fd, buf + n, (size_t)(cap - n))) > 0) n += k;
    close(fd);
    return n;
}

/* ধাপ ৩৯খ: latest.txt (tmp) যাচাই: 0 = চলবে, -1 = বাতিল (err-এ কারণ) */
static int verify_latest(const char *tmp, char *err, size_t en)
{
    static char data[16384];
    char sigtmp[] = "/tmp/rozupdate-latest.sig", sig[400], url[600];
    struct rozhttp_result r;
    long n, sn = -1;
    int fd, res = 1, official = rozsign_official(conf_url);

    n = read_small(tmp, data, (long)sizeof(data));
    if (n < 0 || n >= (long)sizeof(data)) { snprintf(err, en, "the update information is too big or unreadable"); return -1; }
    snprintf(url, sizeof(url), "%s.sig", conf_url);
    memset(&r, 0, sizeof(r));
    fd = open(sigtmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        int ok = rozhttp_get(url, fd, NULL, &r) == 0 && r.status == 200;
        close(fd);
        if (ok) sn = read_small(sigtmp, sig, (long)sizeof(sig));
    }
    unlink(sigtmp);
    if (sn > 0) res = rozsign_check(data, (size_t)n, sig, (size_t)sn, NULL);
    if (res == 0) return 0;
    if (!official) {
        fprintf(stderr, "rozupdate: warning: the update information from %s is not signed with rozOS's key\n", conf_url);
        return 0;
    }
    if (sn <= 0 && r.status != 404 && r.status != 0 && r.status != 200)
        snprintf(err, en, "cannot download the update's signature (HTTP %d)", r.status);
    else if (sn <= 0 && r.status != 404)
        snprintf(err, en, "cannot download the update's signature: %s", r.error[0] ? r.error : "no answer");
    else if (sn <= 0)
        snprintf(err, en, "the update is not signed (no latest.txt.sig) - not trusting it");
    else if (res == -1)
        snprintf(err, en, "the update's signature file is damaged - not trusting it");
    else
        snprintf(err, en, "the update's signature does not match rozOS's key - not trusting it%s",
                 rozsign_nkeys() ? " (if it was just published, try again in a minute)" : " (this rozOS has no signing key)");
    return -1;
}

static int fetch_latest(struct latest *L, char *err, size_t en)
{
    char tmp[] = "/tmp/rozupdate-latest.txt", l[700];
    struct rozhttp_result r;
    FILE *f;
    int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    memset(L, 0, sizeof(*L));
    memset(&r, 0, sizeof(r));
    if (fd < 0) { snprintf(err, en, "cannot write %s", tmp); return -1; }
    if (rozhttp_get(conf_url, fd, NULL, &r) != 0) {
        close(fd);
        if (r.status >= 400) snprintf(err, en, "the update server answered HTTP %d (nothing published there yet?)", r.status);
        else snprintf(err, en, "cannot reach the update server: %s", r.error[0] ? r.error : "no answer");
        return -1;
    }
    close(fd);
    if (r.status != 200) { snprintf(err, en, "the update server answered HTTP %d", r.status); return -1; }
    if (verify_latest(tmp, err, en) != 0) return -1;   /* ধাপ ৩৯খ */
    f = fopen(tmp, "r");
    while (f && fgets(l, sizeof(l), f)) {
        l[strcspn(l, "\r\n")] = 0;
        if (!strncmp(l, "version=", 8)) snprintf(L->version, sizeof(L->version), "%s", l + 8);
        else if (!strncmp(l, "build=", 6)) L->build = strtol(l + 6 + (l[6] == '#'), NULL, 10);
        else if (!strncmp(l, "sha256=", 7)) snprintf(L->sha, sizeof(L->sha), "%s", l + 7);
        else if (!strncmp(l, "size=", 5)) L->size = atoll(l + 5);
        else if (!strncmp(l, "url=", 4)) snprintf(L->url, sizeof(L->url), "%s", l + 4);
        else if (!strncmp(l, "notes=", 6)) snprintf(L->notes, sizeof(L->notes), "%s", l + 6);
    }
    if (f) fclose(f);
    if (!L->build || strlen(L->sha) != 64 || !L->url[0] || L->size <= 0) {
        snprintf(err, en, "the update information is not complete (latest.txt)");
        return -1;
    }
    return 0;
}

static int file_sha(const char *path, char out[65])
{
    struct rozhttp_sha256 h;
    static unsigned char buf[65536];
    int fd = open(path, O_RDONLY);
    long n;
    if (fd < 0) return -1;
    rozhttp_sha256_init(&h);
    while ((n = read(fd, buf, sizeof(buf))) > 0) rozhttp_sha256_update(&h, buf, (size_t)n);
    close(fd);
    rozhttp_sha256_hex(&h, out);
    return n < 0 ? -1 : 0;
}

/* ধাপ ৪১ক: উপরের বারের জন্য অবস্থা (পুরোটা একবারে — নতুন ফাইল লিখে rename, যাতে rozwm অর্ধেক লেখা না দেখে) */
static void status_set(const char *state, long long total)
{
    char b[200];
    int fd = open(STATUS_FILE ".new", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return;
    snprintf(b, sizeof(b), "%s %d %lld %s\n", state, (int)getpid(), total, PART_FILE);
    if (write(fd, b, strlen(b)) < 0) { /* দেখানো না গেলেও আপডেট চলে */ }
    close(fd);
    rename(STATUS_FILE ".new", STATUS_FILE);
}

/* ধাপ ৪১ক: কোনো কার্ডে (তার বা WiFi) IP আছে */
static int net_up(void)
{
    struct rozos_netinfo ni;
    int i;
    for (i = 0; rozos_netinfo(i, &ni) == 0; i++)
        if (ni.configured && ni.ip) return 1;   /* tray-এর LAN আইকনের মতো (৩) */
    return 0;
}

static long long fsize(const char *p)
{
    struct stat st;
    return stat(p, &st) == 0 ? (long long)st.st_size : -1;
}

/* ISO নামানো (থামলে আবার সেখান থেকে); ঠিক থাকলে ISO_FILE-এ, 0 */
static int download(const struct latest *L, char *err, size_t en)
{
    char sha[65], hdr[64];
    long long have;
    int tries;
    roz_home_dir(CACHE_DIR);
    setpriority(PRIO_PROCESS, 0, 10);            /* ধাপ ৪০য: পেছনের কাজ — ডেস্কটপ আর চলা প্রোগ্রাম আগে CPU পায় */
    if (fsize(ISO_FILE) == L->size) status_set("verifying", 0);   /* ধাপ ৪১ক */
    if (fsize(ISO_FILE) == L->size && file_sha(ISO_FILE, sha) == 0 && !strcmp(sha, L->sha)) return 0;   /* আগেই আছে */
    unlink(ISO_FILE);
    status_set("progress", L->size);             /* ধাপ ৪১ক: rozwm .part-এর মাপ দেখে শতাংশ আঁকে */
    for (tries = 0; tries < 5; tries++) {
        struct rozhttp_req rq;
        struct rozhttp_result r;
        int fd;
        have = fsize(PART_FILE);
        if (have > L->size) { unlink(PART_FILE); have = -1; }
        if (have == L->size) break;
        fd = open(PART_FILE, O_WRONLY | O_CREAT | O_APPEND, 0644);
        if (fd < 0) { snprintf(err, en, "cannot write %s: %s", PART_FILE, strerror(errno)); return -1; }
        memset(&rq, 0, sizeof(rq));
        memset(&r, 0, sizeof(r));
        if (have > 0) {
            snprintf(hdr, sizeof(hdr), "Range: bytes=%lld-\r\n", have);
            rq.headers = hdr;
        }
        if (rozhttp_request(L->url, &rq, fd, NULL, &r) != 0) {
            close(fd);
            snprintf(err, en, "download stopped: %s", r.error[0] ? r.error : "network");
            if (have > 0 && r.status == 200) unlink(PART_FILE);   /* Range মানেনি — গোড়া থেকে */
            sleep(20);
            continue;
        }
        if (r.status != 200 && r.status != 206) {    /* 404 ইত্যাদি — যে পাতা এল তা ISO-তে নয় */
            if (ftruncate(fd, have > 0 ? have : 0) != 0) { close(fd); unlink(PART_FILE); }
            else close(fd);
            snprintf(err, en, "the server answered HTTP %d for the ISO", r.status);
            return -1;
        }
        close(fd);
        if (have > 0 && r.status == 200) {           /* সার্ভার পুরোটা পাঠাল — আগের অংশ বাদ দিয়ে আবার */
            unlink(PART_FILE);
            continue;
        }
    }
    if (fsize(PART_FILE) != L->size) { if (!err[0]) snprintf(err, en, "the download is not complete"); return -1; }
    status_set("verifying", 0);                  /* ধাপ ৪১ক */
    if (file_sha(PART_FILE, sha) != 0 || strcmp(sha, L->sha)) {
        unlink(PART_FILE);
        snprintf(err, en, "the downloaded file is damaged (sha256 does not match) - it will be downloaded again");
        return -1;
    }
    if (rename(PART_FILE, ISO_FILE) != 0) { snprintf(err, en, "cannot rename: %s", strerror(errno)); return -1; }
    return 0;
}

static long read_num(const char *path)
{
    FILE *f = fopen(path, "r");
    long v = 0;
    if (f) { if (fscanf(f, "%ld", &v) != 1) v = 0; fclose(f); }
    return v;
}

static void write_num(const char *path, long v)
{
    FILE *f = fopen(path, "w");
    if (f) { fprintf(f, "%ld\n", v); fclose(f); }
}

/* ধাপ ৩৮ড: ডেস্কটপ (rozwm) চালু আছে? না থাকলে (Text mode) পেছনের খোঁজা কোনো জানালা দেখায় না —
 * আগে rozgfx তখন জানালাটা পুরো পর্দায় সরাসরি আঁকত (মাউস নেই, বন্ধ করা যেত না) */
static int desktop_up(void)
{
    struct sockaddr_un a;
    int fd = socket(AF_UNIX, SOCK_STREAM, 0), ok;
    if (fd < 0) return 0;
    memset(&a, 0, sizeof(a));
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof(a.sun_path), "%s", ROZWM_SOCKET);
    ok = connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(fd);
    return ok;
}

/* একবার খোঁজা। interactive = জানালায় ফল (আপ-টু-ডেট/ভুল)। ফেরত: 0 ঠিক (আপডেট নেই বা হলো), 1 পরে আবার চেষ্টা */
static int check_once(int interactive)
{
    struct latest L;
    char err[300] = "", mver[64], msg[700];
    long mine = local_build(mver, sizeof(mver));
    if (!interactive && !desktop_up()) return 1;  /* ধাপ ৩৮ড: Text mode — পরে */
    status_set("checking", 0);                   /* ধাপ ৪১ক: উপরের বারে "- checking for rozOS update..." */
    if (fetch_latest(&L, err, sizeof(err)) != 0) {
        status_set("failed", 0);
        if (interactive) ui_msgbox_window("rozOS update", err, UI_MB_OK | UI_MB_WARN);
        return 1;
    }
    if (L.build <= mine) {
        status_set("none", 0);                   /* ধাপ ৪১ক */
        unlink(ISO_FILE);                            /* আগের নামানো (বসানো হয়ে গেছে) */
        unlink(PART_FILE);
        if (interactive) {
            snprintf(msg, sizeof(msg), "rozOS is up to date.\n\nThis rozOS: %s (build %ld)\nNewest: %s (build %ld)", mver, mine, L.version, L.build);
            ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_INFO);
        }
        return 0;
    }
    if (L.build == read_num(FAILED_FILE)) {          /* ধাপ ৩৯ছ: এটাই চালু হয়নি — আর দেওয়া নয় */
        status_set("none", 0);                   /* ধাপ ৪১ক: দেওয়ার মতো নতুন কিছু নেই */
        if (interactive) {
            snprintf(msg, sizeof(msg), "rozOS %s did not start properly on this PC, so rozOS went back to %s.\n\n"
                     "It is not offered again; the next newer version will be.", L.version, mver);
            ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_INFO);
        }
        return 0;
    }
    if (!installed()) {                              /* live পেন ড্রাইভ — নিজেকে বদলাতে পারে না */
        status_set("available", 0);              /* ধাপ ৪১ক */
        if (interactive || read_num(TOLD_FILE) != L.build) {
            roz_home_dir(CACHE_DIR);
            write_num(TOLD_FILE, L.build);
            snprintf(msg, sizeof(msg), "rozOS %s is available (this one: %s).\n\nThis rozOS runs from a pen drive written from the ISO,\n"
                     "so it cannot update itself - write the new ISO to the pen drive\n(your files stay in the persistent part):\n\n%.200s",
                     L.version, mver, L.url);
            ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_INFO);
        }
        return 0;
    }
    if (!interactive && read_num(ASKED_FILE) == L.build) { status_set("hide", 0); return 0; }   /* এই চালুতে Later বলেছে */
    {
        struct statvfs sv;
        if (statvfs("/", &sv) == 0 &&
            (long long)sv.f_bavail * (long long)sv.f_frsize < L.size * 2 + 300LL * 1024 * 1024 - (fsize(ISO_FILE) > 0 ? L.size : 0)) {
            snprintf(msg, sizeof(msg), "rozOS %s is available, but there is not enough free space on the rozOS disk\n"
                     "(about %lld MB is needed). Free some space and use Check for rozOS updates.",
                     L.version, (L.size * 2) / (1024 * 1024) + 300);
            status_set("nospace", 0);            /* ধাপ ৪১ক */
            if (interactive || read_num(ASKED_FILE) != L.build) ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_WARN);
            write_num(ASKED_FILE, L.build);
            return 0;
        }
    }
    status_set("found", 0);                      /* ধাপ ৪১ক: "- update found" (২ s, তারপর মিলিয়ে যায়) */
    if (interactive && fsize(ISO_FILE) != L.size)
        ui_msgbox_window("rozOS update", "A new rozOS was found. It is downloaded in the background -\nyou will be asked when it is ready.", UI_MB_OK | UI_MB_INFO);
    else sleep(3);
    if (fsize(ISO_FILE) != L.size) {             /* ধাপ ৪১ক: "- downloading..." তারপর শতাংশ */
        status_set("downloading", 0);
        sleep(3);
    }
    if (download(&L, err, sizeof(err)) != 0) {
        status_set("failed", 0);                 /* ধাপ ৪১ক */
        if (interactive) ui_msgbox_window("rozOS update", err, UI_MB_OK | UI_MB_WARN);
        return 1;
    }
    status_set("ready", 0);                      /* ধাপ ৪১ক: "- update ready", মিলিয়ে গেলে জিজ্ঞাসা */
    sleep(3);
    if (!interactive && !desktop_up()) return 1;  /* ধাপ ৩৮ড: নামানোর মধ্যে Text mode-এ গেছে — জিজ্ঞাসা পরে */
    snprintf(msg, sizeof(msg), "New update found for rozOS, install?\n\nThis rozOS: %s\nNew: %s%s%s\n\n"
             "Your files, settings and packages stay.", mver, L.version, L.notes[0] ? "\n" : "", L.notes);
    if (ui_msgbox_window("rozOS update", msg, UI_MB_YESNO | UI_MB_QUESTION) == UI_YES) {
        const char *argv[] = { "rozinstall-gui", "--update", ISO_FILE, NULL };
        if (ui_launch(argv, "/") < 0) ui_msgbox_window("rozOS update", "cannot start the installer (rozinstall-gui)", UI_MB_OK | UI_MB_ERROR);
        write_num(ASKED_FILE, L.build);              /* ইনস্টল চলছে/হয়েছে — এই চালুতে আর জিজ্ঞেস নয় */
    } else
        write_num(ASKED_FILE, L.build);
    return 0;
}

/* একটাই চলবে (পুরনো lock-এর pid মরে গেলে নতুন) */
static int take_lock(const char *path)
{
    char b[32];
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
    if (fd < 0) {
        long pid = read_num(path);
        if (pid > 0 && kill((pid_t)pid, 0) == 0) return -1;
        unlink(path);
        fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0644);
        if (fd < 0) return -1;
    }
    snprintf(b, sizeof(b), "%ld\n", (long)getpid());
    if (write(fd, b, strlen(b)) < 0) { /* lock থাকলেই যথেষ্ট */ }
    close(fd);
    return 0;
}

/* ধাপ ৩৯ছ: আগের সংস্করণে ফেরা — চিহ্ন রাখা, পরের চালুতে init সব ফেরায় (আগের kernel-ও) */
static int do_rollback(int yes)
{
    char ver[100] = "", msg[400];
    FILE *f = fopen(PREV_INFO, "r");
    int gui = !isatty(1);
    if (!f) {
        const char *no = "No previous version is kept on this PC.\n\nrozOS keeps the version before an update "
                         "(from the next update on, when there is enough free space).";
        if (gui) ui_msgbox_window("rozOS update", no, UI_MB_OK | UI_MB_INFO);
        else printf("rozupdate: no previous version is kept (it is kept from the next update on, with enough free space)\n");
        return 1;
    }
    if (fgets(ver, sizeof(ver), f)) ver[strcspn(ver, "\n")] = 0;
    fclose(f);
    snprintf(msg, sizeof(msg), "Go back to the previous rozOS (%s)?\n\nThe update is undone the next time rozOS starts.\n"
             "Your files, settings and packages stay.", ver);
    if (!yes) {
        if (gui) {
            if (ui_msgbox_window("rozOS update", msg, UI_MB_YESNO | UI_MB_QUESTION) != UI_YES) return 1;
        } else {
            char a[16] = "";
            printf("%s\nType yes to go back: ", msg);
            fflush(stdout);
            if (!fgets(a, sizeof(a), stdin) || strncmp(a, "yes", 3)) { printf("nothing changed\n"); return 1; }
        }
    }
    f = fopen(PREV_NOW, "w");
    if (!f) {
        snprintf(msg, sizeof(msg), "cannot write %s: %s", PREV_NOW, strerror(errno));
        if (gui) ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_ERROR);
        else fprintf(stderr, "rozupdate: %s\n", msg);
        return 1;
    }
    fputs("rozupdate --rollback\n", f);
    fclose(f);
    sync();
    snprintf(msg, sizeof(msg), "Restart rozOS: while it starts, it goes back to %s\n(then it restarts once more with that kernel).", ver);
    if (gui) ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_INFO);
    else printf("%s\n", msg);
    return 0;
}

/* ধাপ ৩৯ছ: init নিজে ফিরেছিল — ডেস্কটপে একবার জানানো */
static void tell_rolled_back(void)
{
    char ver[100] = "", why[200] = "", msg[500];
    FILE *f = fopen(ROLLED_FILE, "r");
    if (!f) return;
    if (fgets(ver, sizeof(ver), f)) ver[strcspn(ver, "\n")] = 0;
    if (fgets(why, sizeof(why), f)) why[strcspn(why, "\n")] = 0;
    fclose(f);
    unlink(ROLLED_FILE);
    snprintf(msg, sizeof(msg), "The rozOS update was undone - rozOS went back to %s.\n\nReason: %s.\n"
             "That update is not offered again; a newer one will be.", ver, why);
    ui_msgbox_window("rozOS update", msg, UI_MB_OK | UI_MB_WARN);
}

static void usage(void)
{
    printf("usage: rozupdate --daemon | --now | --check | --on | --off | --rollback\n"
           "  --daemon  check 1 minute after start, then every 6 hours (the desktop starts it)\n"
           "  --now     check now and show the result in a window\n"
           "  --check   print this and the newest version (terminal)\n"
           "  --on/--off  turn the automatic check on or off\n"
           "  --rollback  go back to the version before the last update (at the next start)\n"
           "  server: url= in " CONF "\n");
}

int main(int argc, char **argv)
{
    const char *a = argc > 1 ? argv[1] : "--check";
    conf_load();
    if (!strcmp(a, "--on") || !strcmp(a, "--off")) {
        conf_auto = !strcmp(a, "--on");
        if (conf_save() != 0) { fprintf(stderr, "rozupdate: cannot write %s: %s\n", CONF, strerror(errno)); return 1; }
        printf("automatic update check: %s\n", conf_auto ? "on" : "off");
        return 0;
    }
    if (!strcmp(a, "--check")) {
        struct latest L;
        char err[300] = "", mver[64];
        long mine = local_build(mver, sizeof(mver));
        printf("this rozOS: %s (build %ld)%s\nautomatic check: %s\nserver: %s\n", mver, mine,
               installed() ? "" : " - live/not installed: cannot update itself", conf_auto ? "on" : "off", conf_url);
        if (fetch_latest(&L, err, sizeof(err)) != 0) { printf("newest: ? (%s)\n", err); return 1; }
        printf("newest: %s (build %ld, %lld MB)%s\n", L.version, L.build, L.size / (1024 * 1024),
               L.build > mine ? " - an update is available (rozupdate --now)" : " - up to date");
        return 0;
    }
    if (!strcmp(a, "--now")) {
        if (take_lock(WORK_LOCK) != 0) {
            ui_msgbox_window("rozOS update", "rozOS is already checking or downloading an update in the background.", UI_MB_OK | UI_MB_INFO);
            return 0;
        }
        check_once(1);
        unlink(WORK_LOCK);
        return 0;
    }
    if (!strcmp(a, "--rollback")) return do_rollback(argc > 2 && !strcmp(argv[2], "--yes"));   /* ধাপ ৩৯ছ */
    if (!strcmp(a, "--daemon")) {
        if (take_lock(LOCK_FILE) != 0) return 0;     /* আরেকটা চলছে */
        sleep(5);
        if (desktop_up()) tell_rolled_back();        /* ধাপ ৩৯ছ: আপডেট নিজে থেকে ফেরানো হয়েছিল */
        {                                            /* ধাপ ৪১ক: নেট চালু হলেই খোঁজা (আগে মোট ৬০ s অপেক্ষা) */
            int k;
            for (k = 0; !net_up() && desktop_up(); k++) sleep(k < 30 ? 2 : 10);
            sleep(2);                                /* DNS-এর ঠিকানা আসতে দেওয়া */
        }
        for (;;) {
            int again = 0;
            /* ধাপ ৩৮ড: ডেস্কটপ বন্ধ (Text mode) — চুপচাপ শেষ; ডেস্কটপ আবার চালু হলে autostart আবার চালায় */
            if (!desktop_up()) { unlink(LOCK_FILE); return 0; }
            conf_load();
            if (conf_auto && take_lock(WORK_LOCK) == 0) {   /* --now চললে এবার বাদ */
                again = check_once(0);
                unlink(WORK_LOCK);
            }
            sleep(again ? 15 * 60 : 6 * 60 * 60);
        }
    }
    usage();
    return 2;
}

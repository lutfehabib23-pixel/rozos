/* rozOS — rozhome.h: নিজের ফোল্ডার, নিজের চেহারার সেটিং, নিজের clipboard (ধাপ ৪২ত)
 *
 *   roz_home("Pictures")     $HOME/Pictures (HOME না থাকলে /home/Pictures); "" দিলে শুধু home। ফেরত লেখা ৮টা ডাক
 *                            পর্যন্ত থাকে — রেখে দিতে হলে কপি
 *   roz_home_dir("a/b")      একই, আর ফোল্ডারগুলো না থাকলে বানায়
 *   roz_conf_file(key)       key কোন ফাইলে লেখা হবে: root সবসময় /etc/rozos.conf; বাকিদের চেহারার সেটিং
 *                            (wallpaper, taskbar, theme, font) ~/.config/rozos.conf, অন্যগুলো /etc-র
 *   roz_conf_open(i)         পড়ার জন্য: i = 0 /etc/rozos.conf, 1 = নিজেরটা (root-এর নেই: NULL)। পরেরটা আগেরটাকে ছাপায়,
 *                            তাই নিজের ফাইলে যা নেই তা সিস্টেমেরটাই থাকে; নিজেরটা থেকে শুধু roz_conf_look() key নেওয়া
 *   roz_private(path)        /tmp-র ভাগ করা নামে (clipboard) লেখার FILE, 0600: অন্য ইউজার পড়তে পারে না;
 *                            অন্য কারো বানানো ফাইল হলে NULL (তার ফাইলে লিখলে সে পড়ে ফেলত)
 *
 * শুধু header (static)। এখন ডেস্কটপ root, HOME=/home: সব পথ আগের মতোই। */
#ifndef ROZHOME_H
#define ROZHOME_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>

#define ROZ_CONF "/etc/rozos.conf"

static inline const char *roz_home(const char *rel)
{
    static char ring[8][400];
    static unsigned at;
    char *o = ring[at++ % 8];
    const char *h = getenv("HOME");
    if (!h || !h[0]) h = "/home";
    snprintf(o, sizeof(ring[0]), "%s%s%s", h, rel[0] ? "/" : "", rel);
    return o;
}

static inline const char *roz_home_dir(const char *rel)
{
    char p[400];
    const char *full = roz_home(rel), *root = roz_home("");
    size_t i = strlen(root);
    snprintf(p, sizeof(p), "%s", full);
    mkdir(root, 0755);
    for (i++; i < sizeof(p) && p[i - 1] && p[i]; i++) if (p[i] == '/') { p[i] = 0; mkdir(p, 0755); p[i] = '/'; }
    mkdir(p, 0755);
    return full;
}

/* নোট (0.42.36-phase42ak): এখানে আর প্যাচের কোডে "ধাপ ৪২ai/৪২ak/৪২al" = আমাদের ধাপ 42ak (প্যাচ 40a/40b/40c); আমাদের আসল 42ai = gcc-র x bit */
/* ধাপ ৪২al: নামানো বড় ফাইল (AI মডেল)। root নামালে সবার জন্য /var/lib/APP/models-এ; অন্য ইউজার সেখানে লিখতে পারে না, তার
 * নিজের ~/.local/share/APP/models-এ। পড়ার সময় দুটোই দেখা হয়, নিজেরটা আগে।
 *   roz_models_dir(app, 0)      নিজের ফোল্ডার (root-এর নেই: NULL); 1 = সবার
 *   roz_models_find(...)        ফাইলটা যেখানে আছে তার পথ out-এ; নেই = NULL (out-এ তখন যেখানে নামানো হবে)
 *   roz_models_put(app)         নামানোর ফোল্ডার (না থাকলে বানায়) */
static inline const char *roz_models_dir(const char *app, int all)
{
    static char d[2][400];
    if (!all && geteuid() == 0) return NULL;
    if (all) snprintf(d[1], sizeof(d[1]), "/var/lib/%s/models", app);
    else snprintf(d[0], sizeof(d[0]), "%s/.local/share/%s/models", roz_home(""), app);
    return d[!!all];
}
static inline const char *roz_models_find(const char *app, const char *file, char *out, size_t n)
{
    struct stat st;
    int i;
    for (i = 0; i < 2; i++) {
        const char *d = roz_models_dir(app, i);
        if (!d) continue;
        snprintf(out, n, "%s/%s", d, file);
        if (stat(out, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) return out;
    }
    snprintf(out, n, "%s/%s", roz_models_dir(app, geteuid() == 0), file);
    return NULL;
}
static inline const char *roz_models_put(const char *app)
{
    char p[400];
    if (geteuid()) {
        snprintf(p, sizeof(p), ".local/share/%s/models", app);
        roz_home_dir(p);
        return roz_models_dir(app, 0);
    }
    mkdir("/var/lib", 0755);
    snprintf(p, sizeof(p), "/var/lib/%s", app);
    mkdir(p, 0755);
    mkdir(roz_models_dir(app, 1), 0755);
    return roz_models_dir(app, 1);
}

static inline int roz_conf_look(const char *key)
{
    static const char *const look[] = { "wallpaper", "wallpaper_style", "taskbar_size", "theme", "ui_font", "ui_font_size",
                                        "mono_font", "mono_font_size", "bengali_font", "lock_after", "resolution", NULL };
    int i;
    for (i = 0; look[i]; i++) if (!strcmp(look[i], key)) return 1;
    return 0;
}

static inline const char *roz_conf_file(const char *key)
{
    if (geteuid() == 0 || !roz_conf_look(key)) return ROZ_CONF;
    roz_home_dir(".config");
    return roz_home(".config/rozos.conf");
}

static inline FILE *roz_conf_open(int i)
{
    if (i == 0) return fopen(ROZ_CONF, "r");
    return geteuid() == 0 ? NULL : fopen(roz_home(".config/rozos.conf"), "r");
}

/* দুই ফাইল মিলিয়ে key-এর মান out-এ (না থাকলে out যেমন ছিল); 1 = পাওয়া গেছে */
static inline int roz_conf_get(const char *key, char *out, size_t size)
{
    char line[300];
    size_t kl = strlen(key);
    int i, found = 0;
    for (i = 0; i < 2; i++) {
        FILE *f = i && !roz_conf_look(key) ? NULL : roz_conf_open(i);
        if (!f) continue;
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, key, kl) || line[kl] != '=') continue;
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, size, "%s", line + kl + 1);
            found = 1;
        }
        fclose(f);
    }
    return found;
}

/* ধাপ ৪২ধ: ইউজারের ডেস্কটপে "Run as administrator"-এ চলা প্রোগ্রাম: ভাগ করা ফাইলটা ওই ইউজারেরই থাকে, নইলে পরে সে আর কপি করতে পারত না */
static inline int roz_for_user(int fd)
{
    const char *u = getenv("ROZ_RAISED_FOR");
    long id = u ? atol(u) : 0;
    return geteuid() == 0 && id > 0 ? fchown(fd, (uid_t)id, (gid_t)-1) : 0;
}

static inline FILE *roz_private(const char *path)
{
    struct stat st;
    int fd;
    FILE *f;
    /* root: অন্য কারো (বা অদ্ভুত) ফাইল হলে মুছে নতুন — পুরোনোটা তার হাতে খোলা থাকতে পারে */
    if (geteuid() == 0 && lstat(path, &st) == 0 && (st.st_uid != 0 || !S_ISREG(st.st_mode))) unlink(path);
    fd = open(path, O_WRONLY | O_CREAT | O_NOFOLLOW | O_NONBLOCK, 0600);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode) || st.st_uid != geteuid() || ((st.st_mode & 077) && fchmod(fd, 0600) < 0) ||
        roz_for_user(fd) < 0 || ftruncate(fd, 0) < 0 || !(f = fdopen(fd, "wb"))) { close(fd); return NULL; }
    return f;
}

#endif

/* rozOS — version: rozOS আর প্যাকেজের সংস্করণ (ধাপ ৩৭ক)
 *
 *   version            rozOS-এর সংস্করণ, তারপর বসানো সব প্যাকেজ আর তাদের সংস্করণ
 *   version NAME       একটা প্রোগ্রাম বা প্যাকেজ: প্যাকেজ হলে তার সংস্করণ, rozOS-এর নিজের প্রোগ্রাম হলে rozOS-এর
 *
 * প্যাকেজের তথ্য rozpkg-এর ডাটাবেস থেকে (/var/lib/rozpkg/installed/NAME.ver আর NAME.list — কোন প্যাকেজ কোন
 * ফাইল বসিয়েছে), তাই পুরোনো প্যাকেজেও চলে। নতুন বানানো প্রোগ্রাম নিজেও বলে: `NAME --version`
 * (libc + appver.o / ports/packages/appver.sh)। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/utsname.h>

#define DB_DIR "/var/lib/rozpkg/installed"

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == '\n' || s[n - 1] == '\r' || s[n - 1] == ' ')) s[--n] = '\0';
}

static int pkg_version(const char *name, char *ver, size_t size)
{
    char path[320];
    FILE *f;
    snprintf(path, sizeof(path), DB_DIR "/%s.ver", name);
    f = fopen(path, "r");
    if (!f) return 0;
    if (!fgets(ver, (int)size, f)) ver[0] = '\0';
    fclose(f);
    trim(ver);
    return 1;
}

/* কোন প্যাকেজ prog নামের প্রোগ্রাম বসিয়েছে (তালিকায় .../bin/prog) — pkg-এ নাম, না পেলে 0 */
static int owner_of(const char *prog, char *pkg, size_t size)
{
    DIR *d = opendir(DB_DIR);
    struct dirent *e;
    int found = 0;
    if (!d) return 0;
    while (!found && (e = readdir(d))) {
        char path[320], line[512];
        size_t n = strlen(e->d_name);
        FILE *f;
        if (n < 6 || strcmp(e->d_name + n - 5, ".list")) continue;
        snprintf(path, sizeof(path), DB_DIR "/%s", e->d_name);
        f = fopen(path, "r");
        if (!f) continue;
        while (fgets(line, sizeof(line), f)) {
            const char *base;
            trim(line);
            base = strrchr(line, '/');
            if (base && !strcmp(base + 1, prog) && strstr(line, "/bin/")) {
                snprintf(pkg, size, "%.*s", (int)(n - 5), e->d_name);
                found = 1;
                break;
            }
        }
        fclose(f);
    }
    closedir(d);
    return found;
}

static void os_version(char *out, size_t size)
{
    struct utsname u;
    if (uname(&u) == 0) snprintf(out, size, "%s", u.release);
    else snprintf(out, size, "?");
}

static int list_all(void)
{
    char os[80];
    DIR *d;
    struct dirent *e;
    int n = 0;
    os_version(os, sizeof(os));
    printf("rozOS %s\n", os);
    d = opendir(DB_DIR);
    if (!d) {
        printf("no packages installed (rozpkg install NAME)\n");
        return 0;
    }
    printf("packages:\n");
    while ((e = readdir(d))) {
        char name[256], ver[96];
        size_t len = strlen(e->d_name);
        if (len < 5 || strcmp(e->d_name + len - 4, ".ver")) continue;
        snprintf(name, sizeof(name), "%.*s", (int)(len - 4), e->d_name);
        if (!pkg_version(name, ver, sizeof(ver))) continue;
        printf("  %-20s %s\n", name, ver);
        n++;
    }
    closedir(d);
    if (!n) printf("  (none)\n");
    return 0;
}

int main(int argc, char **argv)
{
    char ver[96], pkg[256], os[80], path[320];
    const char *name;
    if (argc < 2) return list_all();
    name = argv[1];
    if (!strcmp(name, "-h") || !strcmp(name, "--help")) {
        printf("usage: version          rozOS and every installed package\n"
               "       version NAME     one program or package (also: NAME --version)\n");
        return 0;
    }
    if (pkg_version(name, ver, sizeof(ver))) {                     /* প্যাকেজের নাম */
        printf("%s %s (package)\n", name, ver);
        return 0;
    }
    if (owner_of(name, pkg, sizeof(pkg)) && pkg_version(pkg, ver, sizeof(ver))) {   /* প্যাকেজের একটা প্রোগ্রাম */
        printf("%s: package %s %s\n", name, pkg, ver);
        return 0;
    }
    snprintf(path, sizeof(path), "/bin/%s", name);
    if (access(path, X_OK) != 0) snprintf(path, sizeof(path), "/usr/bin/%s", name);
    if (access(path, X_OK) == 0) {                                 /* rozOS-এর নিজের প্রোগ্রাম */
        os_version(os, sizeof(os));
        printf("%s %s (rozOS)\n", name, os);
        return 0;
    }
    fprintf(stderr, "version: %s: no such program or package\n", name);
    return 1;
}

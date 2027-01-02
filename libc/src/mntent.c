/* rozlibc — mntent (ধাপ ৪২as; mntent.h)
 *
 * MOUNTED ("/etc/mtab"), "/proc/mounts", "/proc/self/mounts": কার্নেলের তালিকা (rozos_mounts — প্রতি লাইনে
 * "ডিভাইস পথ ফাইলসিস্টেম [ধরন নাম]") থেকে fstab-আকারের লেখা বানিয়ে fmemopen-এ দেওয়া; বাফার endmntent ছাড়ে।
 * ডিস্কের নাম /dev-এ থাকলে "/dev/NAME", নইলে যেমন আছে (tmpfs, devfs)। অন্য পথ সাধারণ ফাইল।
 * লাইনের নিয়ম (getmntent_r): ফাঁকা আর '#' লাইন বাদ; ঘর ফাঁকা দিয়ে আলাদা; "\040" ধরনের octal = একটা অক্ষর। */
#include <mntent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/stat.h>
#include <rozos.h>

#define MNT_MEM_MAX 8
static struct { FILE *f; char *buf; } mem[MNT_MEM_MAX];    /* fmemopen-এর বাফার — endmntent-এ ছাড়া */

static int is_kernel_list(const char *p)
{
    return !strcmp(p, MOUNTED) || !strcmp(p, "/proc/mounts") || !strcmp(p, "/proc/self/mounts");
}

/* পথে ফাঁকা/ট্যাব/\\ থাকলে octal — getmntent_r আবার ফেরায় */
static size_t put_field(char *out, size_t at, size_t cap, const char *s)
{
    for (; *s; s++) {
        if (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\\') {
            if (at + 4 < cap) at += (size_t)snprintf(out + at, cap - at, "\\%03o", (unsigned char)*s);
        } else if (at + 1 < cap) {
            out[at++] = *s;
        }
    }
    if (at < cap) out[at] = '\0';
    return at;
}

static FILE *kernel_list(void)
{
    char *raw, *out, *line;
    size_t cap = 16384, at = 0;
    FILE *f;
    int i;
    if (!(raw = malloc(cap)) || !(out = malloc(cap))) { free(raw); return NULL; }
    if (rozos_mounts(raw, cap - 1) < 0) { free(raw); free(out); return NULL; }
    raw[cap - 1] = '\0';
    out[0] = '\0';
    for (line = raw; line && *line; ) {
        char dev[64] = "", dir[256] = "", fs[32] = "", full[80];
        char *nl = strchr(line, '\n');
        struct stat st;
        if (nl) *nl = '\0';
        if (sscanf(line, "%63s %255s %31s", dev, dir, fs) == 3) {
            snprintf(full, sizeof(full), "/dev/%s", dev);
            at = put_field(out, at, cap, dev[0] != '/' && stat(full, &st) == 0 ? full : dev);
            if (at + 1 < cap) out[at++] = ' ';
            at = put_field(out, at, cap, dir);
            if (at + 1 < cap) out[at++] = ' ';
            at = put_field(out, at, cap, fs);
            if (at + 12 < cap) at += (size_t)snprintf(out + at, cap - at, " rw 0 0\n");
        }
        line = nl ? nl + 1 : NULL;
    }
    free(raw);
    if (!(f = fmemopen(out, at ? at : 1, "r"))) { free(out); return NULL; }
    if (!at) fgetc(f);                                          /* ফাঁকা তালিকা: সাথে সাথে EOF */
    for (i = 0; i < MNT_MEM_MAX; i++)
        if (!mem[i].f) { mem[i].f = f; mem[i].buf = out; return f; }
    fclose(f);                                                  /* একসাথে বেশি খোলা */
    free(out);
    errno = EMFILE;
    return NULL;
}

FILE *setmntent(const char *path, const char *mode)
{
    if (!path) { errno = EINVAL; return NULL; }
    if (is_kernel_list(path)) {
        if (mode && (strchr(mode, 'w') || strchr(mode, 'a') || strchr(mode, '+'))) { errno = EACCES; return NULL; }
        return kernel_list();
    }
    return fopen(path, mode ? mode : "r");
}

int endmntent(FILE *f)
{
    int i;
    if (!f) return 1;
    for (i = 0; i < MNT_MEM_MAX; i++)
        if (mem[i].f == f) {
            fclose(f);
            free(mem[i].buf);
            mem[i].f = NULL;
            mem[i].buf = NULL;
            return 1;
        }
    fclose(f);
    return 1;                                                   /* glibc-র মতো সবসময় 1 */
}

/* একটা ঘর: ফাঁকা বাদ দিয়ে শুরু, octal খুলে লেখে (জায়গাতেই) */
static char *field(char **pp)
{
    char *p = *pp, *start, *w;
    while (*p == ' ' || *p == '\t') p++;
    if (!*p) { *pp = p; return NULL; }
    start = w = p;
    while (*p && *p != ' ' && *p != '\t') {
        if (p[0] == '\\' && p[1] >= '0' && p[1] <= '7' && p[2] >= '0' && p[2] <= '7' && p[3] >= '0' && p[3] <= '7') {
            *w++ = (char)(((p[1] - '0') << 6) | ((p[2] - '0') << 3) | (p[3] - '0'));
            p += 4;
        } else {
            *w++ = *p++;
        }
    }
    if (*p) p++;
    *w = '\0';
    *pp = p;
    return start;
}

struct mntent *getmntent_r(FILE *f, struct mntent *m, char *buf, int buflen)
{
    if (!f || !m || !buf || buflen < 2) { errno = EINVAL; return NULL; }
    while (fgets(buf, buflen, f)) {
        char *p = buf, *freq, *pass;
        size_t n = strlen(buf);
        if (n && buf[n - 1] == '\n') buf[--n] = '\0';
        else if (n == (size_t)buflen - 1) {                     /* খুব লম্বা লাইন: বাকিটা ফেলে দেওয়া */
            int c;
            while ((c = fgetc(f)) != EOF && c != '\n') {}
        }
        while (*p == ' ' || *p == '\t') p++;
        if (!*p || *p == '#') continue;
        if (!(m->mnt_fsname = field(&p)) || !(m->mnt_dir = field(&p))) continue;
        if (!(m->mnt_type = field(&p))) m->mnt_type = (char *)"";
        if (!(m->mnt_opts = field(&p))) m->mnt_opts = (char *)"";
        freq = field(&p);
        pass = field(&p);
        m->mnt_freq = freq ? atoi(freq) : 0;
        m->mnt_passno = pass ? atoi(pass) : 0;
        return m;
    }
    return NULL;
}

struct mntent *getmntent(FILE *f)
{
    static struct mntent m;
    static char buf[1024];
    return getmntent_r(f, &m, buf, (int)sizeof(buf));
}

int addmntent(FILE *f, const struct mntent *m)
{
    char line[1200];
    size_t at = 0;
    if (!f || !m) { errno = EINVAL; return 1; }
    at = put_field(line, at, sizeof(line), m->mnt_fsname ? m->mnt_fsname : "none");
    if (at + 1 < sizeof(line)) line[at++] = ' ';
    at = put_field(line, at, sizeof(line), m->mnt_dir ? m->mnt_dir : "none");
    if (at + 1 < sizeof(line)) line[at++] = ' ';
    at = put_field(line, at, sizeof(line), m->mnt_type ? m->mnt_type : "none");
    if (at + 1 < sizeof(line)) line[at++] = ' ';
    at = put_field(line, at, sizeof(line), m->mnt_opts && m->mnt_opts[0] ? m->mnt_opts : "defaults");
    if (at < sizeof(line)) line[at] = '\0';
    if (fseek(f, 0, SEEK_END) != 0 && errno != ESPIPE) return 1;
    return fprintf(f, "%s %d %d\n", line, m->mnt_freq, m->mnt_passno) < 0 ? 1 : 0;
}

char *hasmntopt(const struct mntent *m, const char *opt)
{
    size_t n;
    char *p;
    if (!m || !m->mnt_opts || !opt || !(n = strlen(opt))) return NULL;
    for (p = m->mnt_opts; p && *p; ) {
        if (!strncmp(p, opt, n) && (p[n] == '\0' || p[n] == ',' || p[n] == '=')) return p;
        p = strchr(p, ',');
        if (p) p++;
    }
    return NULL;
}

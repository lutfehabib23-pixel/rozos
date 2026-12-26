/* rozOS — ldd: একটা প্রোগ্রাম বা লাইব্রেরির কোন কোন shared library লাগে (ধাপ ৩৮ধ)
 *
 *   ldd PROGRAM...          প্রতিটার DT_NEEDED, আর তাদের নির্ভরতাও (একবার করে), কোথায় পাওয়া গেল
 *
 * ফাইলটা চালায় না — শুধু পড়ে (Linux-এর ldd প্রোগ্রাম চালিয়ে দেখে; এটা নিরাপদ)। খোঁজার নিয়ম
 * ld-rozos.so-র মতোই: DT_RPATH (RUNPATH না থাকলে), LD_LIBRARY_PATH, DT_RUNPATH, /lib, /usr/lib;
 * $ORIGIN = যে ফাইল চাইছে তার ফোল্ডার। ফেরত 1 = কোনোটা পাওয়া যায়নি বা ফাইল পড়া গেল না। */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <elf.h>

#define MAXN 256

struct file {
    char *data;
    size_t size;
    const Elf64_Ehdr *eh;
    const Elf64_Phdr *ph;
};

static char *seen[MAXN];
static int nseen;

static int load_file(const char *path, struct file *f)
{
    int fd = open(path, O_RDONLY);
    off_t sz;
    size_t got = 0;
    memset(f, 0, sizeof(*f));
    if (fd < 0) return -1;
    sz = lseek(fd, 0, SEEK_END);
    if (sz < (off_t)sizeof(Elf64_Ehdr) || lseek(fd, 0, SEEK_SET) < 0) { close(fd); return -2; }
    f->data = malloc((size_t)sz);
    if (!f->data) { close(fd); return -1; }
    while (got < (size_t)sz) {
        ssize_t r = read(fd, f->data + got, (size_t)sz - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    close(fd);
    f->size = got;
    f->eh = (const Elf64_Ehdr *)f->data;
    if (got < sizeof(Elf64_Ehdr) || memcmp(f->eh->e_ident, ELFMAG, SELFMAG) ||
        f->eh->e_ident[EI_CLASS] != ELFCLASS64 || f->eh->e_machine != EM_X86_64 ||
        f->eh->e_phoff + (size_t)f->eh->e_phnum * sizeof(Elf64_Phdr) > got) {
        free(f->data);
        f->data = NULL;
        return -2;
    }
    f->ph = (const Elf64_Phdr *)(f->data + f->eh->e_phoff);
    return 0;
}

/* মেমোরির ঠিকানা → ফাইলের ভেতরের অবস্থান (PT_LOAD দিয়ে) */
static const char *at_vaddr(const struct file *f, uint64_t va)
{
    int i;
    for (i = 0; i < f->eh->e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type == PT_LOAD && va >= p->p_vaddr && va < p->p_vaddr + p->p_filesz) {
            uint64_t off = p->p_offset + (va - p->p_vaddr);
            return off < f->size ? f->data + off : NULL;
        }
    }
    return NULL;
}

static const Elf64_Dyn *dyn_of(const struct file *f)
{
    int i;
    for (i = 0; i < f->eh->e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type == PT_DYNAMIC && p->p_offset + p->p_filesz <= f->size)
            return (const Elf64_Dyn *)(f->data + p->p_offset);
    }
    return NULL;
}

static const char *interp_of(const struct file *f)
{
    int i;
    for (i = 0; i < f->eh->e_phnum; i++) {
        const Elf64_Phdr *p = &f->ph[i];
        if (p->p_type == PT_INTERP && p->p_offset + p->p_filesz <= f->size && p->p_filesz)
            return f->data + p->p_offset;
    }
    return NULL;
}

/* ধাপ ৪০ভ: static-pie — PT_DYNAMIC আছে (নিজের relocation-এর জন্য) কিন্তু PT_INTERP নেই, DT_NEEDED নেই, আর
 * DT_FLAGS_1-এ DF_1_PIE (.so-তে এটা থাকে না) */
static int static_pie(const struct file *f, const Elf64_Dyn *d)
{
    int pie = 0, needed = 0;
    if (interp_of(f) || f->eh->e_type != ET_DYN) return 0;
    for (; d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_NEEDED) needed = 1;
        if (d->d_tag == 0x6ffffffb && (d->d_un.d_val & 0x08000000)) pie = 1;   /* DT_FLAGS_1, DF_1_PIE */
    }
    return pie && !needed;
}

/* dir-তালিকার প্রতিটায় name খোঁজা; $ORIGIN = origin ফাইলের ফোল্ডার */
static int try_list(const char *list, const char *name, const char *origin, char *out, size_t outsz)
{
    const char *p = list;
    while (p && *p) {
        const char *e = strchr(p, ':');
        char dir[512];
        size_t n = e ? (size_t)(e - p) : strlen(p);
        if (n < sizeof(dir)) {
            char *o;
            memcpy(dir, p, n);
            dir[n] = '\0';
            o = strstr(dir, "$ORIGIN");
            if (o) {
                char tmp[512], od[512];
                const char *sl = strrchr(origin, '/');
                if (sl) snprintf(od, sizeof(od), "%.*s", (int)(sl - origin), origin);
                else snprintf(od, sizeof(od), ".");
                *o = '\0';
                snprintf(tmp, sizeof(tmp), "%s%s%s", dir, od, o + 7);
                snprintf(dir, sizeof(dir), "%s", tmp);
            }
            snprintf(out, outsz, "%s/%s", n ? dir : ".", name);
            if (access(out, R_OK) == 0) return 1;
        }
        p = e ? e + 1 : NULL;
    }
    return 0;
}

static int find_lib(const char *name, const char *rpath, const char *runpath, const char *origin,
                    char *out, size_t outsz)
{
    const char *env = getenv("LD_LIBRARY_PATH");
    if (strchr(name, '/')) {
        snprintf(out, outsz, "%s", name);
        return access(out, R_OK) == 0;
    }
    if (rpath && !runpath && try_list(rpath, name, origin, out, outsz)) return 1;
    if (env && try_list(env, name, origin, out, outsz)) return 1;
    if (runpath && try_list(runpath, name, origin, out, outsz)) return 1;
    return try_list("/lib:/usr/lib", name, origin, out, outsz);
}

static int was_seen(const char *name)
{
    int i;
    for (i = 0; i < nseen; i++) if (!strcmp(seen[i], name)) return 1;
    if (nseen < MAXN) seen[nseen++] = strdup(name);
    return 0;
}

/* path-এর DT_NEEDED গুলো দেখানো, তারপর তাদেরটা (প্রস্থ-প্রথম, যেমন ld-rozos.so লোড করে) */
static int list_needed(const char *path, int *missing)
{
    char *queue[MAXN];
    int qn = 0, qi;
    queue[qn++] = strdup(path);
    for (qi = 0; qi < qn; qi++) {
        struct file f;
        const Elf64_Dyn *d;
        const char *strtab = NULL, *rpath = NULL, *runpath = NULL;
        uint64_t rp = 0, rnp = 0;
        int has_rp = 0, has_rnp = 0;
        if (load_file(queue[qi], &f) < 0) continue;
        d = dyn_of(&f);
        for (; d && d->d_tag != DT_NULL; d++) {
            if (d->d_tag == DT_STRTAB) strtab = at_vaddr(&f, d->d_un.d_ptr);
            else if (d->d_tag == DT_RPATH) { rp = d->d_un.d_val; has_rp = 1; }
            else if (d->d_tag == DT_RUNPATH) { rnp = d->d_un.d_val; has_rnp = 1; }
        }
        if (strtab) {
            if (has_rp) rpath = strtab + rp;
            if (has_rnp) runpath = strtab + rnp;
        }
        for (d = dyn_of(&f); d && strtab && d->d_tag != DT_NULL; d++) {
            char found[1024];
            const char *name;
            if (d->d_tag != DT_NEEDED) continue;
            name = strtab + d->d_un.d_val;
            if (was_seen(name)) continue;
            if (find_lib(name, rpath, runpath, queue[qi], found, sizeof(found))) {
                printf("\t%s => %s\n", name, found);
                if (qn < MAXN) queue[qn++] = strdup(found);
            } else {
                printf("\t%s => not found\n", name);
                (*missing)++;
            }
        }
        free(f.data);
    }
    for (qi = 0; qi < qn; qi++) free(queue[qi]);
    return 0;
}

int main(int argc, char **argv)
{
    int i, rc = 0;
    if (argc < 2 || !strcmp(argv[1], "--help") || !strcmp(argv[1], "-h")) {
        printf("usage: ldd PROGRAM-or-LIBRARY...\n"
               "Shows the shared libraries (.so) a dynamically linked program or library needs\n"
               "and where /lib/ld-rozos.so will find them (LD_LIBRARY_PATH, /lib, /usr/lib).\n"
               "The file is only read, not run. See: help ld-rozos\n");
        return argc < 2;
    }
    for (i = 1; i < argc; i++) {
        struct file f;
        char interp[256];
        int r = load_file(argv[i], &f), missing = 0;
        if (argc > 2) printf("%s:\n", argv[i]);
        if (r == -1) { fprintf(stderr, "ldd: %s: cannot open\n", argv[i]); rc = 1; continue; }
        if (r == -2) { printf("\tnot an x86-64 ELF file\n"); rc = 1; continue; }
        snprintf(interp, sizeof(interp), "%s", interp_of(&f) ? interp_of(&f) : "");
        if (!dyn_of(&f)) {
            printf("\tnot a dynamic executable (statically linked - needs no libraries)\n");
            free(f.data);
            continue;
        }
        if (static_pie(&f, dyn_of(&f))) {           /* ধাপ ৪০ভ */
            printf("\tnot a dynamic executable (static-pie: statically linked, loaded at a random address - needs no libraries)\n");
            free(f.data);
            continue;
        }
        free(f.data);
        nseen = 0;
        list_needed(argv[i], &missing);
        if (interp[0]) printf("\t%s (dynamic linker)\n", interp);
        if (missing) rc = 1;
    }
    return rc;
}

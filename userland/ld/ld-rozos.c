/* rozOS — ld-rozos.so: নিজের dynamic linker (ধাপ ৩৮ধ)
 *
 * কার্নেল dynamic প্রোগ্রামের (PT_INTERP = /lib/ld-rozos.so) সাথে এটাকেও লোড করে, প্রথমে এটা চলে:
 *   ১. নিজেকে relocate (শুধু R_X86_64_RELATIVE — তার আগে কোনো pointer-ওয়ালা global ছোঁয়া নয়)
 *   ২. প্রোগ্রামের DT_NEEDED (আর LD_PRELOAD) একে একে খুঁজে লোড — প্রস্থ-প্রথম (BFS):
 *      খোঁজার ক্রম: DT_RPATH (RUNPATH না থাকলে), LD_LIBRARY_PATH, DT_RUNPATH, /lib, /usr/lib;
 *      $ORIGIN = যে বস্তু চাইছে তার ফোল্ডার। একই লাইব্রেরি (soname বা একই ফাইল) একবারই।
 *   ৩. TLS (__thread) — শুরুতে লোড হওয়া সব মডিউল TCB-র নিচে (variant II), নকশা libc-কে দেওয়া
 *   ৪. relocation — সব একবারে (lazy নয়): RELATIVE, 64, GLOB_DAT, JUMP_SLOT, COPY, PC32, 32, 32S,
 *      DTPMOD64, DTPOFF64, TPOFF64, IRELATIVE। লাইব্রেরি আগে (উল্টো ক্রমে), প্রোগ্রাম শেষে (COPY)
 *   ৫. সেগমেন্টের permission (R/W/X) আর RELRO শুধু-পড়া; r_debug/link_map (debugger-এর জন্য)
 *   ৬. libc-র __roz_dl ভরে দেওয়া (dlopen… আর constructor চালানোর ফাংশন) → প্রোগ্রামের entry
 *
 * constructor: libc-র __libc_start TLS তৈরির পরে run_init ডাকে (লাইব্রেরি নির্ভরতার ক্রমে, তারপর
 * প্রোগ্রাম); libc না থাকলে (-nostdlib) এখানেই। destructor: _dl_fini (উল্টো ক্রমে)।
 * dlclose musl-এর মতো: গোনা কমে, লাইব্রেরি মেমোরিতে থেকে যায় (destructor-এর ঠিকানা ভাঙে না)।
 * RAM ভাগ এখনো নয়: প্রতিটা প্রসেস লাইব্রেরি নিজের মেমোরিতে পড়ে নেয় (ডিস্ক বাঁচে, RAM নয়)।
 *
 * libc ছাড়া লেখা (নিজের syscall, string, ছোট মেমোরি-বরাদ্দ) — libc.so নিজেই এর লোড করা লাইব্রেরি। */

#include <stddef.h>
#include <stdint.h>
#include <elf.h>
#include <link.h>
#include "rozdl.h"

#define EXPORT __attribute__((visibility("default")))
#define PAGE 4096UL
#define PG_DOWN(x) ((x) & ~(PAGE - 1))
#define PG_UP(x) (((x) + PAGE - 1) & ~(PAGE - 1))

#define MAX_SCOPE 512
#define MAX_PATH 512

/* ---------- syscall ---------- */

static long sys6(long n, long a, long b, long c, long d, long e, long f)
{
    long r;
    register long r10 __asm__("r10") = d;
    register long r8 __asm__("r8") = e;
    register long r9 __asm__("r9") = f;
    __asm__ __volatile__("syscall" : "=a"(r) : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                         : "rcx", "r11", "memory");
    return r;
}
#define sys_read(fd, b, n)      sys6(0, fd, (long)(b), n, 0, 0, 0)
#define sys_write(fd, b, n)     sys6(1, fd, (long)(b), n, 0, 0, 0)
#define sys_open(p, f)          sys6(2, (long)(p), f, 0, 0, 0, 0)
#define sys_close(fd)           sys6(3, fd, 0, 0, 0, 0, 0)
#define sys_fstat(fd, st)       sys6(5, fd, (long)(st), 0, 0, 0, 0)
#define sys_lseek(fd, o, w)     sys6(8, fd, o, w, 0, 0, 0)
#define sys_mmap(a, l, p, f)    sys6(9, (long)(a), l, p, f, -1, 0)
#define sys_mprotect(a, l, p)   sys6(10, (long)(a), l, p, 0, 0, 0)
#define sys_munmap(a, l)        sys6(11, (long)(a), l, 0, 0, 0, 0)
#define sys_yield()             sys6(24, 0, 0, 0, 0, 0, 0)
#define sys_getcwd(b, n)        sys6(79, (long)(b), n, 0, 0, 0, 0)
#define sys_exit(c)             sys6(231, c, 0, 0, 0, 0, 0)
#define PROT_R 1
#define PROT_W 2
#define PROT_X 4
#define MAP_PRIV_ANON 0x22
#define MAP_PRIV_FIXED 0x12               /* ধাপ ৩৮প: MAP_PRIVATE | MAP_FIXED (ফাইলের) */
#define sys_mmap_file(a, l, p, f, fd, o) sys6(9, (long)(a), l, p, f, fd, (long)(o))

/* ---------- string আর মেমোরি (gcc struct কপির জন্য memcpy/memset ডাকতে পারে — লুকানো) ---------- */

void *memcpy(void *d, const void *s, size_t n)
{
    unsigned char *a = d;
    const unsigned char *b = s;
    while (n--) *a++ = *b++;
    return d;
}

void *memset(void *d, int c, size_t n)
{
    unsigned char *a = d;
    while (n--) *a++ = (unsigned char)c;
    return d;
}

static size_t slen(const char *s)
{
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int scmp(const char *a, const char *b)
{
    while (*a && *a == *b) a++, b++;
    return (unsigned char)*a - (unsigned char)*b;
}

static int sncmp(const char *a, const char *b, size_t n)
{
    while (n && *a && *a == *b) a++, b++, n--;
    return n ? (unsigned char)*a - (unsigned char)*b : 0;
}

static const char *base_name(const char *p)
{
    const char *b = p;
    for (; *p; p++) if (*p == '/') b = p + 1;
    return b;
}

/* ছোট বরাদ্দকারী: ৬৪ KiB-র mmap টুকরো থেকে কেটে নেওয়া (ফেরত হয় না — লাইব্রেরি থেকেই যায়) */
static char *heap_cur, *heap_end;

static void *alloc(size_t n)
{
    void *p;
    n = (n + 15) & ~15UL;
    if (!heap_cur || (size_t)(heap_end - heap_cur) < n) {
        size_t sz = n > 65536 ? PG_UP(n) : 65536;
        long m = sys_mmap(0, sz, PROT_R | PROT_W, MAP_PRIV_ANON);
        if (m < 0 && m > -4096) return NULL;
        heap_cur = (char *)m;
        heap_end = heap_cur + sz;
    }
    p = heap_cur;
    heap_cur += n;
    return p;                         /* mmap-এর জায়গা শূন্য দিয়ে শুরু */
}

static char *sdup(const char *s)
{
    size_t n = slen(s) + 1;
    char *d = alloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

/* ---------- লেখা (stderr) ---------- */

static void out(const char *s) { sys_write(2, s, slen(s)); }

static void out_hex(unsigned long v)
{
    char b[19];
    int i = 18;
    b[18] = 0;
    do { b[--i] = "0123456789abcdef"[v & 15]; v >>= 4; } while (v && i > 2);
    b[--i] = 'x';
    b[--i] = '0';
    out(b + i);
}

static void out_dec(unsigned long v)
{
    char b[24];
    int i = 23;
    b[23] = 0;
    do { b[--i] = (char)('0' + v % 10); v /= 10; } while (v);
    out(b + i);
}

/* ---------- লোড করা বস্তু ---------- */

struct obj {
    struct link_map lm;               /* প্রথমে: debugger link_map হিসেবে পড়ে */
    char *path;                       /* পুরো পথ (প্রোগ্রামে AT_EXECFN) */
    const char *soname;
    uintptr_t bias;                   /* ফাইলের ঠিকানা + bias = মেমোরি */
    uintptr_t map_start, map_len;     /* লাইব্রেরি: আমাদের mmap; প্রোগ্রাম/আমরা: PT_LOAD-এর সীমা */
    const Elf64_Phdr *phdr;
    int phnum;
    Elf64_Dyn *dyn;
    const Elf64_Sym *symtab;
    const char *strtab;
    const uint32_t *hash, *gnu_hash;
    const Elf64_Rela *rela, *jmprel;
    size_t relasz, pltrelsz;
    const uint64_t *relr;
    size_t relrsz;
    void (*init)(void), (*fini)(void);
    void (**init_array)(void), (**fini_array)(void), (**preinit_array)(void);
    size_t init_n, fini_n, preinit_n;
    const char *rpath, *runpath;
    int bind_symbolic, textrel;
    unsigned long dev, ino;
    struct obj **deps;                /* DT_NEEDED-এর বস্তুগুলো */
    int ndeps;
    struct obj **group;               /* dlopen-এ: নিজে + সব নির্ভরতা (নিজস্ব খোঁজার জায়গা) */
    int ngroup;
    int is_main, is_rtld, in_global, relocated, protected_, inited, finied, visit, refs;
    /* TLS */
    const void *tls_image;
    size_t tls_filesz, tls_memsz, tls_align, tls_off;
    int tls_modid;
    uintptr_t relro_start, relro_end;
    struct obj *next;                 /* লোডের ক্রম */
};

static struct obj *objs_head, *objs_tail;
static struct obj *main_obj, *rtld_obj, *libc_obj;
static struct obj *scope[MAX_SCOPE];  /* সাধারণ খোঁজার ক্রম: প্রোগ্রাম, LD_PRELOAD, তারপর BFS */
static int nscope;
static struct obj **init_order;       /* constructor যে ক্রমে চলেছে (destructor উল্টো) */
static int ninit, init_cap;
static int g_argc;
static char **g_argv, **g_envp;
static const char *lib_path_env, *preload_env, *prog_name;
static int debug_on;
static int in_startup = 1;
static char err_buf[600];
static int err_set;
static volatile int dl_lock_word;
static unsigned long adds = 1, subs;
static struct obj rtld_storage, main_storage;
static struct __roz_dl tinfo;         /* TLS-এর হিসাব — শেষে libc-র __roz_dl-এ কপি হয় */

EXPORT struct r_debug _r_debug;
EXPORT void _dl_debug_state(void);
__attribute__((noinline)) EXPORT void _dl_debug_state(void) { __asm__ __volatile__("" ::: "memory"); }

void _dl_fini(void);

/* ভুলের বার্তা: শুরুতে হলে লিখে শেষ (127); dlopen-এ হলে dlerror-এর জন্য রাখা */
static void err_add(const char *s)
{
    size_t n = slen(err_buf), m = slen(s);
    if (n + m >= sizeof(err_buf)) m = sizeof(err_buf) - 1 - n;
    memcpy(err_buf + n, s, m);
    err_buf[n + m] = 0;
}

/* err_buf-এ নতুন বার্তা শুরু (dlerror-এর জন্য); শেষ অংশ err_add দিয়ে, তারপর fail() */
static void error3(const char *a, const char *b, const char *c)
{
    err_buf[0] = 0;
    err_add(a);
    if (b) err_add(b);
    if (c) err_add(c);
    err_set = 1;
}

/* শুরুতে ভুল হলে প্রোগ্রাম চলতে পারে না: বলে দিয়ে শেষ (127); dlopen-এ শুধু ফেরত */
static void fail(void)
{
    if (in_startup) {
        out("ld-rozos.so: ");
        out(prog_name ? prog_name : "program");
        out(": ");
        out(err_buf);
        out("\n");
        sys_exit(127);
    }
}

static const char *obj_name(const struct obj *o)
{
    if (!o) return "?";
    if (o->is_main) return prog_name ? prog_name : "program";
    return o->path ? o->path : "?";
}

static void lock(void)
{
    while (__sync_lock_test_and_set(&dl_lock_word, 1)) sys_yield();
}

static void unlock(void)
{
    __sync_lock_release(&dl_lock_word);
}

/* ---------- .dynamic পড়া ---------- */

static void decode_dyn(struct obj *o)
{
    Elf64_Dyn *d;
    size_t soname = 0, rpath = 0, runpath = 0, i;
    int has_rpath = 0, has_runpath = 0, has_soname = 0;
    uintptr_t b = o->bias;
    if (!o->dyn) return;
    for (d = o->dyn; d->d_tag != DT_NULL; d++) {
        uintptr_t v = d->d_un.d_val;
        switch (d->d_tag) {
        case DT_STRTAB: o->strtab = (const char *)(b + v); break;
        case DT_SYMTAB: o->symtab = (const Elf64_Sym *)(b + v); break;
        case DT_HASH: o->hash = (const uint32_t *)(b + v); break;
        case DT_GNU_HASH: o->gnu_hash = (const uint32_t *)(b + v); break;
        case DT_RELA: o->rela = (const Elf64_Rela *)(b + v); break;
        case DT_RELASZ: o->relasz = v; break;
        case DT_JMPREL: o->jmprel = (const Elf64_Rela *)(b + v); break;
        case DT_PLTRELSZ: o->pltrelsz = v; break;
        case DT_RELR: o->relr = (const uint64_t *)(b + v); break;
        case DT_RELRSZ: o->relrsz = v; break;
        case DT_INIT: o->init = (void (*)(void))(b + v); break;
        case DT_FINI: o->fini = (void (*)(void))(b + v); break;
        case DT_INIT_ARRAY: o->init_array = (void (**)(void))(b + v); break;
        case DT_FINI_ARRAY: o->fini_array = (void (**)(void))(b + v); break;
        case DT_PREINIT_ARRAY: o->preinit_array = (void (**)(void))(b + v); break;
        case DT_INIT_ARRAYSZ: o->init_n = v / 8; break;
        case DT_FINI_ARRAYSZ: o->fini_n = v / 8; break;
        case DT_PREINIT_ARRAYSZ: o->preinit_n = v / 8; break;
        case DT_SONAME: soname = v; has_soname = 1; break;
        case DT_RPATH: rpath = v; has_rpath = 1; break;
        case DT_RUNPATH: runpath = v; has_runpath = 1; break;
        case DT_SYMBOLIC: o->bind_symbolic = 1; break;
        case DT_TEXTREL: o->textrel = 1; break;
        case DT_FLAGS:
            if (v & DF_SYMBOLIC) o->bind_symbolic = 1;
            if (v & DF_TEXTREL) o->textrel = 1;
            break;
        default: break;
        }
    }
    if (o->strtab) {
        if (has_soname) o->soname = o->strtab + soname;
        if (has_runpath) o->runpath = o->strtab + runpath;
        else if (has_rpath) o->rpath = o->strtab + rpath;
    }
    /* DT_NEEDED গোনা (deps-এর জায়গা) */
    for (i = 0, d = o->dyn; d->d_tag != DT_NULL; d++) if (d->d_tag == DT_NEEDED) i++;
    o->deps = i ? alloc(i * sizeof(struct obj *)) : NULL;
}

/* phdr থেকে TLS, RELRO, .dynamic */
static void scan_phdr(struct obj *o)
{
    int i;
    for (i = 0; i < o->phnum; i++) {
        const Elf64_Phdr *p = &o->phdr[i];
        if (p->p_type == PT_DYNAMIC) o->dyn = (Elf64_Dyn *)(o->bias + p->p_vaddr);
        else if (p->p_type == PT_TLS && p->p_memsz) {
            o->tls_image = (const void *)(o->bias + p->p_vaddr);
            o->tls_filesz = p->p_filesz;
            o->tls_memsz = p->p_memsz;
            o->tls_align = p->p_align ? p->p_align : 1;
        } else if (p->p_type == PT_GNU_RELRO) {
            o->relro_start = PG_DOWN(o->bias + p->p_vaddr);
            o->relro_end = PG_DOWN(o->bias + p->p_vaddr + p->p_memsz);
        }
    }
}

static void link_obj(struct obj *o)
{
    if (objs_tail) {
        objs_tail->next = o;
        objs_tail->lm.l_next = &o->lm;
        o->lm.l_prev = &objs_tail->lm;
    } else {
        objs_head = o;
    }
    objs_tail = o;
    o->lm.l_addr = o->bias;
    o->lm.l_name = o->is_main ? (char *)"" : o->path;
    o->lm.l_ld = o->dyn;
}

/* ---------- symbol খোঁজা ---------- */

static uint32_t sysv_hash(const char *s)
{
    uint32_t h = 0, g;
    while (*s) {
        h = (h << 4) + (unsigned char)*s++;
        g = h & 0xf0000000;
        if (g) h ^= g >> 24;
        h &= ~g;
    }
    return h;
}

static uint32_t gnu_hash(const char *s)
{
    uint32_t h = 5381;
    while (*s) h = h * 33 + (unsigned char)*s++;
    return h;
}

/* এই symbol কি "সংজ্ঞা" হিসেবে চলে? want_plt = JUMP_SLOT-এর খোঁজ (প্রোগ্রামের PLT-চিহ্ন চলবে না) */
static int sym_ok(const Elf64_Sym *s, int want_plt)
{
    int t = ELF64_ST_TYPE(s->st_info), bnd = ELF64_ST_BIND(s->st_info);
    if (bnd != STB_GLOBAL && bnd != STB_WEAK && bnd != STB_GNU_UNIQUE) return 0;
    if (t != STT_NOTYPE && t != STT_OBJECT && t != STT_FUNC && t != STT_COMMON && t != STT_TLS &&
        t != STT_GNU_IFUNC) return 0;
    if (s->st_shndx == SHN_UNDEF) {
        /* non-PIE প্রোগ্রামের ফাংশনের ঠিকানা-চিহ্ন (PLT): ফাংশন-pointer সবখানে এক হয় */
        return !want_plt && s->st_value && t == STT_FUNC;
    }
    return 1;
}

static const Elf64_Sym *find_in(const struct obj *o, const char *name, uint32_t hs, uint32_t hg, int want_plt)
{
    if (!o->symtab || !o->strtab) return NULL;
    if (o->gnu_hash) {
        const uint32_t *g = o->gnu_hash;
        uint32_t nb = g[0], symoff = g[1], bsize = g[2], bshift = g[3], i, h2;
        const uint64_t *bloom = (const uint64_t *)(g + 4);
        const uint32_t *buckets = (const uint32_t *)(bloom + bsize), *chain = buckets + nb;
        uint64_t w;
        if (!nb || !bsize) return NULL;
        w = bloom[(hg / 64) % bsize];
        if (!((w >> (hg % 64)) & (w >> ((hg >> bshift) % 64)) & 1)) return NULL;
        i = buckets[hg % nb];
        if (i < symoff) return NULL;
        for (;; i++) {
            h2 = chain[i - symoff];
            if ((hg | 1) == (h2 | 1)) {
                const Elf64_Sym *s = &o->symtab[i];
                if (!scmp(name, o->strtab + s->st_name) && sym_ok(s, want_plt)) return s;
            }
            if (h2 & 1) break;
        }
        return NULL;
    }
    if (o->hash) {
        uint32_t nb = o->hash[0], i;
        const uint32_t *bucket = o->hash + 2, *chain = bucket + nb;
        if (!nb) return NULL;
        for (i = bucket[hs % nb]; i; i = chain[i]) {
            const Elf64_Sym *s = &o->symtab[i];
            if (!scmp(name, o->strtab + s->st_name) && sym_ok(s, want_plt)) return s;
        }
    }
    return NULL;
}

/* সাধারণ খোঁজা: global scope (skip পর্যন্ত বাদ — COPY আর RTLD_NEXT), তারপর req-এর নিজস্ব দল */
static const Elf64_Sym *lookup(const char *name, const struct obj *req, const struct obj *skip_to,
                               int skip_self, int want_plt, struct obj **def)
{
    uint32_t hs = sysv_hash(name), hg = gnu_hash(name);
    const Elf64_Sym *s;
    int i, skipping = skip_to != NULL;
    if (req && req->bind_symbolic && !skip_self) {
        s = find_in(req, name, hs, hg, want_plt);
        if (s) { *def = (struct obj *)req; return s; }
    }
    for (i = 0; i < nscope; i++) {
        struct obj *o = scope[i];
        if (skipping) {
            if (o == skip_to) skipping = 0;
            continue;
        }
        if (skip_self && o == req) continue;
        s = find_in(o, name, hs, hg, want_plt);
        if (s) { *def = o; return s; }
    }
    if (req && req->group) {
        for (i = 0; i < req->ngroup; i++) {
            struct obj *o = req->group[i];
            if (skip_self && o == req) continue;
            s = find_in(o, name, hs, hg, want_plt);
            if (s) { *def = o; return s; }
        }
    }
    return NULL;
}

/* ---------- লাইব্রেরি খোঁজা আর লোড ---------- */

static int read_full(long fd, void *buf, size_t n, unsigned long off)
{
    char *p = buf;
    if (sys_lseek(fd, (long)off, 0) < 0) return -1;
    while (n) {
        long r = sys_read(fd, p, n);
        if (r <= 0) return -1;
        p += r;
        n -= (size_t)r;
    }
    return 0;
}

/* dir (len বাইট) + "/" + name → buf; $ORIGIN = origin-এর ফোল্ডার */
static int make_path(char *buf, const char *dir, size_t len, const char *name, const struct obj *origin)
{
    size_t o = 0, i = 0, n;
    while (i < len) {
        if (dir[i] == '$' && (!sncmp(dir + i, "$ORIGIN", 7) || !sncmp(dir + i, "${ORIGIN}", 9))) {
            const char *op = origin && origin->path ? origin->path : "";
            const char *bn = base_name(op);
            size_t ol = (size_t)(bn - op);
            if (ol > 1) ol--;                     /* শেষের '/' বাদ (রুট "/" থাকে) */
            if (ol == 0) { op = "."; ol = 1; }
            if (o + ol >= MAX_PATH) return -1;
            memcpy(buf + o, op, ol);
            o += ol;
            i += dir[i + 1] == '{' ? 9 : 7;
            continue;
        }
        if (o + 1 >= MAX_PATH) return -1;
        buf[o++] = dir[i++];
    }
    if (o == 0) buf[o++] = '.';
    n = slen(name);
    if (o + 1 + n + 1 > MAX_PATH) return -1;
    buf[o++] = '/';
    memcpy(buf + o, name, n + 1);
    return 0;
}

/* ':' (বা ';' ' ') দিয়ে ভাগ করা তালিকার প্রতিটা ফোল্ডারে খোঁজা */
static long try_dirs(const char *list, const char *name, const struct obj *origin, char *found)
{
    const char *p = list;
    while (p && *p) {
        const char *e = p;
        long fd;
        while (*e && *e != ':' && *e != ';') e++;
        if (make_path(found, p, (size_t)(e - p), name, origin) == 0) {
            fd = sys_open(found, 0);
            if (fd >= 0) return fd;
            if (debug_on) { out("ld-rozos.so:   tried "); out(found); out("\n"); }
        }
        p = *e ? e + 1 : e;
    }
    return -1;
}

static struct obj *find_loaded(const char *name)
{
    struct obj *o;
    for (o = objs_head; o; o = o->next) {
        if (o->is_main) continue;
        if ((o->soname && !scmp(o->soname, name)) || (o->path && !scmp(o->path, name))) return o;
    }
    return NULL;
}

static int needs_textrel(struct obj *o);
static int seg_prot(const Elf64_Phdr *p);

/* ধাপ ৩৮প: লাইব্রেরির শুধু-পড়ার অংশ (কোড, ধ্রুবক) ফাইলেরই ভাগ করা পাতায় বসানো — kernel একই ফাইলের
 * পাতা সব প্রসেসকে একই ফ্রেম দেয় (kernel/mm/fcache.c), তাই ১০টা অ্যাপে libc.so-র কোড RAM-এ একবারই।
 * আগে পড়ে নেওয়া কপির ওপর MAP_FIXED — কোনো পাতা না হলে (পুরোনো kernel, অন্য সেগমেন্টের সাথে ভাগের পাতা,
 * relocation সেখানে লিখবে) সেই কপিটাই থাকে, ফল একই। */
static int ro_page_ok(const struct obj *o, const Elf64_Phdr *ph, int n, const Elf64_Phdr *p, uintptr_t va)
{
    uintptr_t vaddr = o->bias + p->p_vaddr, file_end = vaddr + p->p_filesz;
    int j;
    if (va + PAGE > file_end && !(p->p_memsz == p->p_filesz && va < file_end)) return 0;
    for (j = 0; j < n; j++) {
        uintptr_t s, e;
        if (&ph[j] == p || ph[j].p_type != PT_LOAD || !ph[j].p_memsz) continue;
        s = PG_DOWN(o->bias + ph[j].p_vaddr);
        e = PG_UP(o->bias + ph[j].p_vaddr + ph[j].p_memsz);
        if (va >= s && va < e) return 0;
    }
    return 1;
}

static void share_ro(struct obj *o, const Elf64_Phdr *ph, int n, long fd)
{
    int i;
    if (o->relr || needs_textrel(o)) return;      /* relocation শুধু-পড়ার পাতায় লিখবে */
    for (i = 0; i < n; i++) {
        const Elf64_Phdr *p = &ph[i];
        uintptr_t vaddr, va, end;
        if (p->p_type != PT_LOAD || (p->p_flags & PF_W) || !p->p_filesz) continue;
        vaddr = o->bias + p->p_vaddr;
        if ((p->p_offset ^ vaddr) & (PAGE - 1) || p->p_offset < (vaddr & (PAGE - 1))) continue;
        end = PG_UP(vaddr + p->p_memsz);
        for (va = PG_DOWN(vaddr); va < end; va += PAGE) {
            uintptr_t len = 0;
            while (va + len < end && ro_page_ok(o, ph, n, p, va + len)) len += PAGE;
            if (len) {
                sys_mmap_file(va, len, seg_prot(p), MAP_PRIV_FIXED, fd, p->p_offset - (vaddr - va));
                va += len - PAGE;
            }
        }
    }
}

static struct obj *map_object(long fd, const char *path)
{
    Elf64_Ehdr eh;
    Elf64_Phdr *ph;
    struct obj *o;
    unsigned long st[18];
    uintptr_t minv = ~0UL, maxv = 0, base;
    long m;
    int i;

    if (read_full(fd, &eh, sizeof(eh), 0) < 0 || eh.e_ident[0] != 0x7f || eh.e_ident[1] != 'E' ||
        eh.e_ident[2] != 'L' || eh.e_ident[3] != 'F') {
        error3(path, ": not an ELF file", NULL);
        fail();
        return NULL;
    }
    if (eh.e_ident[EI_CLASS] != ELFCLASS64 || eh.e_ident[EI_DATA] != ELFDATA2LSB ||
        eh.e_machine != EM_X86_64) {
        error3(path, ": not a 64-bit x86-64 ELF file", NULL);
        fail();
        return NULL;
    }
    if (eh.e_type != ET_DYN) {
        error3(path, ": not a shared library (ET_DYN) - was it built with -shared?", NULL);
        fail();
        return NULL;
    }
    if (eh.e_phentsize != sizeof(Elf64_Phdr) || eh.e_phnum == 0 || eh.e_phnum > 64) {
        error3(path, ": bad program headers", NULL);
        fail();
        return NULL;
    }
    ph = alloc(eh.e_phnum * sizeof(Elf64_Phdr));
    o = alloc(sizeof(*o));
    if (!ph || !o) {
        error3(path, ": out of memory", NULL);
        fail();
        return NULL;
    }
    if (read_full(fd, ph, eh.e_phnum * sizeof(Elf64_Phdr), eh.e_phoff) < 0) {
        error3(path, ": cannot read program headers", NULL);
        fail();
        return NULL;
    }
    for (i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD || !ph[i].p_memsz) continue;
        if (ph[i].p_filesz > ph[i].p_memsz) {
            error3(path, ": bad segment", NULL);
            return NULL;
        }
        if (PG_DOWN(ph[i].p_vaddr) < minv) minv = PG_DOWN(ph[i].p_vaddr);
        if (PG_UP(ph[i].p_vaddr + ph[i].p_memsz) > maxv) maxv = PG_UP(ph[i].p_vaddr + ph[i].p_memsz);
    }
    if (maxv <= minv) {
        error3(path, ": no loadable segments", NULL);
        fail();
        return NULL;
    }
    /* পুরো জায়গা একবারে (পরপর, শূন্য), তারপর প্রতিটা সেগমেন্ট ফাইল থেকে পড়ে নেওয়া */
    m = sys_mmap(0, maxv - minv, PROT_R | PROT_W, MAP_PRIV_ANON);
    if (m < 0 && m > -4096) {
        error3(path, ": out of memory (mmap)", NULL);
        fail();
        return NULL;
    }
    base = (uintptr_t)m;
    o->bias = base - minv;
    o->map_start = base;
    o->map_len = maxv - minv;
    for (i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type != PT_LOAD || !ph[i].p_filesz) continue;
        if (read_full(fd, (void *)(o->bias + ph[i].p_vaddr), ph[i].p_filesz, ph[i].p_offset) < 0) {
            sys_munmap(base, maxv - minv);
            error3(path, ": cannot read (file too short?)", NULL);
            fail();
            return NULL;
        }
    }
    /* phdr মেমোরিতে থাকলে সেটা (dl_iterate_phdr), নইলে আমাদের কপি */
    o->phdr = ph;
    for (i = 0; i < eh.e_phnum; i++) {
        if (ph[i].p_type == PT_PHDR) o->phdr = (const Elf64_Phdr *)(o->bias + ph[i].p_vaddr);
    }
    o->phnum = eh.e_phnum;
    o->path = sdup(path);
    if (sys_fstat(fd, st) == 0) {
        o->dev = st[0];
        o->ino = st[1];
    }
    scan_phdr(o);
    if (!o->dyn) {
        sys_munmap(base, maxv - minv);
        error3(path, ": no dynamic section", NULL);
        fail();
        return NULL;
    }
    decode_dyn(o);
    if (!o->symtab || !o->strtab || (!o->hash && !o->gnu_hash)) {
        sys_munmap(base, maxv - minv);
        error3(path, ": no symbol table or hash table", NULL);
        fail();
        return NULL;
    }
    share_ro(o, ph, eh.e_phnum, fd);              /* ধাপ ৩৮প */
    return o;
}

/* name-এর লাইব্রেরি (req চাইছে): আগে লোড করা থাকলে সেটা, নইলে খুঁজে লোড; ব্যর্থ হলে NULL */
static struct obj *load_lib(const char *name, struct obj *req)
{
    char path[MAX_PATH];
    unsigned long st[18];
    struct obj *o;
    long fd = -1;

    o = find_loaded(name);
    if (o) return o;
    if (base_name(name) != name) {
        /* '/' আছে: সরাসরি পথ (আপেক্ষিক হলে বর্তমান ফোল্ডার থেকে) */
        if (slen(name) >= MAX_PATH) { error3(name, ": path too long", NULL); return NULL; }
        memcpy(path, name, slen(name) + 1);
        fd = sys_open(path, 0);
    } else {
        if (req && req->rpath) fd = try_dirs(req->rpath, name, req, path);
        if (fd < 0 && lib_path_env) fd = try_dirs(lib_path_env, name, req, path);
        if (fd < 0 && req && req->runpath) fd = try_dirs(req->runpath, name, req, path);
        if (fd < 0) fd = try_dirs("/lib:/usr/lib", name, req, path);
    }
    if (fd < 0) {
        error3("library ", name, base_name(name) != name ? ": not found" :
               ": not found (looked in LD_LIBRARY_PATH, /lib and /usr/lib)");
        err_add(" - needed by ");
        err_add(obj_name(req));
        fail();
        return NULL;
    }
    /* একই ফাইল অন্য নামে আগেই লোড করা? */
    if (sys_fstat(fd, st) == 0) {
        for (o = objs_head; o; o = o->next) {
            if (!o->is_main && o->ino && o->dev == st[0] && o->ino == st[1]) {
                sys_close(fd);
                return o;
            }
        }
    }
    o = map_object(fd, path);
    sys_close(fd);
    if (!o) return NULL;
    link_obj(o);
    adds++;
    if (debug_on) {
        out("ld-rozos.so: loaded ");
        out(o->path);
        out(" at ");
        out_hex(o->map_start);
        out("\n");
    }
    return o;
}

/* o-র সব DT_NEEDED লোড করে deps-এ রাখা */
static int load_deps(struct obj *o)
{
    Elf64_Dyn *d;
    if (!o->dyn) return 0;
    o->ndeps = 0;
    for (d = o->dyn; d->d_tag != DT_NULL; d++) {
        struct obj *dep;
        if (d->d_tag != DT_NEEDED) continue;
        dep = load_lib(o->strtab + d->d_un.d_val, o);
        if (!dep) return -1;
        o->deps[o->ndeps++] = dep;
    }
    return 0;
}

static void scope_add(struct obj *o)
{
    int i;
    if (o->in_global) return;
    for (i = 0; i < nscope; i++) if (scope[i] == o) return;
    if (nscope < MAX_SCOPE) {
        scope[nscope++] = o;
        o->in_global = 1;
    }
}

/* ---------- relocation ---------- */

static int reloc_one(struct obj *o, const Elf64_Rela *r)
{
    uint32_t type = (uint32_t)ELF64_R_TYPE(r->r_info), si = (uint32_t)ELF64_R_SYM(r->r_info);
    uintptr_t P = o->bias + r->r_offset, S = 0;
    int64_t A = r->r_addend;
    const Elf64_Sym *sym = NULL, *ds = NULL;
    struct obj *def = o;
    const char *name = "";

    if (type == R_X86_64_NONE) return 0;
    if (type == R_X86_64_RELATIVE) {
        *(uint64_t *)P = o->bias + (uint64_t)A;
        return 0;
    }
    if (type == R_X86_64_IRELATIVE) {
        *(uint64_t *)P = ((uint64_t (*)(void))(o->bias + (uint64_t)A))();
        return 0;
    }
    if (si) {
        sym = &o->symtab[si];
        name = o->strtab + sym->st_name;
        if (ELF64_ST_BIND(sym->st_info) == STB_LOCAL) {
            ds = sym;
            def = o;
        } else {
            ds = lookup(name, o, NULL, type == R_X86_64_COPY, type == R_X86_64_JUMP_SLOT, &def);
            if (!ds) {
                if (ELF64_ST_BIND(sym->st_info) == STB_WEAK) {
                    ds = NULL;
                    def = NULL;
                } else {
                    error3("symbol '", name, "' not found - needed by ");
                    err_add(obj_name(o));
                    fail();
                    return -1;
                }
            }
        }
        if (ds) {
            S = def->bias + ds->st_value;
            if (ds->st_shndx == SHN_ABS) S = ds->st_value;
            if (ELF64_ST_TYPE(ds->st_info) == STT_GNU_IFUNC && ds->st_shndx != SHN_UNDEF &&
                type != R_X86_64_COPY)
                S = ((uint64_t (*)(void))S)();
        }
    }
    switch (type) {
    case R_X86_64_64:
        *(uint64_t *)P = S + (uint64_t)A;
        break;
    case R_X86_64_GLOB_DAT:
    case R_X86_64_JUMP_SLOT:
        *(uint64_t *)P = S + (uint64_t)A;
        break;
    case R_X86_64_PC32: {
        int64_t v = (int64_t)(S + (uint64_t)A - P);
        if (v != (int32_t)v) goto overflow;
        *(int32_t *)P = (int32_t)v;
        break;
    }
    case R_X86_64_PC64:
        *(uint64_t *)P = S + (uint64_t)A - P;
        break;
    case R_X86_64_32: {
        uint64_t v = S + (uint64_t)A;
        if (v != (uint32_t)v) goto overflow;
        *(uint32_t *)P = (uint32_t)v;
        break;
    }
    case R_X86_64_32S: {
        int64_t v = (int64_t)(S + (uint64_t)A);
        if (v != (int32_t)v) goto overflow;
        *(int32_t *)P = (int32_t)v;
        break;
    }
    case R_X86_64_COPY:
        if (ds) {
            size_t n = sym->st_size < ds->st_size ? sym->st_size : ds->st_size;
            memcpy((void *)P, (const void *)S, n);
        }
        break;
    case R_X86_64_DTPMOD64:
        if (!def || !def->tls_modid) goto notls;
        *(uint64_t *)P = (uint64_t)def->tls_modid;
        break;
    case R_X86_64_DTPOFF64:
        *(uint64_t *)P = (ds ? ds->st_value : 0) + (uint64_t)A;
        break;
    case R_X86_64_TPOFF64:
        if (!def || !def->tls_modid) goto notls;
        *(uint64_t *)P = (ds ? ds->st_value : 0) + (uint64_t)A - def->tls_off;
        break;
    default:
        error3("unsupported relocation type ", NULL, NULL);
        {
            char nb[12];
            int i = 11;
            uint32_t t = type;
            nb[11] = 0;
            do { nb[--i] = (char)('0' + t % 10); t /= 10; } while (t);
            err_add(nb + i);
        }
        err_add(" in ");
        err_add(obj_name(o));
        fail();
        return -1;
    }
    return 0;
overflow:
    error3("relocation out of range for '", name, "' in ");
    err_add(obj_name(o));
    err_add(" (a non-PIC object? build libraries with -fPIC)");
    fail();
    return -1;
notls:
    error3("thread-local symbol '", name, "' has no TLS block (in ");
    err_add(obj_name(o));
    err_add(")");
    fail();
    return -1;
}

/* RELR (packed relative) — নতুন লিংকারের -z pack-relative-relocs */
static void do_relr(struct obj *o)
{
    const uint64_t *r = o->relr, *e = (const uint64_t *)((const char *)o->relr + o->relrsz);
    uint64_t *where = NULL;
    for (; r < e; r++) {
        uint64_t v = *r;
        if (!(v & 1)) {
            where = (uint64_t *)(o->bias + v);
            *where++ += o->bias;
        } else {
            uint64_t *w = where;
            for (v >>= 1; v; v >>= 1, w++) if (v & 1) *w += o->bias;
            where += 63;
        }
    }
}

/* কোনো relocation যদি শুধু-পড়া সেগমেন্টে লেখে (TEXTREL, প্রোগ্রামের) — সাময়িক লেখা চালু */
static int seg_prot(const Elf64_Phdr *p)
{
    return ((p->p_flags & PF_R) ? PROT_R : 0) | ((p->p_flags & PF_W) ? PROT_W : 0) |
           ((p->p_flags & PF_X) ? PROT_X : 0);
}

static void set_text_writable(struct obj *o, int on)
{
    int i;
    for (i = 0; i < o->phnum; i++) {
        const Elf64_Phdr *p = &o->phdr[i];
        uintptr_t s, e;
        if (p->p_type != PT_LOAD || (p->p_flags & PF_W) || !p->p_memsz) continue;
        s = PG_DOWN(o->bias + p->p_vaddr);
        e = PG_UP(o->bias + p->p_vaddr + p->p_memsz);
        sys_mprotect(s, e - s, on ? (seg_prot(p) | PROT_W) : seg_prot(p));
    }
}

static int needs_textrel(struct obj *o)
{
    const Elf64_Rela *tabs[2] = { o->rela, o->jmprel };
    size_t sizes[2] = { o->relasz, o->pltrelsz }, k, i;
    int j;
    if (o->textrel) return 1;
    for (k = 0; k < 2; k++) {
        if (!tabs[k]) continue;
        for (i = 0; i < sizes[k] / sizeof(Elf64_Rela); i++) {
            uintptr_t a = tabs[k][i].r_offset;
            for (j = 0; j < o->phnum; j++) {
                const Elf64_Phdr *p = &o->phdr[j];
                if (p->p_type == PT_LOAD && a >= p->p_vaddr && a < p->p_vaddr + p->p_memsz &&
                    !(p->p_flags & PF_W)) return 1;
            }
        }
    }
    return 0;
}

static int relocate(struct obj *o)
{
    size_t i;
    int text = 0;
    if (o->relocated || o->is_rtld) return 0;
    if (o->is_main) {
        text = needs_textrel(o);            /* কার্নেল প্রোগ্রামকে আসল permission-এ বসিয়েছে */
        if (text) set_text_writable(o, 1);
    }
    if (o->relr) do_relr(o);
    if (o->rela) {
        for (i = 0; i < o->relasz / sizeof(Elf64_Rela); i++) {
            if (reloc_one(o, &o->rela[i]) < 0) return -1;
        }
    }
    if (o->jmprel) {
        for (i = 0; i < o->pltrelsz / sizeof(Elf64_Rela); i++) {
            if (reloc_one(o, &o->jmprel[i]) < 0) return -1;
        }
    }
    if (text) set_text_writable(o, 0);
    o->relocated = 1;
    return 0;
}

/* লাইব্রেরির সেগমেন্টে আসল permission (পাশাপাশি দুটোর এক পাতা হলে দুটোর মিলিত) আর RELRO */
static void protect(struct obj *o)
{
    uintptr_t prev_end = 0;
    int prev_prot = 0, i;
    if (o->protected_) return;
    o->protected_ = 1;
    if (!o->is_main && !o->is_rtld) {
        for (i = 0; i < o->phnum; i++) {
            const Elf64_Phdr *p = &o->phdr[i];
            uintptr_t s, e;
            int pr;
            if (p->p_type != PT_LOAD || !p->p_memsz) continue;
            s = PG_DOWN(o->bias + p->p_vaddr);
            e = PG_UP(o->bias + p->p_vaddr + p->p_memsz);
            pr = seg_prot(p);
            if (s < prev_end) {
                sys_mprotect(s, PAGE, pr | prev_prot);
                if (e > s + PAGE) sys_mprotect(s + PAGE, e - s - PAGE, pr);
            } else {
                sys_mprotect(s, e - s, pr);
            }
            prev_end = e;
            prev_prot = pr;
        }
    }
    if (o->relro_end > o->relro_start) sys_mprotect(o->relro_start, o->relro_end - o->relro_start, PROT_R);
}

/* ---------- constructor / destructor ---------- */

static void push_init(struct obj *o)
{
    if (ninit == init_cap) {
        int nc = init_cap ? init_cap * 2 : 64;
        struct obj **n = alloc(nc * sizeof(struct obj *));
        if (!n) return;
        if (init_order) memcpy(n, init_order, ninit * sizeof(struct obj *));
        init_order = n;
        init_cap = nc;
    }
    init_order[ninit++] = o;
}

typedef void (*init3_fn)(int, char **, char **);

/* নির্ভরতা আগে (গভীর-প্রথম, post-order), তারপর নিজে */
static void init_dfs(struct obj *o)
{
    int i;
    if (o->inited || o->visit || o->is_rtld) return;
    o->visit = 1;
    for (i = 0; i < o->ndeps; i++) init_dfs(o->deps[i]);
    o->inited = 1;
    push_init(o);
    if (o->init) o->init();
    for (i = 0; i < (int)o->init_n; i++) {
        void (*f)(void) = o->init_array[i];
        if (f && f != (void (*)(void))-1L && f != (void (*)(void))0) ((init3_fn)f)(g_argc, g_argv, g_envp);
    }
}

static void run_init(void)
{
    struct obj *o;
    int i;
    /* প্রোগ্রামের preinit আগে, তারপর LD_PRELOAD ও লাইব্রেরি নির্ভরতার ক্রমে, শেষে প্রোগ্রাম */
    if (main_obj && !main_obj->inited) {
        for (i = 0; i < (int)main_obj->preinit_n; i++) {
            void (*f)(void) = main_obj->preinit_array[i];
            if (f) ((init3_fn)f)(g_argc, g_argv, g_envp);
        }
    }
    for (i = 0; i < nscope; i++) if (scope[i] != main_obj) init_dfs(scope[i]);
    if (main_obj) init_dfs(main_obj);
    for (o = objs_head; o; o = o->next) init_dfs(o);
}

void _dl_fini(void)
{
    int i;
    for (i = ninit - 1; i >= 0; i--) {
        struct obj *o = init_order[i];
        size_t k;
        if (o->finied) continue;
        o->finied = 1;
        for (k = o->fini_n; k > 0; k--) {
            void (*f)(void) = o->fini_array[k - 1];
            if (f && f != (void (*)(void))-1L) f();
        }
        if (o->fini) o->fini();
    }
}

/* ---------- TLS ---------- */

static int tls_assign(struct obj *o)
{
    size_t off;
    if (!o->tls_memsz || o->tls_modid) return 0;
    if (tinfo.ntls >= ROZDL_TLS_MAX) {
        error3("too many libraries with thread-local storage in ", obj_name(o), NULL);
        fail();
        return -1;
    }
    off = tinfo.tls_size + o->tls_memsz;
    off = (off + o->tls_align - 1) & ~(o->tls_align - 1);
    o->tls_off = off;
    o->tls_modid = ++tinfo.ntls;
    tinfo.tls[o->tls_modid - 1].off = off;
    tinfo.tls[o->tls_modid - 1].image = o->tls_image;
    tinfo.tls[o->tls_modid - 1].filesz = o->tls_filesz;
    tinfo.tls[o->tls_modid - 1].memsz = o->tls_memsz;
    tinfo.tls[o->tls_modid - 1].align = o->tls_align;
    tinfo.tls_size = off;
    if (o->tls_align > tinfo.tls_align) tinfo.tls_align = o->tls_align;
    return 0;
}

/* ---------- dlopen পরিবার ---------- */

static void notify(int state)
{
    _r_debug.r_state = state;
    _dl_debug_state();
}

static int is_obj(const void *h)
{
    struct obj *o;
    for (o = objs_head; o; o = o->next) if ((const void *)o == h) return 1;
    return 0;
}

static struct obj *obj_of_addr(uintptr_t a)
{
    struct obj *o;
    for (o = objs_head; o; o = o->next) {
        int i;
        if (!o->is_main && !o->is_rtld) {
            if (a >= o->map_start && a < o->map_start + o->map_len) return o;
            continue;
        }
        for (i = 0; i < o->phnum; i++) {
            const Elf64_Phdr *p = &o->phdr[i];
            if (p->p_type == PT_LOAD && a >= o->bias + p->p_vaddr && a < o->bias + p->p_vaddr + p->p_memsz)
                return o;
        }
    }
    return NULL;
}

/* root আর তার সব নির্ভরতা (BFS) — dlopen-এর বস্তুর নিজস্ব খোঁজার জায়গা */
static int build_group(struct obj *root)
{
    struct obj **g;
    int n = 0, cap = 16, i, j, k;
    g = alloc(cap * sizeof(*g));
    if (!g) return -1;
    g[n++] = root;
    for (i = 0; i < n; i++) {
        for (j = 0; j < g[i]->ndeps; j++) {
            struct obj *d = g[i]->deps[j];
            for (k = 0; k < n; k++) if (g[k] == d) break;
            if (k < n) continue;
            if (n == cap) {
                struct obj **ng = alloc(cap * 2 * sizeof(*g));
                if (!ng) return -1;
                memcpy(ng, g, n * sizeof(*g));
                g = ng;
                cap *= 2;
            }
            g[n++] = d;
        }
    }
    root->group = g;
    root->ngroup = n;
    return 0;
}

static void *dl_open(const char *file, int mode)
{
    struct obj *first_new, *o, *root;
    int i;

    err_set = 0;
    if (!file) return main_obj;
    lock();
    first_new = NULL;
    root = find_loaded(file);
    if (!root && (mode & 4 /* RTLD_NOLOAD */)) {
        unlock();
        error3(file, ": not loaded (RTLD_NOLOAD)", NULL);
        fail();
        return NULL;
    }
    if (!root) {
        struct obj *tail_before = objs_tail;
        root = load_lib(file, main_obj);
        if (!root) { unlock(); return NULL; }
        first_new = tail_before ? tail_before->next : objs_head;
        /* নতুনদের নির্ভরতা (BFS — load_lib নতুনদের তালিকার শেষে জোড়ে) */
        for (o = first_new; o; o = o->next) {
            if (load_deps(o) < 0) { unlock(); return NULL; }
        }
        for (o = first_new; o; o = o->next) {
            if (o->tls_memsz) {
                unlock();
                error3(o->path, ": uses thread-local storage (__thread) - such a library can be used "
                       "when the program is linked with it, not with dlopen", NULL);
                return NULL;
            }
        }
        if (build_group(root) < 0) { unlock(); error3(file, ": out of memory", NULL); return NULL; }
        for (o = first_new; o; o = o->next) if (o != root && !o->group) o->group = root->group, o->ngroup = root->ngroup;
        notify(RT_ADD);
        /* উল্টো ক্রমে relocate (নির্ভরতা আগে) */
        {
            struct obj *list[256];
            int n = 0;
            for (o = first_new; o && n < 256; o = o->next) list[n++] = o;
            for (i = n - 1; i >= 0; i--) {
                if (relocate(list[i]) < 0) { notify(RT_CONSISTENT); unlock(); return NULL; }
            }
            for (i = 0; i < n; i++) protect(list[i]);
        }
        notify(RT_CONSISTENT);
    }
    if (mode & 0x100 /* RTLD_GLOBAL */) {
        if (!root->group) build_group(root);
        for (i = 0; i < root->ngroup; i++) scope_add(root->group[i]);
    }
    root->refs++;
    unlock();
    /* constructor তালার বাইরে (constructor নিজে dlopen ডাকতে পারে) */
    init_dfs(root);
    return root;
}

static void *dl_sym(void *h, const char *name, void *caller)
{
    const Elf64_Sym *s = NULL;
    struct obj *def = NULL;
    uint32_t hs = sysv_hash(name), hg = gnu_hash(name);
    err_set = 0;
    if (h == (void *)0 || h == main_obj) {
        s = lookup(name, NULL, NULL, 0, 0, &def);
    } else if (h == (void *)-1L) {
        struct obj *c = obj_of_addr((uintptr_t)caller);
        s = lookup(name, NULL, c ? c : main_obj, 0, 0, &def);
    } else if (is_obj(h)) {
        struct obj *o = h;
        int i;
        if (!o->group) build_group(o);
        for (i = 0; i < o->ngroup && !s; i++) {
            s = find_in(o->group[i], name, hs, hg, 0);
            if (s) def = o->group[i];
        }
    } else {
        error3("dlsym: invalid handle", NULL, NULL);
        fail();
        return NULL;
    }
    if (!s) {
        error3("dlsym: symbol '", name, "' not found");
        fail();
        return NULL;
    }
    if (ELF64_ST_TYPE(s->st_info) == STT_TLS) {
        char *tp;
        __asm__ __volatile__("movq %%fs:0, %0" : "=r"(tp));
        return tp - def->tls_off + s->st_value;
    }
    if (s->st_shndx == SHN_ABS) return (void *)s->st_value;
    if (ELF64_ST_TYPE(s->st_info) == STT_GNU_IFUNC) return (void *)((uint64_t (*)(void))(def->bias + s->st_value))();
    return (void *)(def->bias + s->st_value);
}

static int dl_close(void *h)
{
    err_set = 0;
    if (h == main_obj) return 0;
    if (!is_obj(h)) {
        error3("dlclose: invalid handle", NULL, NULL);
        return -1;
    }
    if (((struct obj *)h)->refs > 0) ((struct obj *)h)->refs--;
    return 0;                         /* musl-এর মতো: মেমোরিতে থেকে যায় */
}

static char *dl_error(void)
{
    if (!err_set) return NULL;
    err_set = 0;
    return err_buf;
}

static size_t sym_count(const struct obj *o)
{
    if (o->hash) return o->hash[1];
    if (o->gnu_hash) {
        const uint32_t *g = o->gnu_hash;
        uint32_t nb = g[0], symoff = g[1], bsize = g[2], i, max = 0;
        const uint32_t *buckets = (const uint32_t *)((const uint64_t *)(g + 4) + bsize), *chain = buckets + nb;
        for (i = 0; i < nb; i++) if (buckets[i] > max) max = buckets[i];
        if (max < symoff) return symoff;
        while (!(chain[max - symoff] & 1)) max++;
        return max + 1;
    }
    return 0;
}

static int dl_addr(const void *addr, void *info)
{
    struct { const char *fname; void *fbase; const char *sname; void *saddr; } *di = info;
    uintptr_t a = (uintptr_t)addr, best = 0;
    struct obj *o = obj_of_addr(a);
    const Elf64_Sym *bs = NULL;
    size_t n, i;
    if (!o) return 0;
    di->fname = o->is_main ? (prog_name ? prog_name : "") : o->path;
    di->fbase = (void *)(o->is_main || o->is_rtld ? o->bias : o->map_start);
    if (o->is_main) {
        for (i = 0; i < (size_t)o->phnum; i++)
            if (o->phdr[i].p_type == PT_LOAD) { di->fbase = (void *)(o->bias + PG_DOWN(o->phdr[i].p_vaddr)); break; }
    }
    di->sname = NULL;
    di->saddr = NULL;
    n = sym_count(o);
    for (i = 1; i < n; i++) {
        const Elf64_Sym *s = &o->symtab[i];
        uintptr_t v;
        int t = ELF64_ST_TYPE(s->st_info);
        if (s->st_shndx == SHN_UNDEF || (t != STT_FUNC && t != STT_OBJECT && t != STT_NOTYPE)) continue;
        v = o->bias + s->st_value;
        if (v <= a && v >= best) {
            if (s->st_size && a >= v + s->st_size && v != a) continue;
            best = v;
            bs = s;
        }
    }
    if (bs) {
        di->sname = o->strtab + bs->st_name;
        di->saddr = (void *)best;
    }
    return 1;
}

static int dl_iterate(int (*cb)(void *info, size_t size, void *data), void *data)
{
    struct obj *o;
    int r = 0;
    for (o = objs_head; o && !r; o = o->next) {
        struct dl_phdr_info in;
        memset(&in, 0, sizeof(in));
        in.dlpi_addr = o->bias;
        in.dlpi_name = o->is_main ? "" : o->path;
        in.dlpi_phdr = o->phdr;
        in.dlpi_phnum = (Elf64_Half)o->phnum;
        in.dlpi_adds = adds;
        in.dlpi_subs = subs;
        in.dlpi_tls_modid = (size_t)o->tls_modid;
        if (o->tls_modid) {
            char *tp;
            __asm__ __volatile__("movq %%fs:0, %0" : "=r"(tp));
            in.dlpi_tls_data = tp - o->tls_off;
        }
        r = cb(&in, sizeof(in), data);
    }
    return r;
}

/* ---------- শুরু ---------- */

/* নিজেকে relocate — এর আগে কোনো pointer-ভরা global নয় (string literal আর কোড PC-আপেক্ষিক, তাই চলে) */
extern const Elf64_Ehdr __ehdr_start __attribute__((visibility("hidden")));
extern Elf64_Dyn _DYNAMIC[] __attribute__((visibility("hidden")));

static void self_relocate(uintptr_t base)
{
    Elf64_Dyn *d;
    const Elf64_Rela *rela = NULL;
    size_t relasz = 0, i;
    for (d = _DYNAMIC; d->d_tag != DT_NULL; d++) {
        if (d->d_tag == DT_RELA) rela = (const Elf64_Rela *)(base + d->d_un.d_ptr);
        else if (d->d_tag == DT_RELASZ) relasz = d->d_un.d_val;
    }
    for (i = 0; rela && i < relasz / sizeof(Elf64_Rela); i++) {
        if (ELF64_R_TYPE(rela[i].r_info) == R_X86_64_RELATIVE)
            *(uint64_t *)(base + rela[i].r_offset) = base + (uint64_t)rela[i].r_addend;
    }
}

static const char *getenv_(const char *name)
{
    size_t n = slen(name);
    char **e;
    for (e = g_envp; e && *e; e++) {
        if (!sncmp(*e, name, n) && (*e)[n] == '=') return *e + n + 1;
    }
    return NULL;
}

/* আপেক্ষিক পথ (./prog) → পুরো পথ, যাতে $ORIGIN ঠিক থাকে */
static char *abs_path(const char *p)
{
    char cwd[MAX_PATH];
    size_t n, m;
    char *r;
    if (!p) return NULL;
    if (p[0] == '/') return sdup(p);
    if (sys_getcwd(cwd, sizeof(cwd)) < 0) return sdup(p);
    n = slen(cwd);
    while (p[0] == '.' && p[1] == '/') p += 2;
    m = slen(p);
    r = alloc(n + m + 2);
    if (!r) return NULL;
    memcpy(r, cwd, n);
    if (n == 0 || r[n - 1] != '/') r[n++] = '/';
    memcpy(r + n, p, m + 1);
    return r;
}

uintptr_t _dl_main(uintptr_t *sp);

uintptr_t _dl_main(uintptr_t *sp)
{
    uintptr_t base = (uintptr_t)&__ehdr_start, at_phdr = 0, at_entry = 0, at_base = 0, i;
    unsigned long at_phnum = 0;
    const char *execfn = NULL, *interp = "/lib/ld-rozos.so";
    uintptr_t *auxv;
    struct obj *o;
    int k;

    self_relocate(base);

    g_argc = (int)sp[0];
    g_argv = (char **)(sp + 1);
    g_envp = g_argv + g_argc + 1;
    for (auxv = (uintptr_t *)g_envp; *auxv; auxv++) {}
    auxv++;
    for (i = 0; auxv[i] != AT_NULL; i += 2) {
        switch (auxv[i]) {
        case AT_PHDR: at_phdr = auxv[i + 1]; break;
        case AT_PHNUM: at_phnum = auxv[i + 1]; break;
        case AT_ENTRY: at_entry = auxv[i + 1]; break;
        case AT_BASE: at_base = auxv[i + 1]; break;
        case AT_EXECFN: execfn = (const char *)auxv[i + 1]; break;
        default: break;
        }
    }
    prog_name = execfn ? execfn : (g_argc > 0 ? g_argv[0] : "program");
    if (!at_base || at_entry == base + __ehdr_start.e_entry) {
        out("ld-rozos.so - the rozOS dynamic linker (phase 38s).\n"
            "It starts dynamically linked programs: the kernel runs it first, it loads the\n"
            "program's shared libraries (.so) and then jumps to the program. It is not run by hand.\n"
            "  ldd PROGRAM          which libraries a program or library needs\n"
            "  LD_LIBRARY_PATH=dir  also look for libraries there (before /lib and /usr/lib)\n"
            "  LD_PRELOAD=lib.so    load this library first\n"
            "  LD_DEBUG=1           show what is loaded and from where\n"
            "See: help ld-rozos\n");
        sys_exit(1);
    }
    lib_path_env = getenv_("LD_LIBRARY_PATH");
    preload_env = getenv_("LD_PRELOAD");
    debug_on = getenv_("LD_DEBUG") != NULL;

    /* প্রোগ্রাম নিজে (কার্নেল লোড করেছে) */
    main_obj = &main_storage;
    main_obj->is_main = 1;
    main_obj->phdr = (const Elf64_Phdr *)at_phdr;
    main_obj->phnum = (int)at_phnum;
    main_obj->bias = 0;
    for (k = 0; k < main_obj->phnum; k++) {
        if (main_obj->phdr[k].p_type == PT_PHDR) main_obj->bias = at_phdr - main_obj->phdr[k].p_vaddr;
    }
    for (k = 0; k < main_obj->phnum; k++) {
        if (main_obj->phdr[k].p_type == PT_INTERP)
            interp = (const char *)(main_obj->bias + main_obj->phdr[k].p_vaddr);
    }
    main_obj->path = abs_path(execfn);
    scan_phdr(main_obj);
    decode_dyn(main_obj);
    main_obj->refs = 1;
    link_obj(main_obj);
    scope_add(main_obj);

    /* আমরা নিজে (link_map-এ থাকি, খোঁজার জায়গায় নয়) */
    rtld_obj = &rtld_storage;
    rtld_obj->is_rtld = 1;
    rtld_obj->bias = base;
    rtld_obj->phdr = (const Elf64_Phdr *)(base + __ehdr_start.e_phoff);
    rtld_obj->phnum = __ehdr_start.e_phnum;
    rtld_obj->path = (char *)interp;
    rtld_obj->relocated = 1;
    scan_phdr(rtld_obj);
    decode_dyn(rtld_obj);

    /* LD_PRELOAD (':' বা ' ' দিয়ে ভাগ), তারপর প্রস্থ-প্রথম সব DT_NEEDED */
    if (preload_env) {
        const char *p = preload_env;
        while (*p) {
            char nm[MAX_PATH];
            size_t n = 0;
            while (*p == ':' || *p == ' ') p++;
            while (*p && *p != ':' && *p != ' ' && n + 1 < sizeof(nm)) nm[n++] = *p++;
            nm[n] = 0;
            if (n) {
                o = load_lib(nm, main_obj);
                if (o) scope_add(o);
            }
        }
    }
    link_obj(rtld_obj);                 /* আগে জোড়া: কেউ "ld-rozos.so" চাইলে দ্বিতীয় কপি নয় */
    for (o = objs_head; o; o = o->next) {
        load_deps(o);
        for (k = 0; k < o->ndeps; k++) scope_add(o->deps[k]);
    }

    /* TLS: প্রোগ্রামের আগে (মডিউল ১ — static লিংকারের হিসাবের সাথে মেলে), তারপর লোডের ক্রমে */
    tls_assign(main_obj);
    for (o = objs_head; o; o = o->next) if (!o->is_rtld) tls_assign(o);

    /* relocation: লাইব্রেরি উল্টো ক্রমে, প্রোগ্রাম শেষে (COPY-তে লাইব্রেরির মান আগে তৈরি থাকে) */
    {
        struct obj **list;
        int n = 0;
        for (o = objs_head; o; o = o->next) n++;
        list = alloc(n * sizeof(*list));
        n = 0;
        for (o = objs_head; o; o = o->next) list[n++] = o;
        for (k = n - 1; k >= 0; k--) if (!list[k]->is_main) relocate(list[k]);
        relocate(main_obj);
        for (k = 0; k < n; k++) protect(list[k]);
    }

    /* debugger: r_debug আর প্রোগ্রামের DT_DEBUG (শুধু লেখা-যোগ্য হলে) */
    _r_debug.r_version = 1;
    _r_debug.r_map = &main_obj->lm;
    _r_debug.r_brk = (Elf64_Addr)&_dl_debug_state;
    _r_debug.r_ldbase = base;
    _r_debug.r_state = RT_CONSISTENT;
    if (main_obj->dyn) {
        Elf64_Dyn *d;
        int writable = 0;
        for (k = 0; k < main_obj->phnum; k++) {
            const Elf64_Phdr *p = &main_obj->phdr[k];
            uintptr_t a = (uintptr_t)main_obj->dyn;
            if (p->p_type == PT_LOAD && (p->p_flags & PF_W) && a >= main_obj->bias + p->p_vaddr &&
                a < main_obj->bias + p->p_vaddr + p->p_memsz) writable = 1;
        }
        if (main_obj->relro_end > (uintptr_t)main_obj->dyn && main_obj->relro_start <= (uintptr_t)main_obj->dyn)
            writable = 0;
        for (d = main_obj->dyn; writable && d->d_tag != DT_NULL; d++) {
            if (d->d_tag == DT_DEBUG) d->d_un.d_ptr = (Elf64_Addr)&_r_debug;
        }
    }
    _dl_debug_state();

    /* libc-র সাথে চুক্তি */
    {
        struct obj *def = NULL;
        const Elf64_Sym *s = lookup("__roz_dl", NULL, NULL, 0, 0, &def);
        if (s && ELF64_ST_TYPE(s->st_info) == STT_OBJECT) {
            struct __roz_dl *d = (struct __roz_dl *)(def->bias + s->st_value);
            libc_obj = def;
            if (d->version != ROZDL_VERSION) {
                out("ld-rozos.so: ");
                out(def->path ? def->path : "libc");
                out(": libc and ld-rozos.so are from different rozOS versions (update both)\n");
                sys_exit(127);
            }
            /* আমাদের হিসাব (TLS) libc-তে */
            d->ntls = tinfo.ntls;
            d->tls_size = tinfo.tls_size;
            d->tls_align = tinfo.tls_align;
            memcpy(d->tls, tinfo.tls, sizeof(d->tls));
            d->run_init = run_init;
            d->open = dl_open;
            d->sym = dl_sym;
            d->close = dl_close;
            d->error = dl_error;
            d->addr = dl_addr;
            d->iterate = dl_iterate;
            d->active = 1;
        }
    }
    if (debug_on) {
        out("ld-rozos.so: starting ");
        out(prog_name);
        out(" at ");
        out_hex(at_entry);
        out(" (");
        out_dec((unsigned long)nscope);
        out(" objects in scope)\n");
    }
    in_startup = 0;
    if (!libc_obj) run_init();         /* libc নেই (-nostdlib) — constructor এখনই */
    return at_entry;
}


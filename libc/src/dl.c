/* rozlibc — dynamic linking-এর libc-র দিক (ধাপ ৩৮ধ)
 *
 * __roz_dl: ld-rozos.so-র সাথে চুক্তি (rozdl.h)। dynamic প্রোগ্রামে ld-rozos.so এটা ভরে দেয়
 * (active = 1), তখন dlopen/dlsym/… তার কাছে যায়। static প্রোগ্রামে আগের মতো: dlopen ব্যর্থ হয়
 * (dlerror কারণ বলে), dlopen(NULL) প্রোগ্রাম নিজে।
 *
 * auxv (getauxval), dl_iterate_phdr আর TLS-এর নকশা (static প্রোগ্রামে নিজের PT_TLS থেকে,
 * dynamic-এ ld-rozos.so-র দেওয়া) — থ্রেড তৈরির সময় pthread.c এগুলো ব্যবহার করে। */

#include <stddef.h>
#include <string.h>
#include <errno.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/auxv.h>
#include "rozdl.h"

struct __roz_dl __roz_dl = { ROZDL_VERSION, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, { { 0, 0, 0, 0, 0 } } };

unsigned long *__roz_auxv;               /* __libc_start রাখে (envp-র NULL-এর পরে) */

unsigned long getauxval(unsigned long type)
{
    unsigned long *a = __roz_auxv;
    if (a) {
        for (; a[0] != AT_NULL; a += 2) {
            if (a[0] == type) return a[1];
        }
    }
    errno = ENOENT;
    return 0;
}

/* ---------- TLS-এর নকশা ---------- */

static size_t align_up(size_t v, size_t a)
{
    return a > 1 ? (v + a - 1) & ~(a - 1) : v;
}

/* ধাপ ৪০ভ: static প্রোগ্রামের load bias। PT_PHDR থাকলে তা থেকে; static-pie-তে PT_PHDR থাকে না —
 * তখন _DYNAMIC-এর আসল ঠিকানা − PT_DYNAMIC-এর p_vaddr (musl-এর মতো)। non-PIE-তে কোনোটাই নেই = 0। */
extern const char _DYNAMIC[] __attribute__((weak, visibility("hidden")));

static unsigned long static_bias(const Elf64_Phdr *ph, unsigned long n)
{
    unsigned long i, dyn = 0;
    int have_dyn = 0;
    for (i = 0; i < n; i++) {
        if (ph[i].p_type == PT_PHDR) return (unsigned long)ph - ph[i].p_vaddr;
        if (ph[i].p_type == PT_DYNAMIC) { dyn = ph[i].p_vaddr; have_dyn = 1; }
    }
    if (have_dyn && _DYNAMIC) return (unsigned long)_DYNAMIC - dyn;
    return 0;
}

/* static প্রোগ্রাম: নিজের PT_TLS (একটাই মডিউল, নম্বর 1)। dynamic-এ ld-rozos.so আগেই ভরেছে। */
void __roz_tls_layout(void)
{
    const Elf64_Phdr *ph;
    unsigned long n, i, bias = 0;
    if (__roz_dl.active || __roz_dl.ntls) return;
    ph = (const Elf64_Phdr *)getauxval(AT_PHDR);
    n = getauxval(AT_PHNUM);
    if (!ph || !n) return;
    bias = static_bias(ph, n);                   /* PIE (৪০ভ: static-pie-ও) */
    for (i = 0; i < n; i++) {
        if (ph[i].p_type == PT_TLS && ph[i].p_memsz) {
            struct __roz_tls_mod *m = &__roz_dl.tls[0];
            m->align = ph[i].p_align ? ph[i].p_align : 1;
            m->memsz = ph[i].p_memsz;
            m->filesz = ph[i].p_filesz;
            m->image = (const void *)(ph[i].p_vaddr + bias);
            m->off = align_up(m->memsz, m->align);
            __roz_dl.ntls = 1;
            __roz_dl.tls_size = m->off;
            __roz_dl.tls_align = m->align;
            return;
        }
    }
}

/* নতুন থ্রেডের TP-র নিচে সব মডিউলের শুরুর মান (জায়গাটা আগে থেকেই শূন্য) */
void __roz_tls_copy(char *tp)
{
    int i;
    for (i = 0; i < __roz_dl.ntls; i++) {
        const struct __roz_tls_mod *m = &__roz_dl.tls[i];
        if (m->filesz) memcpy(tp - m->off, m->image, m->filesz);
    }
}

/* -fPIC কোডের TLS (general/local dynamic): মডিউল নম্বর আর ব্লকের ভেতরের দূরত্ব */
typedef struct { unsigned long ti_module, ti_offset; } tls_index;

void *__tls_get_addr(tls_index *ti)
{
    char *tp;
    __asm__ __volatile__("movq %%fs:0, %0" : "=r"(tp));
    if (ti->ti_module == 0 || ti->ti_module > (unsigned long)__roz_dl.ntls) return NULL;
    return tp - __roz_dl.tls[ti->ti_module - 1].off + ti->ti_offset;
}

/* ---------- dlfcn.h ---------- */

static const char *dl_msg;
static char dl_self;                     /* static প্রোগ্রামে dlopen(NULL)-এর চিহ্ন */

void *dlopen(const char *file, int mode)
{
    if (__roz_dl.active && __roz_dl.open) return __roz_dl.open(file, mode);
    if (!file) { dl_msg = NULL; return &dl_self; }   /* নিজের প্রোগ্রাম: চিহ্ন হিসেবে */
    dl_msg = "dlopen: this program is statically linked - shared libraries need a dynamically "
             "linked program (help ld-rozos)";
    return NULL;
}

void *dlsym(void *handle, const char *name)
{
    if (__roz_dl.active && __roz_dl.sym) return __roz_dl.sym(handle, name, __builtin_return_address(0));
    (void)handle;
    (void)name;
    dl_msg = "dlsym: symbol lookup is not available (static binary)";
    return NULL;
}

int dlclose(void *handle)
{
    if (__roz_dl.active && __roz_dl.close) return __roz_dl.close(handle);
    (void)handle;
    return 0;
}

char *dlerror(void)
{
    const char *m;
    if (__roz_dl.active && __roz_dl.error) return __roz_dl.error();
    m = dl_msg;
    dl_msg = NULL;
    return (char *)m;
}

int dladdr(const void *addr, Dl_info *info)
{
    if (__roz_dl.active && __roz_dl.addr) return __roz_dl.addr(addr, info);
    (void)addr;
    (void)info;
    return 0;
}

int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *info, size_t size, void *data), void *data)
{
    struct dl_phdr_info in;
    const Elf64_Phdr *ph;
    unsigned long n, i;
    if (__roz_dl.active && __roz_dl.iterate)
        return __roz_dl.iterate((int (*)(void *, size_t, void *))callback, data);
    /* static: শুধু প্রোগ্রাম নিজে */
    ph = (const Elf64_Phdr *)getauxval(AT_PHDR);
    n = getauxval(AT_PHNUM);
    if (!ph) return 0;
    memset(&in, 0, sizeof(in));
    in.dlpi_addr = static_bias(ph, n);           /* ধাপ ৪০ভ: static-pie-ও */
    for (i = 0; i < n; i++) {
        if (ph[i].p_type == PT_TLS) in.dlpi_tls_modid = 1;
    }
    in.dlpi_name = "";
    in.dlpi_phdr = ph;
    in.dlpi_phnum = (Elf64_Half)n;
    in.dlpi_adds = 1;
    return callback(&in, sizeof(in), data);
}

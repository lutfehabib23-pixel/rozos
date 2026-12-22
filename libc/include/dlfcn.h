/* rozlibc — dlfcn.h (ধাপ ১৬ক)। ধাপ ৩৮ধ: dynamic প্রোগ্রামে আসল dlopen/dlsym (ld-rozos.so);
 * static প্রোগ্রামে আগের মতো dlopen ব্যর্থ হয় (dlerror বলে দেয় কেন)। help ld-rozos */
#ifndef _DLFCN_H
#define _DLFCN_H
#ifdef __cplusplus
extern "C" {
#endif

#define RTLD_LAZY     1
#define RTLD_NOW      2
#define RTLD_NOLOAD   4
#define RTLD_NODELETE 0x1000
#define RTLD_GLOBAL   0x100
#define RTLD_LOCAL    0
#define RTLD_DEFAULT  ((void *)0)
#define RTLD_NEXT     ((void *)-1)

typedef struct {
    const char *dli_fname;
    void *dli_fbase;
    const char *dli_sname;
    void *dli_saddr;
} Dl_info;

void *dlopen(const char *file, int mode);
void *dlsym(void *handle, const char *name);
int   dlclose(void *handle);
char *dlerror(void);
int   dladdr(const void *addr, Dl_info *info);

#ifdef __cplusplus
}
#endif
#endif

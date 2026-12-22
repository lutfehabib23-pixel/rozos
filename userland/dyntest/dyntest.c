/* rozOS — dyntest (ধাপ ৩৮ধ): dynamic linking-এর পরীক্ষা (systest চালায়; /usr/lib/rozos-tests/)
 *
 * GCC + GNU ld দিয়ে বানানো dynamic প্রোগ্রাম: libdyntest.so (RUNPATH=$ORIGIN — পাশের ফাইল),
 * libc.so, librozui/librozgfx/librozhttp/libz/liblua.so — সব লোড আর সব symbol বাঁধা না হলে শুরুই
 * হতো না। প্রতিটা পরীক্ষা "ok NAME" বা "FAIL NAME" লেখে; শেষে "dyntest: N ok, M failed"। */
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <pthread.h>
#include <dlfcn.h>
#include <link.h>
#include <sys/auxv.h>
#include <zlib.h>
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include "rozgfx.h"

extern __thread int dt_tls;
extern __thread char dt_name[32];
extern int dt_shared;
extern const char *dt_msg;
int dt_ctor_ran(void);
int *dt_tls_addr(void);
int dt_bump(void);
void *dt_strlen_ptr(void);
void dt_set_name(const char *s);
const char *dt_get_name(void);

__thread int my_tls = 7;
static int nok, nfail;

static void check(int cond, const char *name)
{
    printf("%s %s\n", cond ? "ok" : "FAIL", name);
    if (cond) nok++; else nfail++;
}

static void *thr(void *arg)
{
    long id = (long)arg;
    char nm[32];
    int ok;
    snprintf(nm, sizeof(nm), "thread%ld", id);
    dt_set_name(nm);
    dt_tls += (int)id;
    my_tls += (int)id;
    ok = dt_tls == 41 + (int)id && my_tls == 7 + (int)id && !strcmp(dt_get_name(), nm) &&
         dt_tls_addr() == &dt_tls;
    return (void *)(long)ok;
}

static int count_cb(struct dl_phdr_info *i, size_t size, void *data)
{
    (void)i; (void)size;
    (*(int *)data)++;
    return 0;
}

int main(void)
{
    pthread_t t[4];
    long i, all = 1;
    int nobj = 0;
    void *h;

    check(dt_ctor_ran(), "constructor");
    check(!strcmp(dt_msg, "hello from libdyntest.so"), "data");
    check(dt_bump() == 101 && dt_shared == 101, "copy-reloc");
    check(dt_strlen_ptr() == (void *)strlen, "function-pointer");
    check(dt_tls == 41 && my_tls == 7 && dt_tls_addr() == &dt_tls, "tls");
    for (i = 0; i < 4; i++) pthread_create(&t[i], NULL, thr, (void *)(i + 1));
    for (i = 0; i < 4; i++) { void *r; pthread_join(t[i], &r); all &= (long)r; }
    check(all && dt_tls == 41 && !strcmp(dt_get_name(), "main"), "tls-threads");
    {
        const char *s = "rozOS rozOS rozOS rozOS shared library";
        unsigned char c[128], d[128];
        uLongf cl = sizeof(c), dl = sizeof(d);
        check(compress(c, &cl, (const unsigned char *)s, strlen(s) + 1) == Z_OK &&
              uncompress(d, &dl, c, cl) == Z_OK && !strcmp((char *)d, s), "libz.so");
    }
    {
        lua_State *L = luaL_newstate();
        luaL_openlibs(L);
        check(luaL_dostring(L, "return 6*7") == 0 && lua_tointeger(L, -1) == 42, "liblua.so");
        lua_close(L);
    }
    {
        gfx_surface *s = gfx_surface_new(8, 8);
        check(s != NULL, "librozgfx.so");
        if (s) gfx_surface_free(s);
    }
    check(dlsym(RTLD_DEFAULT, "ui_button") != NULL && dlsym(RTLD_DEFAULT, "rozhttp_get") != NULL,
          "librozui.so+librozhttp.so");
    h = dlopen("libdyntest.so", RTLD_NOW);
    {
        int (*b)(void) = h ? (int (*)(void))dlsym(h, "dt_bump") : NULL;
        int before = dt_shared;
        check(b && b() == before + 1 && dt_shared == before + 1 && dlclose(h) == 0, "dlopen");
    }
    check(dlopen("libnothere.so", RTLD_NOW) == NULL && dlerror() != NULL, "dlopen-missing");
    dl_iterate_phdr(count_cb, &nobj);
    check(nobj >= 9, "dl_iterate_phdr");          /* প্রোগ্রাম, ld-rozos.so আর ৭টা লাইব্রেরি */
    check(getauxval(AT_PAGESZ) == 4096 && getauxval(AT_BASE) != 0, "auxv");
    printf("dyntest: %d ok, %d failed\n", nok, nfail);
    return nfail != 0;
}

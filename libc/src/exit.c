/* rozlibc — exit ও atexit (আলাদা ফাইলে, যাতে `tcc -run`-এর runmain.o নিজের exit/atexit
 * দিতে পারে আর libc.a-র এই অংশ তখন লিংকে না আসে) */

#include <stdlib.h>
#include <unistd.h>

void __stdio_flush_all(void);
#include "rozdl.h"

extern void (*__fini_array_start[])(void) __attribute__((weak));
extern void (*__fini_array_end[])(void) __attribute__((weak));

/* ধাপ ১৭ক: atexit আর __cxa_atexit (C++-এর static object-এর destructor) একই তালিকায়,
 * উল্টো ক্রমে চলে। C++ প্রোগ্রামে অনেক থাকতে পারে, তাই ১০২৪টা।
 * ধাপ ৪০ধ: ১০২৪টা ভরে গেলে আর −1 নয় — malloc দিয়ে আরও ১০২৪-এর খণ্ড (LLVM-এর মতো বড় C++ লাইব্রেরি একাই
 * প্রায় সব ঘর নেয়, তখন OpenSSL-এর atexit ব্যর্থ হয়ে সে চালু হতো না)। প্রথম খণ্ড আগের মতোই স্থির (malloc লাগে না)। */
#define ATEXIT_MAX 1024
struct atexit_block {
    struct atexit_block *prev;               /* আগের (পুরোনো) খণ্ড; প্রথমটায় NULL */
    int count;
    struct { void (*fn)(void *); void *arg; int cxa; } tab[ATEXIT_MAX];
};
static struct atexit_block atexit_first;
static struct atexit_block *atexit_cur = &atexit_first;

static int atexit_add(void (*fn)(void *), void *arg, int cxa)
{
    struct atexit_block *b = atexit_cur;
    if (b->count >= ATEXIT_MAX) {
        struct atexit_block *nb = (struct atexit_block *)malloc(sizeof(*nb));
        if (!nb) return -1;
        nb->prev = b;
        nb->count = 0;
        atexit_cur = b = nb;
    }
    b->tab[b->count].fn = fn;
    b->tab[b->count].arg = arg;
    b->tab[b->count].cxa = cxa;
    b->count++;
    return 0;
}

int atexit(void (*fn)(void))
{
    return atexit_add((void (*)(void *))fn, 0, 0);
}

int __cxa_atexit(void (*fn)(void *), void *arg, void *dso)
{
    (void)dso;
    return atexit_add(fn, arg, 1);
}

/* static প্রোগ্রামে একটাই "DSO" — exit-ই সব চালায় */
void __cxa_finalize(void *dso)
{
    (void)dso;
}

void exit(int code)
{
    /* নতুন খণ্ড থেকে পুরোনোর দিকে, প্রতিটায় শেষ থেকে; handler নতুন atexit ডাকলে সেটাও চলে (আগের মতো) */
    for (;;) {
        struct atexit_block *b = atexit_cur;
        if (b->count > 0) {
            int i = --b->count;
            if (b->tab[i].cxa) b->tab[i].fn(b->tab[i].arg);
            else ((void (*)(void))b->tab[i].fn)();
            continue;
        }
        if (!b->prev) break;
        atexit_cur = b->prev;                    /* খালি খণ্ড ছাড়া হয় না: প্রসেস শেষ হচ্ছে */
    }
    /* ধাপ ৩৮ধ: dynamic প্রোগ্রামে destructor ld-rozos.so চালায় (atexit-এ বসানো rtld_fini) */
    if (!__roz_dl.active && __fini_array_start && __fini_array_end) {
        void (**f)(void) = __fini_array_end;
        while (f > __fini_array_start) {
            (*--f)();                            /* C++ destructor, উল্টো ক্রমে */
        }
    }
    __stdio_flush_all();
    _exit(code);
}

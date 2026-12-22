/* rozlibc ↔ ld-rozos.so — ভেতরের চুক্তি (ধাপ ৩৮ধ; শুধু libc/src আর userland/ld-এর জন্য)
 *
 * libc-তে একটা বস্তু থাকে: struct __roz_dl __roz_dl (libc.so থেকে export)। dynamic প্রোগ্রামে
 * ld-rozos.so সব লাইব্রেরি লোড ও relocate করার পর এটা খুঁজে ভরে দেয়: active = 1, ফাংশনগুলো
 * (dlopen … , constructor চালানো, destructor চালানো) আর TLS-এর নকশা। static প্রোগ্রামে কেউ ভরে না —
 * libc তখন নিজেই (auxv থেকে নিজের PT_TLS)। version না মিললে ld-rozos.so কিছু লেখে না, বলে দেয়।
 *
 * TLS (x86-64-র "variant II"): থ্রেডের TCB (struct __pthread, %fs:0) এর ঠিক নিচে সব মডিউলের
 * TLS-ব্লক; মডিউল i-র ব্লক = TP - tls[i].off। প্রতিটা নতুন থ্রেডে libc জায়গা রেখে image কপি করে
 * (filesz বাইট, বাকিটা শূন্য)। মডিউলের নম্বর (DTPMOD64) = index + 1। */
#ifndef _ROZLIBC_ROZDL_H
#define _ROZLIBC_ROZDL_H

#include <stddef.h>

#define ROZDL_VERSION 1
#define ROZDL_TLS_MAX 32

struct __roz_tls_mod {
    size_t off;                      /* TP থেকে কত নিচে ব্লকের শুরু */
    const void *image;               /* শুরুর মান (.tdata) */
    size_t filesz, memsz, align;
};

struct __roz_dl {
    int version;                     /* libc লেখে: ROZDL_VERSION */
    int active;                      /* ld-rozos.so লেখে: 1 = dynamic প্রোগ্রাম */
    /* ld-rozos.so-র ফাংশন */
    void (*run_init)(void);          /* লাইব্রেরি আর প্রোগ্রামের constructor (libc-র TLS তৈরির পরে) */
    void *(*open)(const char *file, int mode);
    void *(*sym)(void *handle, const char *name, void *caller);
    int (*close)(void *handle);
    char *(*error)(void);
    int (*addr)(const void *addr, void *dl_info);
    int (*iterate)(int (*cb)(void *info, size_t size, void *data), void *data);
    /* TLS-এর নকশা (শুরুতে লোড হওয়া সব মডিউলের) */
    int ntls;
    size_t tls_size;                 /* মোট (TCB-র নিচে কত বাইট) */
    size_t tls_align;
    struct __roz_tls_mod tls[ROZDL_TLS_MAX];
};

extern struct __roz_dl __roz_dl;

#endif

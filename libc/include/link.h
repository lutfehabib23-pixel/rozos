/* rozlibc — link.h (ধাপ ৩৮ধ): dynamic linker-এর তালিকা (r_debug/link_map — debugger পড়ে)
 * আর dl_iterate_phdr (লোড করা প্রতিটা ELF — প্রোগ্রাম আর .so — একে একে)। */
#ifndef _LINK_H
#define _LINK_H

#include <stddef.h>
#include <elf.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ElfW(type) Elf64_##type

/* ld-rozos.so-র লোড করা প্রতিটা বস্তু (glibc-র মতো প্রথম পাঁচটা সদস্য) */
struct link_map {
    Elf64_Addr l_addr;             /* লোড-সরানো (ফাইলের ঠিকানা + l_addr = মেমোরির ঠিকানা) */
    char *l_name;                  /* ফাইলের পথ ("" = প্রোগ্রাম নিজে) */
    Elf64_Dyn *l_ld;               /* .dynamic */
    struct link_map *l_next, *l_prev;
};

/* debugger-এর জন্য: প্রোগ্রামের DT_DEBUG এটাকে দেখায়; বদলের আগে-পরে r_brk ডাকা হয় */
struct r_debug {
    int r_version;
    struct link_map *r_map;
    Elf64_Addr r_brk;
    enum { RT_CONSISTENT, RT_ADD, RT_DELETE } r_state;
    Elf64_Addr r_ldbase;
};

struct dl_phdr_info {
    Elf64_Addr dlpi_addr;
    const char *dlpi_name;
    const Elf64_Phdr *dlpi_phdr;
    Elf64_Half dlpi_phnum;
    unsigned long long dlpi_adds;
    unsigned long long dlpi_subs;
    size_t dlpi_tls_modid;
    void *dlpi_tls_data;
};

int dl_iterate_phdr(int (*callback)(struct dl_phdr_info *info, size_t size, void *data), void *data);

#ifdef __cplusplus
}
#endif
#endif

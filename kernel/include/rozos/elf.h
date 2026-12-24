/* rozOS — ELF64 লোডার (ধাপ ৬): স্ট্যাটিক x86-64 এক্সিকিউটেবল (ET_EXEC)।
 * ধাপ ৩৮ধ: PIE (ET_DYN) আর dynamic প্রোগ্রাম (PT_INTERP → /lib/ld-rozos.so) */
#ifndef ROZOS_ELF_H
#define ROZOS_ELF_H

#include <stdint.h>

#define ELF_MAX_PHDRS 32
#define ELF_INTERP_MAX 256                   /* ধাপ ৩৮ধ: PT_INTERP-এর পথ (NUL সহ) */
#define ELF_PIE_BASE    USER_PIE_BASE        /* PIE প্রোগ্রাম এখানে (Linux-এ ASLR ছাড়া যেমন) */
#define ELF_INTERP_BASE USER_INTERP_BASE     /* ld-rozos.so এখানে; প্রোগ্রাম আর brk এর নিচে */

struct vmm_space;

struct elf_image {
    uint64_t entry;          /* প্রথম নির্দেশ: প্রোগ্রামের, বা interpreter থাকলে তার (ধাপ ৩৮ধ) */
    uint64_t brk_start;      /* সবচেয়ে উঁচু সেগমেন্টের শেষ (পেজ-সীমায়) */
    uint64_t phdr_vaddr;     /* AT_PHDR (জানা গেলে, নইলে 0) */
    uint16_t phnum;
    uint64_t prog_entry;     /* ধাপ ৩৮ধ: প্রোগ্রামের নিজের entry (AT_ENTRY) */
    uint64_t interp_base;    /* ধাপ ৩৮ধ: interpreter-এর লোড-ঠিকানা (AT_BASE), না থাকলে 0 */
    uint64_t load_bias;      /* ধাপ ৩৮ধ: PIE-র সরানো (ET_EXEC-এ 0) */
    uint64_t stack_top;      /* ধাপ ৩৯ঝ: ASLR — build_image বসায় */
    uint64_t mmap_base;
    uint64_t brk_limit;
};

/* path-এর ELF space-এ লোড করে; সফল হলে 0, নইলে -ENOEXEC/-ENOENT/-ENOMEM ... */
int elf_load(struct vmm_space *space, const char *path, struct elf_image *out);
/* ধাপ ৩৯ঝ: PIE, ld-rozos.so আর mmap-এর শুরু নিজে দেওয়া (ASLR); elf_load = আগের স্থির ঠিকানা */
int elf_load_at(struct vmm_space *space, const char *path, struct elf_image *out,
                uint64_t pie_base, uint64_t interp_base, uint64_t mmap_base);

#endif

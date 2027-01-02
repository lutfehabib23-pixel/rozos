/* rozOS — বুটলোডারের তথ্যের কার্নেল-নিজস্ব কপি
 *
 * Limine-এর সব response (এবং সেগুলোর স্ট্রিং/অ্যারে) bootloader-reclaimable মেমোরিতে
 * থাকে (PROTOCOL.md)। ধাপ ৩-এর শেষে PMM ওই মেমোরি ফেরত নেয়, তাই তার আগেই
 * bootinfo_save() দরকারি সবকিছু এখানে কপি করে রাখে। এরপর কার্নেলের কোথাও সরাসরি
 * limine_*_req.response পড়া যাবে না — এই struct ব্যবহার করতে হবে। */
#ifndef ROZOS_BOOTINFO_H
#define ROZOS_BOOTINFO_H

#include <stdint.h>
#include <stddef.h>

#define BOOTINFO_MAX_MEMMAP   1024   /* ধাপ ১৯ঝ: ২৫৬ ছিল — নতুন UEFI বোর্ডে (RTX কার্ডসহ) এর বেশি entry আসে */
#define BOOTINFO_MAX_MODULES  16
#define BOOTINFO_STR_MAX      128

/* memmap type — Limine-এর LIMINE_MEMMAP_* মানগুলোই রাখা হয় */
struct boot_memmap_entry {
    uint64_t base;
    uint64_t length;
    uint64_t type;
};

struct boot_module {
    uint64_t phys;                       /* মডিউলের ফিজিক্যাল ঠিকানা */
    uint64_t virt;                       /* HHDM ভার্চুয়াল ঠিকানা */
    uint64_t size;
    char     path[BOOTINFO_STR_MAX];
    char     cmdline[BOOTINFO_STR_MAX];
    uint32_t mbr_disk_id;                /* ধাপ ২৪খ: যে ডিস্ক থেকে এল তার MBR signature (0 = অজানা) */
    uint32_t media_type;                 /* LIMINE_MEDIA_TYPE_* */
    uint8_t  gpt_disk_uuid[16];          /* ধাপ ৩০ক: যে GPT ডিস্ক থেকে এল (শূন্য = GPT নয়/অজানা) */
};

struct bootinfo {
    char     bootloader_name[32];
    char     bootloader_version[32];
    uint64_t firmware_type;              /* LIMINE_FIRMWARE_TYPE_* */
    int      firmware_known;
    uint64_t paging_mode;                /* LIMINE_PAGING_MODE_X86_64_* */
    int      paging_mode_known;
    uint64_t hhdm_offset;
    uint64_t kernel_phys;
    uint64_t kernel_virt;
    char     cmdline[256];
    uint64_t rsdp_phys;                  /* 0 = ACPI নেই */
    int64_t  boot_unix_time;             /* বুটের মুহূর্ত (UNIX সেকেন্ড, UTC); 0 = অজানা */

    uint64_t memmap_count;
    struct boot_memmap_entry memmap[BOOTINFO_MAX_MEMMAP];
    uint64_t memmap_truncated;           /* জায়গা না থাকায় বাদ পড়া entry */

    uint64_t module_count;
    struct boot_module modules[BOOTINFO_MAX_MODULES];

    /* ধাপ ৩৮ঢ: SMBIOS entry point-এর ফিজিক্যাল ঠিকানা (0 = নেই); response-টা bootloader-reclaimable
     * মেমোরিতে থাকে, তাই ঠিকানাটা এখানেই কপি হয় */
    uint64_t smbios32_phys, smbios64_phys;
};

/* Limine response থেকে কপি; HHDM ও memmap না থাকলে 0 */
int bootinfo_save(void);
const struct bootinfo *bootinfo(void);

/* ধাপ ৪২ar: KASLR — কার্নেল লিংকের ঠিকানা থেকে কতটা সরে বসেছে (0 = সরেনি) */
#define KERNEL_LINK_BASE 0xffffffff80000000ULL
#define HHDM_FIXED_BASE  0xffff800000000000ULL     /* এলোমেলো না হলে Limine-এর HHDM (4-level) */
uint64_t kernel_slide(void);
/* কার্নেলের কোডের ঠিকানা → rozos.elf-এর ঠিকানা (addr2line-এ সোজা লাগে, আর লগে আসল জায়গা ফাঁস হয় না);
 * কার্নেলের বাইরের ঠিকানা (ইউজার, মডিউল) যেমন আছে তেমনই */
uint64_t kernel_link_addr(uint64_t a);

#endif

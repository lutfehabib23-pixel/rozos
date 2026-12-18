/* rozOS — GDT ও TSS তৈরি করে লোড করা
 *
 * Limine-এর দেওয়া GDT bootloader-reclaimable মেমোরিতে থাকে (PROTOCOL.md), তাই
 * PMM সেই মেমোরি ফেরত নেওয়ার আগেই কার্নেলের নিজস্ব GDT বসাতে হয়। */

#include <rozos/printf.h>
#include <stdint.h>
#include <stddef.h>
#include <rozos/string.h>
#include <rozos/smp.h>
#include <rozos/sched.h>
#include "gdt.h"

#define IST_STACK_SIZE 16384

/* access byte */
#define GDT_ACC_PRESENT   0x80
#define GDT_ACC_DPL3      0x60
#define GDT_ACC_CODE_DATA 0x10   /* S bit: code/data (system নয়) */
#define GDT_ACC_EXEC      0x08
#define GDT_ACC_RW        0x02   /* code: readable, data: writable */
#define GDT_ACC_TSS_AVAIL 0x09   /* 64-bit TSS (available) */
#define GDT_ACC_ACCESSED  0x01   /* ধাপ ১৯ঞ: আগেই বসানো — CPU যেন segment লোডের সময় GDT-তে
                                  * নিজে লিখতে না যায় (Linux-ও তাই করে; AMD-তে আসল PC-তে
                                  * iretq #GP 0x18-এর সন্দেহভাজন) */

/* flags nibble (byte 6-এর উপরের 4 বিট) */
#define GDT_FLAG_GRAN     0x8    /* limit 4 KiB এককে */
#define GDT_FLAG_SIZE32   0x4    /* data segment-এর জন্য */
#define GDT_FLAG_LONG     0x2    /* 64-bit code */

/* ৫টা সাধারণ descriptor + TSS-এর জন্য ২টা (16 বাইট)
 * ধাপ ৩৬ম: প্রতিটা কোরের GDT আর TSS নিজের একটা পুরো পেজে (GDT_PAGE_TSS_OFF-এ TSS) — আগে AP-রগুলো kzalloc-এ
 * অন্য heap বস্তুর পাশে ছিল, পাশের বাফার উপচালে GDT নষ্ট হতে পারত (KVM-এর iretq #GP 0x18-এর সন্দেহ)।
 * BSP-রটাও .bss-এ পেজে সাজানো নিজের ঘরে। cpu_gdt[] = কোন কোরের কোন টেবিল (gdt_check_repair, লগ)। */
#define GDT_ENTRIES      7
#define GDT_BYTES        (GDT_ENTRIES * sizeof(uint64_t))
static uint8_t bsp_gdt_page[GDT_PAGE_SIZE] ROZ_ALIGNED(4096);
static uint64_t *const gdt = (uint64_t *)bsp_gdt_page;
static struct tss *const bsp_tss = (struct tss *)(bsp_gdt_page + GDT_PAGE_TSS_OFF);
static uint64_t gdt_expected[5];         /* ধাপ ১৫ক: শুরুর মান — নষ্ট হলে ধরা ও ঠিক করা */
static uint64_t *cpu_gdt[SMP_MAX_CPUS];  /* ধাপ ৩৬ম */
static struct tss *cpu_tss[SMP_MAX_CPUS];
static uint64_t cpu_tss_desc[SMP_MAX_CPUS][2];   /* প্রতিটা কোরের TSS descriptor-এর শুরুর মান */
static uint64_t cpu_ist[SMP_MAX_CPUS][3];        /* প্রতিটা কোরের IST স্ট্যাকের মাথা (শুরুর মান) */

static uint8_t ist_df_stack[IST_STACK_SIZE] ROZ_ALIGNED(16);
static uint8_t ist_nmi_stack[IST_STACK_SIZE] ROZ_ALIGNED(16);
static uint8_t ist_mc_stack[IST_STACK_SIZE] ROZ_ALIGNED(16);

static uint64_t make_descriptor(uint32_t base, uint32_t limit, uint8_t access, uint8_t flags)
{
    uint64_t d = 0;
    d |= (uint64_t)(limit & 0xFFFF);
    d |= (uint64_t)(base & 0xFFFFFF) << 16;
    d |= (uint64_t)access << 40;
    d |= (uint64_t)((limit >> 16) & 0xF) << 48;
    d |= (uint64_t)(flags & 0xF) << 52;
    d |= (uint64_t)((base >> 24) & 0xFF) << 56;
    return d;
}

static void set_tss_descriptor_in(uint64_t *g, int index, uint64_t base, uint32_t limit)
{
    g[index] = make_descriptor((uint32_t)(base & 0xFFFFFFFF), limit,
                               GDT_ACC_PRESENT | GDT_ACC_TSS_AVAIL, 0);
    /* উপরের 8 বাইট: base-এর 63:32 */
    g[index + 1] = base >> 32;
}

static void set_tss_descriptor(int index, uint64_t base, uint32_t limit)
{
    set_tss_descriptor_in(gdt, index, base, limit);
}

void gdt_init(void)
{
    struct gdt_pointer ptr;

    gdt[0] = 0;
    gdt[1] = make_descriptor(0, 0xFFFFF,
                             GDT_ACC_PRESENT | GDT_ACC_CODE_DATA | GDT_ACC_EXEC | GDT_ACC_RW | GDT_ACC_ACCESSED,
                             GDT_FLAG_GRAN | GDT_FLAG_LONG);
    gdt[2] = make_descriptor(0, 0xFFFFF,
                             GDT_ACC_PRESENT | GDT_ACC_CODE_DATA | GDT_ACC_RW | GDT_ACC_ACCESSED,
                             GDT_FLAG_GRAN | GDT_FLAG_SIZE32);
    gdt[3] = make_descriptor(0, 0xFFFFF,
                             GDT_ACC_PRESENT | GDT_ACC_DPL3 | GDT_ACC_CODE_DATA | GDT_ACC_RW | GDT_ACC_ACCESSED,
                             GDT_FLAG_GRAN | GDT_FLAG_SIZE32);
    gdt[4] = make_descriptor(0, 0xFFFFF,
                             GDT_ACC_PRESENT | GDT_ACC_DPL3 | GDT_ACC_CODE_DATA | GDT_ACC_EXEC | GDT_ACC_RW | GDT_ACC_ACCESSED,
                             GDT_FLAG_GRAN | GDT_FLAG_LONG);

    memcpy(gdt_expected, gdt, sizeof(gdt_expected));

    memset(bsp_tss, 0, sizeof(*bsp_tss));
    bsp_tss->ist[IST_DOUBLE_FAULT - 1]  = (uint64_t)(uintptr_t)(ist_df_stack + IST_STACK_SIZE);
    bsp_tss->ist[IST_NMI - 1]           = (uint64_t)(uintptr_t)(ist_nmi_stack + IST_STACK_SIZE);
    bsp_tss->ist[IST_MACHINE_CHECK - 1] = (uint64_t)(uintptr_t)(ist_mc_stack + IST_STACK_SIZE);
    bsp_tss->iopb_offset = sizeof(struct tss);
    set_tss_descriptor(GDT_TSS / 8, (uint64_t)(uintptr_t)bsp_tss, sizeof(struct tss) - 1);
    cpu_gdt[0] = gdt;                            /* ধাপ ৩৬ম */
    cpu_tss[0] = bsp_tss;
    cpu_tss_desc[0][0] = gdt[5];
    cpu_tss_desc[0][1] = gdt[6];
    memcpy(cpu_ist[0], bsp_tss->ist, sizeof(cpu_ist[0]));

    ptr.limit = GDT_BYTES - 1;
    ptr.base  = (uint64_t)(uintptr_t)gdt;
    gdt_load(&ptr, GDT_KERNEL_CODE, GDT_KERNEL_DATA);
    tss_load(GDT_TSS);
}

/* ধাপ ২০ক: অন্য কোরের নিজের GDT আর TSS — একই descriptor (BSP-র gdt_expected থেকে), নিজের
 * IST স্ট্যাক (ist থেকে পরপর তিনটা, প্রতিটা ist_size)। g-তে ৭টা ঘর লাগে। gdt_init()-এর পরে। */
void gdt_init_cpu(unsigned idx, uint64_t *g, struct tss *t, uint8_t *ist, uint32_t ist_size)
{
    struct gdt_pointer ptr;
    memcpy(g, gdt_expected, sizeof(gdt_expected));
    memset(t, 0, sizeof(*t));
    t->ist[IST_DOUBLE_FAULT - 1]  = (uint64_t)(uintptr_t)(ist + 1 * ist_size);
    t->ist[IST_NMI - 1]           = (uint64_t)(uintptr_t)(ist + 2 * ist_size);
    t->ist[IST_MACHINE_CHECK - 1] = (uint64_t)(uintptr_t)(ist + 3 * ist_size);
    t->iopb_offset = sizeof(struct tss);
    set_tss_descriptor_in(g, GDT_TSS / 8, (uint64_t)(uintptr_t)t, sizeof(struct tss) - 1);
    if (idx < SMP_MAX_CPUS) {                    /* ধাপ ৩৬ম */
        cpu_gdt[idx] = g;
        cpu_tss[idx] = t;
        cpu_tss_desc[idx][0] = g[5];
        cpu_tss_desc[idx][1] = g[6];
        memcpy(cpu_ist[idx], t->ist, sizeof(cpu_ist[idx]));
    }
    ptr.limit = GDT_BYTES - 1;
    ptr.base  = (uint64_t)(uintptr_t)g;
    gdt_load(&ptr, GDT_KERNEL_CODE, GDT_KERNEL_DATA);
    tss_load(GDT_TSS);
}

/* ধাপ ৩৬ম: এই কোরের নিজের টেবিল (আগে সবসময় BSP-রটা দেখত — AP-তে ডাকলে নিজের ঠিক GDT-কে "ভুল" ভেবে
 * BSP-রটা lgdt করত) */
static unsigned this_idx(void)
{
    unsigned i = sched_this_cpu();
    return i < SMP_MAX_CPUS && cpu_gdt[i] ? i : 0;
}

int gdt_check_repair(void)
{
    struct gdt_pointer cur;
    int i, bad = 0;
    const uint64_t acc = 1ULL << 40;              /* "accessed" বিট — CPU নিজে বসায়, উপেক্ষা */
    const uint64_t busy = 1ULL << 41;             /* TSS-এর busy বিট — ltr-এ CPU নিজে বসায়, উপেক্ষা */
    unsigned idx = this_idx();
    uint64_t *g = cpu_gdt[idx];
    __asm__ __volatile__("sgdt %0" : "=m"(cur));
    for (i = 0; i < 5; i++) {
        if ((g[i] | acc) != (gdt_expected[i] | acc)) {
            kprintf("  CPU %u GDT[%d] = %016llx, expected %016llx - repaired\n", idx, i,
                    (unsigned long long)g[i], (unsigned long long)gdt_expected[i]);
            g[i] = gdt_expected[i];
            bad = 1;
        }
    }
    /* ধাপ ৩৬ম: TSS descriptor-ও (ঠিক করা হয় মেমোরিতে; TR-এর ভেতরের কপি আগের মতোই থাকে) */
    if ((g[5] | busy) != (cpu_tss_desc[idx][0] | busy) || g[6] != cpu_tss_desc[idx][1]) {
        kprintf("  CPU %u GDT[5..6] (TSS) = %016llx %016llx, expected %016llx %016llx - repaired\n", idx,
                (unsigned long long)g[5], (unsigned long long)g[6], (unsigned long long)cpu_tss_desc[idx][0],
                (unsigned long long)cpu_tss_desc[idx][1]);
        g[5] = cpu_tss_desc[idx][0] | (g[5] & busy);
        g[6] = cpu_tss_desc[idx][1];
        bad = 1;
    }
    if (cur.base != (uint64_t)(uintptr_t)g || cur.limit != GDT_BYTES - 1) {
        struct gdt_pointer ptr;
        kprintf("  CPU %u GDTR = %016llx/%x, expected %016llx/%x - reloaded\n", idx, (unsigned long long)cur.base,
                cur.limit, (unsigned long long)(uintptr_t)g, (unsigned)(GDT_BYTES - 1));
        ptr.limit = GDT_BYTES - 1;
        ptr.base = (uint64_t)(uintptr_t)g;
        __asm__ __volatile__("lgdt %0" : : "m"(ptr) : "memory");
        bad = 1;
    }
    return bad;
}

/* ধাপ ৩৬ম: সব কোরের GDT আর TSS — iretq ভাঙার প্রথম ঘটনায় (idt.c) আর kmon `gdtdump`-এ। শুধু পড়া, কিছু বদলায় না।
 * প্রতি কোর: টেবিলের ঠিকানা, যে ঘর শুরুর মানের সাথে মেলে না সেগুলো, TSS-এর rsp0 আর IST ঠিক আছে কিনা। */
void gdt_dump_all(void)
{
    const uint64_t acc = 1ULL << 40, busy = 1ULL << 41;
    struct gdt_pointer cur;
    unsigned i, me = sched_this_cpu();
    int k;
    __asm__ __volatile__("sgdt %0" : "=m"(cur));
    kprintf("  GDT/TSS of all cores (this is CPU %u, GDTR %016llx/%x):\n", me, (unsigned long long)cur.base,
            cur.limit);
    for (i = 0; i < SMP_MAX_CPUS; i++) {
        const volatile uint64_t *g = cpu_gdt[i];
        const volatile struct tss *t = cpu_tss[i];
        int nbad = 0;
        if (!g) continue;
        kprintf("   CPU %u GDT %016llx TSS %016llx rsp0 %016llx", i, (unsigned long long)(uintptr_t)g,
                (unsigned long long)(uintptr_t)t, t ? (unsigned long long)t->rsp[0] : 0ULL);
        for (k = 0; k < 5; k++) if ((g[k] | acc) != (gdt_expected[k] | acc)) nbad++;
        if ((g[5] | busy) != (cpu_tss_desc[i][0] | busy) || g[6] != cpu_tss_desc[i][1]) nbad++;
        if (t) for (k = 0; k < 3; k++) if (t->ist[k] != cpu_ist[i][k]) nbad++;
        kprintf(nbad ? "  BAD:\n" : "  ok\n");
        if (!nbad) continue;
        for (k = 0; k < GDT_ENTRIES; k++)
            kprintf("     [%d] %016llx%s\n", k, (unsigned long long)g[k],
                    k < 5 ? ((g[k] | acc) != (gdt_expected[k] | acc) ? "  <- differs" : "")
                          : ((k == 5 ? (g[5] | busy) != (cpu_tss_desc[i][0] | busy) : g[6] != cpu_tss_desc[i][1])
                                 ? "  <- differs" : ""));
        if (t) for (k = 0; k < 3; k++)
            if (t->ist[k] != cpu_ist[i][k])
                kprintf("     IST%d %016llx, expected %016llx\n", k + 1, (unsigned long long)t->ist[k],
                        (unsigned long long)cpu_ist[i][k]);
    }
}

void gdt_debug_break_user_data(void)
{
    cpu_gdt[this_idx()][3] &= ~(1ULL << 41);      /* writable বিট মোছা — SS হিসেবে অচল (#GP 0x18); ৩৬ম: এই কোরের */
}

void tss_set_kernel_stack(uint64_t rsp0)
{
    bsp_tss->rsp[0] = rsp0;
}

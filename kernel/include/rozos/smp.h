/* rozOS — ধাপ ২০ক: SMP (একাধিক CPU কোর) — কোর জাগানো আর প্রতি-কোর ভিত্তি
 *
 * Limine-এর MP request-এ বুটলোডার সব কোর (AP) জাগিয়ে নিজের লুপে বসিয়ে রাখে; কার্নেল
 * প্রতিটার goto_address-এ smp_ap_start লিখলে কোরটা কার্নেলে আসে (INIT-SIPI/trampoline
 * লাগে না)। প্রতি AP: নিজের স্ট্যাক, GDT + TSS + IST, ভাগ করা IDT, কার্নেলের CR3, MSR
 * (syscall, PAT, GS), SSE, LAPIC আর নিজের LAPIC টাইমার।
 *
 * ২০ক-তে AP-গুলো শুধু জেগে "hlt"-এ বসে থাকে (টাইমার আর IPI নেয়) — প্রোগ্রাম চলে এখনো
 * শুধু CPU 0-তে। ২০খ-তে সব কোরে শিডিউল (Big Kernel Lock)। বুটে `nosmp` দিলে AP জাগে না। */
#ifndef ROZOS_SMP_H
#define ROZOS_SMP_H

#include <stdint.h>

#define SMP_MAX_CPUS     64

/* IPI ভেক্টর (0xF0-0xF3; 0xFF = spurious) */
#define SMP_VEC_RESCHED  0xF0                /* "জেগে ওঠো / আবার দেখো" (২০খ-তে শিডিউল) */
#define SMP_VEC_TLB      0xF1                /* TLB মোছো (পেজ টেবিল বদলেছে) */
#define SMP_VEC_STOP     0xF2                /* থামো (panic) */

enum smp_state {
    SMP_OFF = 0,                             /* জাগানো হয়নি (nosmp বা সীমার বাইরে) */
    SMP_STARTING,                            /* goto_address লেখা হয়েছে, সাড়ার অপেক্ষা */
    SMP_ONLINE,                              /* চালু (hlt-এ, টাইমার আর IPI নেয়) */
    SMP_FAILED,                              /* সাড়া দেয়নি বা নিজের প্রস্তুতি ব্যর্থ */
    SMP_STOPPED                              /* panic-এ থামানো */
};

struct smp_cpu {
    /* smp_entry.S এই দুটো offset 0 আর 8 ধরে নেয় — ক্রম বদলানো যাবে না */
    uint64_t boot_cr3;
    uint64_t boot_stack;
    uint32_t index;                          /* 0 = BSP (বুটের কোর) */
    uint32_t lapic_id;
    uint32_t processor_id;                   /* ACPI processor UID (Limine) */
    volatile uint32_t state;                 /* enum smp_state */
    volatile uint64_t timer_ticks;           /* নিজের LAPIC টাইমারের টিক */
    volatile uint64_t ipi_resched, ipi_tlb, ipi_stop;
    volatile uint64_t wakeups;               /* hlt থেকে কতবার জাগল */
    uint64_t online_ms;                      /* কখন চালু হলো (বুট থেকে ms) */
    void *gdt, *tss, *ist, *gs_local, *stack;
    volatile uint64_t dev_irqs;              /* ধাপ ৩৪ঙ-৫: এই কোরে আসা ডিভাইসের ইন্টারাপ্ট (MSI) */
};

/* বুটে একবার (main.c, bootloader মেমোরি ফেরতের আগে): AP-গুলো জাগানো। ফেরত: চালু কোর
 * (BSP সহ)। msg-এ এক লাইনের বিবরণ। */
int smp_init(char *msg, unsigned msg_size);

unsigned smp_cpu_count(void);                /* জানা কোর (BSP সহ) */
unsigned smp_online_count(void);             /* চালু কোর (BSP সহ) */
struct smp_cpu *smp_cpu(unsigned index);     /* index-এর কোর, নেই হলে NULL */
struct smp_cpu *smp_this_cpu(void);          /* এই মুহূর্তে যে কোরে চলছি */
unsigned smp_this_index(void);

/* IPI */
int  smp_send_resched(unsigned index);       /* 0 = পাঠানো হয়েছে */
int  smp_tlb_shootdown(void);                /* অন্য সব চালু কোরের TLB মোছা; ফেরত: কতজন নিশ্চিত করল */
int  smp_tlb_shootdown_mask(uint64_t mask);  /* ধাপ ৩৪ঙ-৫: শুধু mask-এর কোর (বিট i = কোর i; ৬৩ = তার পরের সবাই) */
void smp_stop_others(void);                  /* panic: অন্য কোর থামানো */

/* apic.c-এর টাইমার হ্যান্ডলার থেকে (AP-তে) */
void smp_ap_timer_tick(void);

/* kmon "cpus" */
void smp_dump(int what);                     /* 0 = তালিকা, 1 = IPI পরীক্ষা, 2 = TLB পরীক্ষা */

#endif

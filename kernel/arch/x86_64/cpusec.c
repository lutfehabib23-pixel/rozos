/* rozOS — ধাপ ৩৯জ: CPU-র সুরক্ষা — SMEP আর SMAP
 *
 * SMEP (CR4 বিট ২০): kernel কখনো ইউজারের পেজের কোড চালায় না (চালালে #PF → panic)।
 * SMAP (CR4 বিট ২১): kernel ইউজারের মেমরি ছুঁতে পারে শুধু EFLAGS.AC = 1 থাকলে — ap_copy_user (ap_copy.S, সব
 * copy_from_user/copy_to_user/copy_string_from_user এর ভেতর দিয়েই) stac/clac দিয়ে খোলে-বন্ধ করে।
 * syscall-এ ঢোকার সময় FMASK (syscall.c) AC মোছে; interrupt/int 0x80-এ isr_common নিজে clac করে।
 *
 * এর বাইরে কোথাও kernel সরাসরি ইউজারের মেমরি ছুঁলে (পুরোনো কোনো ড্রাইভারের ioctl ইত্যাদি) —
 * ডিফল্টে (strict, ধাপ ৪২ar থেকে) panic — ভুলটা আক্রমণের পথ হওয়ার আগেই থামা। cmdline `smapwarn` = আগের ডিফল্ট:
 * dmesg-এ একবার "SMAP: kernel touched user memory at RIP ..." আর AC দিয়ে আবার চালানো (ভাঙে না; জায়গা খুঁজতে)।
 * `smapstrict` এখনো চলে (smapwarn-এর চেয়ে জোরালো)। RIP = rozos.elf-এর ঠিকানা (KASLR-এর সরণ বাদ)।
 * cmdline `nosmep` / `nosmap` = বন্ধ। CPU-তে না থাকলে (QEMU qemu64) চুপচাপ বন্ধ — আগের মতো। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/printf.h>
#include <rozos/vmm.h>
#include <rozos/cpusec.h>
#include <rozos/bootinfo.h>
#include "cpu.h"
#include "idt.h"

#define CR4_SMEP     (1ULL << 20)
#define CR4_SMAP     (1ULL << 21)
#define RFLAGS_AC    (1ULL << 18)
#define PF_PRESENT   0x1
#define PF_FETCH     0x10
#define MAX_SITES    32

volatile uint8_t smap_on;                    /* ap_copy.S আর isr.S পড়ে — ১ হলে stac/clac চালানো */
static int smep_on, smap_strict, have_smep, have_smap;
static uint64_t sites[MAX_SITES];
static volatile uint64_t nsites, nfaults;

static inline void write_cr4(uint64_t v) { __asm__ __volatile__("mov %0, %%cr4" : : "r"(v) : "memory"); }

static void cpuid7(uint32_t *ebx)
{
    uint32_t a, b, c, d;
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(0u), "c"(0u));
    if (a < 7) { *ebx = 0; return; }
    __asm__ __volatile__("cpuid" : "=a"(a), "=b"(b), "=c"(c), "=d"(d) : "a"(7u), "c"(0u));
    *ebx = b;
}

/* এই কোরে CR4-এ বসানো (BSP: cpusec_setup থেকে; AP: smp_ap_main থেকে) */
void cpusec_cpu_init(void)
{
    uint64_t cr4 = cpu_read_cr4();
    if (smep_on) cr4 |= CR4_SMEP;
    if (smap_on) {
        __asm__ __volatile__(".byte 0x0f, 0x01, 0xca" ::: "memory");   /* clac — AC মোছা আগে */
        cr4 |= CR4_SMAP;
    }
    write_cr4(cr4);
}

void cpusec_setup(int want_smep, int want_smap, int strict, char *msg, size_t n)
{
    uint32_t b;
    cpuid7(&b);
    have_smep = (b >> 7) & 1;
    have_smap = (b >> 20) & 1;
    smep_on = want_smep && have_smep;
    smap_on = (uint8_t)(want_smap && have_smap);
    smap_strict = strict;
    cpusec_cpu_init();
    ksnprintf(msg, n, "CPU protection: SMEP %s, SMAP %s",
              smep_on ? "on" : have_smep ? "off (nosmep)" : "not in this CPU",
              smap_on ? (strict ? "on (strict)" : "on (only warns)") : have_smap ? "off (nosmap)" : "not in this CPU");
}

int cpusec_smep(void) { return smep_on; }
int cpusec_smap(void) { return smap_on; }
uint64_t cpusec_smap_faults(void) { return nfaults; }

/* interrupt_dispatch থেকে: kernel-মোডে ইউজারের থাকা পেজ ছোঁয়ায় #PF (AC নেই) = SMAP। ১ = সামলানো (আবার চালাও) */
int cpusec_smap_fault(struct interrupt_frame *f)
{
    uint64_t addr, i;
    if (!smap_on || (f->cs & 3) || (f->rflags & RFLAGS_AC)) return 0;
    if (!(f->error_code & PF_PRESENT) || (f->error_code & PF_FETCH)) return 0;   /* না-থাকা পেজ / SMEP — আগের পথে */
    addr = cpu_read_cr2();
    if (addr >= VMM_USER_TOP) return 0;
    nfaults++;
    for (i = 0; i < nsites && i < MAX_SITES; i++)
        if (sites[i] == f->rip) break;
    if (i == nsites && nsites < MAX_SITES) {     /* প্রতিটা জায়গা একবারই জানানো */
        sites[nsites++] = f->rip;
        kprintf("[WARN] SMAP: kernel touched user memory at RIP 0x%llx (address 0x%llx)%s\n",
                (unsigned long long)kernel_link_addr(f->rip), (unsigned long long)addr,
                smap_strict ? " - stopping (boot word smapwarn: only warn)" : " - allowed this time (kmon smap)");
    }
    if (smap_strict) return 0;                    /* panic-এর পথে */
    f->rflags |= RFLAGS_AC;                       /* এই একবার খোলা — iretq-এ AC সহ আবার চালানো */
    return 1;
}

/* kmon `smap` */
void cpusec_dump(void)
{
    uint64_t i;
    kprintf("SMEP: %s, SMAP: %s, kernel touched user memory outside the copy routine: %llu time(s)\n",
            smep_on ? "on" : have_smep ? "off" : "not in this CPU",
            smap_on ? (smap_strict ? "on (strict)" : "on (only warns)") : have_smap ? "off" : "not in this CPU",
            (unsigned long long)nfaults);
    for (i = 0; i < nsites && i < MAX_SITES; i++)
        kprintf("  RIP 0x%llx\n", (unsigned long long)kernel_link_addr(sites[i]));
}

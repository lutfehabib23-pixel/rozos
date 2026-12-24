/* rozOS — ধাপ ৩৯জ: SMEP / SMAP (kernel/arch/x86_64/cpusec.c) */
#ifndef ROZOS_CPUSEC_H
#define ROZOS_CPUSEC_H

#include <stdint.h>
#include <stddef.h>

struct interrupt_frame;

extern volatile uint8_t smap_on;              /* ১ = SMAP চালু (ap_copy.S, isr.S stac/clac চালায়) */

/* BSP-তে একবার (AP জাগার আগে): CPU-তে থাকলে চালু, msg-এ বুটের লাইন */
void cpusec_setup(int want_smep, int want_smap, int strict, char *msg, size_t n);
void cpusec_cpu_init(void);                    /* প্রতিটা AP-তে */
int  cpusec_smap_fault(struct interrupt_frame *f);   /* idt.c: ১ = SMAP-এর ফল্ট সামলানো */
int  cpusec_smep(void);
int  cpusec_smap(void);
uint64_t cpusec_smap_faults(void);
void cpusec_dump(void);                        /* kmon smap */

#endif

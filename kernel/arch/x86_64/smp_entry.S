/* rozOS — ধাপ ২০ক: AP (বুট-কোর বাদে অন্য কোর)-এর প্রথম নির্দেশ (GAS/AT&T, TCC-বান্ধব)
 *
 * Limine প্রতিটা AP-কে নিজের লুপে রাখে; কার্নেল struct limine_mp_info-র goto_address-এ
 * smp_ap_start লিখলে কোরটা এখানে আসে: rdi = struct limine_mp_info *, তখনো Limine-এর পেজ
 * টেবিল আর স্ট্যাকে (দুটোই bootloader-reclaimable মেমোরিতে — পরে ফেরত নেওয়া হবে)।
 * তাই প্রথমেই কার্নেলের CR3 আর কার্নেলের দেওয়া স্ট্যাকে বদলে C-তে যাওয়া।
 *
 *   mp_info + 24 = extra_argument = struct smp_cpu *  (smp.h: offset 0 boot_cr3, 8 boot_stack) */

    .section .text

    .global smp_ap_start
    .type smp_ap_start, @function
smp_ap_start:
    cli
    cld
    movq    24(%rdi), %rbx          /* struct smp_cpu * */
    movq    0(%rbx), %rax
    movq    %rax, %cr3              /* কার্নেলের পেজ টেবিল (কার্নেলের অংশ একই ঠিকানায়) */
    movq    8(%rbx), %rsp           /* কার্নেলের দেওয়া স্ট্যাক (16-byte aligned) */
    xorq    %rbp, %rbp
    movq    %rbx, %rdi
    call    smp_ap_main             /* ফেরে না */
1:
    cli
    hlt
    jmp     1b
    .size smp_ap_start, . - smp_ap_start

    .section .note.GNU-stack, "", @progbits

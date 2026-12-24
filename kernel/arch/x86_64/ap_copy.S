/* rozOS — ধাপ ২০চ: অন্য কোরে (AP) চলা syscall-এর ইউজার-মেমোরিতে লেখা।
 *
 * ap_copy_user(dst, src, len): ফেরত 0 = লেখা হয়েছে, -1 = page fault (পেজ নেই/শুধু-পড়া/সরিয়ে নেওয়া)।
 * এখানে page fault হলে idt.c (interrupt_dispatch) rip-কে ap_copy_user_fault-এ সরিয়ে দেয় — panic নয়।
 * তখন syscall CPU 0-তে সাধারণ পথে আবার চলে (copy_to_user, স্ট্যাক বাড়ানো ইত্যাদি সেখানেই)।
 * ধাপ ৩৯জ: SMAP চালু থাকলে (smap_on) কপির আগে stac, পরে clac — kernel শুধু এখানেই ইউজারের মেমরি ছোঁয়।
 * stac/clac বাইটে (TCC-র assembler নাম চেনে না); smap_on ০ হলে চালানো নয় (পুরোনো CPU-তে #UD)।
 * `testb $1, smap_on(%rip)` নয় — TCC-র assembler immediate-এর পরে থাকা rip-ঠিকানায় addend ১ বাইট ভুল দেয়;
 * তাই movzbl দিয়ে রেজিস্টারে (r8 — এখানে ফাঁকা) এনে test। */

    .text
    .global ap_copy_user
    .global ap_copy_user_fault
    .global ap_copy_user_end

ap_copy_user:
    movq    %rdx, %rcx
    movzbl  smap_on(%rip), %r8d
    testl   %r8d, %r8d
    jz      1f
    .byte   0x0f, 0x01, 0xcb            /* stac */
1:
    rep movsb
    xorl    %eax, %eax
    jmp     2f
ap_copy_user_fault:
    movq    $-1, %rax
2:
    movzbl  smap_on(%rip), %r8d
    testl   %r8d, %r8d
    jz      3f
    .byte   0x0f, 0x01, 0xca            /* clac */
3:
    ret
ap_copy_user_end:

    .section .note.GNU-stack,"",@progbits

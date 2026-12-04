/* rozOS — ধাপ ২০চ: অন্য কোরে (AP) চলা syscall-এর ইউজার-মেমোরিতে লেখা।
 *
 * ap_copy_user(dst, src, len): ফেরত 0 = লেখা হয়েছে, -1 = page fault (পেজ নেই/শুধু-পড়া/সরিয়ে নেওয়া)।
 * এখানে page fault হলে idt.c (interrupt_dispatch) rip-কে ap_copy_user_fault-এ সরিয়ে দেয় — panic নয়।
 * তখন syscall CPU 0-তে সাধারণ পথে আবার চলে (copy_to_user, স্ট্যাক বাড়ানো ইত্যাদি সেখানেই)। */

    .text
    .global ap_copy_user
    .global ap_copy_user_fault
    .global ap_copy_user_end

ap_copy_user:
    movq    %rdx, %rcx
    rep movsb
    xorl    %eax, %eax
    ret
ap_copy_user_fault:
    movq    $-1, %rax
    ret
ap_copy_user_end:

    .section .note.GNU-stack,"",@progbits

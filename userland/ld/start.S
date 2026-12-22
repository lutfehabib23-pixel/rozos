/* rozOS — ld-rozos.so-র শুরু (ধাপ ৩৮ধ)
 *
 * কার্নেল dynamic প্রোগ্রাম চালালে প্রথমে এখানে আসে, প্রোগ্রামের স্ট্যাক নিয়েই:
 * (%rsp) = argc, argv…, NULL, envp…, NULL, auxv (AT_PHDR/AT_ENTRY = প্রোগ্রামের, AT_BASE = আমাদের)।
 * _dl_main সব লাইব্রেরি লোড আর relocate করে প্রোগ্রামের entry ফেরত দেয়; স্ট্যাক আগের জায়গায়
 * ফিরিয়ে সেখানে লাফ — %rdx = _dl_fini (crt0 এটা atexit-এ বসায়: শেষে লাইব্রেরির destructor)। */

    .section .text
    .global _dl_start
    .hidden _dl_start
    .type _dl_start, @function
_dl_start:
    xorl    %ebp, %ebp
    movq    %rsp, %rbx              /* rbx: callee-saved — _dl_main-এর পরেও থাকে */
    movq    %rsp, %rdi
    andq    $-16, %rsp
    call    _dl_main                /* ফেরত: প্রোগ্রামের entry */
    movq    %rbx, %rsp
    leaq    _dl_fini(%rip), %rdx
    xorl    %ebx, %ebx
    jmpq    *%rax
    .size _dl_start, . - _dl_start

    .section .note.GNU-stack, "", @progbits

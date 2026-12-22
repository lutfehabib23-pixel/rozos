/* rozlibc — প্রোগ্রামের শুরু (_start)
 *
 * কার্নেল স্ট্যাক সাজায় (SysV ABI): (%rsp) = argc, তারপর argv[], NULL, envp[], NULL, auxv।
 * __libc_start(argc, argv, envp, rtld_fini, main) libc তৈরি করে main ডাকে, তারপর exit()।
 * ধাপ ৩৮ধ: %rdx = ld-rozos.so-র destructor-চালানো ফাংশন (dynamic প্রোগ্রামে; static-এ কার্নেল 0 দেয়),
 * আর main-এর ঠিকানা সরাসরি (libc.so থেকে প্রোগ্রামের main খুঁজতে হয় না)। */

    .section .text
    .global _start
    .type _start, @function
_start:
    xorl    %ebp, %ebp              /* স্ট্যাক-ফ্রেম শৃঙ্খলের শেষ */
    movq    %rdx, %rcx              /* ৩৮ধ: rtld_fini (envp-র হিসাবে %rdx বদলানোর আগে) */
    leaq    main(%rip), %r8         /* ৩৮ধ: main */
    movq    (%rsp), %rdi            /* argc */
    leaq    8(%rsp), %rsi           /* argv */
    leaq    8(%rsi,%rdi,8), %rdx    /* envp = argv + (argc + 1) ঘর */
    andq    $-16, %rsp
    call    __libc_start            /* ফেরে না */
    hlt
    .size _start, . - _start

    .section .note.GNU-stack, "", @progbits

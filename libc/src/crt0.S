/* rozlibc — প্রোগ্রামের শুরু (_start)
 *
 * কার্নেল স্ট্যাক সাজায় (SysV ABI): (%rsp) = argc, তারপর argv[], NULL, envp[], NULL, auxv।
 * __libc_start(argc, argv, envp, rtld_fini, main) libc তৈরি করে main ডাকে, তারপর exit()।
 * ধাপ ৩৮ধ: %rdx = ld-rozos.so-র destructor-চালানো ফাংশন (dynamic প্রোগ্রামে; static-এ কার্নেল 0 দেয়),
 * আর main-এর ঠিকানা সরাসরি (libc.so থেকে প্রোগ্রামের main খুঁজতে হয় না)।
 * ধাপ ৪০ভ: static-pie — প্রোগ্রাম ET_DYN আর কোনো dynamic linker চলেনি (%rdx = 0) হলে C কোডের আগে নিজের
 * R_X86_64_RELATIVE relocation বসায় (base = __ehdr_start-এর আসল ঠিকানা, তালিকা _DYNAMIC-এর DT_RELA/DT_RELASZ)।
 * অন্য ধরনের relocation (বা DT_RELR) থাকলে লিখে থামে (exit 127)। সাধারণ non-PIE, dynamic আর TCC-র প্রোগ্রামে
 * (weak প্রতীক নেই = 0, বা ET_EXEC) এই অংশ কিছুই করে না। */

    .section .text
    .global _start
    .type _start, @function
_start:
    xorl    %ebp, %ebp              /* স্ট্যাক-ফ্রেম শৃঙ্খলের শেষ */
    movq    %rdx, %rcx              /* ৩৮ধ: rtld_fini (envp-র হিসাবে %rdx বদলানোর আগে) */
    testq   %rcx, %rcx              /* ৪০ভ: ld-rozos.so চলেছে — relocation তার কাজ */
    jnz     .Lreloc_done
    leaq    __ehdr_start(%rip), %r9 /* base (static-pie-তে link-ঠিকানা 0) */
    testq   %r9, %r9
    jz      .Lreloc_done
    cmpw    $3, 16(%r9)             /* e_type == ET_DYN? */
    jne     .Lreloc_done
    leaq    _DYNAMIC(%rip), %r10
    testq   %r10, %r10
    jz      .Lreloc_done
    xorl    %r11d, %r11d            /* DT_RELA */
    xorl    %eax, %eax              /* DT_RELASZ */
.Ldyn_loop:
    movq    (%r10), %rsi
    testq   %rsi, %rsi              /* DT_NULL */
    jz      .Ldyn_end
    cmpq    $7, %rsi                /* DT_RELA */
    jne     1f
    movq    8(%r10), %r11
    jmp     2f
1:  cmpq    $8, %rsi                /* DT_RELASZ */
    jne     3f
    movq    8(%r10), %rax
    jmp     2f
3:  cmpq    $36, %rsi               /* DT_RELR — এই crt চেনে না */
    je      .Lreloc_bad
    cmpq    $23, %rsi               /* DT_JMPREL (PLT relocation) — static-pie-তে থাকার কথা নয় */
    je      .Lreloc_bad
2:  addq    $16, %r10
    jmp     .Ldyn_loop
.Ldyn_end:
    testq   %r11, %r11
    jz      .Lreloc_done
    addq    %r9, %r11               /* তালিকার আসল ঠিকানা */
    addq    %r11, %rax              /* তালিকার শেষ */
.Lrela_loop:
    cmpq    %rax, %r11
    jae     .Lreloc_done
    movl    8(%r11), %esi           /* r_info-র নিচের ৩২ বিট = ধরন */
    cmpl    $8, %esi                /* R_X86_64_RELATIVE: *(base + off) = base + addend */
    jne     4f
    movq    (%r11), %rdi
    addq    %r9, %rdi
    movq    16(%r11), %rsi
    addq    %r9, %rsi
    movq    %rsi, (%rdi)
    jmp     5f
4:  testl   %esi, %esi              /* R_X86_64_NONE — কিছু নয়; অন্য যেকোনো ধরন — থামা */
    jnz     .Lreloc_bad
5:  addq    $24, %r11
    jmp     .Lrela_loop
.Lreloc_bad:
    movl    $1, %eax                /* write(2, msg, len) */
    movl    $2, %edi
    leaq    .Lreloc_msg(%rip), %rsi
    movl    $.Lreloc_msg_end - .Lreloc_msg, %edx
    syscall
    movl    $231, %eax              /* exit_group(127) */
    movl    $127, %edi
    syscall
    hlt
.Lreloc_done:
    leaq    main(%rip), %r8         /* ৩৮ধ: main */
    movq    (%rsp), %rdi            /* argc */
    leaq    8(%rsp), %rsi           /* argv */
    leaq    8(%rsi,%rdi,8), %rdx    /* envp = argv + (argc + 1) ঘর */
    andq    $-16, %rsp
    call    __libc_start            /* ফেরে না */
    hlt
    .size _start, . - _start

    .weak   __ehdr_start            /* ৪০ভ: না থাকলে 0 — তখন relocation নেই */
    .hidden __ehdr_start
    .weak   _DYNAMIC
    .hidden _DYNAMIC

    .section .rodata
.Lreloc_msg:
    .ascii  "rozlibc: this static-pie program has a relocation the start code does not know\n"
.Lreloc_msg_end:

    .section .note.GNU-stack, "", @progbits

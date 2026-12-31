; rozOS — NASM example: main() in assembly, with the C library (help nasm)
;   nasm -f elf64 main.asm -o main.o
;   tcc main.o -o sum
;   ./sum
; The C calling convention (System V AMD64): arguments in rdi, rsi, rdx, rcx, r8, r9,
; the answer in rax; rbx, rbp, r12-r15 must keep their values; the stack is 16-byte
; aligned at a call. printf with no float arguments wants al = 0.

        bits 64
        default rel

        section .rodata
fmt:    db  "1 + 2 + ... + 100 = %ld", 10, 0

        section .text
        global main
        extern printf
main:
        push    rbx             ; keeps the stack 16-byte aligned for the call
        xor     eax, eax        ; sum = 0
        mov     ecx, 100
.loop:  add     rax, rcx
        loop    .loop

        lea     rdi, [fmt]
        mov     rsi, rax
        xor     eax, eax
        call    printf

        xor     eax, eax        ; return 0
        pop     rbx
        ret

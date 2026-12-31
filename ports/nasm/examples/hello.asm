; rozOS — NASM example: a program without the C library (help nasm)
;   nasm -f elf64 hello.asm -o hello.o
;   tcc -nostdlib hello.o -o hello
;   ./hello
; rozOS uses the Linux x86-64 system call numbers and the `syscall` instruction:
; rax = number, rdi, rsi, rdx = arguments, the answer comes back in rax.

        bits 64
        default rel

        section .data
msg:    db  "Hello from NASM on rozOS!", 10
len     equ $ - msg

        section .text
        global _start
_start:
        mov     eax, 1          ; write
        mov     edi, 1          ; fd 1 = the screen (stdout)
        lea     rsi, [msg]
        mov     edx, len
        syscall

        mov     eax, 231        ; exit_group
        xor     edi, edi        ; exit code 0
        syscall

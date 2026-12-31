; rozOS — NASM example: a BIOS boot sector, the first step of your own OS (help nasm)
;   nasm -f bin boot.asm -o boot.bin       (exactly 512 bytes, ends with 55 AA)
;   ndisasm -b 16 -o 0x7c00 boot.bin       (look at the machine code)
; The BIOS loads it to 0x7C00 in 16-bit real mode and jumps there. It writes a line on the
; screen (BIOS int 10h) and on the first serial port, then stops.
; Try it on a Linux PC:  qemu-system-x86_64 -drive format=raw,file=boot.bin -serial stdio

        bits 16
        org 0x7c00

start:
        cli
        xor     ax, ax
        mov     ds, ax
        mov     es, ax
        mov     ss, ax
        mov     sp, 0x7c00
        sti

        mov     si, msg
.next:  lodsb
        test    al, al
        jz      .done
        mov     ah, 0x0e        ; BIOS: write one character
        mov     bx, 0x0007
        int     0x10
        mov     dx, 0x3fd       ; COM1: wait until it can take a byte
.wait:  mov     bl, al
        in      al, dx
        test    al, 0x20
        mov     al, bl
        jz      .wait
        mov     dx, 0x3f8
        out     dx, al
        jmp     .next

.done:  cli
.halt:  hlt
        jmp     .halt

msg:    db  "Hello from my own boot sector!", 13, 10, 0

        times 510 - ($ - $$) db 0
        dw  0xaa55

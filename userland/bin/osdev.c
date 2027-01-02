/* rozOS — osdev: নিজের OS বানানোর শুরু (ধাপ ৪২aj; help osdev)
 *
 *   osdev new NAME     এখনকার ফোল্ডারে NAME/ — ন্যূনতম kernel (পর্দায় লেখা + serial লগ), linker script,
 *                      Limine-এর config আর header, ফন্ট, Makefile (make, make iso, make img — ধাপ ৪২aq: FAT ডিস্ক-ছবি,
 *                      mtools দিয়ে; তার জন্য mtools.conf)
 *
 *   osdev boot [FILE]  ধাপ ৪২am (root: runas): FILE (ডিফল্ট এই ফোল্ডারের নাম.elf) → /boot/osdev/NAME.elf, নাম
 *                      /boot/osdev/list-এ, তারপর kinstall -m — মেনুর শেষে "My OS: NAME (osdev)", কখনো ডিফল্ট নয়
 *   osdev boot -l      তালিকা;   osdev boot -r NAME   সরানো
 *
 * টেমপ্লেটগুলো এই ফাইলেই (নিচে), "@NAME@" নামে বদলায়। limine.h, ফন্ট আর তার লাইসেন্স rozOS থেকে কপি।
 * ফোল্ডার আগে থেকে থাকলে কিছুই লেখে না। boot শুধু /boot/osdev-এ লেখে, rozOS-এর নিজের কোনো ফাইলে হাত দেয় না। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/wait.h>

#define LIMINE_H  "/usr/src/rozos/kernel/boot/limine.h"
#define FONT_PSF  "/usr/share/fonts/rozos-mono-16.psf"
#define FONT_LIC  "/usr/share/fonts/LICENSE-fonts.txt"
#define GCC_BIN   "/usr/bin/gcc"
#define BOOT_CONF "/boot/limine.conf"          /* ধাপ ৪২am: boot partition লাগানো থাকলে আছে */
#define OS_DIR    "/boot/osdev"
#define OS_LIST   OS_DIR "/list"
#define OS_MAX    16                           /* kinstall-এর OSDEV_MAX */
#define OS_MAXSZ  (64L * 1024 * 1024)

static const char T_KERNEL[] =
    "/* @NAME@ — একটা ছোট kernel, rozOS-এর `osdev new` বানিয়েছে (help osdev)\n"
    " * A tiny kernel made by rozOS `osdev new`.\n"
    " *\n"
    " * Limine বুটলোডার এটা 64-bit long mode-এ, higher half-এ (0xffffffff80000000) চালু করে, stack দিয়ে\n"
    " * kmain() ডাকে। আমরা Limine-এর কাছে framebuffer চাই, পর্দায় লিখি, আর COM1 serial port-এ লগ পাঠাই।\n"
    " * Limine starts us in 64-bit long mode in the higher half with a stack and calls kmain().\n"
    " * We ask Limine for a framebuffer, draw text on it and log to the COM1 serial port. */\n"
    "\n"
    "#include <stdint.h>\n"
    "#include <stddef.h>\n"
    "#include \"limine.h\"\n"
    "\n"
    "/* ---------- Limine-এর কাছে চাওয়া (requests) ---------- */\n"
    "/* এগুলো আলাদা section-এ, linker.ld এদের kernel-এর শুরুতে রাখে; Limine খুঁজে নিয়ে response লেখে */\n"
    "__attribute__((used, section(\".limine_requests_start\")))\n"
    "static volatile uint64_t requests_start[4] = LIMINE_REQUESTS_START_MARKER;\n"
    "\n"
    "__attribute__((used, section(\".limine_requests\")))\n"
    "static volatile uint64_t base_revision[3] = LIMINE_BASE_REVISION(3);\n"
    "\n"
    "__attribute__((used, section(\".limine_requests\")))\n"
    "static volatile struct limine_framebuffer_request fb_request = {\n"
    "    .id = LIMINE_FRAMEBUFFER_REQUEST_ID,\n"
    "    .revision = 0,\n"
    "};\n"
    "\n"
    "__attribute__((used, section(\".limine_requests_end\")))\n"
    "static volatile uint64_t requests_end[2] = LIMINE_REQUESTS_END_MARKER;\n"
    "\n"
    "/* ---------- port I/O আর serial (COM1 = 0x3F8) ---------- */\n"
    "static inline void outb(uint16_t port, uint8_t v) { __asm__ volatile (\"outb %0, %1\" : : \"a\"(v), \"Nd\"(port)); }\n"
    "static inline uint8_t inb(uint16_t port) { uint8_t v; __asm__ volatile (\"inb %1, %0\" : \"=a\"(v) : \"Nd\"(port)); return v; }\n"
    "\n"
    "static void serial_init(void)\n"
    "{\n"
    "    outb(0x3F8 + 1, 0x00);      /* interrupt বন্ধ */\n"
    "    outb(0x3F8 + 3, 0x80);      /* DLAB: গতির ভাগফল লেখা */\n"
    "    outb(0x3F8 + 0, 0x01);      /* 115200 baud */\n"
    "    outb(0x3F8 + 1, 0x00);\n"
    "    outb(0x3F8 + 3, 0x03);      /* 8 bit, no parity, 1 stop */\n"
    "    outb(0x3F8 + 2, 0xC7);      /* FIFO */\n"
    "    outb(0x3F8 + 4, 0x03);\n"
    "}\n"
    "\n"
    "static void serial_putc(char c)\n"
    "{\n"
    "    if (c == '\\n') serial_putc('\\r');\n"
    "    for (int i = 0; i < 100000 && !(inb(0x3F8 + 5) & 0x20); i++) { }   /* পাঠানোর জায়গা খালি? */\n"
    "    outb(0x3F8, (uint8_t)c);\n"
    "}\n"
    "\n"
    "static void serial_print(const char *s) { while (*s) serial_putc(*s++); }\n"
    "\n"
    "/* ---------- ফন্ট: font.psf (PSF2), Makefile `ld -b binary` দিয়ে kernel-এ ঢোকায় ---------- */\n"
    "extern const uint8_t _binary_font_psf_start[];\n"
    "\n"
    "struct psf2 {\n"
    "    uint32_t magic, version, headersize, flags, numglyph, bytesperglyph, height, width;\n"
    "};\n"
    "\n"
    "static struct limine_framebuffer *fb;\n"
    "\n"
    "static void put_pixel(uint64_t x, uint64_t y, uint32_t rgb)\n"
    "{\n"
    "    if (x >= fb->width || y >= fb->height) return;\n"
    "    volatile uint32_t *row = (volatile uint32_t *)((uint8_t *)fb->address + y * fb->pitch);\n"
    "    row[x] = rgb;\n"
    "}\n"
    "\n"
    "static void fill(uint32_t rgb)\n"
    "{\n"
    "    for (uint64_t y = 0; y < fb->height; y++)\n"
    "        for (uint64_t x = 0; x < fb->width; x++) put_pixel(x, y, rgb);\n"
    "}\n"
    "\n"
    "/* একটা অক্ষর আঁকা; scale = প্রতিটা বিন্দু কত পিক্সেল */\n"
    "static void draw_char(const struct psf2 *f, unsigned char c, uint64_t x0, uint64_t y0, int scale, uint32_t rgb)\n"
    "{\n"
    "    const uint8_t *g = (const uint8_t *)f + f->headersize + (uint64_t)(c < f->numglyph ? c : '?') * f->bytesperglyph;\n"
    "    uint32_t rowbytes = (f->width + 7) / 8;\n"
    "    for (uint32_t y = 0; y < f->height; y++)\n"
    "        for (uint32_t x = 0; x < f->width; x++)\n"
    "            if (g[y * rowbytes + x / 8] & (0x80 >> (x % 8)))\n"
    "                for (int dy = 0; dy < scale; dy++)\n"
    "                    for (int dx = 0; dx < scale; dx++)\n"
    "                        put_pixel(x0 + x * scale + dx, y0 + y * scale + dy, rgb);\n"
    "}\n"
    "\n"
    "static void draw_text(const char *s, uint64_t x, uint64_t y, int scale, uint32_t rgb)\n"
    "{\n"
    "    const struct psf2 *f = (const struct psf2 *)_binary_font_psf_start;\n"
    "    if (f->magic != 0x864ab572) { serial_print(\"font.psf is not PSF2\\n\"); return; }\n"
    "    for (; *s; s++, x += f->width * scale) draw_char(f, (unsigned char)*s, x, y, scale, rgb);\n"
    "}\n"
    "\n"
    "static void halt(void)\n"
    "{\n"
    "    for (;;) __asm__ volatile (\"cli; hlt\");\n"
    "}\n"
    "\n"
    "/* ---------- শুরু ---------- */\n"
    "void kmain(void)\n"
    "{\n"
    "    serial_init();\n"
    "    serial_print(\"Hello from @NAME@! (serial COM1)\\n\");\n"
    "\n"
    "    if (!LIMINE_BASE_REVISION_SUPPORTED(base_revision)) { serial_print(\"Limine is too old\\n\"); halt(); }\n"
    "    if (!fb_request.response || fb_request.response->framebuffer_count < 1) { serial_print(\"no framebuffer\\n\"); halt(); }\n"
    "    fb = fb_request.response->framebuffers[0];\n"
    "\n"
    "    fill(0x1e3a5f);                                           /* গাঢ় নীল পটভূমি */\n"
    "    draw_text(\"Hello from @NAME@!\", 40, 40, 3, 0xffffff);\n"
    "    draw_text(\"This is your own kernel. Edit kernel.c, then: make iso\", 40, 40 + 16 * 3 + 20, 1, 0xa0d0ff);\n"
    "\n"
    "    serial_print(\"screen: drawn. Now halting.\\n\");\n"
    "    halt();\n"
    "}\n";

static const char T_LINKER[] =
    "/* @NAME@ — linker script: kernel 0xffffffff80000000-এ (higher half), Limine-এর নিয়মে */\n"
    "OUTPUT_FORMAT(elf64-x86-64)\n"
    "ENTRY(kmain)\n"
    "\n"
    "PHDRS\n"
    "{\n"
    "    limine_requests PT_LOAD;\n"
    "    text   PT_LOAD;\n"
    "    rodata PT_LOAD;\n"
    "    data   PT_LOAD;\n"
    "}\n"
    "\n"
    "SECTIONS\n"
    "{\n"
    "    . = 0xffffffff80000000;\n"
    "\n"
    "    .limine_requests : {\n"
    "        KEEP(*(.limine_requests_start))\n"
    "        KEEP(*(.limine_requests))\n"
    "        KEEP(*(.limine_requests_end))\n"
    "    } :limine_requests\n"
    "\n"
    "    . = ALIGN(CONSTANT(MAXPAGESIZE));\n"
    "    .text : { *(.text .text.*) } :text\n"
    "\n"
    "    . = ALIGN(CONSTANT(MAXPAGESIZE));\n"
    "    .rodata : { *(.rodata .rodata.*) } :rodata\n"
    "\n"
    "    . = ALIGN(CONSTANT(MAXPAGESIZE));\n"
    "    .data : { *(.data .data.*) } :data\n"
    "    .bss : { *(.bss .bss.*) *(COMMON) } :data\n"
    "\n"
    "    /DISCARD/ : { *(.eh_frame*) *(.note .note.*) }\n"
    "}\n";

static const char T_LIMINE_CONF[] =
    "# @NAME@ — Limine-এর বুট মেনু (help osdev)\n"
    "timeout: 3\n"
    "\n"
    "/@NAME@\n"
    "    protocol: limine\n"
    "    path: boot():/boot/kernel.elf\n";

/* ধাপ ৪২aq: mtools-এর "drive p:" = @NAME@.img-এর প্রথম partition (Makefile-এর make img এটা দিয়ে লেখে) */
static const char T_MTOOLS_CONF[] =
    "# mtools: drive p: = @NAME@.img-এর প্রথম partition (make img; help fat-tools)\n"
    "# ব্যবহার: MTOOLSRC=mtools.conf mdir p:\n"
    "drive p: file=\"@NAME@.img\" partition=1\n"
    "mtools_skip_check=1\n";

static const char T_MAKEFILE[] =
    "# @NAME@ — rozOS `osdev new`-এর বানানো kernel (help osdev)\n"
    "#   make        @NAME@.elf (kernel)\n"
    "#   make iso    @NAME@.iso (BIOS + UEFI, Limine) — পেন ড্রাইভ বা QEMU-তে বুট\n"
    "#   make img    @NAME@.img (ডিস্ক-ছবি: MBR + FAT32, BIOS + UEFI) — mtools দিয়ে, mount ছাড়াই\n"
    "#   make clean\n"
    "# Linux-এ: make CC=x86_64-elf-gcc LD=x86_64-elf-ld LIMINE=/path/to/limine\n"
    "# (নিয়মের কমান্ড এক লাইনে: rozOS-এর make লাইনের শেষের \\ শেলকে যেমন আছে তেমন দেয়)\n"
    "\n"
    "NAME = @NAME@\n"
    "CC = gcc\n"
    "LD = ld\n"
    "LIMINE = /usr/share/limine\n"
    "LIMINE_TOOL = limine\n"
    "CFLAGS = -O2 -g -Wall -Wextra -std=gnu11 -ffreestanding -fno-stack-protector -fno-stack-check \\\n"
    "\t-fno-pic -fno-pie -m64 -march=x86-64 -mno-80387 -mno-mmx -mno-sse -mno-sse2 \\\n"
    "\t-mno-red-zone -mcmodel=kernel\n"
    "LDFLAGS = -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T linker.ld\n"
    "# BIOS (limine-bios-cd.bin) আর UEFI (limine-uefi-cd.bin) — একই ISO দুটোতেই বুট করে\n"
    "ISOFLAGS = -R -J -b boot/limine/limine-bios-cd.bin -no-emul-boot -boot-load-size 4 -boot-info-table \\\n"
    "\t--efi-boot boot/limine/limine-uefi-cd.bin -efi-boot-part --efi-boot-image --protective-msdos-label\n"
    "# make img: ছবির মাপ = IMG_BLOCKS × 64 KiB (1024 = 64 MiB; rozOS-এ এক read সর্বোচ্চ 64 KiB, তাই dd-র bs এটাই)\n"
    "# আর mtools-এর drive p: (mtools.conf — ছবির প্রথম partition)\n"
    "IMG_BLOCKS = 1024\n"
    "MT = MTOOLSRC=mtools.conf\n"
    "\n"
    ".PHONY: all iso img clean\n"
    "\n"
    "all: $(NAME).elf\n"
    "\n"
    "$(NAME).elf: kernel.o font.o linker.ld\n"
    "\t$(LD) $(LDFLAGS) kernel.o font.o -o $(NAME).elf\n"
    "\n"
    "kernel.o: kernel.c limine.h\n"
    "\t$(CC) $(CFLAGS) -c kernel.c -o kernel.o\n"
    "\n"
    "# font.psf → _binary_font_psf_start (kernel.c পড়ে)\n"
    "font.o: font.psf\n"
    "\t$(LD) -r -b binary -z noexecstack font.psf -o font.o\n"
    "\n"
    "iso: $(NAME).iso\n"
    "\n"
    "$(NAME).iso: $(NAME).elf limine.conf\n"
    "\trm -rf iso_root\n"
    "\tmkdir -p iso_root/boot/limine iso_root/EFI/BOOT\n"
    "\tcp $(NAME).elf iso_root/boot/kernel.elf\n"
    "\tcp limine.conf $(LIMINE)/limine-bios.sys $(LIMINE)/limine-bios-cd.bin $(LIMINE)/limine-uefi-cd.bin iso_root/boot/limine/\n"
    "\tcp $(LIMINE)/BOOTX64.EFI $(LIMINE)/BOOTIA32.EFI iso_root/EFI/BOOT/\n"
    "\txorriso -as mkisofs $(ISOFLAGS) iso_root -o $(NAME).iso\n"
    "\t$(LIMINE_TOOL) bios-install $(NAME).iso\n"
    "\n"
    "# ডিস্ক-ছবি: MBR, 1 MiB থেকে একটা FAT32 partition (mpartition, mformat), ফাইল mcopy দিয়ে, তারপর Limine-এর BIOS বুট কোড\n"
    "img: $(NAME).img\n"
    "\n"
    "$(NAME).img: $(NAME).elf limine.conf mtools.conf\n"
    "\trm -f $(NAME).img\n"
    "\tdd if=/dev/zero of=$(NAME).img bs=65536 count=$(IMG_BLOCKS)\n"
    "\t$(MT) mpartition -I p:\n"
    "\t$(MT) mpartition -c -b 2048 -a -T 0x0c p:\n"
    "\t$(MT) mformat -F -H 2048 -v $(NAME) p:\n"
    "\t$(MT) mmd p:/boot p:/boot/limine p:/EFI p:/EFI/BOOT\n"
    "\t$(MT) mcopy $(NAME).elf p:/boot/kernel.elf\n"
    "\t$(MT) mcopy limine.conf $(LIMINE)/limine-bios.sys p:/boot/limine/\n"
    "\t$(MT) mcopy $(LIMINE)/BOOTX64.EFI $(LIMINE)/BOOTIA32.EFI p:/EFI/BOOT/\n"
    "\t$(LIMINE_TOOL) bios-install $(NAME).img\n"
    "\n"
    "clean:\n"
    "\trm -rf kernel.o font.o $(NAME).elf $(NAME).iso $(NAME).img iso_root\n";

static const char T_README[] =
    "# @NAME@\n"
    "\n"
    "rozOS-এর `osdev new @NAME@` দিয়ে বানানো একটা ছোট kernel (help osdev)।\n"
    "A tiny kernel made with rozOS `osdev new @NAME@`.\n"
    "\n"
    "## বানানো আর চালানো / Build and run\n"
    "    make          # @NAME@.elf\n"
    "    make iso      # @NAME@.iso — BIOS আর UEFI দুটোতেই বুট হয়\n"
    "    make img      # @NAME@.img — ডিস্ক-ছবি (MBR + FAT32), BIOS আর UEFI\n"
    "    make clean\n"
    "\n"
    "`@NAME@.iso` পেন ড্রাইভে লিখে বা QEMU-তে চালান:\n"
    "\n"
    "    qemu-system-x86_64 -cdrom @NAME@.iso -serial stdio\n"
    "    qemu-system-x86_64 -drive file=@NAME@.img,format=raw -serial stdio\n"
    "\n"
    "ছবির ভেতরে দেখা বা ফাইল রাখা, mount ছাড়াই (help fat-tools) / Look inside the image:\n"
    "\n"
    "    MTOOLSRC=mtools.conf mdir p:/boot\n"
    "\n"
    "পর্দায় \"Hello from @NAME@!\" আসে, serial-এ (COM1) লগ। / The screen says\n"
    "\"Hello from @NAME@!\" and the serial port (COM1) gets a log.\n"
    "\n"
    "## ফাইল / Files\n"
    "- `kernel.c` — kmain(): Limine-এর framebuffer, ফন্ট দিয়ে লেখা, serial।\n"
    "- `linker.ld` — kernel 0xffffffff80000000-এ (higher half)।\n"
    "- `limine.conf` — বুট মেনু। `limine.h` — Limine protocol-এর header।\n"
    "- `font.psf` — rozOS-এর ৮×১৬ কনসোল ফন্ট (DejaVu থেকে; `LICENSE-fonts.txt`)।\n"
    "- `Makefile` — gcc, ld, xorriso, limine; `make img`-এ mtools (mpartition, mformat, mmd, mcopy)।\n"
    "- `mtools.conf` — mtools-এর `p:` = @NAME@.img-এর প্রথম partition।\n"
    "\n"
    "## পরের ধাপ / Next steps\n"
    "GDT আর IDT (exception দেখা), physical memory map (Limine-এর memmap request),\n"
    "paging, timer interrupt, কিবোর্ড। Limine-এর সব request: `limine.h`।\n"
    "rozOS-এর নিজের kernel-ও শেখার জন্য আছে: `/usr/src/rozos` (help kernel)।\n"
    "\n"
    "## Linux-এ / On Linux\n"
    "    make CC=x86_64-elf-gcc LD=x86_64-elf-ld LIMINE=/path/to/limine\n";

static void usage(void)
{
    fprintf(stderr,
            "usage: osdev new NAME     start your own OS: a small kernel in ./NAME\n"
            "                          (screen text + serial log, Limine, make, make iso, make img)\n"
            "       osdev boot [FILE]  put your kernel (default ./FOLDER.elf) in rozOS's boot menu\n"
            "                          (as administrator: runas osdev boot)\n"
            "       osdev boot -l      list;   osdev boot -r NAME   take it out again\n"
            "see: help osdev\n");
}

static int name_ok(const char *n)
{
    size_t i, len = strlen(n);
    if (len < 1 || len > 32 || n[0] == '-' || n[0] == '.') return 0;
    for (i = 0; i < len; i++)
        if (!((n[i] >= 'a' && n[i] <= 'z') || (n[i] >= 'A' && n[i] <= 'Z') || (n[i] >= '0' && n[i] <= '9') ||
              n[i] == '-' || n[i] == '_'))
            return 0;
    return 1;
}

/* টেমপ্লেট লেখা, "@NAME@" → name */
static int write_tpl(const char *dir, const char *file, const char *tpl, const char *name, int mode)
{
    char path[256];
    const char *p = tpl, *q;
    FILE *f;
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    if (!(f = fopen(path, "w"))) { fprintf(stderr, "osdev: %s: %s\n", path, strerror(errno)); return -1; }
    while ((q = strstr(p, "@NAME@"))) {
        fwrite(p, 1, (size_t)(q - p), f);
        fputs(name, f);
        p = q + 6;
    }
    fputs(p, f);
    if (fclose(f) != 0) { fprintf(stderr, "osdev: %s: %s\n", path, strerror(errno)); return -1; }
    chmod(path, (mode_t)mode);
    return 0;
}

static int copy_file(const char *from, const char *dir, const char *file)
{
    char path[256], buf[8192];
    ssize_t n;
    int in, out, ok = 1;
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    if ((in = open(from, O_RDONLY)) < 0) {
        fprintf(stderr, "osdev: %s: %s (is rozOS complete? help osdev)\n", from, strerror(errno));
        return -1;
    }
    if ((out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) {
        fprintf(stderr, "osdev: %s: %s\n", path, strerror(errno));
        close(in);
        return -1;
    }
    while ((n = read(in, buf, sizeof(buf))) > 0)
        if (write(out, buf, (size_t)n) != n) { ok = 0; break; }
    if (n < 0) ok = 0;
    close(in);
    if (close(out) != 0) ok = 0;
    if (!ok) { fprintf(stderr, "osdev: could not copy %s\n", from); return -1; }
    return 0;
}

static int cmd_new(const char *name)
{
    struct stat st;
    if (!name_ok(name)) {
        fprintf(stderr, "osdev: the name may have letters, digits, - and _ (up to 32)\n");
        return 2;
    }
    if (mkdir(name, 0755) < 0) {
        fprintf(stderr, "osdev: %s: %s%s\n", name, strerror(errno),
                errno == EEXIST ? " - nothing changed, choose another name" : "");
        return 1;
    }
    if (write_tpl(name, "kernel.c", T_KERNEL, name, 0644) || write_tpl(name, "linker.ld", T_LINKER, name, 0644) ||
        write_tpl(name, "limine.conf", T_LIMINE_CONF, name, 0644) || write_tpl(name, "Makefile", T_MAKEFILE, name, 0644) ||
        write_tpl(name, "README.md", T_README, name, 0644) || write_tpl(name, "mtools.conf", T_MTOOLS_CONF, name, 0644) ||
        copy_file(LIMINE_H, name, "limine.h") ||
        copy_file(FONT_PSF, name, "font.psf") || copy_file(FONT_LIC, name, "LICENSE-fonts.txt"))
        return 1;
    printf("osdev: made %s/ - kernel.c linker.ld limine.conf limine.h font.psf Makefile README.md mtools.conf\n", name);
    printf("next:\n  cd %s\n  make iso        (%s.iso boots with BIOS and UEFI: pen drive or QEMU)\n", name, name);
    printf("  make img        (%s.img - a disk image, FAT32: BIOS and UEFI)\n", name);   /* ধাপ ৪২aq */
    printf("  runas osdev boot   (or put it in rozOS's own boot menu - no pen drive needed)\n");   /* ধাপ ৪২am */
    if (stat(GCC_BIN, &st) < 0)
        printf("note: gcc is not here (live ISO?). An installed rozOS has gcc and binutils - help gcc\n");
    return 0;
}

/* ---------- ধাপ ৪২am: osdev boot ---------- */
static int read_list(char names[OS_MAX][40])
{
    FILE *f = fopen(OS_LIST, "r");
    char line[64];
    int n = 0;
    if (!f) return 0;
    while (n < OS_MAX && fgets(line, sizeof(line), f)) {
        line[strcspn(line, "\r\n ")] = 0;
        if (name_ok(line)) snprintf(names[n++], 40, "%s", line);
    }
    fclose(f);
    return n;
}

static int write_list(char names[OS_MAX][40], int n)
{
    FILE *f = fopen(OS_LIST, "w");
    int i;
    if (!f) { fprintf(stderr, "osdev: %s: %s\n", OS_LIST, strerror(errno)); return -1; }
    for (i = 0; i < n; i++) fprintf(f, "%s\n", names[i]);
    return fclose(f) == 0 ? 0 : -1;
}

static int menu(void)                            /* kinstall -m: মেনু নতুন করে, আমাদের এন্ট্রিসহ */
{
    char *av[] = { "/bin/kinstall", "-m", NULL };
    int st = -1;
    pid_t c = fork();
    if (c == 0) { execv(av[0], av); _exit(127); }
    if (c < 0 || waitpid(c, &st, 0) != c || !WIFEXITED(st) || WEXITSTATUS(st)) {
        fprintf(stderr, "osdev: kinstall -m did not work - the boot menu is unchanged\n");
        return -1;
    }
    sync();
    return 0;
}

static int boot_ready(void)
{
    struct stat st;
    if (geteuid() != 0) {
        fprintf(stderr, "osdev: the boot menu belongs to the administrator - run: runas osdev boot ...\n");
        return -1;
    }
    if (stat(BOOT_CONF, &st) < 0) {
        fprintf(stderr, "osdev: no boot partition on /boot (live ISO?) - an installed rozOS has one; or: make iso\n");
        return -1;
    }
    mkdir(OS_DIR, 0755);
    return 0;
}

static int boot_list(void)
{
    char names[OS_MAX][40];
    int i, n = read_list(names);
    if (!n) { printf("no own kernels in the boot menu (osdev boot in your project folder)\n"); return 0; }
    for (i = 0; i < n; i++) printf("  My OS: %s   %s/%s.elf\n", names[i], OS_DIR, names[i]);
    return 0;
}

static int boot_remove(const char *name)
{
    char names[OS_MAX][40], path[128];
    int i, j, n;
    if (!name_ok(name)) { fprintf(stderr, "osdev: bad name %s\n", name); return 2; }
    if (boot_ready() < 0) return 1;
    n = read_list(names);
    for (i = j = 0; i < n; i++) if (strcmp(names[i], name)) memmove(names[j++], names[i], 40);
    if (j == n) { fprintf(stderr, "osdev: %s is not in the boot menu (osdev boot -l)\n", name); return 1; }
    if (write_list(names, j) < 0) return 1;
    snprintf(path, sizeof(path), "%s/%s.elf", OS_DIR, name);
    unlink(path);
    if (menu() < 0) return 1;
    printf("osdev: %s is out of the boot menu\n", name);
    return 0;
}

static int boot_add(const char *file)
{
    char def[300], cwd[256], name[64], path[128], names[OS_MAX][40], buf[8192];
    unsigned char h[64];
    const char *b, *dot;
    struct stat st;
    int in, out, i, n, ok = 1;
    ssize_t k;
    if (!file) {                                 /* এই ফোল্ডারের নাম = প্রজেক্টের নাম (osdev new) */
        if (!getcwd(cwd, sizeof(cwd))) { perror("osdev"); return 1; }
        b = strrchr(cwd, '/');
        snprintf(def, sizeof(def), "%s.elf", b ? b + 1 : cwd);
        file = def;
    }
    b = strrchr(file, '/');
    b = b ? b + 1 : file;
    dot = strrchr(b, '.');
    if (!dot || strcmp(dot, ".elf") || dot == b || (size_t)(dot - b) >= sizeof(name)) {
        fprintf(stderr, "osdev: %s - give the kernel file, NAME.elf (make builds it)\n", file);
        return 2;
    }
    snprintf(name, sizeof(name), "%.*s", (int)(dot - b), b);
    if (!name_ok(name)) { fprintf(stderr, "osdev: the name may have letters, digits, - and _ (up to 32)\n"); return 2; }
    if ((in = open(file, O_RDONLY)) < 0) {
        fprintf(stderr, "osdev: %s: %s%s\n", file, strerror(errno), errno == ENOENT ? " (run make first)" : "");
        return 1;
    }
    /* ELF64, x86-64, executable, entry higher half-এ (Limine-এর kernel) */
    if (fstat(in, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 64 || st.st_size > OS_MAXSZ ||
        read(in, h, sizeof(h)) != (ssize_t)sizeof(h) || memcmp(h, "\177ELF", 4) || h[4] != 2 || h[16] != 2 || h[18] != 62 ||
        *(unsigned long long *)(h + 24) < 0xffffffff80000000ull) {
        fprintf(stderr, "osdev: %s is not a Limine kernel (x86-64 ELF at 0xffffffff80000000, below 64 MB)\n", file);
        close(in);
        return 1;
    }
    if (boot_ready() < 0) { close(in); return 1; }
    n = read_list(names);
    for (i = 0; i < n && strcmp(names[i], name); i++) { }
    if (i == n && n >= OS_MAX) { fprintf(stderr, "osdev: already %d kernels - osdev boot -r one first\n", OS_MAX); close(in); return 1; }
    snprintf(path, sizeof(path), "%s/%s.elf", OS_DIR, name);
    if ((out = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0) {
        fprintf(stderr, "osdev: %s: %s\n", path, strerror(errno));
        close(in);
        return 1;
    }
    lseek(in, 0, SEEK_SET);
    while ((k = read(in, buf, sizeof(buf))) > 0) if (write(out, buf, (size_t)k) != k) { ok = 0; break; }
    if (k < 0) ok = 0;
    close(in);
    if (close(out) != 0) ok = 0;
    if (!ok) { fprintf(stderr, "osdev: could not write %s\n", path); unlink(path); return 1; }
    if (i == n) { snprintf(names[n++], 40, "%s", name); if (write_list(names, n) < 0) return 1; }
    if (menu() < 0) return 1;
    printf("osdev: \"My OS: %s (osdev)\" is at the end of the boot menu (%s)\n"
           "  reboot and choose it with the arrow keys; rozOS stays the default, so the next start is rozOS again\n"
           "  take it out: runas osdev boot -r %s\n", name, path, name);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 3 && !strcmp(argv[1], "new")) return cmd_new(argv[2]);
    if (argc >= 2 && !strcmp(argv[1], "boot")) {   /* ধাপ ৪২am */
        if (argc == 2) return boot_add(NULL);
        if (argc == 3 && !strcmp(argv[2], "-l")) return boot_list();
        if (argc == 4 && !strcmp(argv[2], "-r")) return boot_remove(argv[3]);
        if (argc == 3 && argv[2][0] != '-') return boot_add(argv[2]);
    }
    usage();
    return argc == 1 || (argc == 2 && (!strcmp(argv[1], "--help") || !strcmp(argv[1], "-h"))) ? 0 : 2;
}

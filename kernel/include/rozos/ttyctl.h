/* rozOS — টার্মিনালের নিয়ন্ত্রণ (ধাপ ১৪): foreground process group, Ctrl+C → SIGINT,
 * termios-এর ISIG বিট, মাপ। কনসোল (/dev/console) আর প্রতিটা PTY-র একটা করে।
 *
 * নিয়ম: Ctrl+C (0x03) এলে — ISIG চালু থাকলে — foreground গ্রুপকে SIGINT। বাইটটাও
 * পড়ার জন্য থাকে (shell SIGINT উপেক্ষা করে আর বাইট দেখে লাইন বাতিল করে)। এডিটরের মতো
 * প্রোগ্রাম ISIG বন্ধ করে (tcsetattr) Ctrl+C-কে নিজের কাজে (copy) লাগায়।
 * TIOCSPGRP (shell নতুন কাজ সামনে আনলে) ISIG আবার চালু করে — তাই কোনো প্রোগ্রাম বন্ধ
 * না করে চলে গেলেও Ctrl+C হারায় না।
 *
 * ধাপ ৩৮প: line discipline — ICANON (লাইন ধরে পড়া: Backspace, Ctrl+U, Ctrl+W, Ctrl+D = শেষ) আর
 * ECHO (টাইপ করা অক্ষর দেখানো), Linux-এর মতো। পড়ার সময় হয় (ttyctl_read): ড্রাইভার একটা করে বাইট দেয়,
 * echo ড্রাইভারের লেখার পথে যায়। নতুন pty শুরু হয় "cooked"-এ (scanf/fgets-এর প্রোগ্রামে লেখা দেখা যায়);
 * কনসোল আর serial আগের মতো শুধু ISIG ("raw") দিয়ে (বুটের সময় init/rozwm সরাসরি পড়ে)। TIOCSPGRP
 * (shell কাজ সামনে আনলে) আগের ISIG-এর মতো সবটাই সাধারণ cooked-এ ফেরায়। নিজে কী ধরে ধরে পড়া প্রোগ্রাম
 * (shell, edit, menu …) ICANON/ECHO বন্ধ করে (tcsetattr) — তখন সব আগের মতোই। গ্রাফিক্স মোডে (fb0-এর মালিক)
 * কনসোল নিজে থেকেই raw, মালিক শেষ হলে আগের অবস্থা। */
#ifndef ROZOS_TTYCTL_H
#define ROZOS_TTYCTL_H

#include <stdint.h>
#include <stddef.h>

#define TCGETS      0x5401
#define TCSETS      0x5402
#define TCSETSW     0x5403
#define TCSETSF     0x5404
#define TIOCSCTTY   0x540E
#define TIOCGPGRP   0x540F
#define TIOCSPGRP   0x5410
#define TIOCGWINSZ  0x5413
#define TIOCSWINSZ  0x5414
#define TIOCNOTTY   0x5422

#define TTY_ISIG    0x0001       /* termios c_lflag-এর বিট (Linux-এর মতো) */
#define TTY_ICANON  0x0002       /* ধাপ ৩৮প */
#define TTY_ECHO    0x0008
#define TTY_ECHOE   0x0010
#define TTY_ECHOK   0x0020
#define TTY_IEXTEN  0x8000
#define TTY_ICRNL   0x0100       /* c_iflag: '\r' → '\n' */
#define TTY_TIO     60           /* rozlibc-এর struct termios-এর মাপ (TCGETS/TCSETS) */
#define TTY_LINE    1024         /* এক লাইনে সর্বোচ্চ */
#define TTY_HUP     (-1000)      /* ttyctl_read-এর getc: অন্য মুখ বন্ধ (আর কিছু আসবে না) */

struct ttyctl {
    int fg_pgid;                 /* 0 = কেউ না */
    uint32_t lflag;              /* ISIG, ধাপ ৩৮প: ICANON, ECHO, ECHOE, ECHOK (tio-র c_lflag-এর কপি) */
    uint16_t rows, cols;         /* PTY-র মাপ (কনসোলের মাপ sys_fs.c নিজে রাখে) */
    /* ধাপ ৩৮প: line discipline */
    uint8_t tio[TTY_TIO];        /* প্রোগ্রাম যা বসিয়েছে (iflag 0, oflag 4, cflag 8, lflag 12, c_cc 17…) */
    char line[TTY_LINE];         /* এখন লেখা হচ্ছে এমন লাইন */
    char rd[TTY_LINE];           /* শেষ হওয়া লাইন — পাঠককে দেওয়া বাকি */
    uint16_t line_len, rd_pos, rd_len;
    uint8_t esc;                 /* ESC-এর ক্রম (তীর-কী) বাদ দেওয়ার অবস্থা */
    volatile uint8_t flush;      /* Ctrl+C-এর signal গেছে — অর্ধেক লাইন বাদ */
    uint8_t gfx_saved;           /* গ্রাফিক্স মোডে raw করার আগে ICANON/ECHO ছিল কিনা */
    uint32_t gfx_lflag;
};

/* নতুন টার্মিনাল: cooked (ISIG ICANON ECHO ECHOE ECHOK IEXTEN, ICRNL) — pty */
void ttyctl_init(struct ttyctl *t);
/* ধাপ ৩৮প: কনসোল/serial — শুধু ISIG (আগের মতো raw); বাকি মান cooked-এর মতো রাখা */
void ttyctl_init_raw(struct ttyctl *t);
/* ধাপ ৩৮প: ICANON বা ECHO চালু কিনা (তখন ড্রাইভার ttyctl_read দিয়ে পড়ে) */
int  ttyctl_cooked(const struct ttyctl *t);
/* ধাপ ৩৮প: cooked পড়া। getc = একটা বাইট (অপেক্ষা করে), TTY_HUP বা -EINTR; echo = টার্মিনালে লেখা */
int64_t ttyctl_read(struct ttyctl *t, void *buf, size_t len, int (*getc)(void *ctx),
                    void (*echo)(void *ctx, const char *s, size_t n), void *ctx);
/* ধাপ ৩৮প: raw পড়ার আগে — ICANON বন্ধ করার সময় অর্ধেক/তৈরি লাইন থাকলে সেটা আগে (নইলে 0) */
size_t ttyctl_take_pending(struct ttyctl *t, void *buf, size_t len);
/* ধাপ ৩৮প: poll — পড়ার মতো তৈরি লাইন আছে কিনা; c = আসা বাইট লাইনের শেষ কিনা */
int  ttyctl_has_pending(const struct ttyctl *t);
int  ttyctl_is_eol(const struct ttyctl *t, unsigned char c);
/* ধাপ ৩৮প: গ্রাফিক্স মোড (fbdev) — on: raw (আগেরটা মনে রাখা), off: আগের অবস্থা */
void ttyctl_graphics(struct ttyctl *t, int on);
/* ইনপুটে একটা বাইট এল: 0x03 হলে আর ISIG চালু থাকলে SIGINT পাঠায়। ফেরত 1 = কেউ
 * signal পেয়েছে, বাইটটা ফেলে দাও (নইলে shell পরে আবার "^C" দেখত); 0 = বাইট রাখো */
int  ttyctl_input(struct ttyctl *t, unsigned char c);
/* ধাপ ৩৪ঙ-১: ইন্টারাপ্ট/টিক থেকে — একই ফেরত মান, signal পাঠানো kworker-এ */
int  ttyctl_input_irq(struct ttyctl *t, unsigned char c);
/* টার্মিনাল বন্ধ: foreground গ্রুপে SIGHUP */
void ttyctl_hangup(struct ttyctl *t);
/* pgrp/termios-এর ioctl; না চিনলে -ENOTTY (ডাকা ফাংশন বাকিগুলো দেখে)
 * copy_in/copy_out = copy_from_user/copy_to_user */
int  ttyctl_ioctl(struct ttyctl *t, uint64_t req, uint64_t arg,
                  int (*copy_in)(void *, const void *, size_t),
                  int (*copy_out)(void *, const void *, size_t));

struct ttyctl *console_ttyctl(void);   /* devfs.c */
struct ttyctl *serial_ttyctl(void);    /* /dev/serial0 */

#endif

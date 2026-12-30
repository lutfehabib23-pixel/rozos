/* rozOS — টার্মিনালের নিয়ন্ত্রণ (ধাপ ১৪), rozos/ttyctl.h দেখুন */

#include <stdint.h>
#include <stddef.h>
#include <rozos/ttyctl.h>
#include <rozos/proc.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/irqwork.h>

/* ধাপ ৩৮প: termios-এর জায়গা (rozlibc-এর struct termios: iflag oflag cflag lflag, c_line, c_cc[32]) */
#define TIO_IFLAG 0
#define TIO_LFLAG 12
#define TIO_CC    17
#define V_ERASE   2
#define V_KILL    3
#define V_EOF     4
#define V_WERASE  14
#define LFLAG_SANE (TTY_ISIG | TTY_ICANON | TTY_ECHO | TTY_ECHOE | TTY_ECHOK | TTY_IEXTEN)

static uint32_t tio_u32(const struct ttyctl *t, int off)
{
    uint32_t v;
    memcpy(&v, t->tio + off, 4);
    return v;
}

static void set_lflag(struct ttyctl *t, uint32_t lf)
{
    t->lflag = lf;
    memcpy(t->tio + TIO_LFLAG, &lf, 4);
}

static void line_reset(struct ttyctl *t)
{
    t->line_len = t->rd_pos = t->rd_len = 0;
    t->esc = 0;
    t->flush = 0;
}

/* সাধারণ ("sane") মান: Linux-এর `stty sane`-এর মতো */
static void tio_sane(struct ttyctl *t)
{
    static const uint8_t cc[17] = { 3, 0x1c, 0x7f, 0x15, 4, 0, 1, 0, 0x11, 0x13, 0x1a, 0, 0x12, 0x0f, 0x17, 0x16, 0 };
    uint32_t iflag = TTY_ICRNL, oflag = 0x5 /* OPOST|ONLCR */, cflag = 0xB0 /* CS8|CREAD */;
    memset(t->tio, 0, sizeof(t->tio));
    memcpy(t->tio + 0, &iflag, 4);
    memcpy(t->tio + 4, &oflag, 4);
    memcpy(t->tio + 8, &cflag, 4);
    memcpy(t->tio + TIO_CC, cc, sizeof(cc));
    set_lflag(t, LFLAG_SANE);
}

void ttyctl_init(struct ttyctl *t)
{
    memset(t, 0, sizeof(*t));
    tio_sane(t);                         /* ধাপ ৩৮প: নতুন pty cooked (আগে শুধু ISIG) */
    t->rows = 24;
    t->cols = 80;
}

void ttyctl_init_raw(struct ttyctl *t)
{
    ttyctl_init(t);
    set_lflag(t, TTY_ISIG);              /* কনসোল/serial: আগের মতো */
}

int ttyctl_cooked(const struct ttyctl *t)
{
    return (t->lflag & (TTY_ICANON | TTY_ECHO)) != 0;
}

int ttyctl_input(struct ttyctl *t, unsigned char c)
{
    if (c == 0x03 && (t->lflag & TTY_ISIG) && t->fg_pgid > 0) {
        int r = proc_kill_group(t->fg_pgid, SIGINT) > 0;
        if (r) t->flush = 1;             /* ধাপ ৩৮প: অর্ধেক লেখা লাইন বাদ (Linux-এর মতো) */
        return r;
    }
    return 0;
}

/* ধাপ ৩৪ঙ-১: ইন্টারাপ্ট/টিক থেকে (কিবোর্ড, serial) — ফেরত মান আগের মতো এখনই (কী ফেলা হবে কিনা),
 * কিন্তু SIGINT পাঠানো kworker-এ, সাধারণ কার্নেল প্রসঙ্গে। pty (প্রসেস প্রসঙ্গ) আগের ttyctl_input-ই */
static void intr_work(uint64_t pgid)
{
    proc_kill_group((int)pgid, SIGINT);
}

int ttyctl_input_irq(struct ttyctl *t, unsigned char c)
{
    int pg;
    if (c != 0x03 || !(t->lflag & TTY_ISIG) || t->fg_pgid <= 0) return 0;
    pg = t->fg_pgid;
    if (proc_group_would_take(pg, SIGINT) <= 0) return 0;
    t->flush = 1;                        /* ধাপ ৩৮প */
    if (irqwork_queue(intr_work, (uint64_t)pg) < 0) {
        return proc_kill_group(pg, SIGINT) > 0;  /* সারি ভরা (খুব বিরল): আগের মতো সরাসরি */
    }
    return 1;
}

void ttyctl_hangup(struct ttyctl *t)
{
    if (t->fg_pgid > 0) proc_kill_group(t->fg_pgid, SIGHUP);
}

int ttyctl_ioctl(struct ttyctl *t, uint64_t req, uint64_t arg,
                 int (*copy_in)(void *, const void *, size_t),
                 int (*copy_out)(void *, const void *, size_t))
{
    if (req == TIOCSPGRP) {
        int32_t pg;
        if (copy_in(&pg, (const void *)(uintptr_t)arg, sizeof(pg)) < 0) return -EFAULT;
        if (pg < 0) return -EINVAL;
        /* ধাপ ৪২ণ: root ছাড়া কেউ শুধু নিজের গ্রুপ সামনে আনে; নইলে নিজের pty-তে root-এর গ্রুপ বসিয়ে Ctrl+C লিখে
         * (বা pty বন্ধ করে) তাকে থামানো যেত — kill() যা দেয় না */
        if (proc_group_foreign(pg)) return -EPERM;
        t->fg_pgid = pg;
        /* নতুন কাজ সামনে: Ctrl+C আবার চালু; ধাপ ৩৮প: লাইন ধরে পড়া আর echo-ও (আগের প্রোগ্রাম raw রেখে গেলেও) */
        tio_sane(t);
        line_reset(t);
        return 0;
    }
    if (req == TIOCGPGRP) {
        int32_t pg = t->fg_pgid;
        return copy_out((void *)(uintptr_t)arg, &pg, sizeof(pg));
    }
    if (req == TCGETS) {
        /* ধাপ ৩৮প: প্রোগ্রাম যা বসিয়েছিল তার পুরোটা (আগে শুধু lflag, বাকি শূন্য) */
        return copy_out((void *)(uintptr_t)arg, t->tio, sizeof(t->tio));
    }
    if (req == TCSETS || req == TCSETSW || req == TCSETSF) {
        uint8_t tio[TTY_TIO];
        uint32_t lf;
        if (copy_in(tio, (const void *)(uintptr_t)arg, sizeof(tio)) < 0) return -EFAULT;
        memcpy(&lf, tio + TIO_LFLAG, 4);
        if ((t->lflag & TTY_ICANON) && !(lf & TTY_ICANON) && t->line_len && t->rd_pos >= t->rd_len) {
            /* লাইন ধরে পড়া বন্ধ হলো — অর্ধেক লেখা অংশ হারায় না, raw পাঠক আগে পায় */
            memcpy(t->rd, t->line, t->line_len);
            t->rd_pos = 0;
            t->rd_len = t->line_len;
            t->line_len = 0;
        }
        memcpy(t->tio, tio, sizeof(tio));
        t->lflag = lf;
        if (req == TCSETSF) line_reset(t);
        return 0;
    }
    if (req == TIOCSCTTY || req == TIOCNOTTY) {
        return 0;
    }
    return -ENOTTY;
}

/* ================= ধাপ ৩৮প: line discipline ================= */

static unsigned char cc_of(const struct ttyctl *t, int i, unsigned char def)
{
    unsigned char c = t->tio[TIO_CC + i];
    return c ? c : def;
}

int ttyctl_is_eol(const struct ttyctl *t, unsigned char c)
{
    return c == '\n' || (c == '\r' && (tio_u32(t, TIO_IFLAG) & TTY_ICRNL)) || c == cc_of(t, V_EOF, 4);
}

int ttyctl_has_pending(const struct ttyctl *t)
{
    return t->rd_pos < t->rd_len;
}

size_t ttyctl_take_pending(struct ttyctl *t, void *buf, size_t len)
{
    size_t n = (size_t)(t->rd_len - t->rd_pos);
    if (t->rd_pos >= t->rd_len) return 0;
    if (n > len) n = len;
    memcpy(buf, t->rd + t->rd_pos, n);
    t->rd_pos = (uint16_t)(t->rd_pos + n);
    if (t->rd_pos >= t->rd_len) t->rd_pos = t->rd_len = 0;
    return n;
}

/* লাইনের শেষ অক্ষর মোছা (UTF-8: পুরো অক্ষর), echo-তে একঘর পেছনে */
static void erase_char(struct ttyctl *t, void (*echo)(void *, const char *, size_t), void *ctx)
{
    if (!t->line_len) return;
    do {
        t->line_len--;
    } while (t->line_len && ((unsigned char)t->line[t->line_len] & 0xC0) == 0x80);
    if (t->lflag & TTY_ECHO) echo(ctx, (t->lflag & TTY_ECHOE) ? "\b \b" : "\b", (t->lflag & TTY_ECHOE) ? 3 : 1);
}

static void submit(struct ttyctl *t)
{
    memcpy(t->rd, t->line, t->line_len);
    t->rd_pos = 0;
    t->rd_len = t->line_len;
    t->line_len = 0;
}

int64_t ttyctl_read(struct ttyctl *t, void *buf, size_t len, int (*getc)(void *ctx),
                    void (*echo)(void *ctx, const char *s, size_t n), void *ctx)
{
    if (len == 0) return 0;
    if (t->flush) line_reset(t);
    if (t->rd_pos < t->rd_len) return (int64_t)ttyctl_take_pending(t, buf, len);
    if (!(t->lflag & TTY_ICANON)) {
        /* শুধু ECHO: আগের মতো এক এক বাইট, সাথে দেখানো */
        int c = getc(ctx);
        char ch;
        if (c == TTY_HUP) return 0;
        if (c < 0) return c;
        if (c == '\r' && (tio_u32(t, TIO_IFLAG) & TTY_ICRNL)) c = '\n';
        ch = (char)c;
        if (t->lflag & TTY_ECHO) echo(ctx, &ch, 1);
        *(char *)buf = ch;
        return 1;
    }
    for (;;) {
        int c = getc(ctx);
        unsigned char ch;
        if (c < 0 && c != TTY_HUP) return c;   /* অর্ধেক লাইন থেকে যায় */
        if (t->flush) line_reset(t);
        if (c == TTY_HUP) {
            if (!t->line_len) return 0;
            submit(t);
            return (int64_t)ttyctl_take_pending(t, buf, len);
        }
        ch = (unsigned char)c;
        if (t->esc) {                    /* ESC [ … শেষ অক্ষর — তীর-কী ইত্যাদি লাইনে ঢোকে না */
            if (t->esc == 1) t->esc = (ch == '[' || ch == 'O') ? 2 : 0;
            else if ((ch >= 0x40 && ch <= 0x7E)) t->esc = 0;
            continue;
        }
        if (ch == 0x1B) { t->esc = 1; continue; }
        if (ch == '\r' && (tio_u32(t, TIO_IFLAG) & TTY_ICRNL)) ch = '\n';
        if (ch == cc_of(t, V_ERASE, 0x7f) || ch == 0x7f || ch == 0x08) {
            erase_char(t, echo, ctx);
            continue;
        }
        if (ch == cc_of(t, V_KILL, 0x15)) {
            while (t->line_len) erase_char(t, echo, ctx);
            continue;
        }
        if (ch == cc_of(t, V_WERASE, 0x17) && (t->lflag & TTY_IEXTEN)) {
            while (t->line_len && t->line[t->line_len - 1] == ' ') erase_char(t, echo, ctx);
            while (t->line_len && t->line[t->line_len - 1] != ' ') erase_char(t, echo, ctx);
            continue;
        }
        if (ch == cc_of(t, V_EOF, 4)) {   /* Ctrl+D: লাইন যেমন আছে তেমন; ফাঁকা লাইনে = শেষ (EOF) */
            if (!t->line_len) return 0;
            submit(t);
            return (int64_t)ttyctl_take_pending(t, buf, len);
        }
        if (ch == '\n') {
            if (t->line_len < TTY_LINE) t->line[t->line_len++] = '\n';
            if (t->lflag & TTY_ECHO) echo(ctx, "\n", 1);
            submit(t);
            return (int64_t)ttyctl_take_pending(t, buf, len);
        }
        if (ch < 0x20 && ch != '\t') continue;   /* অন্য নিয়ন্ত্রণ-অক্ষর লাইনে নয় */
        if (t->line_len >= TTY_LINE - 1) continue;   /* '\n'-এর জায়গা রেখে */
        t->line[t->line_len++] = (char)ch;
        if (t->lflag & TTY_ECHO) echo(ctx, (const char *)&ch, 1);
    }
}

void ttyctl_graphics(struct ttyctl *t, int on)
{
    if (on) {
        if (t->gfx_saved) return;
        t->gfx_saved = 1;
        t->gfx_lflag = t->lflag;
        set_lflag(t, t->lflag & ~(uint32_t)(TTY_ICANON | TTY_ECHO));
    } else if (t->gfx_saved) {
        t->gfx_saved = 0;
        set_lflag(t, (t->lflag & ~(uint32_t)(TTY_ICANON | TTY_ECHO)) | (t->gfx_lflag & (TTY_ICANON | TTY_ECHO)));
        line_reset(t);
    }
}

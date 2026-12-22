/* rozlibc — termios.h (ধাপ ১৪, ছোট রূপ)
 * ISIG: চালু থাকলে Ctrl+C foreground প্রোগ্রামকে SIGINT দেয়। এডিটরের মতো যারা Ctrl+C নিজে চায়
 * তারা ISIG বন্ধ করে:
 *   struct termios t; tcgetattr(0, &t); t.c_lflag &= ~ISIG; tcsetattr(0, TCSANOW, &t);
 * ধাপ ৩৮প: ICANON (লাইন ধরে পড়া: Backspace, Ctrl+U, Ctrl+W, Ctrl+D) আর ECHO (লেখা দেখানো) এখন
 * কার্নেল সত্যিই করে — নতুন pty আর shell-এর চালানো প্রোগ্রাম এভাবেই শুরু হয়। কী ধরে ধরে পড়তে
 * cfmakeraw বা ICANON/ECHO বন্ধ (rozos.h-এর rozos_tty_raw)। c_cc-এর VERASE VKILL VEOF VWERASE মানে রাখে;
 * বাকি ফিল্ড Linux-এর মাপে, যাতে বাইরের কোড কম্পাইল হয়। */
#ifndef _TERMIOS_H
#define _TERMIOS_H
#ifdef __cplusplus
extern "C" {
#endif

#include <_rozlibc.h>

typedef unsigned int tcflag_t;
typedef unsigned char cc_t;
typedef unsigned int speed_t;

#define NCCS 32
struct termios {
    tcflag_t c_iflag, c_oflag, c_cflag, c_lflag;
    cc_t c_line;
    cc_t c_cc[NCCS];
    speed_t c_ispeed, c_ospeed;
};

/* c_lflag */
#define ISIG    0000001
#define ICANON  0000002
#define ECHO    0000010
#define ECHOE   0000020
#define ECHOK   0000040
#define ECHONL  0000100
#define IEXTEN  0100000
/* ধাপ ৩২ক: c_iflag / c_oflag / c_cflag — শুধু মান (Linux-এর); কার্নেল এগুলো ব্যবহার করে না */
#define IGNBRK  0000001
#define BRKINT  0000002
#define IGNPAR  0000004
#define PARMRK  0000010
#define INPCK   0000020
#define ISTRIP  0000040
#define INLCR   0000100
#define IGNCR   0000200
#define ICRNL   0000400
#define IXON    0002000
#define IXOFF   0010000
#define OPOST   0000001
#define ONLCR   0000004
#define CSIZE   0000060
#define CS8     0000060
#define CSTOPB  0000100
#define CREAD   0000200
#define PARENB  0000400
#define CLOCAL  0004000
#define TOSTOP  0000400
/* c_cc */
#define VINTR 0
#define VQUIT 1
#define VERASE 2                  /* ধাপ ৩৮প */
#define VKILL 3
#define VEOF  4
#define VMIN  6
#define VTIME 5
#define VWERASE 14
/* tcsetattr */
#define TCSANOW   0
#define TCSADRAIN 1
#define TCSAFLUSH 2

int   tcgetattr(int fd, struct termios *t);
int   tcsetattr(int fd, int action, const struct termios *t);
void  cfmakeraw(struct termios *t);
pid_t tcgetpgrp(int fd);
int   tcsetpgrp(int fd, pid_t pgrp);

#ifdef __cplusplus
}
#endif
#endif

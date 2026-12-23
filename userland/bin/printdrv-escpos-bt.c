/* printdrv-escpos-bt — rozOS-এর প্রথম প্রিন্টার ড্রাইভার (ধাপ ৩৮ব)
 *
 * ৫৮ মিমি Bluetooth thermal প্রিন্টার (ESC/POS "GS v 0" raster — YHK-182A/WalkPrint ইত্যাদি)।
 * `print` আর Print অ্যাপ একে চালায়; নিজে হাতে চালানোর দরকার নেই।
 *
 *   printdrv-escpos-bt info
 *       → key=value: name, dots, dpi, paper, color, connection
 *   printdrv-escpos-bt print DEVICE FILE.pbm [density=N] [rate=N] [copies=N]
 *       → ১-বিট PBM (P4, যেকোনো চওড়া — ৩৮৪-এর বেশি হলে ডান দিক কাটা) ESC/POS-এ বদলে
 *         `bt raw DEVICE RATE JOB` দিয়ে পাঠায়। অগ্রগতি stdout-এ। ফেরত ০ = ছাপা হলো।
 *
 * কাজের বাইট ৩৮ফ-এর print-এর মতোই: [1D 49 F0 nn] 1B 40, ২৫৬ লাইন করে 1D 76 30 00 30 00 nL nH + ডট, শেষে 0A×৪।
 * নতুন ড্রাইভার = একই দুই কমান্ডের আরেকটা প্রোগ্রাম (/usr/lib/print/NAME বা /bin/printdrv-NAME)। help print দেখো।
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/wait.h>

#define DOTS     384
#define ROWBYTES (DOTS / 8)
#define MAXROWS  200000

static int read_num(FILE *f)
{
    int c, v = 0, any = 0;
    for (;;) {                                            /* ফাঁকা আর # মন্তব্য বাদ */
        c = fgetc(f);
        if (c == '#') { while (c != '\n' && c != EOF) c = fgetc(f); continue; }
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') continue;
        break;
    }
    while (c >= '0' && c <= '9') { v = v * 10 + (c - '0'); any = 1; if (v > 10000000) return -1; c = fgetc(f); }
    return any ? v : -1;                                  /* শেষের একটা ফাঁকা খাওয়া হলো */
}

static void put_job(FILE *o, const unsigned char *bits, int rows, int density)
{
    int y = 0;
    if (density > 0) { fputc(0x1D, o); fputc(0x49, o); fputc(0xF0, o); fputc(density & 255, o); }
    fputc(0x1B, o); fputc(0x40, o);                       /* ESC @ */
    while (y < rows) {
        int n = rows - y > 256 ? 256 : rows - y;
        unsigned char h[8] = { 0x1D, 0x76, 0x30, 0x00, ROWBYTES & 255, ROWBYTES >> 8, 0, 0 };
        h[6] = (unsigned char)(n & 255); h[7] = (unsigned char)(n >> 8);
        fwrite(h, 1, 8, o);
        fwrite(bits + (size_t)y * ROWBYTES, 1, (size_t)n * ROWBYTES, o);
        y += n;
    }
    fputs("\n\n\n\n", o);
}

int main(int argc, char **argv)
{
    const char *dev, *in;
    int density = 0, rate = 10000, copies = 1, w, h, y, i, inb, rc = 1, k;
    unsigned char *bits, *line;
    char job[64], rs[24];
    FILE *f, *o;
    pid_t pid;

    if (argc >= 2 && !strcmp(argv[1], "info")) {
        printf("name=58 mm Bluetooth thermal printer (ESC/POS)\n"
               "dots=%d\ndpi=203\npaper=58mm roll\ncolor=0\nconnection=bluetooth\n", DOTS);
        return 0;
    }
    if (argc < 4 || strcmp(argv[1], "print")) {
        fprintf(stderr, "usage: printdrv-escpos-bt info | print DEVICE FILE.pbm [density=N] [rate=N] [copies=N]\n");
        return 2;
    }
    dev = argv[2]; in = argv[3];
    for (i = 4; i < argc; i++) {
        if (!strncmp(argv[i], "density=", 8)) density = atoi(argv[i] + 8);
        else if (!strncmp(argv[i], "rate=", 5)) rate = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "copies=", 7)) copies = atoi(argv[i] + 7);
    }
    if (density < 0 || density > 255) density = 0;
    if (rate < 500) rate = 500;
    if (rate > 200000) rate = 200000;
    if (copies < 1) copies = 1;
    if (copies > 50) copies = 50;

    f = fopen(in, "rb");
    if (!f) { fprintf(stderr, "printdrv-escpos-bt: cannot open %s: %s\n", in, strerror(errno)); return 1; }
    if (fgetc(f) != 'P' || fgetc(f) != '4' || (w = read_num(f)) <= 0 || (h = read_num(f)) <= 0 || h > MAXROWS) {
        fprintf(stderr, "printdrv-escpos-bt: %s is not a 1-bit PBM (P4) picture\n", in);
        fclose(f);
        return 1;
    }
    inb = (w + 7) / 8;
    bits = (unsigned char *)calloc((size_t)h, ROWBYTES);
    line = (unsigned char *)malloc((size_t)inb);
    if (!bits || !line) { fprintf(stderr, "printdrv-escpos-bt: out of memory\n"); fclose(f); return 1; }
    for (y = 0; y < h; y++) {                             /* চওড়া ৩৮৪-এর কম হলে বাঁয়ে, বেশি হলে ডান কাটা */
        if (fread(line, 1, (size_t)inb, f) != (size_t)inb) { fprintf(stderr, "printdrv-escpos-bt: %s is cut short\n", in); fclose(f); return 1; }
        memcpy(bits + (size_t)y * ROWBYTES, line, (size_t)(inb < ROWBYTES ? inb : ROWBYTES));
        if (w < DOTS && (w & 7)) bits[(size_t)y * ROWBYTES + (size_t)(inb - 1)] &= (unsigned char)(0xFF << (8 - (w & 7)));
    }
    fclose(f);

    snprintf(job, sizeof job, "/tmp/.printjob-%d.bin", (int)getpid());
    o = fopen(job, "wb");
    if (!o) { fprintf(stderr, "printdrv-escpos-bt: cannot write %s: %s\n", job, strerror(errno)); return 1; }
    for (k = 0; k < copies; k++) put_job(o, bits, h, k ? 0 : density);
    if (fclose(o) != 0) { fprintf(stderr, "printdrv-escpos-bt: cannot write %s\n", job); unlink(job); return 1; }
    free(bits); free(line);

    snprintf(rs, sizeof rs, "%d", rate);
    printf("Connecting to %s...\n", dev);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        execl("/bin/bt", "bt", "raw", dev, rs, job, (char *)NULL);
        fprintf(stderr, "printdrv-escpos-bt: cannot run bt: %s\n", strerror(errno));
        _exit(127);
    }
    if (pid > 0) {
        int st = 0;
        if (waitpid(pid, &st, 0) == pid && WIFEXITED(st)) rc = WEXITSTATUS(st);
    } else fprintf(stderr, "printdrv-escpos-bt: fork: %s\n", strerror(errno));
    unlink(job);
    return rc ? 1 : 0;
}

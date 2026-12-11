/* rozOS — rec: মাইক (বা line in) থেকে WAV-এ রেকর্ড (ধাপ ৩৩ছ)
 *   rec FILE.wav            Ctrl+C পর্যন্ত
 *   rec FILE.wav SECONDS    এতক্ষণ
 *   rec -r HZ -c 1|2 ...    rate (ডিফল্ট 48000) আর চ্যানেল (ডিফল্ট 2)
 * /dev/dsp থেকে 16-bit পড়ে; ফাইল চলতে চলতে লেখা হয়, শেষে WAV হেডারে মাপ বসে। help sound */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>

static volatile int stop;
static void on_int(int s) { (void)s; stop = 1; }

static void put32(unsigned char *p, uint32_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }
static void put16(unsigned char *p, uint16_t v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }

static void wav_header(FILE *f, int rate, int ch, uint32_t data)
{
    unsigned char h[44];
    memcpy(h, "RIFF", 4); put32(h + 4, 36 + data); memcpy(h + 8, "WAVEfmt ", 8);
    put32(h + 16, 16); put16(h + 20, 1); put16(h + 22, (uint16_t)ch); put32(h + 24, (uint32_t)rate);
    put32(h + 28, (uint32_t)(rate * ch * 2)); put16(h + 32, (uint16_t)(ch * 2)); put16(h + 34, 16);
    memcpy(h + 36, "data", 4); put32(h + 40, data);
    fseek(f, 0, SEEK_SET);
    fwrite(h, 1, 44, f);
}

int main(int argc, char **argv)
{
    int rate = 48000, ch = 2, fmt = AFMT_S16_LE, fd, i;
    const char *out = NULL;
    double secs = 0;
    uint32_t total = 0;
    long peak_shown = -1;
    FILE *f;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-r") && i + 1 < argc) rate = atoi(argv[++i]);
        else if (!strcmp(argv[i], "-c") && i + 1 < argc) ch = atoi(argv[++i]) == 1 ? 1 : 2;
        else if (!out) out = argv[i];
        else secs = atof(argv[i]);
    }
    if (!out) { fprintf(stderr, "usage: rec [-r HZ] [-c 1|2] FILE.wav [SECONDS]   (Ctrl+C stops; help sound)\n"); return 2; }
    fd = open("/dev/dsp", O_RDONLY);
    if (fd < 0) { fprintf(stderr, "rec: no sound card driver (help sound)\n"); return 1; }
    ioctl(fd, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(fd, SNDCTL_DSP_CHANNELS, &ch);
    ioctl(fd, SNDCTL_DSP_SPEED, &rate);
    f = fopen(out, "wb");
    if (!f) { perror(out); return 1; }
    wav_header(f, rate, ch, 0);
    signal(SIGINT, on_int);
    printf("rec: %s - %d Hz, %d channel(s)%s. Ctrl+C stops.\n", out, rate, ch, secs > 0 ? "" : "");
    while (!stop) {
        unsigned char buf[8192];
        ssize_t n = read(fd, buf, sizeof buf);
        long pk = 0, j;
        if (n <= 0) { fprintf(stderr, n == 0 ? "rec: this card cannot record (no microphone input found)\n" : "rec: the card sends no sound (is a microphone plugged in?)\n"); break; }
        fwrite(buf, 1, (size_t)n, f);
        total += (uint32_t)n;
        for (j = 0; j + 1 < n; j += 2) { long v = (int16_t)(buf[j] | buf[j + 1] << 8); if (v < 0) v = -v; if (v > pk) pk = v; }
        if (total / (uint32_t)(rate * ch * 2 / 4) != (uint32_t)peak_shown) {     /* ¼ সেকেন্ড পরপর মাত্রা */
            int bars = (int)(pk * 30 / 32768);
            peak_shown = total / (rate * ch * 2 / 4);
            printf("\r%6.1f s  [%-30.*s]", (double)total / (rate * ch * 2), bars, "##############################");
            fflush(stdout);
        }
        if (secs > 0 && total >= (uint32_t)(secs * rate * ch * 2)) break;
    }
    wav_header(f, rate, ch, total);
    fclose(f);
    close(fd);
    printf("\nrec: saved %s (%.1f s)\n", out, (double)total / (rate * ch * 2));
    return 0;
}

/* rozOS — play: WAV ফাইল বা পরীক্ষার সুর বাজানো (/dev/dsp, ধাপ ৩৩খ)
 *
 *   play FILE.wav            WAV (PCM 8/16/24/32-bit, ১–৮ চ্যানেল, যেকোনো rate)
 *   play --tone [HZ] [SEC]   সাইন সুর (ডিফল্ট 440 Hz, ২ সেকেন্ড) — বাম, তারপর ডান, তারপর দুটো
 *   play --info              শব্দের কার্ড আর ভলিউম
 * কার্ড যে rate পারে না তা প্রোগ্রাম নিজে বদলে নেয় (রৈখিক), ২-এর বেশি চ্যানেল stereo-তে মেশে। */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/soundcard.h>

static int dsp = -1, out_rate, out_ch;

static int open_dsp(int want_rate, int want_ch)
{
    int fmt = AFMT_S16_LE;
    dsp = open("/dev/dsp", O_WRONLY);
    if (dsp < 0) {
        perror("play: /dev/dsp");
        fprintf(stderr, "play: no sound card driver (help sound)\n");
        return -1;
    }
    out_ch = want_ch > 1 ? 2 : 1;
    out_rate = want_rate;
    ioctl(dsp, SNDCTL_DSP_SETFMT, &fmt);
    ioctl(dsp, SNDCTL_DSP_CHANNELS, &out_ch);
    ioctl(dsp, SNDCTL_DSP_SPEED, &out_rate);
    if (fmt != AFMT_S16_LE) { fprintf(stderr, "play: the card does not take 16-bit sound\n"); return -1; }
    return 0;
}

static int write_all(const int16_t *s, size_t frames)
{
    const char *p = (const char *)s;
    size_t n = frames * (size_t)out_ch * 2;
    while (n > 0) {
        ssize_t w = write(dsp, p, n);
        if (w <= 0) { perror("play: write"); return -1; }
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

static int tone(double hz, double sec)
{
    int part, i;
    if (open_dsp(48000, 2) < 0) return 1;
    printf("play: %.0f Hz, %.1f s - left, right, both (%d Hz)\n", hz, sec, out_rate);
    for (part = 0; part < 3; part++) {
        size_t frames = (size_t)(out_rate * sec / 3), f;
        int16_t *buf = malloc(frames * (size_t)out_ch * 2);
        if (!buf) return 1;
        for (f = 0; f < frames; f++) {
            double env = f < 480 ? f / 480.0 : (frames - f < 480 ? (frames - f) / 480.0 : 1.0);
            int16_t v = (int16_t)(sin(2 * M_PI * hz * (double)f / out_rate) * 12000 * env);
            if (out_ch == 2) {
                buf[f * 2] = part == 1 ? 0 : v;
                buf[f * 2 + 1] = part == 0 ? 0 : v;
            } else {
                buf[f] = v;
            }
        }
        i = write_all(buf, frames);
        free(buf);
        if (i < 0) return 1;
    }
    ioctl(dsp, SNDCTL_DSP_SYNC, 0);
    return 0;
}

static uint32_t le32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const unsigned char *p) { return (uint16_t)(p[0] | p[1] << 8); }

/* একটা নমুনা → int (16-bit মাপে) */
static int sample16(const unsigned char *p, int bits, int isfloat)
{
    if (isfloat && bits == 32) {
        float f;
        memcpy(&f, p, 4);
        if (f > 1) f = 1;
        if (f < -1) f = -1;
        return (int)(f * 32767);
    }
    switch (bits) {
    case 8:  return ((int)p[0] - 128) << 8;
    case 16: return (int16_t)le16(p);
    case 24: return (int16_t)le16(p + 1);
    case 32: return (int16_t)le16(p + 2);
    }
    return 0;
}

static int play_wav(const char *path)
{
    FILE *f = fopen(path, "rb");
    unsigned char hdr[12], ch[8], fmtb[40];
    int fmt_ok = 0, wch = 0, wrate = 0, bits = 0, isfloat = 0, bpf;
    uint32_t data_len = 0;
    if (!f) { perror(path); return 1; }
    if (fread(hdr, 1, 12, f) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        fprintf(stderr, "play: %s: not a WAV file (other formats: rozplay or ffplay)\n", path);
        fclose(f);
        return 1;
    }
    while (fread(ch, 1, 8, f) == 8) {
        uint32_t len = le32(ch + 4);
        if (!memcmp(ch, "fmt ", 4)) {
            size_t n = len < sizeof(fmtb) ? len : sizeof(fmtb);
            if (fread(fmtb, 1, n, f) != n) break;
            if (len > n) fseek(f, (long)(len - n), SEEK_CUR);
            isfloat = le16(fmtb) == 3 || (le16(fmtb) == 0xFFFE && n >= 26 && fmtb[24] == 3);
            if (le16(fmtb) != 1 && le16(fmtb) != 3 && le16(fmtb) != 0xFFFE) {
                fprintf(stderr, "play: %s: compressed WAV (code %u) - use rozplay or ffplay\n", path, le16(fmtb));
                fclose(f);
                return 1;
            }
            wch = le16(fmtb + 2);
            wrate = (int)le32(fmtb + 4);
            bits = le16(fmtb + 14);
            fmt_ok = 1;
        } else if (!memcmp(ch, "data", 4)) {
            data_len = len;
            break;
        } else {
            fseek(f, (long)(len + (len & 1)), SEEK_CUR);
        }
    }
    if (!fmt_ok || !data_len || wch < 1 || wch > 8 || wrate < 1000 || (bits != 8 && bits != 16 && bits != 24 && bits != 32)) {
        fprintf(stderr, "play: %s: unsupported WAV\n", path);
        fclose(f);
        return 1;
    }
    if (open_dsp(wrate, wch) < 0) { fclose(f); return 1; }
    bpf = wch * bits / 8;
    printf("play: %s - %d Hz, %d-bit, %d channel(s), %.1f s", path, wrate, bits, wch,
           (double)data_len / bpf / wrate);
    if (out_rate != wrate) printf(" (card: %d Hz)", out_rate);
    printf("\n");
    {
        enum { IN = 4096 };
        unsigned char *in = malloc((size_t)IN * bpf);
        int16_t *outb = malloc((size_t)IN * 4 * 2 * 2 + 64);
        double step = (double)wrate / out_rate, pos = 0;
        uint32_t left = data_len;
        if (!in || !outb) { fclose(f); return 1; }
        while (left >= (uint32_t)bpf) {
            size_t want = left / bpf < IN ? left / bpf : IN, got = fread(in, (size_t)bpf, want, f), o = 0;
            if (got == 0) break;
            left -= (uint32_t)(got * bpf);
            /* rate বদল: রৈখিক (টুকরোর শেষ নমুনায় পরেরটা নেই — সেখানে একই নমুনা) */
            while (pos < (double)got) {
                size_t i0 = (size_t)pos;
                double fr = pos - (double)i0;
                int L0, R0, L1, R1;
                const unsigned char *s1 = in + i0 * bpf;
                if (pos < 0) break;
                L1 = sample16(s1, bits, isfloat);
                R1 = wch > 1 ? sample16(s1 + bits / 8, bits, isfloat) : L1;
                if (wch > 2) {                       /* বাকি চ্যানেল মেশানো */
                    int c;
                    for (c = 2; c < wch; c++) { int v = sample16(s1 + c * bits / 8, bits, isfloat) / 2; L1 += v; R1 += v; }
                }
                if (i0 + 1 < got) {
                    const unsigned char *s2 = s1 + bpf;
                    L0 = L1; R0 = R1;
                    L1 = sample16(s2, bits, isfloat);
                    R1 = wch > 1 ? sample16(s2 + bits / 8, bits, isfloat) : L1;
                    if (wch > 2) {
                        int c;
                        for (c = 2; c < wch; c++) { int v = sample16(s2 + c * bits / 8, bits, isfloat) / 2; L1 += v; R1 += v; }
                    }
                } else {
                    L0 = L1; R0 = R1;
                }
                {
                    int L = (int)(L0 + (L1 - L0) * fr), R = (int)(R0 + (R1 - R0) * fr);
                    if (L > 32767) L = 32767;
                    if (L < -32768) L = -32768;
                    if (R > 32767) R = 32767;
                    if (R < -32768) R = -32768;
                    if (out_ch == 2) { outb[o++] = (int16_t)L; outb[o++] = (int16_t)R; }
                    else outb[o++] = (int16_t)((L + R) / 2);
                }
                pos += step;
                if (o + 4 > (size_t)IN * 4 * 2) { if (write_all(outb, o / (size_t)out_ch) < 0) goto done; o = 0; }
            }
            pos -= (double)got;
            if (o && write_all(outb, o / (size_t)out_ch) < 0) break;
        }
        ioctl(dsp, SNDCTL_DSP_SYNC, 0);
done:
        free(in);
        free(outb);
    }
    fclose(f);
    return 0;
}

static int show_info(void)
{
    int m = open("/dev/mixer", O_RDONLY), v = 0;
    if (access("/dev/dsp", F_OK) != 0) {
        printf("no sound card driver: /dev/dsp is missing (dmesg | grep hda)\n");
        return 1;
    }
    if (m >= 0 && ioctl(m, SOUND_MIXER_READ_VOLUME, &v) == 0)
        printf("sound: /dev/dsp ready, volume %d%% (left) %d%% (right)\n", v & 0xFF, (v >> 8) & 0xFF);
    if (m >= 0) close(m);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc >= 2 && !strcmp(argv[1], "--tone"))
        return tone(argc >= 3 ? atof(argv[2]) : 440, argc >= 4 ? atof(argv[3]) : 2.0);
    if (argc >= 2 && !strcmp(argv[1], "--info")) return show_info();
    if (argc != 2 || argv[1][0] == '-') {
        fprintf(stderr, "usage: play FILE.wav | play --tone [HZ] [SECONDS] | play --info   (help sound)\n");
        return 2;
    }
    return play_wav(argv[1]);
}

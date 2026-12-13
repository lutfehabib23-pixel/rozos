/* rozOS — SBC এনকোডার (Bluetooth A2DP-এর বাধ্যতামূলক codec), ধাপ ৩৫গ
 * ৮ subband, ১৬ block, Stereo বা Mono, Loudness বা SNR bit allocation, 16/32/44.1/48 kHz। float, TCC-বান্ধব।
 * শুধু header (একটা .c-তে #include) — userland/net-এর প্রতিটা .c একটা প্রোগ্রাম। */
#ifndef ROZOS_SBCENC_H
#define ROZOS_SBCENC_H
#include <stdint.h>
#include <string.h>
#include <math.h>

struct sbc_enc {
    int rate_idx;          /* 0 = 16000, 1 = 32000, 2 = 44100, 3 = 48000 */
    int channels;          /* 1 বা 2 (2 = Stereo mode) */
    int bitpool;           /* 2..250 (A2DP-তে সাধারণত ৩৫–৫৩) */
    int snr;               /* 0 = Loudness, 1 = SNR */
    float x[2][80];        /* analysis-এর ইতিহাস */
};

#define SBC_FRAME_SAMPLES 128                       /* প্রতি channel-এ */

/* বাস্তবায়ন — নিজের লেখা, Bluetooth A2DP spec (Appendix B) অনুযায়ী
 *
 * analysis: X-এ নতুন ৮টা নমুনা (উল্টো ক্রমে), Z = X·C, Y[i] = Σ Z[i + 16j], S[k] = Σ cos((k+½)(i−4)π/8)·Y[i]।
 * scale factor → bit allocation (stereo-তে দুই channel একসাথে) → quantize → frame (header, CRC-8, scale factor, নমুনা)।
 * C[] = spec-এর ৮০টা prototype filter coefficient (Table 12.24 "Proto_8")। সংখ্যাগুলো Broadcom/AOSP-এর
 * Apache-2.0 লাইসেন্সের sbc_enc_coeffs.c-র Q31 টেবিল থেকে float-এ নেওয়া (Copyright 1999-2012 Broadcom Corporation)। */
static const float C8[80] = {
    0.000000000e+00, 1.565753482e-04, 3.432561643e-04, 5.546198227e-04,
    8.239191957e-04, 1.139924861e-03, 1.476401463e-03, 1.783716958e-03,
    2.011825331e-03, 2.103719860e-03, 1.994545106e-03, 1.616562717e-03,
    9.021544829e-04, -1.788050868e-04, -1.649730839e-03, -3.497174475e-03,
    5.659494549e-03, 8.029411547e-03, 1.045844425e-02, 1.274723327e-02,
    1.465252601e-02, 1.590456022e-02, 1.622084668e-02, 1.531841047e-02,
    1.293718023e-02, 8.857575245e-03, 2.924084198e-03, -4.915779922e-03,
    -1.464040717e-02, -2.610987518e-02, -3.907513805e-02, -5.318730278e-02,
    6.799894292e-02, 8.298475761e-02, 9.757539164e-02, 1.111966888e-01,
    1.232645479e-01, 1.332644150e-01, 1.407535048e-01, 1.453898470e-01,
    1.469550678e-01, 1.453898470e-01, 1.407535048e-01, 1.332644150e-01,
    1.232645479e-01, 1.111966888e-01, 9.757539164e-02, 8.298475761e-02,
    -6.799894292e-02, -5.318730278e-02, -3.907513805e-02, -2.610987518e-02,
    -1.464040717e-02, -4.915779922e-03, 2.924084198e-03, 8.857575245e-03,
    1.293718023e-02, 1.531841047e-02, 1.622084668e-02, 1.590456022e-02,
    1.465252601e-02, 1.274723327e-02, 1.045844425e-02, 8.029411547e-03,
    -5.659494549e-03, -3.497174475e-03, -1.649730839e-03, -1.788050868e-04,
    9.021544829e-04, 1.616562717e-03, 1.994545106e-03, 2.103719860e-03,
    2.011825331e-03, 1.783716958e-03, 1.476401463e-03, 1.139924861e-03,
    8.239191957e-04, 5.546198227e-04, 3.432561643e-04, 1.565753482e-04,
};

static const int offset8[4][8] = {
    { -2, 0, 0, 0, 0, 0, 0, 1 }, { -3, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 }, { -4, 0, 0, 0, 0, 0, 1, 2 }
};

static float M8[8][16];
static int ready;

static void sbc_enc_init(struct sbc_enc *e, int rate_idx, int channels, int bitpool, int snr)
{
    int k, i;
    memset(e, 0, sizeof *e);
    e->rate_idx = rate_idx & 3;
    e->channels = channels == 1 ? 1 : 2;
    e->bitpool = bitpool;
    e->snr = snr;
    if (!ready) {
        for (k = 0; k < 8; k++)
            for (i = 0; i < 16; i++) M8[k][i] = (float)cos((k + 0.5) * (i - 4) * 3.14159265358979323846 / 8.0);
        ready = 1;
    }
}

static int sbc_frame_bytes(const struct sbc_enc *e)
{
    /* 4 header + scale factor (4 bit × 8 × ch) + নমুনা; stereo-তে bitpool দুই channel মিলিয়ে, mono-তে এক channel */
    return 4 + (4 * 8 * e->channels) / 8 + (16 * e->bitpool + 7) / 8;
}

static void analyze(float *x, const int16_t *in, int stride, float *s)
{
    float y[16];
    int i, j, k;
    memmove(x + 8, x, 72 * sizeof(float));
    for (i = 0; i < 8; i++) x[7 - i] = in[i * stride];
    for (i = 0; i < 16; i++) {
        float a = 0;
        for (j = 0; j < 5; j++) a += x[i + 16 * j] * C8[i + 16 * j];
        y[i] = a;
    }
    for (k = 0; k < 8; k++) {
        float a = 0;
        for (i = 0; i < 16; i++) a += M8[k][i] * y[i];
        s[k] = a;
    }
}

/* CRC-8, polynomial x^8 + x^4 + x^3 + x^2 + 1, শুরু 0x0F; bit সংখ্যা যেকোনো */
static uint8_t crc_bits(uint8_t crc, const uint8_t *d, int bits)
{
    int i;
    for (i = 0; i < bits; i++) {
        int bit = (d[i >> 3] >> (7 - (i & 7))) & 1;
        int top = (crc >> 7) & 1;
        crc = (uint8_t)(crc << 1);
        if (top ^ bit) crc ^= 0x1D;
    }
    return crc;
}

struct bitw { uint8_t *p; int pos; };
static void putbits(struct bitw *w, uint32_t v, int n)
{
    while (n-- > 0) {
        int bit = (v >> n) & 1;
        if (bit) w->p[w->pos >> 3] |= (uint8_t)(0x80 >> (w->pos & 7));
        w->pos++;
    }
}

/* pcm: ১২৮ × channels টা interleaved int16 → out-এ একটা frame; ফেরত = বাইট */
static int sbc_encode_frame(struct sbc_enc *e, const int16_t *pcm, uint8_t *out)
{
    float sb[16][2][8];
    int sf[2][8], bits[2][8], need[2][8];
    int ch, blk, k, nch = e->channels, len = sbc_frame_bytes(e);
    int maxneed = -100, bitcount = 0, slicecount = 0, bitslice;
    struct bitw w;
    for (blk = 0; blk < 16; blk++)
        for (ch = 0; ch < nch; ch++) analyze(e->x[ch], pcm + blk * 8 * nch + ch, nch, sb[blk][ch]);
    /* scale factor: |নমুনা| < 2^(sf+1) */
    for (ch = 0; ch < nch; ch++)
        for (k = 0; k < 8; k++) {
            float m = 0;
            int s = 0;
            for (blk = 0; blk < 16; blk++) { float a = fabsf(sb[blk][ch][k]); if (a > m) m = a; }
            while (s < 15 && m >= (float)(2 << s)) s++;
            sf[ch][k] = s;
        }
    /* bit allocation */
    for (ch = 0; ch < nch; ch++)
        for (k = 0; k < 8; k++) {
            int b;
            if (e->snr) b = sf[ch][k];
            else if (sf[ch][k] == 0) b = -5;
            else { int l = sf[ch][k] - offset8[e->rate_idx][k]; b = l > 0 ? l / 2 : l; }
            need[ch][k] = b;
            if (b > maxneed) maxneed = b;
        }
    bitslice = maxneed + 1;
    do {
        bitslice--;
        bitcount += slicecount;
        slicecount = 0;
        for (ch = 0; ch < nch; ch++)
            for (k = 0; k < 8; k++) {
                if (need[ch][k] > bitslice + 1 && need[ch][k] < bitslice + 16) slicecount++;
                else if (need[ch][k] == bitslice + 1) slicecount += 2;
            }
    } while (bitcount + slicecount < e->bitpool);
    if (bitcount + slicecount == e->bitpool) { bitcount += slicecount; bitslice--; }
    for (ch = 0; ch < nch; ch++)
        for (k = 0; k < 8; k++) {
            if (need[ch][k] < bitslice + 2) bits[ch][k] = 0;
            else { int b = need[ch][k] - bitslice; bits[ch][k] = b > 16 ? 16 : b; }
        }
    {
        int c = 0, s = 0;
        while (bitcount < e->bitpool && s < 8) {
            if (bits[c][s] >= 2 && bits[c][s] < 16) { bits[c][s]++; bitcount++; }
            else if (need[c][s] == bitslice + 1 && e->bitpool > bitcount + 1) { bits[c][s] = 2; bitcount += 2; }
            if (nch == 2) { if (c == 1) { c = 0; s++; } else c = 1; } else s++;
        }
        c = 0; s = 0;
        while (bitcount < e->bitpool && s < 8) {
            if (bits[c][s] < 16) { bits[c][s]++; bitcount++; }
            if (nch == 2) { if (c == 1) { c = 0; s++; } else c = 1; } else s++;
        }
    }
    /* frame */
    memset(out, 0, (size_t)len);
    out[0] = 0x9C;
    out[1] = (uint8_t)((e->rate_idx << 6) | (3 << 4) | ((nch == 2 ? 2 : 0) << 2) | ((e->snr ? 1 : 0) << 1) | 1);
    out[2] = (uint8_t)e->bitpool;
    w.p = out; w.pos = 32;
    for (ch = 0; ch < nch; ch++) for (k = 0; k < 8; k++) putbits(&w, (uint32_t)sf[ch][k], 4);
    {
        uint8_t hb[2 + 8];
        hb[0] = out[1]; hb[1] = out[2];
        memcpy(hb + 2, out + 4, nch == 2 ? 8u : 4u);
        out[3] = crc_bits(0x0F, hb, 16 + 32 * nch);
    }
    for (blk = 0; blk < 16; blk++)
        for (ch = 0; ch < nch; ch++)
            for (k = 0; k < 8; k++) {
                int b = bits[ch][k];
                float scale, v;
                uint32_t q, levels;
                if (!b) continue;
                levels = (1u << b) - 1;
                scale = (float)(2 << sf[ch][k]);
                v = (sb[blk][ch][k] / scale + 1.0f) * (float)levels / 2.0f;
                if (v < 0) v = 0;
                q = (uint32_t)v;
                if (q > levels - 1) q = levels - 1;
                putbits(&w, q, b);
            }
    return len;
}

#endif

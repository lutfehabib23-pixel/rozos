/*
 * rozOS — Intel High Definition Audio (HDA) ড্রাইভার (ধাপ ৩৩খ)
 *
 * কাজের ধারা:
 *   ১. PCI-তে class 04/03 খোঁজা; প্রতিটা controller-এ reset (GCTL.CRST), CORB/RIRB চালু
 *      (না চললে Immediate Command দিয়ে)। AMD/ATI-তে snoop চালু, TCSEL = 0 (Linux-এর মতো)।
 *   ২. প্রতিটা codec-এর Audio Function Group-এ widget পড়া; analog আউটপুট পিন (line out,
 *      speaker, headphone — HDMI/SPDIF বাদ) থেকে connection list ধরে DAC পর্যন্ত পথ (DFS, ৫ ধাপ)।
 *      পথের প্রতিটা node: D0, connection select, amp খোলা (0 dB), পিনে OUT (+HP), EAPD।
 *      যে controller-এ প্রথম এমন পথ মেলে সেটাই ব্যবহার (আসল পিসিতে NVIDIA-র HDMI-only
 *      controller বাদ পড়ে, AMD/Realtek নেওয়া হয়)।
 *   ৩. প্রথম output stream: ৬৪ KiB ঘুরন্ত buffer, ১৬টা BDL এন্ট্রি; stream tag 1।
 *      ইন্টারাপ্ট নেই — লেখক (write) LPIB থেকে জায়গা হিসাব করে; টাইমারের টিক (প্রতি ৪ ms)
 *      বাজানো অংশ শূন্য করে দেয়, যাতে নতুন লেখা না এলে আগের শব্দ ফিরে না বাজে (চুপ থাকে);
 *      সব বাজানো শেষে ২ সেকেন্ড পরে stream থামে, পরের write-এ আবার চলে।
 *   ৪. /dev/dsp (OSS-এর মতো) আর /dev/mixer (সফটওয়্যার ভলিউম, ০–১০০)।
 *   ৫. ধাপ ৩৯ঘ: একসাথে একাধিক প্রোগ্রাম — প্রতিটার নিজের stream, kernel মেশায় (নিচে "mixing" দেখুন);
 *      কার্ড সবসময় ~48 kHz স্টেরিও, ring-এ লেখে শুধু মেশানো (টিক/লেখক), USB/Bluetooth-এ "sndmix" thread।
 */
#include <stdint.h>
#include <stddef.h>
#include <rozos/hda.h>
#include <rozos/pci.h>
#include <rozos/driver.h>
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/sched.h>
#include <rozos/devfs.h>
#include <rozos/spinlock.h>
#include <rozos/printf.h>
#include <rozos/usb.h>                           /* ধাপ ৩৩ড: USB মাইক */
#include <rozos/proc.h>                          /* ধাপ ৩৬ষ: পাঠক চেনা (pid) */
#include <arch/x86_64/cpu.h>

/* ---------- controller রেজিস্টার ---------- */
#define GCAP      0x00
#define GCTL      0x08
#define STATESTS  0x0E
#define INTCTL    0x20
#define CORBLBASE 0x40
#define CORBUBASE 0x44
#define CORBWP    0x48
#define CORBRP    0x4A
#define CORBCTL   0x4C
#define CORBSIZE  0x4E
#define RIRBLBASE 0x50
#define RIRBUBASE 0x54
#define RIRBWP    0x58
#define RINTCNT   0x5A
#define RIRBCTL   0x5C
#define RIRBSTS   0x5D
#define RIRBSIZE  0x5E
#define ICOI      0x60
#define IRII      0x64
#define ICS       0x68

/* stream descriptor-এর ভেতরের অফসেট */
#define SD_CTL    0x00
#define SD_STS    0x03
#define SD_LPIB   0x04
#define SD_CBL    0x08
#define SD_LVI    0x0C
#define SD_FIFOS  0x10
#define SD_FMT    0x12
#define SD_BDPL   0x18
#define SD_BDPU   0x1C

/* verb */
#define V_GET_PARAM   0xF00
#define V_GET_CONN    0xF02
#define V_GET_CONFIG  0xF1C
#define V_SET_SEL     0x701
#define V_SET_POWER   0x705
#define V_SET_STREAM  0x706
#define V_SET_PINCTL  0x707
#define V_SET_EAPD    0x70C
#define V_SET_SENSE   0x709                      /* ধাপ ৩৯ঙ: Execute Pin Sense (trigger লাগে এমন পিনে) */
#define V_GET_SENSE   0xF09                      /* ধাপ ৩৯ঙ: বিট ৩১ = জ্যাকে কিছু লাগানো */
#define V4_SET_FMT    0x2
#define V4_SET_AMP    0x3

#define P_VENDOR      0x00
#define P_SUBNODES    0x04
#define P_FGTYPE      0x05
#define P_WCAPS       0x09
#define P_PCM         0x0A
#define P_PINCAPS     0x0C
#define P_INAMP       0x0D
#define P_CONNLEN     0x0E
#define P_OUTAMP      0x12

#define RING_PAGES 16
#define RING_SIZE  (RING_PAGES * 4096u)
#define NBDL       16
#define STREAM_TAG 1
#define MAX_PATH   6
#define MAX_PINS   6

struct hda {
    volatile uint8_t *r;
    const struct pci_device *pci;
    uint32_t *corb; uint64_t corb_phys; unsigned corb_n;
    volatile uint64_t *rirb; uint64_t rirb_phys; unsigned rirb_n; unsigned rirb_rp;
    int immediate;                   /* 1 = CORB চলেনি, ICOI/IRII দিয়ে */
    int sd;                          /* output stream descriptor-এর অফসেট */
    int cad;                         /* ব্যবহার করা codec */
    int afg;
    int dacs[MAX_PINS]; int ndac;
    uint32_t rates;                  /* DAC-এর P_PCM বিট (সবার মিল) */
    int sdi;                         /* ধাপ ৩৩ছ: input stream descriptor (০ = নেই) */
    int adc, in_pin;                 /* রেকর্ডের ADC আর পিন (০ = নেই) */
};

static struct hda H;
static struct hda_info info;

/* ---------- ধাপ ৩৯ঙ: জ্যাক চেনা ----------
 * বুটে প্রতিটা চালু আউটপুট পিন আর রেকর্ডের প্রার্থী পিন মনে রাখা হয়। "sndmix" thread প্রতি ৫০০ ms-এ
 * (dsp_mu ধরে — CORB একসাথে একজনই) Get Pin Sense পড়ে (jack_poll)। নিয়ম: হেডফোন জ্যাকে কিছু লাগানো
 * থাকলে স্পিকার পিন বন্ধ (pin ctl-এর OUT বিট), খুললে আবার চালু; line out বদলায় না। রেকর্ড: লাগানো জ্যাক বা
 * বিল্ট-ইন মাইকের মধ্যে আগের পছন্দের ক্রম (মাইক জ্যাক > বিল্ট-ইন > line in); কিছুই লাগানো না থাকলে আগের
 * মতো। জ্যাক চিনতে পারে না এমন পিন (pincaps বিট ২ নেই, বা config-এ "no presence detect") সবসময় আগের মতো। */
struct jpin {
    int nid, dev;                  /* dev: ০ line out, ১ speaker, ২ headphone (আউটপুট); ৮/৯/A (ইনপুট) */
    int jack;                      /* ১ = জ্যাক (বিল্ট-ইন নয়) */
    int detect, trig;              /* জ্যাক চিনতে পারে / আগে Execute Pin Sense লাগে */
    int present;                   /* শেষ দেখা: কিছু লাগানো */
    int on;                        /* আউটপুট: পিন এখন চালু */
    uint8_t ctl;                   /* আউটপুট: চালু অবস্থার pin ctl */
};
static struct jpin outp[MAX_PINS];
static int n_outp;
struct path { int n; int node[MAX_PATH]; int idx[MAX_PATH]; };
#define MAX_ICAND 4
struct icand { struct jpin j; int pri, conn; struct path p; };
static struct icand icands[MAX_ICAND];
static int n_icand, in_cur = -1;
static volatile int hp_plugged, hp_detect;      /* tray (mixer 0xF0) আর kmon */
static uint64_t jack_last;
static int controllers;
static int dsp_registered;                       /* ধাপ ৩৩ড: /dev/dsp বসানো হয়েছে */

/* ---------- MMIO ---------- */
static inline uint8_t  r8(int o)  { return *(volatile uint8_t *)(H.r + o); }
static inline uint16_t r16(int o) { return *(volatile uint16_t *)(H.r + o); }
static inline uint32_t r32(int o) { return *(volatile uint32_t *)(H.r + o); }
static inline void w8(int o, uint8_t v)   { *(volatile uint8_t *)(H.r + o) = v; }
static inline void w16(int o, uint16_t v) { *(volatile uint16_t *)(H.r + o) = v; }
static inline void w32(int o, uint32_t v) { *(volatile uint32_t *)(H.r + o) = v; }

/* শর্ত সত্য হওয়া পর্যন্ত (সর্বোচ্চ ms); 0 = হয়েছে */
static int wait_bits32(int o, uint32_t mask, uint32_t want, unsigned ms)
{
    uint64_t end = timer_uptime_ms() + ms;
    while ((r32(o) & mask) != want) {
        if (timer_uptime_ms() > end) return -1;
        cpu_pause();
    }
    return 0;
}

static int wait_bits8(int o, uint8_t mask, uint8_t want, unsigned ms)
{
    uint64_t end = timer_uptime_ms() + ms;
    while ((r8(o) & mask) != want) {
        if (timer_uptime_ms() > end) return -1;
        cpu_pause();
    }
    return 0;
}

static void delay_ms(unsigned ms)
{
    uint64_t end = timer_uptime_ms() + ms;
    while (timer_uptime_ms() < end) cpu_pause();
}

/* ---------- codec কমান্ড ---------- */
static int cmd_immediate(uint32_t verb, uint32_t *resp)
{
    uint64_t end = timer_uptime_ms() + 20;
    while (r16(ICS) & 1) { if (timer_uptime_ms() > end) return -1; cpu_pause(); }
    w16(ICS, 2);                                    /* IRV মুছে */
    w32(ICOI, verb);
    w16(ICS, 1);
    end = timer_uptime_ms() + 20;
    while ((r16(ICS) & 3) != 2) { if (timer_uptime_ms() > end) return -1; cpu_pause(); }
    *resp = r32(IRII);
    w16(ICS, 2);
    return 0;
}

static int cmd(uint32_t verb, uint32_t *resp)
{
    unsigned wp;
    uint64_t end;
    if (H.immediate) return cmd_immediate(verb, resp);
    wp = (r16(CORBWP) + 1) % H.corb_n;
    H.corb[wp] = verb;
    __asm__ __volatile__("mfence" ::: "memory");
    w16(CORBWP, (uint16_t)wp);
    end = timer_uptime_ms() + 30;
    for (;;) {
        unsigned hw = r16(RIRBWP) & 0xFF;
        while (H.rirb_rp != hw) {
            uint64_t e;
            H.rirb_rp = (H.rirb_rp + 1) % H.rirb_n;
            e = H.rirb[H.rirb_rp];
            if ((e >> 32) & 0x10) continue;         /* unsolicited — বাদ */
            *resp = (uint32_t)e;
            w8(RIRBSTS, 0x05);
            return 0;
        }
        if (timer_uptime_ms() > end) return -1;
        cpu_pause();
    }
}

static uint32_t verb12(int nid, int verb, int payload)
{
    uint32_t r = 0;
    if (cmd(((uint32_t)H.cad << 28) | ((uint32_t)nid << 20) | ((uint32_t)verb << 8) | (uint32_t)(payload & 0xFF), &r) < 0)
        return 0xFFFFFFFF;
    return r;
}

static uint32_t verb4(int nid, int verb, int payload)
{
    uint32_t r = 0;
    if (cmd(((uint32_t)H.cad << 28) | ((uint32_t)nid << 20) | ((uint32_t)verb << 16) | (uint32_t)(payload & 0xFFFF), &r) < 0)
        return 0xFFFFFFFF;
    return r;
}

static uint32_t param(int nid, int p) { return verb12(nid, V_GET_PARAM, p); }

/* ---------- controller চালু ---------- */
static uint64_t alloc_dma(unsigned pages)
{
    /* 64OK না হলে ৪ GiB-এর নিচে। ধাপ ৪১শ: HD Audio নেই, শুধু USB/Bluetooth — register-ও নেই (আগে এখানে panic) */
    uint64_t lim = !H.r || (r16(GCAP) & 1) ? 0 : 0xFFFFFFFFull;
    uint64_t p = pmm_alloc_contiguous(pages, lim);
    if (p) memset(pmm_phys_to_virt(p), 0, (size_t)pages * 4096);
    return p;
}

static int ring_size_sel(uint8_t cap, unsigned *n)
{
    if (cap & 0x40) { *n = 256; return 2; }
    if (cap & 0x20) { *n = 16; return 1; }
    *n = 2; return 0;
}

static int setup_corb_rirb(void)
{
    int sel;
    w8(CORBCTL, 0);
    wait_bits8(CORBCTL, 0x02, 0, 20);
    w8(RIRBCTL, 0);
    wait_bits8(RIRBCTL, 0x02, 0, 20);
    if (!H.corb_phys) { H.corb_phys = alloc_dma(1); H.rirb_phys = alloc_dma(1); }
    if (!H.corb_phys || !H.rirb_phys) return -1;
    H.corb = (uint32_t *)pmm_phys_to_virt(H.corb_phys);
    H.rirb = (volatile uint64_t *)pmm_phys_to_virt(H.rirb_phys);

    sel = ring_size_sel(r8(CORBSIZE), &H.corb_n);
    w8(CORBSIZE, (uint8_t)((r8(CORBSIZE) & ~3) | sel));
    w32(CORBLBASE, (uint32_t)H.corb_phys);
    w32(CORBUBASE, (uint32_t)(H.corb_phys >> 32));
    w16(CORBRP, 0x8000);                            /* RP reset (কিছু controller বিট ফেরত দেয় না) */
    {
        uint64_t end = timer_uptime_ms() + 10;
        while (!(r16(CORBRP) & 0x8000) && timer_uptime_ms() < end) cpu_pause();
    }
    w16(CORBRP, 0);
    {
        uint64_t end = timer_uptime_ms() + 10;
        while ((r16(CORBRP) & 0x8000) && timer_uptime_ms() < end) cpu_pause();
    }
    w16(CORBWP, 0);

    sel = ring_size_sel(r8(RIRBSIZE), &H.rirb_n);
    w8(RIRBSIZE, (uint8_t)((r8(RIRBSIZE) & ~3) | sel));
    w32(RIRBLBASE, (uint32_t)H.rirb_phys);
    w32(RIRBUBASE, (uint32_t)(H.rirb_phys >> 32));
    w16(RIRBWP, 0x8000);
    w16(RINTCNT, 0xFF);
    H.rirb_rp = 0;
    w8(CORBCTL, 0x02);
    w8(RIRBCTL, 0x02);
    wait_bits8(CORBCTL, 0x02, 0x02, 20);
    return 0;
}

static int reset_controller(void)
{
    w32(GCTL, r32(GCTL) & ~1u);
    if (wait_bits32(GCTL, 1, 0, 100) < 0) return -1;
    delay_ms(1);
    w32(GCTL, r32(GCTL) | 1u);
    if (wait_bits32(GCTL, 1, 1, 100) < 0) return -1;
    delay_ms(2);                                     /* codec-রা STATESTS-এ নিজেদের জানায় (৫২১ µs) */
    w32(INTCTL, 0);                                  /* ইন্টারাপ্ট নয় — polling */
    return 0;
}

/* ---------- widget গাছ ---------- */
/* (struct path — ধাপ ৩৯ঙ থেকে ওপরে, struct icand-এর আগে) */

static int conn_list(int nid, int *out, int max)
{
    uint32_t len = param(nid, P_CONNLEN);
    int longf, n, i, cnt = 0, prev = 0;
    if (len == 0xFFFFFFFF) return 0;
    longf = (len >> 7) & 1;
    n = (int)(len & 0x7F);
    for (i = 0; i < n && cnt < max; i += longf ? 2 : 4) {
        uint32_t r = verb12(nid, V_GET_CONN, i);
        int j, per = longf ? 2 : 4, bits = longf ? 16 : 8;
        for (j = 0; j < per && i + j < n && cnt < max; j++) {
            uint32_t e = (r >> (j * bits)) & (longf ? 0xFFFF : 0xFF);
            int range = (int)(e >> (bits - 1)) & 1;
            int v = (int)(e & (longf ? 0x7FFF : 0x7F));
            if (range && prev) {                    /* prev+1 .. v */
                int k;
                for (k = prev + 1; k <= v && cnt < max; k++) out[cnt++] = k;
            } else {
                out[cnt++] = v;
            }
            prev = v;
        }
    }
    return cnt;
}

static int find_dac(int nid, struct path *p, int depth)
{
    uint32_t caps = param(nid, P_WCAPS);
    int t = (int)((caps >> 20) & 0xF), conns[32], n, i;
    if (caps == 0xFFFFFFFF || depth >= MAX_PATH) return 0;
    p->node[depth] = nid;
    p->idx[depth] = 0;
    p->n = depth + 1;
    if (t == 0) return !(caps & (1u << 9));         /* DAC (digital নয়) */
    if (t != 4 && t != 2 && t != 3) return 0;       /* পিন, mixer, selector দিয়েই যাওয়া যায় */
    n = conn_list(nid, conns, 32);
    for (i = 0; i < n; i++) {
        p->idx[depth] = i;
        if (find_dac(conns[i], p, depth + 1)) return 1;
    }
    p->n = depth;
    return 0;
}

static void amp_unmute(int nid, uint32_t caps, int out, int index)
{
    uint32_t ac = (caps & (1u << 3)) ? param(nid, out ? P_OUTAMP : P_INAMP) : param(H.afg, out ? P_OUTAMP : P_INAMP);
    int offset = (int)(ac & 0x7F);                  /* 0 dB-এর ধাপ */
    if (ac == 0xFFFFFFFF) offset = 0;
    verb4(nid, V4_SET_AMP, (out ? 0x8000 : 0x4000) | 0x3000 | ((index & 0xF) << 8) | offset);
}

/* ধাপ ৩৬স: রেকর্ডের ইনপুট amp-এ 0 dB-এর ওপরে (num/den) — মাইকের শব্দ খুব কম আসত */
static void amp_gain_in(int nid, uint32_t caps, int index, int num, int den)
{
    uint32_t ac = (caps & (1u << 3)) ? param(nid, P_INAMP) : param(H.afg, P_INAMP);
    int offset = (int)(ac & 0x7F), steps = (int)((ac >> 8) & 0x7F), g;
    if (ac == 0xFFFFFFFF) { offset = 0; steps = 0; }
    g = steps > offset ? offset + (steps - offset) * num / den : offset;
    verb4(nid, V4_SET_AMP, 0x4000 | 0x3000 | ((index & 0xF) << 8) | (g & 0x7F));
}

static void setup_path(const struct path *p, uint32_t pincfg, uint32_t pincaps)
{
    int k;
    for (k = 0; k < p->n; k++) {
        int nid = p->node[k];
        uint32_t caps = param(nid, P_WCAPS);
        int t = (int)((caps >> 20) & 0xF);
        verb12(nid, V_SET_POWER, 0);
        if (k + 1 < p->n) {
            if (t == 4 || t == 3) verb12(nid, V_SET_SEL, p->idx[k]);
            if (caps & (1u << 1)) amp_unmute(nid, caps, 0, t == 2 ? p->idx[k] : 0);   /* ইনপুট amp */
        }
        if (caps & (1u << 2)) amp_unmute(nid, caps, 1, 0);                             /* আউটপুট amp */
        if (t == 0 && H.ndac < MAX_PINS) {
            int j, dup = 0;
            for (j = 0; j < H.ndac; j++) if (H.dacs[j] == nid) dup = 1;
            if (!dup) H.dacs[H.ndac++] = nid;
        }
    }
    {
        int dev = (int)((pincfg >> 20) & 0xF);
        verb12(p->node[0], V_SET_PINCTL, 0x40 | (dev == 2 ? 0x80 : 0));
        if (pincaps & (1u << 16)) verb12(p->node[0], V_SET_EAPD, 0x02);
    }
}

static const char *const devname[] = { "line out", "speaker", "headphone" };

/* info.desc-এ "line out + headphone" — একই নাম দুবার নয় */
static void add_desc(const char *name)
{
    size_t have = strlen(info.desc), nl = strlen(name), i;
    for (i = 0; i + nl <= have; i++)
        if (!memcmp(info.desc + i, name, nl)) return;
    if (have && have + 3 < sizeof(info.desc)) { memcpy(info.desc + have, " + ", 4); have += 3; }
    if (have + nl < sizeof(info.desc)) memcpy(info.desc + have, name, nl + 1);
}

/* ---------- ধাপ ৩৩ছ: রেকর্ড — ADC থেকে connection list ধরে ইনপুট পিন পর্যন্ত ---------- */
static int find_pin_from(int nid, int target, struct path *p, int depth)
{
    uint32_t caps = param(nid, P_WCAPS);
    int t = (int)((caps >> 20) & 0xF), conns[32], n, i;
    if (caps == 0xFFFFFFFF || depth >= MAX_PATH) return 0;
    p->node[depth] = nid;
    p->idx[depth] = 0;
    p->n = depth + 1;
    if (nid == target) return 1;
    if (t != 1 && t != 2 && t != 3) return 0;       /* ADC, mixer, selector দিয়েই যাওয়া */
    n = conn_list(nid, conns, 32);
    for (i = 0; i < n; i++) {
        p->idx[depth] = i;
        if (find_pin_from(conns[i], target, p, depth + 1)) return 1;
    }
    p->n = depth;
    return 0;
}

static const char *in_name(int dev, int conn)
{
    return dev == 0xA ? (conn == 2 ? "built-in microphone" : "microphone jack") : dev == 0x8 ? "line in" : "aux in";
}

/* ধাপ ৩৯ঙ: জ্যাকে কিছু লাগানো আছে কিনা (১/০; -১ = উত্তর নেই) */
static int pin_sense(const struct jpin *j)
{
    uint32_t r;
    if (j->trig) verb12(j->nid, V_SET_SENSE, 0);
    r = verb12(j->nid, V_GET_SENSE, 0);
    if (r == 0xFFFFFFFF) return -1;
    return (int)(r >> 31);
}

/* ধাপ ৩৯ঙ: প্রার্থী এখন ব্যবহারযোগ্য — বিল্ট-ইন, জ্যাক চিনতে পারে না, বা জ্যাকে কিছু লাগানো */
static int in_avail(const struct icand *c) { return !c->j.jack || !c->j.detect || c->j.present; }

/* পছন্দের ক্রমে প্রথম ব্যবহারযোগ্য; কোনোটাই না হলে আগের মতো সবচেয়ে পছন্দেরটা */
static int select_input(void)
{
    int i, best = -1, any = -1;
    for (i = 0; i < n_icand; i++) {
        if (any < 0 || icands[i].pri < icands[any].pri) any = i;
        if (in_avail(&icands[i]) && (best < 0 || icands[i].pri < icands[best].pri)) best = i;
    }
    return best >= 0 ? best : any;
}

/* রেকর্ডের পথ বসানো (ধাপ ৩৩ছ/৩৬স-এর কোড, ৩৯ঙ-এ probe_input থেকে আলাদা করা — জ্যাক বদলালে আবার ডাকা হয়) */
static void apply_input(int ci)
{
    const struct icand *c = &icands[ci];
    int best = c->j.nid, best_dev = c->j.dev, best_conn = c->conn;
    const struct path *bpp = &c->p;
    {
        int k;
        uint32_t pc = param(best, P_PINCAPS), caps;
        for (k = 0; k < bpp->n; k++) {
            int nid = bpp->node[k];
            int t;
            caps = param(nid, P_WCAPS);
            t = (int)((caps >> 20) & 0xF);
            verb12(nid, V_SET_POWER, 0);
            if (k + 1 < bpp->n) {
                if (t == 1 || t == 3) verb12(nid, V_SET_SEL, bpp->idx[k]);
                if ((caps & (1u << 1)) && k == 0 && t == 1) amp_gain_in(nid, caps, 0, 1, 3);   /* ৩৬স: ADC +⅓ */
                else if (caps & (1u << 1)) amp_unmute(nid, caps, 0, t == 2 ? bpp->idx[k] : 0);
            }
            if (k > 0 && k + 1 < bpp->n && (caps & (1u << 2))) amp_unmute(nid, caps, 1, 0);
        }
        caps = param(best, P_WCAPS);
        if (caps & (1u << 1)) {                               /* পিনের boost amp: ৩৬স — সবচেয়ে বেশি (আগে মাঝামাঝি; শব্দ কম আসত) */
            uint32_t ac = (caps & (1u << 3)) ? param(best, P_INAMP) : param(H.afg, P_INAMP);
            int steps = (int)((ac >> 8) & 0x7F), off = (int)(ac & 0x7F), g = steps > off ? steps : off;
            if (ac == 0xFFFFFFFF) g = 0;
            verb4(best, V4_SET_AMP, 0x4000 | 0x3000 | (g & 0x7F));
        }
        {
            int vref = 0;
            if (best_dev == 0xA) vref = (pc & (1u << 10)) ? 4 : (pc & (1u << 8)) ? 1 : 0;   /* 80% / 50% */
            verb12(best, V_SET_PINCTL, 0x20 | vref);
        }
        H.adc = bpp->node[0];
        H.in_pin = best;
        info.in_present = 1;
        {
            const char *nm = in_name(best_dev, best_conn);
            size_t l = strlen(nm);
            if (l >= sizeof(info.in_desc)) l = sizeof(info.in_desc) - 1;
            memcpy(info.in_desc, nm, l);
            info.in_desc[l] = '\0';
        }
        kprintf("hda: record from pin 0x%x (%s) <- ADC 0x%x via %d node(s)\n", (unsigned)best,
                in_name(best_dev, best_conn), (unsigned)H.adc, bpp->n);
    }
}

/* পছন্দ: মাইক জ্যাক > বিল্ট-ইন মাইক > line in; যেকোনো analog ADC যেটা পিনে পৌঁছায়।
 * ধাপ ৩৯ঙ: সবচেয়ে পছন্দের ৪টা প্রার্থী মনে রাখা (আগে শুধু একটা), জ্যাক খালি হলে পরেরটা */
static void probe_input(void)
{
    uint32_t s = param(H.afg, P_SUBNODES), ws = (s >> 16) & 0xFF, wc = s & 0xFF, w, a;
    int pri;
    n_icand = 0;
    in_cur = -1;
    if (!H.sdi) return;
    for (w = ws; w < ws + wc; w++) {
        uint32_t caps = param((int)w, P_WCAPS), cfg, pc;
        int dev, conn, slot;
        if (((caps >> 20) & 0xF) != 4 || (caps & (1u << 9))) continue;
        pc = param((int)w, P_PINCAPS);
        if (!(pc & (1u << 5))) continue;                      /* ইনপুট পারে না */
        cfg = verb12((int)w, V_GET_CONFIG, 0);
        dev = (int)((cfg >> 20) & 0xF);
        conn = (int)((cfg >> 30) & 3);
        if (conn == 1 || (dev != 0xA && dev != 0x8 && dev != 0x9)) continue;
        pri = dev == 0xA ? (conn == 2 ? 1 : 0) : dev == 0x8 ? 2 : 3;
        slot = n_icand < MAX_ICAND ? n_icand : -1;           /* ভরা হলে সবচেয়ে কম পছন্দেরটার জায়গায় */
        if (slot < 0) {
            int k, worst = 0;
            for (k = 1; k < n_icand; k++) if (icands[k].pri > icands[worst].pri) worst = k;
            if (icands[worst].pri <= pri) continue;
            slot = worst;
        }
        for (a = ws; a < ws + wc; a++) {                      /* কোন ADC এই পিনে পৌঁছায় */
            uint32_t ac = param((int)a, P_WCAPS);
            struct path p;
            if (((ac >> 20) & 0xF) != 1 || (ac & (1u << 9))) continue;
            memset(&p, 0, sizeof(p));
            if (find_pin_from((int)a, (int)w, &p, 0)) {
                struct icand *c = &icands[slot];
                memset(c, 0, sizeof(*c));
                c->j.nid = (int)w;
                c->j.dev = dev;
                c->j.jack = conn != 2;
                c->j.detect = (pc & (1u << 2)) && !(cfg & (1u << 8));
                c->j.trig = (pc & (1u << 3)) != 0;
                c->j.present = 1;
                if (c->j.jack && c->j.detect) c->j.present = pin_sense(&c->j) == 1;
                c->pri = pri;
                c->conn = conn;
                c->p = p;
                if (slot == n_icand) n_icand++;
                break;
            }
        }
    }
    if (!n_icand) return;
    in_cur = select_input();
    apply_input(in_cur);
}

static int probe_codec(int cad)
{
    uint32_t r, start, count, n;
    int pins = 0;
    H.cad = cad;
    r = param(0, P_SUBNODES);
    if (r == 0xFFFFFFFF) return 0;
    start = (r >> 16) & 0xFF;
    count = r & 0xFF;
    for (n = start; n < start + count; n++) {
        uint32_t s, ws, wc, w;
        if ((param((int)n, P_FGTYPE) & 0xFF) != 1) continue;   /* Audio Function Group */
        H.afg = (int)n;
        H.ndac = 0;
        n_outp = 0;                                  /* ধাপ ৩৯ঙ */
        info.desc[0] = '\0';
        verb12(H.afg, V_SET_POWER, 0);
        delay_ms(10);
        s = param(H.afg, P_SUBNODES);
        ws = (s >> 16) & 0xFF;
        wc = s & 0xFF;
        for (w = ws; w < ws + wc && pins < MAX_PINS; w++) {
            uint32_t caps = param((int)w, P_WCAPS), cfg, pc;
            int dev, conn;
            struct path p;
            if (((caps >> 20) & 0xF) != 4 || (caps & (1u << 9))) continue;   /* analog পিন */
            pc = param((int)w, P_PINCAPS);
            if (!(pc & (1u << 4))) continue;                                   /* আউটপুট পারে না */
            cfg = verb12((int)w, V_GET_CONFIG, 0);
            dev = (int)((cfg >> 20) & 0xF);
            conn = (int)((cfg >> 30) & 3);
            if (conn == 1 || dev > 2) continue;                                /* যুক্ত নয় / অন্য কিছু */
            memset(&p, 0, sizeof(p));
            if (!find_dac((int)w, &p, 0)) continue;
            setup_path(&p, cfg, pc);
            if (n_outp < MAX_PINS) {                 /* ধাপ ৩৯ঙ: জ্যাক চেনার জন্য মনে রাখা */
                struct jpin *jp = &outp[n_outp++];
                memset(jp, 0, sizeof(*jp));
                jp->nid = (int)w;
                jp->dev = dev;
                jp->jack = conn != 2;
                jp->detect = (pc & (1u << 2)) && !(cfg & (1u << 8));   /* presence detect, override নয় */
                jp->trig = (pc & (1u << 3)) != 0;
                jp->present = jp->jack && jp->detect ? pin_sense(jp) == 1 : 1;   /* বুটের অবস্থা (প্রথম poll-এ ভুল খবর নয়) */
                jp->on = 1;
                jp->ctl = (uint8_t)(0x40 | (dev == 2 ? 0x80 : 0));      /* setup_path-এর মতো */
            }
            kprintf("hda: codec %d pin 0x%x (%s, %s%s) -> DAC 0x%x via %d node(s)\n", cad, (unsigned)w,
                    devname[dev], conn == 2 ? "built in" : "jack", (pc & (1u << 2)) && !(cfg & (1u << 8)) ? ", detects plugs" : "",
                    (unsigned)p.node[p.n - 1], p.n);
            add_desc(devname[dev]);
            pins++;
        }
        if (pins > 0) {
            int j;
            H.rates = 0xFFFFFFFF;
            for (j = 0; j < H.ndac; j++) {
                uint32_t pcm = param(H.dacs[j], P_PCM);
                if (pcm == 0 || pcm == 0xFFFFFFFF) pcm = param(H.afg, P_PCM);
                H.rates &= pcm;
            }
            if (!(H.rates & 0x7FF)) H.rates = 1u << 6;            /* অন্তত 48 kHz */
            info.codec_id = param(0, P_VENDOR);
            info.codec_addr = cad;
            info.pins = pins;
            info.dac = H.dacs[0];
            probe_input();                               /* ধাপ ৩৩ছ */
            return pins;
        }
    }
    return 0;
}

/* ---------- stream আর ঘুরন্ত buffer ---------- */
static uint8_t *ring;
static uint64_t ring_phys;
static uint32_t *bdl;
static uint64_t bdl_phys;
static spinlock_t lk;
/* ধাপ ৩৪ঙ-৫: /dev/dsp-এর lock (নিচে dsp_enter দেখুন)। ঘুমানোর সময় ছাড়া হয় (dsp_sleep) — আগে BKL-ও
 * ঘুমে ছাড়ত, তাই লম্বা লেখার মাঝেও `volume` (ioctl) সাথে সাথে চলে */
static struct kmutex dsp_mu = KMUTEX_INIT("dsp");

static void dsp_sleep(unsigned ms)
{
    unsigned d = kmutex_release_all(&dsp_mu);
    sched_sleep_ms(ms);
    kmutex_relock(&dsp_mu, d);
}
static volatile uint64_t hw_abs, zeroed_abs, wr_abs;
static uint32_t last_lpib;
static int running;
static uint64_t idle_since;
static unsigned fifo;
static int rate = 48000, channels = 2;
static int vol_l = 100, vol_r = 100;
static int nonblock;                             /* ধাপ ৩৩ঘ: আর বসানো হয় না (নিচে) — থাকল পরের জন্য */
/* ধাপ ৩৯ঘ: rate/channels এখন কার্ডের ফরম্যাট (সবসময় ~48 kHz স্টেরিও); প্রোগ্রামের ফরম্যাট আর
 * SETFRAGMENT-এর সীমা প্রতিটা stream-এর নিজের (নিচে struct pstream) */
static uint64_t underruns;
/* ধাপ ৩৩ঝ: দেরির হিসাব (শেষে dmesg-এ) — টিক কত দেরিতে এল, কতবার শব্দ ফুরাল */
static volatile uint64_t last_tick_ms, max_gap_ms, played_abs_last;
static volatile uint64_t rep_underruns, rep_gap, rep_bytes;
static volatile int rep_pending;

/* ---------- ধাপ ৩৯ঘ: একসাথে একাধিক প্রোগ্রাম (mixing) ----------
 * প্রতিটা প্রোগ্রামের (pid) নিজের stream: নিজের ৬৪ KiB buffer, নিজের rate/channels, নিজের দেরির সীমা।
 * লেখক শুধু নিজের buffer-এ লেখে। মেশানো (mix_chunk): সব stream কার্ডের rate-এ (রৈখিক interpolation —
 * একই rate হলে হুবহু) যোগ, তারপর মূল ভলিউম আর ±32767-এ কাটা। HDA: টাইমার টিক (আর লেখক) কার্ডের ring
 * hw_abs থেকে lead_bytes() পর্যন্ত ভরে রাখে (৪০ ms, টিক দেরিতে এলে ১৫০ ms পর্যন্ত)। USB/Bluetooth:
 * "sndmix" kernel thread ১০ ms করে মিশিয়ে uaudio_write-এ দেয়। কোনো stream ফুরালে শুধু তার অংশ চুপ।
 * প্রোগ্রাম শেষ হলে (hda_proc_exit) জমা শব্দ বাজা শেষ হওয়া পর্যন্ত stream থাকে (PS_ORPHAN), আগের মতো। */
#define MAX_PS       8
#define PS_PAGES     16
#define PS_SIZE      (PS_PAGES * 4096u)          /* ২-এর ঘাত — ফ্রেম (২/৪ বাইট) কখনো ভাঙে না */
#define PS_BIG_PAGES 128                         /* ধাপ ৪৩খ: ৫১২ KiB — যে প্রোগ্রাম SETFRAGMENT-এ ৩৪০ ms-এর বেশি চায় (গান) */
#define PS_DEEP_MS   1000                        /* ৪৩খ: জমার সীমা এর বেশি = গান: যন্ত্রেও বেশি আগে থেকে */
#define PS_ORPHAN    (-2)                        /* প্রোগ্রাম শেষ, জমা শব্দ বাজছে */
#define PS_DEF_MS    341                         /* আগের মতো: ৬৪ KiB @ 48 kHz স্টেরিও */
#define MIX_CHUNK    256                         /* ফ্রেম (স্ট্যাকে ২ KiB) */
#define LEAD_MIN_MS  40
#define LEAD_MAX_MS  150
struct pstream {
    int pid;                       /* ০ = খালি, PS_ORPHAN = প্রোগ্রাম শেষ */
    char name[16];
    int opid;                      /* dmesg-এর জন্য (pid পরে ০/PS_ORPHAN হতে পারে) */
    int rate, ch;                  /* প্রোগ্রামের ফরম্যাট */
    uint8_t *buf;                  /* size বাইট (একবার নেওয়া, পরে আবার ব্যবহার) */
    uint64_t phys;                 /* ৪৩খ: buf-এর ঠিকানা (বদলালে ফেরত দিতে) */
    uint32_t size;                 /* ৪৩খ: PS_SIZE বা PS_BIG_PAGES পাতা (২-এর ঘাত); ০ = এখনো নেই */
    volatile uint64_t wr, rd;      /* বাইট (প্রোগ্রামের ফরম্যাটে): লেখা মোট, মেশানো মোট */
    uint32_t frac;                 /* prev-এর পরে কতটা (Q16) */
    int32_t prev[2];
    int have_prev;
    uint32_t lat_ms;               /* SETFRAGMENT: জমার সীমা (ms) */
    uint64_t last, last_write;     /* শেষ ব্যবহার / লেখা (ms) */
    uint64_t underruns, rep_bytes; /* dmesg-এর হিসাব */
    int starving;                  /* ফুরিয়ে গিয়েছিল — পরের লেখায় underrun */
};
static struct pstream ps[MAX_PS];
static volatile int usb_route;                   /* ১ = বাজানো USB/Bluetooth-এ (sndmix), HDA-র ring চুপ */
static struct thread *mix_thr;

static const struct { int hz; uint16_t fmt; int bit; } rate_tab[] = {
    { 8000, 0x0500, 0 }, { 11025, 0x4300, 1 }, { 16000, 0x0200, 2 }, { 22050, 0x4100, 3 },
    { 32000, 0x0A00, 4 }, { 44100, 0x4000, 5 }, { 48000, 0x0000, 6 }, { 88200, 0x4800, 7 },
    { 96000, 0x0800, 8 },
};

static int pick_rate(int want)
{
    int i, best = -1, bd = 0x7FFFFFFF;
    for (i = 0; i < (int)(sizeof(rate_tab) / sizeof(rate_tab[0])); i++) {
        int d = rate_tab[i].hz > want ? rate_tab[i].hz - want : want - rate_tab[i].hz;
        if (!(H.rates & (1u << rate_tab[i].bit))) continue;
        if (d < bd) { bd = d; best = i; }
    }
    return best < 0 ? 48000 : rate_tab[best].hz;
}

static uint16_t cur_fmt(void)
{
    int i;
    for (i = 0; i < (int)(sizeof(rate_tab) / sizeof(rate_tab[0])); i++)
        if (rate_tab[i].hz == rate) return (uint16_t)(rate_tab[i].fmt | 0x10 | (channels - 1));
    return (uint16_t)(0x10 | (channels - 1));
}

static void stream_stop(void)
{
    if (!H.sd) return;
    w8(H.sd + SD_CTL, (uint8_t)(r8(H.sd + SD_CTL) & ~0x02));
    wait_bits8(H.sd + SD_CTL, 0x02, 0, 20);
    w8(H.sd + SD_STS, 0x1C);
    running = 0;
}

/* stream reset করে নতুন ফরম্যাটে প্রস্তুত (চালু নয়); কাউন্টার শূন্য */
static void stream_program(void)
{
    int j;
    uint16_t fmt = cur_fmt();
    stream_stop();
    w8(H.sd + SD_CTL, (uint8_t)(r8(H.sd + SD_CTL) | 0x01));
    wait_bits8(H.sd + SD_CTL, 0x01, 0x01, 20);
    delay_ms(1);
    w8(H.sd + SD_CTL, (uint8_t)(r8(H.sd + SD_CTL) & ~0x01));
    wait_bits8(H.sd + SD_CTL, 0x01, 0, 20);
    delay_ms(1);
    memset(ring, 0, RING_SIZE);
    for (j = 0; j < NBDL; j++) {
        uint64_t a = ring_phys + (uint64_t)j * (RING_SIZE / NBDL);
        bdl[j * 4 + 0] = (uint32_t)a;
        bdl[j * 4 + 1] = (uint32_t)(a >> 32);
        bdl[j * 4 + 2] = RING_SIZE / NBDL;
        bdl[j * 4 + 3] = 0;                          /* IOC নয় */
    }
    w32(H.sd + SD_BDPL, (uint32_t)bdl_phys);
    w32(H.sd + SD_BDPU, (uint32_t)(bdl_phys >> 32));
    w32(H.sd + SD_CBL, RING_SIZE);
    w16(H.sd + SD_LVI, NBDL - 1);
    w16(H.sd + SD_FMT, fmt);
    w8(H.sd + SD_CTL + 2, (uint8_t)((r8(H.sd + SD_CTL + 2) & 0x0F) | (STREAM_TAG << 4)));
    for (j = 0; j < H.ndac; j++) {
        verb4(H.dacs[j], V4_SET_FMT, fmt);
        verb12(H.dacs[j], V_SET_STREAM, STREAM_TAG << 4);
    }
    fifo = r16(H.sd + SD_FIFOS) + 1u;
    hw_abs = zeroed_abs = wr_abs = 0;
    last_lpib = 0;
}

static void stream_start(void)
{
    last_lpib = 0;                                   /* SRST LPIB শূন্য করে (কিছু controller RUN-এ) */
    last_tick_ms = 0;                                /* ধাপ ৩৩ঝ */
    max_gap_ms = 0;
    underruns = 0;
    w8(H.sd + SD_CTL, (uint8_t)(r8(H.sd + SD_CTL) | 0x02));
    running = 1;
    idle_since = 0;
}

static unsigned frame_bytes(void);

/* টাইমার টিক: হার্ডওয়্যারের অবস্থান, বাজানো অংশ শূন্য, অলস হলে থামা */
static void in_tick(uint64_t ticks);
static volatile int in_running;
static void hw_fill_locked(void);                /* ধাপ ৩৯ঘ */
static void in_stop(void);                       /* ধাপ ৩৯ঙ: jack_poll */
static int ps_active_locked(void);

static void hda_tick(uint64_t ticks)
{
    uint64_t f;
    uint32_t lpib, d;
    if (in_running && !(ticks & 3)) in_tick(ticks);         /* ধাপ ৩৩ছ: রেকর্ড */
    if (!running || (ticks & 3)) return;
    f = spin_lock_irqsave(&lk);
    lpib = r32(H.sd + SD_LPIB) % RING_SIZE;
    d = (lpib + RING_SIZE - last_lpib) % RING_SIZE;
    /* অসম্ভব লাফ (পুরোনো LPIB) — নতুন ভিত্তি। ধাপ ৩৩ঝ: সীমা আগের টিক থেকে আসলে কত সময় গেল তা দিয়ে
     * (আগে সবসময় ~৫০ ms — CPU 0 ব্যস্ত থাকায় টিক দেরিতে এলে সত্যিকারের অগ্রগতিও বাদ পড়ত, হিসাব
     * কার্ডের পেছনে পড়ে শব্দ ভাঙত: মাউস নাড়া বা নতুন জানালা খোলার সময়) */
    {
        uint64_t gap = last_tick_ms ? ticks - last_tick_ms : 0, lim;
        if (gap > max_gap_ms) max_gap_ms = gap;
        lim = (uint64_t)rate * frame_bytes() * (gap > 25 ? gap : 25) / 500 + 8192;   /* ২× সময় + ফাঁক */
        if (lim > RING_SIZE - 1024) lim = RING_SIZE - 1024;
        if (d > lim) d = 0;
        last_tick_ms = ticks;
    }
    last_lpib = lpib;
    hw_abs += d;
    while (zeroed_abs < hw_abs) {
        uint32_t off = (uint32_t)(zeroed_abs % RING_SIZE);
        uint32_t n = RING_SIZE - off;
        if (n > hw_abs - zeroed_abs) n = (uint32_t)(hw_abs - zeroed_abs);
        memset(ring + off, 0, n);
        zeroed_abs += n;
    }
    if (!usb_route) hw_fill_locked();                /* ধাপ ৩৯ঘ: সব stream মিশিয়ে সামনে ভরা */
    if (usb_route || !ps_active_locked()) {          /* ৩৯ঘ: কোনো stream-এ শব্দ নেই (আগে: hw_abs >= wr_abs) */
        if (!idle_since) idle_since = ticks;
        else if (ticks - idle_since > 2000) {   /* সব বাজানো শেষ — থামা (ইন্টারাপ্টে, অপেক্ষা ছাড়া) */
            w8(H.sd + SD_CTL, (uint8_t)(r8(H.sd + SD_CTL) & ~0x02));
            running = 0;
            rep_underruns = underruns;               /* ধাপ ৩৩ঝ: পরের syscall-এ dmesg-এ (এখানে IRQ) */
            rep_gap = max_gap_ms;
            rep_bytes = hw_abs;
            rep_pending = 1;
        }
    } else {
        idle_since = 0;
    }
    spin_unlock_irqrestore(&lk, f);
}

static unsigned frame_bytes(void) { return (unsigned)channels * 2u; }

/* ধাপ ৩৩ঝ: শেষ বাজানোর হিসাব (dmesg | grep hda) — syscall থেকে ডাকা, IRQ থেকে নয় */
static void report_stats(void)
{
    if (!rep_pending) return;
    rep_pending = 0;
    if (rep_bytes < 65536) return;
    kprintf("hda: played %llu KiB, underruns %llu, longest tick gap %llu ms\n",
            (unsigned long long)(rep_bytes / 1024), (unsigned long long)rep_underruns, (unsigned long long)rep_gap);
}

/* ---------- ধাপ ৩৯ঘ: stream, মেশানো, লেখা ----------
 * (আগে: space_locked — কার্ডের ring-এ কত জায়গা; copy_scaled — লেখার সময় ভলিউম। এখন ভলিউম মেশানোর সময়,
 * তাই বদলালে ~৪০ ms-এ শোনা যায়; কার্ডের ring-এর হিসাব hw_fill_locked-এ) */
static unsigned ps_fb(const struct pstream *s) { return s->ch == 1 ? 2u : 4u; }

static uint64_t ps_limit(const struct pstream *s)   /* কত বাইট জমা থাকতে পারে */
{
    unsigned fb = ps_fb(s);
    uint64_t b = (uint64_t)s->rate * fb * (s->lat_ms ? s->lat_ms : PS_DEF_MS) / 1000;
    uint32_t sz = s->size ? s->size : PS_SIZE;       /* ৪৩খ */
    if (b > sz - 1024) b = sz - 1024;
    return b / fb * fb;
}

static uint64_t ps_space_locked(const struct pstream *s)
{
    uint64_t used = s->wr - s->rd, lim = ps_limit(s);
    return used + ps_fb(s) <= lim ? (lim - used) / ps_fb(s) * ps_fb(s) : 0;
}

static int ps_cur_pid(void)
{
    struct process *pr = proc_current();
    return pr && pr->pid ? pr->pid : -1;
}

/* এই প্রসেসের stream (create = না থাকলে নতুন; buffer নয় — সেটা প্রথম লেখায়) */
static struct pstream *ps_get(int create)
{
    int pid = ps_cur_pid(), i, pick = -1;
    uint64_t now = timer_uptime_ms(), oldest = ~0ull, f;
    struct pstream *s = NULL;
    f = spin_lock_irqsave(&lk);
    for (i = 0; i < MAX_PS; i++)
        if (ps[i].pid == pid) { s = &ps[i]; s->last = now; break; }
    if (!s && create) {
        for (i = 0; i < MAX_PS; i++)
            if (!ps[i].pid) { pick = i; break; }
        if (pick < 0)                                /* সব ভরা — ১০ s অলস, শব্দ নেই এমন সবচেয়ে পুরোনোটা */
            for (i = 0; i < MAX_PS; i++)
                if (ps[i].pid != PS_ORPHAN && ps[i].wr == ps[i].rd && now - ps[i].last > 10000 && ps[i].last < oldest) {
                    oldest = ps[i].last;
                    pick = i;
                }
        if (pick >= 0) {
            struct process *pr = proc_current();
            s = &ps[pick];
            s->pid = pid;
            s->opid = pid;
            memset(s->name, 0, sizeof(s->name));
            if (pr) strncpy(s->name, pr->name, sizeof(s->name) - 1);
            s->rate = 48000;                         /* আগের মতো: শুরুতে 48 kHz স্টেরিও */
            s->ch = 2;
            s->rd = s->wr;
            s->frac = 0;
            s->have_prev = 0;
            s->lat_ms = 0;
            s->last = s->last_write = now;
            s->underruns = s->rep_bytes = 0;
            s->starving = 0;
        }
    }
    spin_unlock_irqrestore(&lk, f);
    return s;
}

/* রেকর্ডের জন্য (lk ধরে ডাকা হতে পারে — তাই lock ছাড়া): এই প্রসেসের ফরম্যাট, না থাকলে 48 kHz স্টেরিও */
static void ps_cfg_nolock(int *r, int *c)
{
    int pid = ps_cur_pid(), i;
    *r = 48000;
    *c = 2;
    for (i = 0; i < MAX_PS; i++)
        if (ps[i].pid == pid) { *r = ps[i].rate; *c = ps[i].ch; return; }
}

static int ps_active_locked(void)                /* কোনো stream-এ শব্দ জমা আছে */
{
    int i;
    for (i = 0; i < MAX_PS; i++)
        if (ps[i].pid && ps[i].buf && ps[i].wr - ps[i].rd >= ps_fb(&ps[i])) return 1;
    return 0;
}

/* ধাপ ৪৩খ: যারা বাজছে সবাই লম্বা জমা চেয়েছে (গান) — তখন যন্ত্রেও বেশি আগে থেকে; অন্য কেউ (ব্রাউজার, খেলা) বাজলে
 * আগের মতো কম দেরি */
static int ps_deep_locked(void)
{
    int i, n = 0;
    for (i = 0; i < MAX_PS; i++) {
        if (!ps[i].pid || !ps[i].buf || ps[i].wr - ps[i].rd < ps_fb(&ps[i])) continue;
        if (ps[i].lat_ms < PS_DEEP_MS) return 0;
        n++;
    }
    return n > 0;
}

/* ধাপ ৪৩খ: কোনো প্রোগ্রাম সবে শুরু করেছে বা একটু পিছিয়ে — ms-এর চেয়ে কম শব্দ হাতে */
static int ps_short_locked(unsigned ms)
{
    int i;
    for (i = 0; i < MAX_PS; i++) {
        uint64_t have = ps[i].wr - ps[i].rd;
        if (!ps[i].pid || ps[i].pid == PS_ORPHAN || !ps[i].buf || have < ps_fb(&ps[i])) continue;
        if (timer_uptime_ms() - ps[i].last_write > 120) continue;   /* আর লিখছে না: গানের শেষটুকু — অপেক্ষা নয় */
        if (have < (uint64_t)ps[i].rate * ms / 1000 * ps_fb(&ps[i])) return 1;
    }
    return 0;
}

/* ধাপ ৪৩খ: বড় buffer (dsp_mu ধরে)। শুধু জমা শব্দ না থাকলে বদল — অবস্থান মাপে ভাগ হয়, তাই মাঝপথে নয়। RAM না পেলে
 * আগেরটাই থাকে (সীমাও আগের) */
static void ps_grow(struct pstream *s)
{
    uint64_t f, ph, old = 0;
    if (s->size >= PS_BIG_PAGES * 4096u || s->wr != s->rd) return;
    ph = alloc_dma(PS_BIG_PAGES);
    if (!ph) return;
    f = spin_lock_irqsave(&lk);
    if (s->buf) old = s->phys;
    s->phys = ph;
    s->buf = (uint8_t *)pmm_phys_to_virt(ph);
    s->size = PS_BIG_PAGES * 4096u;
    spin_unlock_irqrestore(&lk, f);
    if (old) pmm_free_pages(old, PS_PAGES);
}

static int ps_others_active(const struct pstream *me)
{
    uint64_t f = spin_lock_irqsave(&lk);
    int i, r = 0;
    for (i = 0; i < MAX_PS; i++)
        if (&ps[i] != me && ps[i].pid && ps[i].buf && ps[i].wr - ps[i].rd >= ps_fb(&ps[i])) r = 1;
    spin_unlock_irqrestore(&lk, f);
    return r;
}

static void ps_load(const struct pstream *s, int32_t v[2])
{
    int16_t a[2];
    uint32_t off = (uint32_t)(s->rd & (s->size - 1));
    if (s->ch == 1) { memcpy(a, s->buf + off, 2); a[1] = a[0]; }
    else memcpy(a, s->buf + off, 4);
    v[0] = a[0];
    v[1] = a[1];
}

/* lk ধরে ডাকো। out-এ nfr (≤ MIX_CHUNK) স্টেরিও ফ্রেম, hz-এ: সব stream-এর যোগফল; vol = মূল ভলিউমও লাগানো।
 * ফেরত: কয়টা stream শব্দ দিল */
static int mix_chunk(int16_t *out, unsigned nfr, int hz, int vol)
{
    int32_t acc[MIX_CHUNK * 2];
    unsigned i;
    int k, n = 0;
    if (nfr > MIX_CHUNK) nfr = MIX_CHUNK;
    memset(acc, 0, nfr * 2 * sizeof(int32_t));
    for (k = 0; k < MAX_PS; k++) {
        struct pstream *s = &ps[k];
        unsigned fb, got = 0;
        uint32_t step;
        uint64_t rd0;
        int dry = 0;
        if (!s->pid || !s->buf) continue;
        fb = ps_fb(s);
        step = (uint32_t)(((uint64_t)s->rate << 16) / (uint64_t)(hz > 0 ? hz : 48000));
        if (!step) step = 1;
        rd0 = s->rd;
        for (i = 0; i < nfr && !dry; i++) {
            int32_t cur[2];
            if (!s->have_prev) {
                if (s->wr - s->rd < fb) { dry = 1; break; }
                ps_load(s, s->prev);
                s->rd += fb;
                s->have_prev = 1;
                s->frac = 0;
            }
            while (s->frac >= 65536) {
                if (s->wr - s->rd < fb) { dry = 1; break; }
                ps_load(s, s->prev);
                s->rd += fb;
                s->frac -= 65536;
            }
            if (dry) break;
            if (s->frac) {                           /* দুই ফ্রেমের মাঝে — রৈখিক */
                int32_t nx[2];
                if (s->wr - s->rd < fb) { dry = 1; break; }
                ps_load(s, nx);
                cur[0] = s->prev[0] + (int32_t)(((int64_t)(nx[0] - s->prev[0]) * s->frac) >> 16);
                cur[1] = s->prev[1] + (int32_t)(((int64_t)(nx[1] - s->prev[1]) * s->frac) >> 16);
            } else {
                cur[0] = s->prev[0];
                cur[1] = s->prev[1];
            }
            acc[i * 2] += cur[0];
            acc[i * 2 + 1] += cur[1];
            s->frac += step;
            got++;
        }
        if (got) { n++; s->starving = 0; }
        s->rep_bytes += s->rd - rd0;
        if (dry) {
            s->starving = 1;
            if (s->pid == PS_ORPHAN) { s->pid = 0; s->have_prev = 0; }   /* প্রোগ্রাম নেই, শব্দও শেষ */
        }
    }
    {
        int gl = 32768, gr = 32768;
        if (vol) { gl = vol_l * vol_l * 32768 / 10000; gr = vol_r * vol_r * 32768 / 10000; }
        for (i = 0; i < nfr; i++) {
            int32_t l = acc[i * 2], r = acc[i * 2 + 1];
            if (gl < 32768) l = (int32_t)(((int64_t)l * gl) >> 15);
            if (gr < 32768) r = (int32_t)(((int64_t)r * gr) >> 15);
            if (l > 32767) l = 32767;
            if (l < -32768) l = -32768;
            if (r > 32767) r = 32767;
            if (r < -32768) r = -32768;
            out[i * 2] = (int16_t)l;
            out[i * 2 + 1] = (int16_t)r;
        }
    }
    return n;
}

static uint64_t lead_bytes(void)                 /* কার্ডের ring-এ কতটা আগে থেকে মেশানো থাকবে */
{
    uint64_t ms = LEAD_MIN_MS;
    if (max_gap_ms * 2 + 10 > ms) ms = max_gap_ms * 2 + 10;   /* টিক দেরিতে এসেছিল — বেশি */
    if (ms > LEAD_MAX_MS) ms = LEAD_MAX_MS;
    return (uint64_t)rate * frame_bytes() * ms / 1000 / frame_bytes() * frame_bytes();
}

/* lk ধরে ডাকো: কার্ডের ring hw_abs + lead পর্যন্ত মেশানো শব্দে ভরা (wr_abs = কতদূর ভরা) */
static void hw_fill_locked(void)
{
    uint64_t min_wr = hw_abs + fifo + 256, target, lim;
    unsigned fbh = frame_bytes();
    if (!running) return;
    if (wr_abs < min_wr) {                           /* টিক এত দেরিতে এল যে কার্ড সামনে চলে গেছে */
        if (wr_abs && ps_active_locked()) underruns++;
        wr_abs = (min_wr + fbh - 1) / fbh * fbh;
    }
    target = hw_abs + lead_bytes();
    lim = zeroed_abs + RING_SIZE - 1024;
    if (target > lim) target = lim;
    while (wr_abs + fbh <= target) {
        uint32_t off = (uint32_t)(wr_abs % RING_SIZE);
        uint64_t n = RING_SIZE - off;
        if (n > target - wr_abs) n = target - wr_abs;
        if (n > MIX_CHUNK * fbh) n = MIX_CHUNK * fbh;
        n -= n % fbh;
        if (!n) break;
        if (!usb_route) mix_chunk((int16_t *)(ring + off), (unsigned)(n / fbh), rate, 1);
        wr_abs += n;                                 /* USB-তে বাজলে এখানে চুপ (আগেই ০) */
    }
    __asm__ __volatile__("sfence" ::: "memory");
}

/* dmesg: প্রতিটা প্রোগ্রামের হিসাব, শব্দ থামার ২ s পরে (syscall থেকে ডাকা, IRQ নয়) */
static void ps_report(void)
{
    uint64_t now = timer_uptime_ms();
    int i;
    for (i = 0; i < MAX_PS; i++) {
        struct pstream *s = &ps[i];
        if (s->rep_bytes < 65536 || s->wr != s->rd || now - s->last_write < 2000) continue;
        kprintf("hda: %s (pid %d) played %llu KiB, underruns %llu\n", s->name[0] ? s->name : "?",
                s->opid, (unsigned long long)(s->rep_bytes / 1024), (unsigned long long)s->underruns);
        s->rep_bytes = 0;
        s->underruns = 0;
    }
}

/* কার্ড থামা থাকলে চালু (dsp_mu ধরে; stream_program-এ অপেক্ষা আছে) */
static void hw_ensure_running(void)
{
    uint64_t f;
    if (usb_route || !info.present || running) return;
    stream_program();
    max_gap_ms = 0;
    stream_start();
    f = spin_lock_irqsave(&lk);
    hw_fill_locked();
    spin_unlock_irqrestore(&lk, f);
}

/* ---------- ধাপ ৩৯ঙ: জ্যাক দেখা (sndmix থেকে, প্রতি ৫০০ ms; dsp_mu ধরে ডাকো) ---------- */
static void jack_poll(void)
{
    int i, hp = 0, det = 0, ni;
    if (!info.present || !n_outp) return;
    for (i = 0; i < n_outp; i++) {
        struct jpin *j = &outp[i];
        int pr;
        if (!j->detect || !j->jack) continue;
        pr = pin_sense(j);
        if (pr < 0) continue;
        if (pr != j->present) {
            j->present = pr;
            kprintf("hda: %s jack (pin 0x%x): %s\n", devname[j->dev], (unsigned)j->nid, pr ? "plugged in" : "pulled out");
        }
        if (j->dev == 2) { det = 1; if (pr) hp = 1; }
    }
    for (i = 0; i < n_outp; i++) {                   /* হেডফোন লাগানো → স্পিকার বন্ধ; line out যেমন ছিল */
        struct jpin *j = &outp[i];
        int want = j->dev == 1 ? !hp : 1;
        if (want == j->on) continue;
        verb12(j->nid, V_SET_PINCTL, want ? j->ctl : 0);
        j->on = want;
        kprintf("hda: speaker (pin 0x%x) %s\n", (unsigned)j->nid, want ? "on" : "off - headphones are plugged in");
    }
    hp_plugged = hp;
    hp_detect = det;
    for (i = 0; i < n_icand; i++) {                  /* রেকর্ড: জ্যাকে মাইক লাগানো / খোলা */
        struct icand *c = &icands[i];
        int pr;
        if (!c->j.jack || !c->j.detect) continue;
        pr = pin_sense(&c->j);
        if (pr >= 0 && pr != c->j.present) {
            c->j.present = pr;
            kprintf("hda: %s (pin 0x%x): %s\n", in_name(c->j.dev, c->conn), (unsigned)c->j.nid, pr ? "plugged in" : "pulled out");
        }
    }
    ni = select_input();
    if (ni >= 0 && ni != in_cur) {
        uint64_t f;
        if (in_running) in_stop();                   /* পরের read নতুন পথে আবার শুরু করে */
        f = spin_lock_irqsave(&lk);
        info.in_desc[0] = '\0';
        spin_unlock_irqrestore(&lk, f);
        in_cur = ni;
        apply_input(ni);
    }
}

/* ---------- USB/Bluetooth-এ মেশানো: "sndmix" kernel thread (BKL ধরে চলে) ---------- */
#define USB_CHUNK 480                            /* ১০ ms @ 48 kHz */
static int sndmix_main(void *arg)
{
    static int16_t ub[USB_CHUNK * 2];
    (void)arg;
    for (;;) {
        uint64_t f;
        int act, deep;
        if (info.present && n_outp && timer_uptime_ms() - jack_last >= 500) {   /* ধাপ ৩৯ঙ: জ্যাক */
            jack_last = timer_uptime_ms();
            kmutex_lock(&dsp_mu);
            jack_poll();
            kmutex_unlock(&dsp_mu);
        }
        usb_route = uaudio_out_active();
        if (!usb_route) {
            if (info.present && !running) {          /* প্রোগ্রাম শেষ অথচ শব্দ বাকি (যেমন USB খুলে নেওয়া হলো) */
                f = spin_lock_irqsave(&lk);
                act = ps_active_locked();
                spin_unlock_irqrestore(&lk, f);
                if (act) {
                    kmutex_lock(&dsp_mu);
                    hw_ensure_running();
                    kmutex_unlock(&dsp_mu);
                }
            }
            sched_sleep_ms(20);
            continue;
        }
        f = spin_lock_irqsave(&lk);
        act = ps_active_locked();
        deep = act && ps_deep_locked();              /* ৪৩খ */
        /* ৪৩খ: এক টুকরোর (১০ ms) কম শব্দ, অথচ যন্ত্রে এখনো যথেষ্ট আছে — একটু অপেক্ষা; আগে বাকিটা চুপ দিয়ে ভরে
         * গানের শুরুতে আর seek-এর পরে ছোট ছোট ফাঁক পড়ত */
        if (act && ps_short_locked(12) && uaudio_out_queued_ms() > 40) {
            spin_unlock_irqrestore(&lk, f);
            sched_sleep_ms(4);
            continue;
        }
        if (act) {
            mix_chunk(ub, USB_CHUNK / 2, 48000, 0);  /* ভলিউম uaudio/bta নিজে (Bluetooth-এ স্পিকারের নিজের ভলিউম) */
            mix_chunk(ub + USB_CHUNK, USB_CHUNK / 2, 48000, 0);
        }
        spin_unlock_irqrestore(&lk, f);
        if (!act) { sched_sleep_ms(10); continue; }
        /* যন্ত্রে ~১০০ ms — নতুন শব্দ দ্রুত শোনা যায়; ৪৩খ: শুধু গান বাজলে ~২৫০ ms — কিছু আটকালেও গান চলে */
        uaudio_out_deep(deep);
        uaudio_out_latency(48000u * 4u * (deep ? 250u : 100u) / 1000u, 48000, 2);
        if (uaudio_write(ub, sizeof(ub), 48000, 2, vol_l, vol_r) < 0) sched_sleep_ms(10);
    }
    return 0;
}

static void mix_thread_ensure(void)
{
    if (mix_thr) return;
    mix_thr = sched_create_kthread("sndmix", sndmix_main, NULL);
    if (!mix_thr) kprintf("hda: cannot start the sndmix thread (USB/Bluetooth sound)\n");
}

/* প্রোগ্রাম শেষ (proc_exit): জমা শব্দ থাকলে বাজা শেষ হওয়া পর্যন্ত রাখা, না থাকলে খালি */
void hda_proc_exit(int pid)
{
    uint64_t f = spin_lock_irqsave(&lk);
    int i;
    for (i = 0; i < MAX_PS; i++)
        if (ps[i].pid == pid && pid > 0) {
            if (ps[i].buf && ps[i].wr - ps[i].rd >= ps_fb(&ps[i])) ps[i].pid = PS_ORPHAN;
            else { ps[i].pid = 0; ps[i].have_prev = 0; }
        }
    spin_unlock_irqrestore(&lk, f);
}

static int64_t dsp_write_l(void *ctx, uint64_t o, const void *buf, size_t len)
{
    const uint8_t *src = (const uint8_t *)buf;
    size_t done = 0;
    struct pstream *s;
    unsigned fb;
    (void)ctx; (void)o;
    usb_route = uaudio_out_active();                 /* ধাপ ৩৪ঘ: USB স্পিকার / ৩৫গ: Bluetooth — sndmix পাঠায় */
    if (!usb_route && !info.present) return -ENODEV;
    report_stats();                                  /* ধাপ ৩৩ঝ */
    ps_report();
    s = ps_get(1);
    if (!s) return -EBUSY;                           /* ৮টা প্রোগ্রাম একসাথে বাজাচ্ছে */
    if (!s->buf) {
        uint64_t ph = alloc_dma(PS_PAGES), f0;
        if (!ph) return -ENOMEM;
        f0 = spin_lock_irqsave(&lk);                 /* ৪৩খ: size আর buf একসাথে */
        s->size = PS_SIZE;
        s->phys = ph;
        s->buf = (uint8_t *)pmm_phys_to_virt(ph);
        spin_unlock_irqrestore(&lk, f0);
    }
    mix_thread_ensure();
    fb = ps_fb(s);
    len -= len % fb;
    while (done < len) {
        uint64_t f, sp;
        usb_route = uaudio_out_active();
        if (!usb_route && !info.present) return done ? (int64_t)done : -ENODEV;
        hw_ensure_running();
        f = spin_lock_irqsave(&lk);
        s->last = timer_uptime_ms();
        sp = ps_space_locked(s);
        spin_unlock_irqrestore(&lk, f);
        if (sp == 0) {
            if (nonblock) return done ? (int64_t)done : -EAGAIN;
            if (sched_should_abort()) return done ? (int64_t)done : -EINTR;
            dsp_sleep(4);                            /* ৩৪ঙ-৫: dsp_mu ছেড়ে */
            continue;
        }
        {
            uint32_t off = (uint32_t)(s->wr & (s->size - 1));
            uint64_t n = s->size - off;
            if (n > sp) n = sp;
            if (n > len - done) n = len - done;
            memcpy(s->buf + off, src + done, n);     /* মেশানো [rd, wr) পড়ে — এখানে তার বাইরে */
            f = spin_lock_irqsave(&lk);
            if (s->starving && s->have_prev) s->underruns++;   /* ফুরিয়ে যাওয়ার পরে আবার লেখা */
            s->starving = 0;
            s->wr += n;
            s->last_write = timer_uptime_ms();
            if (!usb_route) hw_fill_locked();        /* টিকের অপেক্ষা ছাড়াই */
            spin_unlock_irqrestore(&lk, f);
            done += n;
        }
    }
    return (int64_t)done;
}

/* SYNC: নিজের জমা শব্দ মেশানো শেষ, তারপর কার্ড/যন্ত্রে যা আছে তা বাজা পর্যন্ত (৩ s সীমা) */
static void ps_drain(struct pstream *s)
{
    uint64_t end = timer_uptime_ms() + 3000, f, tail;
    while (s->wr - s->rd >= ps_fb(s) && timer_uptime_ms() < end && !sched_should_abort()) {
        if (!usb_route) hw_ensure_running();
        dsp_sleep(5);
    }
    if (usb_route) {
        uint64_t ms = uaudio_out_delay(48000, 2) / 4 * 1000 / 48000;
        if (ms > 1000) ms = 1000;
        if (ms) dsp_sleep((unsigned)ms);
        return;
    }
    f = spin_lock_irqsave(&lk);
    tail = wr_abs;
    spin_unlock_irqrestore(&lk, f);
    while (running && hw_abs < tail && timer_uptime_ms() < end && !sched_should_abort()) dsp_sleep(5);
}

/* ---------- ধাপ ৩৩ছ: রেকর্ড (input stream, tag 2) ----------
 * সবসময় stereo 16-bit-এ ধরা (অনেক ADC mono পারে না); mono চাইলে ড্রাইভার মেশায়। DMA ring-এ লেখে,
 * LPIB = কতটা লেখা হলো; পাঠক rd_abs থেকে পড়ে। পিছিয়ে পড়লে (ring প্রায় ভরা) পুরোনো অংশ বাদ।
 * ৩ সেকেন্ড কেউ না পড়লে টিক stream থামায়। মাইকের জোর: /dev/mixer MIC/RECLEV (৫০ = ১×, ১০০ = ২×)। */
#define IN_TAG 2
static uint8_t *ring_in;
static uint64_t ring_in_phys;
static uint32_t *bdl_in;
static uint64_t bdl_in_phys;
static volatile uint64_t in_hw_abs, rd_abs;
static uint32_t in_last_lpib;
static volatile uint64_t in_last_read;
static int mic_gain = 50;
/* ধাপ ৩৬স: Mic স্লাইডার → গুণ (/50): ০-৫০ আগের মতো (৫০ = ১×), ৫০-১০০ = ১× থেকে ৪× (আগে সর্বোচ্চ ২×) */
static int mic_eff(void) { return mic_gain <= 50 ? mic_gain : 50 + (mic_gain - 50) * 3; }
/* ধাপ ৩৬থ: USB মাইকে স্লাইডার আগে মাইকের নিজের volume বদলায় (xhci.c); ৬৭-এর ওপরে বাড়তি সফটওয়্যার জোর (সর্বোচ্চ ২×) */
static int mic_eff_usb(void) { return mic_gain <= 66 ? 50 : 50 + (mic_gain - 66) * 50 / 34; }
static uint64_t overruns;

/* ধাপ ৩৬ষ: কয়েকজন একসাথে পড়া (যেমন Rozy পেছনে + Sound recorder) — আগে সবার একটাই rd_abs ছিল, তাই
 * প্রত্যেকে পালা করে অর্ধেক শব্দ পেত (রেকর্ড দ্বিগুণ দ্রুত বাজত, whisper কাটা শব্দ পেত)। এখন প্রতিটা
 * প্রসেসের নিজের অবস্থান, আর প্রথম পড়ার সময়ের rate/channels (পরে কেউ বাজাতে rate বদলালেও রেকর্ড বদলায় না)।
 * কার্ড সবসময় 48 kHz স্টেরিওতে ধরে; অন্য rate চাইলে পাঠকের জন্য নামানো/বাড়ানো। */
#define MAX_RDR 6
struct dsp_reader {
    int pid;
    uint64_t pos;                  /* ring-এ বাইট (৪ বাইট/ফ্রেম) */
    uint32_t acc;                  /* rate বদলের ভগ্নাংশ (Q16) */
    uint64_t upos;                 /* USB মাইকে অবস্থান (ফ্রেম << 16) */
    int rate, ch;
    uint64_t last;                 /* শেষ পড়া (ms) */
};
static struct dsp_reader rdrs[MAX_RDR];

static struct dsp_reader *rdr_get(int create)
{
    struct process *pr = proc_current();
    int pid = pr ? pr->pid : 0, i, pick = -1;
    uint64_t now = timer_uptime_ms(), oldest = ~0ull;
    for (i = 0; i < MAX_RDR; i++)
        if (rdrs[i].pid == pid && pid && now - rdrs[i].last < 10000) { rdrs[i].last = now; return &rdrs[i]; }
    if (!create) return NULL;
    for (i = 0; i < MAX_RDR; i++) {
        if (!rdrs[i].pid || now - rdrs[i].last > 5000) { pick = i; break; }
        if (rdrs[i].last < oldest) { oldest = rdrs[i].last; pick = i; }
    }
    rdrs[pick].pid = pid ? pid : -1;
    rdrs[pick].pos = in_hw_abs - in_hw_abs % 4;   /* এখন থেকে (পুরোনো শব্দ নয়) */
    rdrs[pick].acc = 0;
    rdrs[pick].upos = uaudio_mic_present() ? uaudio_pos_now() : 0;
    ps_cfg_nolock(&rdrs[pick].rate, &rdrs[pick].ch);   /* ৩৯ঘ: এই প্রসেসের ফরম্যাট (আগে সবার একটাই) */
    rdrs[pick].last = now;
    return &rdrs[pick];
}

static int rdr_others_active(const struct dsp_reader *me)   /* অন্য কেউ সম্প্রতি পড়ছে */
{
    uint64_t now = timer_uptime_ms();
    int i;
    for (i = 0; i < MAX_RDR; i++)
        if (&rdrs[i] != me && rdrs[i].pid && now - rdrs[i].last < 1500) return 1;
    return 0;
}

static uint16_t in_fmt(void)
{
    int i;
    for (i = 0; i < (int)(sizeof(rate_tab) / sizeof(rate_tab[0])); i++)
        if (rate_tab[i].hz == 48000) return (uint16_t)(rate_tab[i].fmt | 0x10 | 1);   /* ৩৬ষ: সবসময় 48 kHz */
    return 0x11;
}

static void in_stop(void)
{
    if (!H.sdi) return;
    w8(H.sdi + SD_CTL, (uint8_t)(r8(H.sdi + SD_CTL) & ~0x02));
    wait_bits8(H.sdi + SD_CTL, 0x02, 0, 20);
    w8(H.sdi + SD_STS, 0x1C);
    in_running = 0;
}

static void in_start(void)
{
    int j;
    uint16_t fmt = in_fmt();
    in_stop();
    w8(H.sdi + SD_CTL, (uint8_t)(r8(H.sdi + SD_CTL) | 0x01));
    wait_bits8(H.sdi + SD_CTL, 0x01, 0x01, 20);
    delay_ms(1);
    w8(H.sdi + SD_CTL, (uint8_t)(r8(H.sdi + SD_CTL) & ~0x01));
    wait_bits8(H.sdi + SD_CTL, 0x01, 0, 20);
    delay_ms(1);
    for (j = 0; j < NBDL; j++) {
        uint64_t a = ring_in_phys + (uint64_t)j * (RING_SIZE / NBDL);
        bdl_in[j * 4 + 0] = (uint32_t)a;
        bdl_in[j * 4 + 1] = (uint32_t)(a >> 32);
        bdl_in[j * 4 + 2] = RING_SIZE / NBDL;
        bdl_in[j * 4 + 3] = 0;
    }
    w32(H.sdi + SD_BDPL, (uint32_t)bdl_in_phys);
    w32(H.sdi + SD_BDPU, (uint32_t)(bdl_in_phys >> 32));
    w32(H.sdi + SD_CBL, RING_SIZE);
    w16(H.sdi + SD_LVI, NBDL - 1);
    w16(H.sdi + SD_FMT, fmt);
    w8(H.sdi + SD_CTL + 2, (uint8_t)((r8(H.sdi + SD_CTL + 2) & 0x0F) | (IN_TAG << 4)));
    verb4(H.adc, V4_SET_FMT, fmt);
    verb12(H.adc, V_SET_STREAM, IN_TAG << 4);
    in_hw_abs = rd_abs = 0;
    for (j = 0; j < MAX_RDR; j++) { rdrs[j].pos = 0; rdrs[j].acc = 0; }   /* ৩৬ষ */
    in_last_lpib = 0;
    in_last_read = timer_uptime_ms();
    w8(H.sdi + SD_CTL, (uint8_t)(r8(H.sdi + SD_CTL) | 0x02));
    in_running = 1;
}

static void in_tick(uint64_t ticks)
{
    uint32_t lpib, d;
    lpib = r32(H.sdi + SD_LPIB) % RING_SIZE;
    d = (lpib + RING_SIZE - in_last_lpib) % RING_SIZE;
    if (d > 48000u * 4u / 20 + 8192) d = 0;      /* ৩৬ষ: কার্ড সবসময় 48 kHz */
    in_last_lpib = lpib;
    in_hw_abs += d;
    if (timer_uptime_ms() - in_last_read > 3000) {          /* কেউ পড়ছে না — থামা (অপেক্ষা ছাড়া) */
        w8(H.sdi + SD_CTL, (uint8_t)(r8(H.sdi + SD_CTL) & ~0x02));
        in_running = 0;
    }
    (void)ticks;
}

static int64_t dsp_read_l(void *ctx, uint64_t o, void *buf, size_t len)
{
    uint8_t *dst = (uint8_t *)buf;
    size_t done = 0;
    unsigned fb;
    uint64_t wait0;
    struct dsp_reader *rd = rdr_get(1);              /* ৩৬ষ: এই প্রসেসের অবস্থান */
    uint32_t step = (uint32_t)((48000ull << 16) / (uint64_t)(rd->rate > 0 ? rd->rate : 48000));
    (void)ctx; (void)o;
    fb = rd->ch == 1 ? 2u : 4u;
    if (uaudio_mic_present()) {                      /* ধাপ ৩৩ড: USB মাইক আগে */
        int64_t r;
        int t = !sched_bkl_held();                   /* ৩৪ঙ-৫ (dsp_write_l-এর মতো) */
        if (t) sched_bkl_enter();
        r = uaudio_read_at(&rd->upos, buf, len, rd->rate, rd->ch, mic_eff_usb());   /* ৩৬স, ৩৬ষ, ৩৬থ */
        if (t) sched_bkl_exit();
        rd->last = timer_uptime_ms();
        return r;
    }
    if (!info.in_present || !ring_in) return 0;              /* রেকর্ড করার পথ নেই */
    len -= len % fb;
    if (!len) return 0;
    if (!in_running) in_start();
    in_last_read = timer_uptime_ms();
    wait0 = in_last_read;
    while (done < len) {
        uint64_t f = spin_lock_irqsave(&lk), avail, need;
        if (rd->pos > in_hw_abs + 4096) rd->pos = in_hw_abs - in_hw_abs % 4;   /* ৩৬ষ: stream আবার শুরু */
        avail = in_hw_abs > rd->pos ? in_hw_abs - rd->pos : 0;
        if (avail > RING_SIZE - 8192) {                      /* পিছিয়ে পড়েছে — পুরোনোটা বাদ */
            rd->pos = in_hw_abs - RING_SIZE / 2;
            rd->pos -= rd->pos % 4;
            avail = in_hw_abs - rd->pos;
            overruns++;
        }
        spin_unlock_irqrestore(&lk, f);
        need = (uint64_t)(len - done) / fb * 4;               /* ring-এ সবসময় stereo (৪ বাইট/ফ্রেম) */
        if (avail < 4) {
            if (done >= 4096 || done == len) break;          /* যতটা আছে দিয়ে দেওয়া */
            if (sched_should_abort()) return done ? (int64_t)done : -EINTR;
            if (timer_uptime_ms() - wait0 > 1500) {          /* কার্ড কিছুই দিচ্ছে না (যেমন ইনপুট নেই) */
                kprintf("hda: recording gets no data\n");
                return done ? (int64_t)done : -EIO;
            }
            in_last_read = timer_uptime_ms();
            dsp_sleep(4);                            /* ৩৪ঙ-৫ */
            continue;
        }
        if (need > avail) need = avail - avail % 4;
        wait0 = timer_uptime_ms();
        while (need >= 4 && done + fb <= len && in_hw_abs >= rd->pos + 4) {
            uint32_t off = (uint32_t)(rd->pos % RING_SIZE);
            const int16_t *sp = (const int16_t *)(ring_in + off);
            int32_t l = sp[0], r = sp[1];
            {
                int me = mic_eff();                      /* ৩৬স */
                l = l * me / 50; r = r * me / 50;
            }
            if (l > 32767) l = 32767;
            if (l < -32768) l = -32768;
            if (r > 32767) r = 32767;
            if (r < -32768) r = -32768;
            if (rd->ch == 1) {
                int16_t m = (int16_t)((l + r) / 2);
                memcpy(dst + done, &m, 2);
                done += 2;
            } else {
                int16_t lr[2] = { (int16_t)l, (int16_t)r };
                memcpy(dst + done, lr, 4);
                done += 4;
            }
            rd->acc += step;                         /* ৩৬ষ: 48 kHz থেকে পাঠকের rate-এ */
            while (rd->acc >= 65536) { rd->acc -= 65536; rd->pos += 4; need = need >= 4 ? need - 4 : 0; }
        }
    }
    in_last_read = timer_uptime_ms();
    rd->last = in_last_read;
    return (int64_t)done;
}

static int dsp_poll_l(void *ctx, int events)
{
    uint64_t f, sp, want = 4096;
    struct pstream *s = (events & VFS_POLLOUT) ? ps_get(0) : NULL;   /* ৩৯ঘ: নিজের stream-এ জায়গা (USB-তেও) */
    (void)ctx;
    f = spin_lock_irqsave(&lk);
    if (s) { sp = ps_space_locked(s); if (ps_limit(s) / 2 < want) want = ps_limit(s) / 2; }
    else sp = info.present || uaudio_out_active() ? 4096 : 0;          /* এখনো লেখেনি — পুরোটা খালি */
    spin_unlock_irqrestore(&lk, f);
    {
        int rv = (events & VFS_POLLOUT) && sp >= want ? VFS_POLLOUT : 0;
        if (events & VFS_POLLIN) {                   /* ৩৬ষ: এই প্রসেসের অবস্থান থেকে */
            struct dsp_reader *rd = rdr_get(1);
            if (info.in_present && in_running && in_hw_abs >= rd->pos && in_hw_abs - rd->pos >= 4096) rv |= VFS_POLLIN;   /* ধাপ ৩৩ছ */
            if (uaudio_mic_present() && uaudio_avail_at(&rd->upos, rd->rate, rd->ch) >= 4096) rv |= VFS_POLLIN;   /* ধাপ ৩৩ড */
        }
        return rv;
    }
}

/* ---------- ধাপ ৩৪ঙ-৫: /dev/dsp BKL ছাড়া ----------
 * HDA-র অবস্থা (stream চালু/থামা, ফরম্যাট, ring-এর হিসাব) — dsp_mu (kmutex: অপেক্ষমাণ ঘুমায়)।
 * টাইমার-টিকের সাথে ভাগ করা হিসাব আগের মতোই lk (spinlock)। USB অডিও (uaudio) xhci/usbd-র
 * অবস্থা ছোঁয় — সেটা আগের মতো BKL-এ। ক্রম: BKL → dsp_mu (ioctl BKL ধরে আসে, তাই এখানেও আগে BKL)। */
static int dsp_enter(int usb)
{
    int t = usb && !sched_bkl_held();
    if (t) sched_bkl_enter();
    kmutex_lock(&dsp_mu);
    return t;
}

static void dsp_exit(int t)
{
    kmutex_unlock(&dsp_mu);
    if (t) sched_bkl_exit();
}

static int64_t dsp_write(void *ctx, uint64_t o, const void *buf, size_t len)
{
    int t = dsp_enter(0);                            /* ৩৯ঘ: লেখা শুধু নিজের buffer-এ — USB sndmix পাঠায় (BKL নয়) */
    int64_t r = dsp_write_l(ctx, o, buf, len);
    dsp_exit(t);
    return r;
}

static int64_t dsp_read(void *ctx, uint64_t o, void *buf, size_t len)
{
    int t = dsp_enter(uaudio_mic_present());
    int64_t r = dsp_read_l(ctx, o, buf, len);
    dsp_exit(t);
    return r;
}

/* poll আটকায় না (drain-এর সময়ও উত্তর দেয়) — তাই dsp_mu নয়; lk আর USB-র জন্য BKL */
static int dsp_poll(void *ctx, int events)
{
    int t = (uaudio_out_active() || uaudio_mic_present()) && !sched_bkl_held(), r;
    if (t) sched_bkl_enter();
    r = dsp_poll_l(ctx, events);
    if (t) sched_bkl_exit();
    return r;
}

static int64_t mixer_rw(void *ctx, uint64_t o, void *buf, size_t len)
{
    (void)ctx; (void)o; (void)buf; (void)len;
    return 0;
}
static int64_t mixer_w(void *ctx, uint64_t o, const void *buf, size_t len)
{
    (void)ctx; (void)o; (void)buf;
    return (int64_t)len;
}

/* (ধাপ ৩৯ঘ: drain() — এখন ps_drain, প্রতিটা প্রোগ্রামের নিজের) */

/* OSS ioctl (sys/soundcard.h) */
#define SNDCTL_DSP_RESET       0x00005000UL
#define SNDCTL_DSP_SYNC        0x00005001UL
#define SNDCTL_DSP_SPEED       0xC0045002UL
#define SNDCTL_DSP_STEREO      0xC0045003UL
#define SNDCTL_DSP_GETBLKSIZE  0xC0045004UL
#define SNDCTL_DSP_SETFMT      0xC0045005UL
#define SNDCTL_DSP_CHANNELS    0xC0045006UL
#define SNDCTL_DSP_POST        0x00005008UL
#define SNDCTL_DSP_SETFRAGMENT 0xC004500AUL
#define SNDCTL_DSP_GETFMTS     0x8004500BUL
#define SNDCTL_DSP_GETOSPACE   0x8010500CUL
#define SNDCTL_DSP_NONBLOCK    0x0000500EUL
#define SNDCTL_DSP_GETCAPS     0x8004500FUL
#define SNDCTL_DSP_GETOPTR     0x800C5012UL
#define SNDCTL_DSP_GETODELAY   0x80045017UL
#define AFMT_S16_LE            0x00000010
#define MIXER_READ(n)          (0x80044D00UL | (n))
#define MIXER_WRITE(n)         (0xC0044D00UL | (n))
#define MIX_VOLUME 0
#define MIX_PCM    4
#define MIXER_DEVMASK  0xFE
#define MIXER_STEREODEVS 0xFB
#define MIXER_RECMASK  0xFD
#define MIXER_CAPS     0xFC

static int hda_ioctl_l(int mixer, uint64_t req, uint64_t arg,
                       int (*cfu)(void *dst, const void *src, size_t n),
                       int (*ctu)(void *dst, const void *src, size_t n))
{
    int v = 0;
    uint64_t f;
    void *ua = (void *)(uintptr_t)arg;
    report_stats();                                  /* ধাপ ৩৩ঝ: যেমন `volume` চালালে */
    ps_report();                                     /* ধাপ ৩৯ঘ */
    if (!info.present && !uaudio_mic_present() && !uaudio_out_active()) return -ENODEV;   /* ধাপ ৩৩ড/৩৪ঘ: HDA ছাড়া USB অডিও */
    if (mixer || (req & 0xFF00) == 0x4D00) {
        unsigned nr = (unsigned)(req & 0xFF);
        if ((req & 0xFFFFFF00UL) == 0x80044D00UL) {             /* READ */
            if (nr == MIX_VOLUME || nr == MIX_PCM) v = vol_l | (vol_r << 8);
            else if (nr == 7 || nr == 11) v = mic_gain | (mic_gain << 8);           /* ধাপ ৩৩ছ: MIC, RECLEV */
            else if (nr == MIXER_DEVMASK) v = (1 << MIX_VOLUME) | (1 << MIX_PCM) | (info.in_present || uaudio_mic_present() ? (1 << 7) | (1 << 11) : 0);
            else if (nr == MIXER_STEREODEVS) v = (1 << MIX_VOLUME) | (1 << MIX_PCM);
            else if (nr == MIXER_RECMASK || nr == 0xFF) v = info.in_present || uaudio_mic_present() ? (1 << 7) : 0;   /* RECMASK, RECSRC */
            else if (nr == MIXER_CAPS) v = 0;
            else if (nr == 0xF0) v = (uaudio_mic_present() ? 1 : 0) | (uaudio_out_active() ? 2 : 0)    /* ধাপ ৩৪চ: rozOS — USB মাইক/স্পিকার আছে কিনা (tray) */
                                   | (hp_plugged ? 4 : 0) | (hp_detect ? 8 : 0);                    /* ধাপ ৩৯ঙ: হেডফোন লাগানো / জ্যাক চেনে */
            else return -EINVAL;
            return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
        }
        if ((req & 0xFFFFFF00UL) == 0xC0044D00UL && (nr == 7 || nr == 11)) {      /* ধাপ ৩৩ছ: মাইকের জোর */
            if (cfu(&v, ua, 4) < 0) return -EFAULT;
            mic_gain = v & 0xFF;
            if (mic_gain > 100) mic_gain = 100;
            uaudio_set_mic_level(mic_gain);              /* ধাপ ৩৬থ: USB মাইকের নিজের volume */
            v = mic_gain | (mic_gain << 8);
            return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
        }
        if ((req & 0xFFFFFF00UL) == 0xC0044D00UL && (nr == MIX_VOLUME || nr == MIX_PCM)) {
            if (cfu(&v, ua, 4) < 0) return -EFAULT;
            vol_l = v & 0xFF; vol_r = (v >> 8) & 0xFF;
            if (vol_l > 100) vol_l = 100;
            if (vol_r > 100) vol_r = 100;
            v = vol_l | (vol_r << 8);
            return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
        }
        return -EINVAL;
    }
    switch (req) {
    case SNDCTL_DSP_RESET: {
        /* ৩৯ঘ: শুধু নিজের জমা শব্দ বাদ আর নিজের দেরির সীমা আগের মতো — অন্য প্রোগ্রামের শব্দ চলতে থাকে
         * (আগে: পুরো কার্ড থামা) */
        struct pstream *s = ps_get(0);
        int others = ps_others_active(s);
        if (s) {
            f = spin_lock_irqsave(&lk);
            s->rd = s->wr;
            s->have_prev = 0;
            s->frac = 0;
            s->starving = 0;
            s->lat_ms = 0;                           /* ধাপ ৩৩ঘ */
            spin_unlock_irqrestore(&lk, f);
        }
        {                                            /* ৩৬ষ: শুধু নিজের রেকর্ড শেষ; অন্য কেউ পড়ছে না হলে তবেই কার্ড থামা */
            struct dsp_reader *rd = rdr_get(0);
            if (rd) rd->pid = 0;
            if (in_running && !rdr_others_active(rd)) in_stop();   /* ধাপ ৩৩ছ: রেকর্ডও (পরের read নতুন করে) */
        }
        uaudio_flush();                              /* ধাপ ৩৩ড: USB মাইকের পুরোনো শব্দ বাদ */
        if (!others) uaudio_out_flush();             /* ধাপ ৩৪ঘ: USB স্পিকারে জমা শব্দও (৩৯ঘ: অন্য কেউ না বাজালে) */
        return 0;
    }
    case SNDCTL_DSP_SYNC:
    case SNDCTL_DSP_POST:
        if (req == SNDCTL_DSP_SYNC) {                /* ৩৯ঘ: নিজের শব্দ (USB/Bluetooth-এও — ps_drain) */
            struct pstream *s = ps_get(0);
            usb_route = uaudio_out_active();
            if (s) ps_drain(s);
        }
        return 0;
    case SNDCTL_DSP_NONBLOCK:
        /* ধাপ ৩৩ঘ: খোলা/বন্ধের খবর ড্রাইভার পায় না, তাই চিরকালের জন্য বসালে পরের প্রোগ্রামও
         * EAGAIN পেত — এখন লেখা সবসময় অপেক্ষা করে (OSS-এ এটাও চলে), প্রোগ্রাম GETOSPACE দেখে লিখতে পারে */
        return 0;
    case SNDCTL_DSP_SPEED:
    case SNDCTL_DSP_CHANNELS:
    case SNDCTL_DSP_STEREO:
    case SNDCTL_DSP_SETFMT: {
        /* ৩৯ঘ: শুধু এই প্রোগ্রামের stream-এর ফরম্যাট — কার্ড 48 kHz-এ চলে, মেশানোর সময় বদল। তাই যেকোনো
         * rate (4000–192000) হুবহু ফেরত (আগে: কার্ডের কাছের rate, আর বদলালে পুরো কার্ড থামা) */
        struct pstream *s = ps_get(1);
        int nr, nc;
        if (!s) return -EBUSY;
        nr = s->rate; nc = s->ch;
        if (cfu(&v, ua, 4) < 0) return -EFAULT;
        if (req == SNDCTL_DSP_SPEED && v > 0) nr = v < 4000 ? 4000 : v > 192000 ? 192000 : v;
        if (req == SNDCTL_DSP_CHANNELS && v > 0) nc = v >= 2 ? 2 : 1;
        if (req == SNDCTL_DSP_STEREO) nc = v ? 2 : 1;
        if (nr != s->rate || nc != s->ch) {
            usb_route = uaudio_out_active();
            ps_drain(s);                             /* পুরোনো ফরম্যাটের শব্দ আগে বাজা শেষ */
            /* ৩৬ষ: রেকর্ড সবসময় 48 kHz-এ চলে (পাঠক নিজের rate পায়) — আর থামানো নয় */
            f = spin_lock_irqsave(&lk);
            s->rd = s->wr;
            s->rate = nr;
            s->ch = nc;
            s->have_prev = 0;
            s->frac = 0;
            spin_unlock_irqrestore(&lk, f);
        }
        v = req == SNDCTL_DSP_SPEED ? s->rate : req == SNDCTL_DSP_CHANNELS ? s->ch :
            req == SNDCTL_DSP_STEREO ? s->ch == 2 : AFMT_S16_LE;
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    }
    case SNDCTL_DSP_GETFMTS:
        v = AFMT_S16_LE;
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    case SNDCTL_DSP_GETBLKSIZE:
        v = RING_SIZE / NBDL;
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    case SNDCTL_DSP_SETFRAGMENT: {
        /* ধাপ ৩৩ঘ: চাওয়া মাপ (fragments × 2^size) দিয়ে জমার সীমা — কম দেরি (SDL, ffplay);
         * ৮৫ ms-এর কম নয় (৪ ms টিক আর ঘুমের ফাঁকেও যেন না ফুরোয়), পুরো ring-এর বেশি নয় */
        uint32_t want, minb, bps;
        struct pstream *s = ps_get(1);               /* ৩৯ঘ: নিজের stream-এর সীমা */
        if (!s) return -EBUSY;
        if (cfu(&v, ua, 4) < 0) return -EFAULT;
        want = (uint32_t)(((v >> 16) & 0x7FFF) ? ((v >> 16) & 0x7FFF) : 2) << (v & 0xFFFF ? (v & 0x1F) : 12);
        bps = (uint32_t)s->rate * ps_fb(s);
        minb = bps * 85 / 1000;
        if (want < minb) want = minb;
        if (want > PS_SIZE - 1024) ps_grow(s);       /* ৪৩খ: গান — বড় buffer (না পেলে আগের সীমা) */
        {
            uint32_t sz = s->size ? s->size : PS_SIZE;
            if (want > sz - 1024) want = sz - 1024;
        }
        s->lat_ms = (uint32_t)((uint64_t)want * 1000 / bps);
        if (s->lat_ms < 85) s->lat_ms = 85;
        /* ধাপ ৩৪ঘ: USB স্পিকারের দেরি — ৩৯ঘ থেকে sndmix নিজে (~১০০ ms) */
        v = (NBDL << 16) | 12;                       /* ১৬ × ৪ KiB */
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    }
    case SNDCTL_DSP_GETCAPS:
        v = 0;
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    case SNDCTL_DSP_GETOSPACE: {
        int bi[4];
        uint64_t sp;
        struct pstream *s = ps_get(0);               /* ৩৯ঘ: নিজের stream-এ জায়গা (USB/Bluetooth-এও) */
        f = spin_lock_irqsave(&lk);
        sp = s ? ps_space_locked(s) : (uint64_t)48000 * 4 * PS_DEF_MS / 1000;
        spin_unlock_irqrestore(&lk, f);
        bi[0] = (int)(sp / (RING_SIZE / NBDL));      /* fragments */
        bi[1] = NBDL;                                /* fragstotal */
        bi[2] = RING_SIZE / NBDL;                    /* fragsize */
        bi[3] = (int)sp;                             /* bytes */
        return ctu(ua, bi, sizeof(bi)) < 0 ? -EFAULT : 0;
    }
    case 0x8010500DUL: {                             /* ধাপ ৩৩ছ: SNDCTL_DSP_GETISPACE */
        int bi[4];
        uint64_t av;
        f = spin_lock_irqsave(&lk);
        {
            struct dsp_reader *rd = rdr_get(1);      /* ৩৬ষ */
            av = in_running && in_hw_abs >= rd->pos ? (in_hw_abs - rd->pos) / 4 * (uint64_t)rd->rate / 48000 * 4 : 0;
            spin_unlock_irqrestore(&lk, f);
            if (rd->ch == 1) av /= 2;
            if (uaudio_mic_present()) av = uaudio_avail_at(&rd->upos, rd->rate, rd->ch);   /* ধাপ ৩৩ড */
        }
        bi[0] = (int)(av / (RING_SIZE / NBDL)); bi[1] = NBDL; bi[2] = RING_SIZE / NBDL; bi[3] = (int)av;
        return ctu(ua, bi, sizeof(bi)) < 0 ? -EFAULT : 0;
    }
    case SNDCTL_DSP_GETODELAY: {
        /* ৩৯ঘ: নিজের জমা + কার্ডে/যন্ত্রে আগে থেকে মেশানো অংশ (নিজের ফরম্যাটে) — rozplay-এর শব্দ-ঘড়ি */
        struct pstream *s = ps_get(0);
        uint64_t d = 0;
        if (s) {
            int usb = uaudio_out_active();
            f = spin_lock_irqsave(&lk);
            d = s->wr - s->rd;
            if (!usb && running && wr_abs > hw_abs)
                d += (wr_abs - hw_abs) / frame_bytes() * (uint64_t)s->rate / (uint64_t)rate * ps_fb(s);
            spin_unlock_irqrestore(&lk, f);
            if (usb) d += uaudio_out_delay(s->rate, s->ch);   /* ধাপ ৩৪ঘ */
        }
        v = (int)d;
        return ctu(ua, &v, 4) < 0 ? -EFAULT : 0;
    }
    case SNDCTL_DSP_GETOPTR: {
        int ci[3];
        struct pstream *s = ps_get(0);               /* ৩৯ঘ: নিজের মেশানো বাইট (আগে কার্ডের/USB-র মোট) */
        uint64_t pb = s ? s->rd : 0;
        ci[0] = (int)pb;
        ci[1] = 0;
        ci[2] = (int)(pb % RING_SIZE);
        return ctu(ua, ci, sizeof(ci)) < 0 ? -EFAULT : 0;
    }
    default:
        return -EINVAL;
    }
}

/* ---------- বুট ---------- */
/* ধাপ ৪১খ: এই ioctl-গুলো শুধু নিজের stream-এর হিসাব পড়ে (lk-এ) — BKL বা dsp_mu লাগে না।
 * ধাপ ৪১গ: USB/Bluetooth-এও — তাদের হিসাবের সংখ্যাগুলো একবার করে পড়া হয় (uaudio_out_delay), কিছু বদলায় না */
int hda_ioctl_quick(uint64_t req)
{
    return (req == SNDCTL_DSP_GETOSPACE || req == SNDCTL_DSP_GETODELAY || req == SNDCTL_DSP_GETOPTR);
}

/* ধাপ ৩৪ঙ-৫: ioctl (BKL ধরে আসে; ৪১খ: hda_ioctl_quick ছাড়া) — /dev/dsp-এর লেখা/পড়ার সাথে একসাথে নয় */
int hda_ioctl(int mixer, uint64_t req, uint64_t arg,
              int (*cfu)(void *dst, const void *src, size_t n),
              int (*ctu)(void *dst, const void *src, size_t n))
{
    int r;
    if (!mixer && hda_ioctl_quick(req)) return hda_ioctl_l(mixer, req, arg, cfu, ctu);
    kmutex_lock(&dsp_mu);
    r = hda_ioctl_l(mixer, req, arg, cfu, ctu);
    kmutex_unlock(&dsp_mu);
    return r;
}

static int init_controller(const struct pci_device *d)
{
    uint16_t gcap;
    int cad, iss;
    uint16_t sts;
    memset(&H, 0, sizeof(H));
    H.pci = d;
    pci_enable_device(d);
    pci_set_power_d0(d);
    {
        uint32_t v = pci_read32(d, 0x44);                 /* TCSEL = 0 */
        pci_write32(d, 0x44, v & ~7u);
        if (d->vendor_id == 0x1022 || d->vendor_id == 0x1002) {   /* AMD/ATI: snoop চালু */
            v = pci_read32(d, 0x40);
            pci_write32(d, 0x40, (v & ~(0x07u << 16)) | (0x02u << 16));
        }
    }
    if (d->bar_is_io[0] || !d->bar[0]) return -1;
    H.r = (volatile uint8_t *)vmm_map_mmio(d->bar[0], 0x4000);
    if (!H.r) return -1;
    if (reset_controller() < 0) {
        kprintf("hda: %04x:%04x reset failed\n", d->vendor_id, d->device_id);
        return -1;
    }
    gcap = r16(GCAP);
    sts = r16(STATESTS);
    w16(STATESTS, sts);
    kprintf("hda: %04x:%04x gcap 0x%04x codecs 0x%x\n", d->vendor_id, d->device_id, gcap, sts);
    if (!sts) return -1;
    iss = (gcap >> 8) & 0xF;
    if (((gcap >> 12) & 0xF) == 0) return -1;            /* output stream নেই */
    H.sd = 0x80 + 0x20 * iss;
    H.sdi = iss > 0 ? 0x80 : 0;                          /* ধাপ ৩৩ছ: প্রথম input stream */
    if (setup_corb_rirb() < 0) return -1;
    for (cad = 0; cad < 15; cad++) {
        uint32_t id;
        if (!(sts & (1u << cad))) continue;
        H.cad = cad;
        id = param(0, P_VENDOR);
        if (id == 0xFFFFFFFF && !H.immediate) {          /* CORB চলেনি — immediate দিয়ে আবার */
            w8(CORBCTL, 0);
            w8(RIRBCTL, 0);
            H.immediate = 1;
            id = param(0, P_VENDOR);
        }
        if (id == 0xFFFFFFFF) continue;
        kprintf("hda: codec %d id %08x%s\n", cad, id, H.immediate ? " (immediate commands)" : "");
        if (probe_codec(cad) > 0) return 0;
    }
    return -1;
}

/* ধাপ ৪১ব: probe table থেকে, প্রতিটা controller-এ একবার */
static int hda_probe(struct pci_device *d)
{
    controllers++;
    if (info.present) return -ENODEV;            /* একটাই সাউন্ড কার্ড ব্যবহার হয় */
    if (init_controller(d) != 0) return -ENODEV; /* যেমন HDMI-র শব্দ: analog পথ নেই */
    ring_phys = alloc_dma(RING_PAGES);
    bdl_phys = alloc_dma(1);
    if (!ring_phys || !bdl_phys) return -ENOMEM;
    ring = (uint8_t *)pmm_phys_to_virt(ring_phys);
    bdl = (uint32_t *)pmm_phys_to_virt(bdl_phys);
    if (info.in_present) {                          /* ধাপ ৩৩ছ: রেকর্ডের ring */
        ring_in_phys = alloc_dma(RING_PAGES);
        bdl_in_phys = alloc_dma(1);
        if (ring_in_phys && bdl_in_phys) {
            ring_in = (uint8_t *)pmm_phys_to_virt(ring_in_phys);
            bdl_in = (uint32_t *)pmm_phys_to_virt(bdl_in_phys);
        } else {
            info.in_present = 0;
        }
    }
    info.present = 1;
    info.vendor = d->vendor_id;
    info.device = d->device_id;
    rate = pick_rate(48000);
    stream_program();
    return 0;
}

static const struct pci_match hda_ids[] = { PCI_MATCH_CLASS(0x04, 0x03, PCI_ANY_CLASS) };
static struct pci_driver hda_driver = { .name = "hda", .ids = hda_ids, .nids = 1, .probe = hda_probe };

int hda_init(void)
{
    spin_init(&lk);
    pci_driver_register(&hda_driver);
    info.controllers = controllers;
    if (info.present) {
        if (!dsp_registered) {                       /* ধাপ ৩৩ড: USB মাইক আগেই বসিয়ে থাকতে পারে */
            dsp_registered = 1;
            devfs_register("dsp", dsp_read, dsp_write, NULL);
            devfs_set_poll("dsp", dsp_poll);
            devfs_set_nobkl("dsp");                  /* ধাপ ৩৪ঙ-৫ */
            devfs_register("mixer", mixer_rw, mixer_w, NULL);
        }
        timer_add_tick_hook(hda_tick);
        mix_thread_ensure();                         /* ধাপ ৩৯ঙ: জ্যাক দেখা বুট থেকেই (বাজানো ছাড়াও) */
    }
    return info.present;
}

/* ধাপ ৩৩ড: HDA নেই অথচ USB মাইক লাগানো হলো — রেকর্ডের জন্য /dev/dsp আর /dev/mixer
 * (ধাপ ৩৪ঘ: USB স্পিকার লাগালেও — তখন বাজানোও USB-তে; শুধু মাইক হলে বাজানো ENODEV) */
void hda_dsp_for_usb_mic(void)
{
    if (dsp_registered) return;
    dsp_registered = 1;
    devfs_register("dsp", dsp_read, dsp_write, NULL);
    devfs_set_poll("dsp", dsp_poll);
    devfs_set_nobkl("dsp");                          /* ধাপ ৩৪ঙ-৫ */
    devfs_register("mixer", mixer_rw, mixer_w, NULL);
}

void hda_get_info(struct hda_info *out)
{
    *out = info;
}

/* ধাপ ৩৯ঘ: kmon `sound` — কার্ড, পথ আর প্রতিটা প্রোগ্রামের stream */
void hda_dump(void)
{
    uint64_t f, now = timer_uptime_ms();
    int i, n = 0;
    kprintf("sound: plays on %s; HD Audio %s, card %d Hz, mixed ahead %llu ms, underruns %llu, longest tick gap %llu ms\n",
            uaudio_out_active() ? "USB/Bluetooth" : info.present ? "HD Audio" : "nothing",
            info.present ? (running ? "running" : "idle") : "not found", rate,
            (unsigned long long)(lead_bytes() * 1000 / ((uint64_t)rate * frame_bytes())),
            (unsigned long long)underruns, (unsigned long long)max_gap_ms);
    for (i = 0; i < n_outp; i++)                     /* ধাপ ৩৯ঙ: আউটপুট পিন আর জ্যাক */
        kprintf("  output pin 0x%x %s (%s): %s, %s\n", (unsigned)outp[i].nid, devname[outp[i].dev],
                outp[i].jack ? "jack" : "built in",
                !outp[i].detect || !outp[i].jack ? "always on (no plug detection)" : outp[i].present ? "plugged in" : "empty",
                outp[i].on ? "on" : "off");
    for (i = 0; i < n_icand; i++)
        kprintf("  input pin 0x%x %s: %s%s\n", (unsigned)icands[i].j.nid, in_name(icands[i].j.dev, icands[i].conn),
                !icands[i].j.detect || !icands[i].j.jack ? "no plug detection" : icands[i].j.present ? "plugged in" : "empty",
                i == in_cur ? " - recording uses it" : "");
    f = spin_lock_irqsave(&lk);
    for (i = 0; i < MAX_PS; i++) {
        struct pstream *s = &ps[i];
        uint64_t q;
        if (!s->pid) continue;
        q = (s->wr - s->rd) * 1000 / ((uint64_t)s->rate * ps_fb(s));
        kprintf("  pid %d %s: %d Hz %s, queued %llu ms, limit %u ms, underruns %llu, last write %llu ms ago\n",
                s->pid, s->pid == PS_ORPHAN ? "(ended, finishing)" : s->name, s->rate, s->ch == 1 ? "mono" : "stereo",
                (unsigned long long)q, s->lat_ms ? s->lat_ms : PS_DEF_MS, (unsigned long long)s->underruns,
                (unsigned long long)(now - s->last_write));
        n++;
    }
    spin_unlock_irqrestore(&lk, f);
    if (!n) kprintf("  no program is playing\n");
}

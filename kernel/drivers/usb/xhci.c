/* rozOS — USB: xHCI কন্ট্রোলার + পেন ড্রাইভ (mass storage) + কিবোর্ড/মাউস (HID) — ধাপ ১৫খ
 * rozos/usb.h দেখুন।
 *
 * xHCI-র মূল কথা: কন্ট্রোলারের সাথে কথা হয় মেমোরির "ring" দিয়ে — প্রতিটা ১৬ বাইটের TRB।
 *   command ring  (আমরা লিখি)  : Enable Slot, Address Device, Configure Endpoint ...
 *   transfer ring (প্রতি endpoint): Setup/Data/Status (control), Normal (bulk/interrupt)
 *   event ring    (কন্ট্রোলার লেখে): কমান্ড শেষ, transfer শেষ, port বদল
 * প্রতিটা TRB-র "cycle" বিট দিয়ে বোঝা যায় কোনটা নতুন। doorbell লিখে কন্ট্রোলারকে জানানো।
 * সব polling-এ: ঘটনা পড়ে endpoint-এর "done" চিহ্ন, অপেক্ষাকারী সেটাই দেখে।
 *
 * ডিভাইস চেনা (enumeration): port reset → Enable Slot → Address Device → descriptor পড়া →
 * SET_CONFIGURATION → Configure Endpoint (bulk/interrupt) → ধরন অনুযায়ী:
 *   mass storage (class 8, SCSI, Bulk-Only): CBW → data → CSW; INQUIRY, READ CAPACITY,
 *     READ(10)/WRITE(10) → ব্লক ডিভাইস "sd?" (removable), partition, /mnt/usb-তে mount
 *   HID boot keyboard/mouse (class 3): interrupt IN রিপোর্ট → PS/2 scancode / মাউস-ঘটনা
 * কোন যন্ত্র কোন ড্রাইভার পায়: usb_drivers টেবিল (ধাপ ৪১ব)। hub-ও চলে (ধাপ ৩৪ক) */

#include <stdint.h>
#include <stddef.h>
#include "usbnet.h"                       /* ধাপ ৪১ষ */
#include "uvc.h"                          /* ধাপ ৪২ছ */
#include <rozos/net.h>
#include <rozos/proc.h>                         /* ধাপ ৪২ছ */
#include <rozos/usb.h>
#include <rozos/pci.h>
#include <rozos/driver.h>                        /* ধাপ ৪১ব */
#include <rozos/pmm.h>
#include <rozos/vmm.h>
#include <rozos/heap.h>
#include <rozos/timer.h>
#include <rozos/errno.h>
#include <rozos/string.h>
#include <rozos/printf.h>
#include <rozos/sched.h>
#include <rozos/block.h>
#include <rozos/vfs.h>
#include <rozos/fat.h>
#include <rozos/keyboard.h>
#include <rozos/mouse.h>
#include <rozos/devfs.h>
#include <rozos/hda.h>                           /* ধাপ ৩৩ড: hda_dsp_for_usb_mic */
#include <rozos/spinlock.h>                      /* ধাপ ৩৫ক: Bluetooth-এর ring */
#include <rozos/joystick.h>                      /* ধাপ ৪০খ: গেমপ্যাড */
#include <arch/x86_64/cpu.h>
#include <arch/x86_64/idt.h>
#include <arch/x86_64/apic.h>

#define MAX_HC      4
#define MAX_DEVS    32
#define RING_TRBS   256
#define EV_TRBS     256
#define MSC_PAGES   16                   /* ৬৪ KiB এক কমান্ডে */

/* ---------- রেজিস্টার ---------- */
#define CAP_CAPLENGTH 0x00
#define CAP_HCSP1     0x04
#define CAP_HCSP2     0x08
#define CAP_HCCP1     0x10
#define CAP_DBOFF     0x14
#define CAP_RTSOFF    0x18
#define OP_USBCMD     0x00
#define OP_USBSTS     0x04
#define OP_CRCR       0x18
#define OP_DCBAAP     0x30
#define OP_CONFIG     0x38
#define OP_PORTSC(n)  (0x400 + 0x10 * ((n) - 1))
#define PORTSC_CCS    (1u << 0)
#define PORTSC_PED    (1u << 1)
#define PORTSC_PR     (1u << 4)
#define PORTSC_PP     (1u << 9)
#define PORTSC_CHANGE 0x00FE0000u        /* CSC PEC WRC OCC PRC PLC CEC — লিখে ১ = মোছা */
#define PORTSC_PRC    (1u << 21)
#define PORTSC_CSC    (1u << 17)         /* ধাপ ৩৮ঠ: সংযোগ বদলেছে (খোলা/লাগানো) */

/* TRB ধরন */
enum {
    TRB_NORMAL = 1, TRB_SETUP = 2, TRB_DATA = 3, TRB_STATUS = 4, TRB_ISOCH = 5, TRB_LINK = 6, TRB_NOOP = 8,
    TRB_ENABLE_SLOT = 9, TRB_DISABLE_SLOT = 10, TRB_ADDRESS = 11, TRB_CONFIG_EP = 12,
    TRB_EVAL_CTX = 13, TRB_RESET_EP = 14, TRB_STOP_EP = 15, TRB_SET_DEQ = 16,
    TRB_EV_TRANSFER = 32, TRB_EV_CMD = 33, TRB_EV_PORT = 34
};
#define CC_SUCCESS 1
#define CC_STALL   6
#define CC_SHORT   13

struct trb { uint32_t d0, d1, d2, d3; };

struct ring {
    volatile struct trb *t;
    uint64_t phys;
    uint32_t enq, cycle;
    uint32_t trbs;                                /* ধাপ ৪৩খ: কয় ঘর (সাধারণত RING_TRBS; HS স্পিকারে AU_BIG_TRBS) */
    uint64_t mem, pages;                          /* আসল জায়গা (বড় ring সাজাতে একটু বেশি নেওয়া) — ফেরত দিতে */
};

struct usb_ep {
    struct ring ring;
    int dci, mps;
    volatile int done;
    uint32_t cc, residual;
    int stream;                                   /* ধাপ ৩৬চ: UAS — ring = stream ১-এর ring (০ = stream নেই) */
    uint64_t sca_phys;                            /* Stream Context Array */
};

struct xhci;

/* ধাপ ৩৪ঘ: USB অডিওর একটা stream (মাইক = IN, স্পিকার = OUT) — হেডসেটে দুটোই একসাথে */
/* ring-এর প্রতি ঘরে নিজের বাফার (শেষটা Link): s->slots = ring.trbs − ১।
 * ধাপ ৪৩খ: 480 Mb/s-এর স্পিকারে এক ঘর মাত্র 125 µs, তাই ২৫৫ ঘরে ~৩০ ms-এর বেশি আগে থেকে দেওয়া যেত না (সীমা ২০০ =
 * ২৫ ms) — তখন ring বড় */
#define AU_BIG_TRBS  1024
#define AU_AHEAD_MS  64                          /* সাধারণ: কতটা শব্দ যন্ত্রের ring-এ আগে থেকে */
#define AU_DEEP_MS   200                         /* শুধু গান বাজলে (uaudio_out_deep) — কিছু আটকালেও শব্দ চলে */
struct au_stream {
    int as_if, alt, in, link, clock;              /* AudioStreaming interface, alt, দিক; UAC2: terminal, clock */
    uint8_t ep_addr;
    uint16_t mps_raw;                             /* wMaxPacketSize হুবহু (HS-এ ১১-১২ বিট = বাড়তি packet) */
    int freqctl, dci, mps, ivl, ivl_b;            /* mps = এক সময়-টুকরোর বাইট; ivl = 125 µs-এর ঘাত */
    int ch, sub, bits, rate;
    uint32_t stride;                              /* প্রতি TRB-এর বাফার (২-এর ঘাত ≥ mps) */
    uint8_t *buf;
    uint64_t buf_phys;
    uint64_t buf_pages;                           /* ধাপ ৪১শ: খুললে ফেরত দিতে */
    volatile int running, want;
    int target, deep, inflight, deq, ioc_every;   /* ৪৩খ: deep = গান বাজার সময়ের target */
    int slots;                                    /* ৪৩খ */
    uint32_t ioc_ctr, acc;                        /* acc: OUT-এ ফ্রেম গোনার ভগ্নাংশ */
    uint64_t qframes;                             /* OUT: যন্ত্রে পাঠানো অথচ এখনো বাজেনি এমন ফ্রেম */
    uint16_t *slen;                               /* প্রতি ঘরের বাইট (IN: ছোট packet-এ আসল মাপ); ৪৩খ: buf-এর শেষে */
    uint8_t *qioc;                                /* এই ঘরে IOC আছে; ৪৩খ: buf-এর শেষে */
    uint64_t frames, pkts, nshort, missed, err, starts, last_ev;
};

struct usb_driver;                       /* ধাপ ৪১ব: নিচে, usb_drivers টেবিল */

struct usb_dev {
    struct xhci *hc;
    const struct usb_driver *drv;        /* NULL = ড্রাইভার নেই */
    int used, gone, slot, port, speed;
    uint8_t *out_ctx, *in_ctx, *ctl;
    uint64_t out_phys, in_phys, ctl_phys;
    struct usb_ep ep0, ep[32];           /* ep[dci] */
    uint16_t vid, pid;
    uint8_t cls, sub, proto, iface;
    char product[48];
    int kind;                            /* 1 পেন ড্রাইভ, 2 কিবোর্ড, 3 মাউস, 4 অডিও (ধাপ ৩৩ড), 5 hub (ধাপ ৩৪ক),
                                            6 Bluetooth, 7 WiFi, 8 গেমপ্যাড (ধাপ ৪০খ), 9 ফোন/ক্যামেরা (ধাপ ৪১ভ), 10 নেটওয়ার্ক (ধাপ ৪১ষ), 11 শুধু ক্যামেরা (ধাপ ৪২ছ) */
    /* mass storage */
    int bin, bout;                       /* dci */
    uint8_t bin_addr, bout_addr;
    uint32_t tag;
    uint8_t *buf;                        /* পেজ ০: CBW/CSW, পেজ ১..: ডেটা */
    uint64_t buf_phys;
    struct block_device bdev;
    int registered, mount_tried;
    int need_scan, need_umount;          /* usbd lock-এর বাইরে করে (deadlock এড়াতে); ৪১শ: umount ২ = ফাইল খোলা, পরে আবার */
    uint64_t umount_ms;
    char mountpoint[24];
    /* ধাপ ৪১ল: CD/DVD — od_gone: ডিস্ক নেই, mount আর নাম সরানো বাকি (২ = ফাইল খোলা); od_blank: ফাঁকা ডিস্ক */
    int optical, od_blank;
    volatile int od_gone;
    uint64_t od_ms;
    /* ধাপ ২৪ঘ: গতি মাপা (kmon usbstat) */
    uint64_t st_cmds, st_rd, st_wr, st_bytes, st_ns, st_max_ns, st_lock_ns, st_lock_max_ns;
    uint64_t st_timeouts, st_stalls, st_errors, st_last_ms;
    uint64_t st_sense, st_retries, st_resets;   /* ধাপ ২৭ক-৩: কারণ জানা, আবার চেষ্টা, reset recovery */
    uint64_t sick_ms, st_fastfail;              /* ধাপ ২৭ক-৪: পরপর গোলমালের পরে ৩ s সাথে সাথে EIO */
    uint8_t last_sense[3];                      /* key, ASC, ASCQ */
    /* ধাপ ৩৬চ: UAS (USB Attached SCSI, protocol 0x62) — command/status pipe; data = bin/bout */
    int uas, uas_alt, uas_streams, ucmd, ustat;
    uint8_t ucmd_addr, ustat_addr;
    uint8_t uas_sense[18];
    int ss_burst, ss_streams;                   /* enumerate-এর সময়: SS companion descriptor থেকে */
    /* HID */
    int iin, queued;
    uint8_t last[8];
    int held;                            /* শেষ চাপা কী (usage) — নিজে থেকে পুনরাবৃত্তি */
    uint64_t held_at, repeat_at;
    uint64_t svc_ms;                    /* ধাপ ৩১গ: শেষবার hid_service কখন (কী-repeat-এর ভুল ঠেকাতে) */
    /* ধাপ ২৫গ: মাউস report protocol-এ (চাকা boot protocol-এ আসে না) — report descriptor থেকে */
    int hid_rlen;                        /* report descriptor-এর মাপ (HID descriptor থেকে) */
    int mlayout;                         /* 1 = নিচের ঘরগুলো ঠিক আছে */
    int mrid;                            /* report ID (0 = নেই) */
    int mbtn_off, mbtn_n;                /* বোতাম ১.. — বিট অবস্থান (report ID-এর পরে), কয়টা */
    int mx_off, mx_sz, my_off, my_sz, mw_off, mw_sz, mh_off, mh_sz;   /* X, Y, চাকা, পাশের চাকা (৪০থ) (মাপ 0 = নেই) */
    int rep_len;                         /* interrupt transfer-এর মাপ */
    int joy_slot;                        /* ধাপ ৪০খ: গেমপ্যাড — /dev/jsN-এর N */
    uint16_t bcd_dev;                    /* ধাপ ৪০খ: device descriptor-এর bcdDevice (গেমপ্যাডের version) */
    /* ধাপ ৩৩ড + ৩৪ঘ: USB Audio Class 1 আর 2 — aus[0] মাইক (IN), aus[1] স্পিকার (OUT) */
    int au_ac_if, au_uac2;                    /* AudioControl interface; 1 = Audio Class 2 */
    uint8_t au_fu[4];                         /* Feature Unit (mute/volume) */
    int au_nfu;
    uint8_t au_fu_kind[4];                    /* ধাপ ৩৬থ: 1 = মাইকের পথে, 2 = স্পিকারের পথে, 0 = অজানা */
    int16_t au_fu_min[4], au_fu_max[4];       /* মাইকের volume-এর সীমা (১/২৫৬ dB) */
    uint8_t au_fu_vch[4];                     /* কোন চ্যানেলে volume আছে (বিট ০..২) */
    struct au_stream aus[2];
    uint64_t au_tone_until, au_tone_ph;       /* kmon uaudio tone */
    /* ধাপ ৩৪ক: hub — d->port সবসময় root port (slot context), পেছনের ডিভাইসে parent/hub_port */
    struct usb_dev *parent;
    int hub_port, depth;                      /* depth: কয়টা hub পেরিয়ে (root-এ ০) */
    uint32_t route;                           /* xHCI route string (প্রতি hub-এর পোর্ট ৪ বিটে) */
    int hub_nports, hub_tt, hub_pwr_ms;
    struct usb_dev *child[16];                /* child[পোর্ট] */
    uint8_t child_failed[16];
    int ctl_busy;                             /* ধাপ ৪১শ: EP0-তে কাজ চলছে (hub_ask যেন তার মাঝে না ঢোকে) */
    /* ধাপ ৩৫ক: Bluetooth (HCI over USB, class E0/01/01) — kind 6 */
    int bt_ev, bt_in, bt_out;                 /* dci: ঘটনা (interrupt IN), ACL in/out (bulk) */
    uint8_t bt_ev_addr, bt_in_addr, bt_out_addr;
    int bt_ev_q, bt_in_q;                     /* transfer অপেক্ষায় */
    uint8_t *bt_buf;                          /* DMA: ০ ঘটনা, ১০২৪ ACL in, ৪০৯৬ ACL out */
    uint64_t bt_buf_phys;
    uint8_t bt_eacc[300];                     /* ঘটনা জোড়া লাগানো (mps ১৬ হলে কয়েক টুকরোয় আসে) */
    int bt_en;
    uint8_t bt_aacc[2100];                    /* ACL জোড়া লাগানো */
    /* ধাপ ৩৬ক: USB WiFi (RTL8188EU; ৪২ঠ: RTL8188FU) — kind 7 */
    int wl_in, wl_out[3], wl_nout, wl_q;
    uint8_t wl_in_addr, wl_out_addr[3];
    uint8_t *wl_buf;                          /* DMA: ০ RX (১৬ KiB), ১৬ KiB থেকে TX */
    uint64_t wl_buf_phys;
    int bt_an;
    int mtp_in, mtp_out;                      /* ধাপ ৪১ভ: ফোন (MTP) — kind 9, bulk-এর dci */
    uint8_t mtp_in_addr, mtp_out_addr;
    /* ধাপ ৪১ষ: USB নেটওয়ার্ক — kind 10 (un_*) */
    struct usbnet_cfg un;
    struct ncm_tx un_ncm;                     /* ধাপ ৪২ঠ: NCM — পাঠানোর সাজানো আর NTB-র ক্রম */
    uint32_t un_seq;
    int un_in, un_out, un_int;                /* dci */
    uint8_t un_in_addr, un_out_addr, un_mac[6];
    uint64_t un_mem, un_pages, un_buf_phys;   /* un_mem: ফেরত দেওয়ার ঠিকানা; un_buf: সাজানো শুরু (RX, TX, int) */
    uint8_t *un_buf, *un_msg;
    int un_on, un_busy, un_link, un_told;
    int un_rxn, un_rxi, un_rxq, un_txi, un_txq;   /* বাফার কয়টা; সবচেয়ে পুরোনো; কয়টা অপেক্ষায়; পরের TX ঘর; কয়টা যাচ্ছে */
    volatile int un_rxerr, un_txerr;
    uint32_t un_errs, un_bad;
    uint64_t un_errms;
    int uv;                                   /* ধাপ ৪২ছ: ক্যামেরা আছে (kind যা-ই হোক) — uv_* */
    int ctl_big;                              /* control()-এর সীমা সাময়িক ১৬ KiB (বড় configuration descriptor) */
};

struct xhci {
    volatile uint8_t *base, *op, *rt;
    volatile uint32_t *db;
    uint32_t max_slots, max_ports, csz, ac64;
    uint32_t max_psa;                     /* ধাপ ৩৬চ: HCCPARAMS1 MaxPSASize (০ = stream নেই) */
    uint64_t *dcbaa, dcbaa_phys;
    struct ring cmd;
    volatile struct trb *ev;
    uint64_t ev_phys, erst_phys;
    uint32_t ev_deq, ev_ccs;
    volatile int cmd_done;
    uint32_t cmd_cc, cmd_slot;
    uint64_t cmd_trb;
    struct usb_dev *slot_dev[256];
    struct usb_dev *port_dev[256];
    uint8_t port_failed[256];
    struct kmutex lock;
    int index;
    /* ধাপ ২০ঙ-২: ইন্টারাপ্ট (MSI)। irq_vec 0 = polling (আগের মতো) */
    struct pci_device *pci;
    int irq_vec;
    volatile uint64_t irqs;               /* কতবার ইন্টারাপ্ট এল */
    uint64_t evs;                         /* handle_events কতগুলো ঘটনা পড়ল */
    uint64_t chk_ms, chk_evs, chk_irqs;   /* ইন্টারাপ্ট সত্যি আসছে কিনা পাহারা */
    /* ধাপ ৩৮ঠ: কে কতক্ষণ এই controller ধরে আছে (hangwatch দেখায়) আর বারবার খোলা-লাগানো পোর্ট */
    volatile uint64_t busy_since;          /* 0 = কেউ ধরে নেই (বা ছোট কাজ) */
    char busy_what[64];
    uint64_t flap_ms[256];                 /* এই পোর্টে শেষ খোলার সময় */
    uint8_t flaps[256];                    /* অল্প সময়ে কতবার */
    uint64_t flap_quiet_until[256];        /* এর আগে এই পোর্ট উপেক্ষা */
};

static struct xhci hcs[MAX_HC];
static int nhc;
static struct usb_dev devs[MAX_DEVS];
static int booting = 1;                  /* বুটের সময় partition main.c নিজে খোঁজে */
static int fs_ready;                     /* "/" mount হয়েছে — এখন /mnt/usb বানানো যায় */

/* ---------- ছোট সাহায্য ---------- */
static inline uint32_t r32(volatile uint8_t *b, uint32_t o) { return *(volatile uint32_t *)(b + o); }
static inline void w32(volatile uint8_t *b, uint32_t o, uint32_t v) { *(volatile uint32_t *)(b + o) = v; }
static inline void w64(volatile uint8_t *b, uint32_t o, uint64_t v) { w32(b, o, (uint32_t)v); w32(b, o + 4, (uint32_t)(v >> 32)); }

static uint64_t dma(struct xhci *hc, uint64_t pages)
{
    uint64_t p = pmm_alloc_contiguous(pages, hc && !hc->ac64 ? 0x100000000ULL : 0);
    if (p) memset(pmm_phys_to_virt(p), 0, (size_t)(pages * VMM_PAGE_SIZE));
    return p;
}

/* ধাপ ২০ঙ-২: কমান্ড/ট্রান্সফার শেষের অপেক্ষা। আগে CPU 0 sched_yield দিয়ে ঘুরত (পেন ড্রাইভে কপির সময়
 * প্রায় পুরো CPU 0) — এখন ইন্টারাপ্ট চালু থাকলে ঘুম: controller ঘটনা লিখে MSI পাঠায় → xhci_isr →
 * sched_event() → জাগা। সর্বোচ্চ ৪ ms (ইন্টারাপ্ট হারালেও শুধু দেরি)। IF = 0 অবস্থায় ডাকা হলে আগের পথ। */
static int irqs_enabled_now(void)
{
    uint64_t f;
    __asm__ __volatile__("pushfq; popq %0" : "=r"(f));
    return (f & 0x200) != 0;
}

static volatile uint64_t usb_wq;                 /* ISR বাড়ায় — USB-র অপেক্ষমাণরাই শুধু জাগে */

static void idle_wait(struct xhci *hc, uint64_t seen)
{
    if (!sched_can_sleep()) {
        cpu_pause();
    } else if (hc && hc->irq_vec && irqs_enabled_now()) {
        sched_wq_wait(&usb_wq, seen, 4);
    } else {
        sched_yield();
    }
}

static int ring_init(struct xhci *hc, struct ring *r)
{
    r->phys = r->mem = dma(hc, 1);
    if (!r->phys) return -ENOMEM;
    r->pages = 1;
    r->trbs = RING_TRBS;
    r->t = (volatile struct trb *)pmm_phys_to_virt(r->phys);
    r->enq = 0;
    r->cycle = 1;
    return 0;
}

/* ধাপ ৪৩খ: AU_BIG_TRBS ঘরের ring (১৬ KiB)। xHCI-র নিয়ম: ring-এর এক টুকরো ৬৪ KiB-এর সীমা পেরোয় না — ১৬ KiB-এ সাজানো
 * থাকলে কখনো পেরোয় না, তাই ৭ পাতা নিয়ে তার ভেতরে সাজানো। RAM না পেলে <0 */
static int ring_init_big(struct xhci *hc, struct ring *r)
{
    uint64_t bytes = AU_BIG_TRBS * 16u, pages = bytes / VMM_PAGE_SIZE * 2 - 1, m = dma(hc, pages);
    if (!m) return -ENOMEM;
    r->mem = m;
    r->pages = pages;
    r->phys = (m + bytes - 1) & ~(bytes - 1);
    r->trbs = AU_BIG_TRBS;
    r->t = (volatile struct trb *)pmm_phys_to_virt(r->phys);
    r->enq = 0;
    r->cycle = 1;
    return 0;
}

/* একটা TRB যোগ; ফেরত তার ফিজিক্যাল ঠিকানা */
static uint64_t ring_push(struct ring *r, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3)
{
    volatile struct trb *t = &r->t[r->enq];
    uint64_t at = r->phys + (uint64_t)r->enq * 16;
    t->d0 = d0;
    t->d1 = d1;
    t->d2 = d2;
    __asm__ __volatile__("" : : : "memory");
    t->d3 = (d3 & ~1u) | r->cycle;              /* cycle বিট শেষে — তখনই TRB "তৈরি" */
    r->enq++;
    if (r->enq == r->trbs - 1) {                 /* শেষ ঘর: Link TRB → শুরুতে, cycle উল্টো */
        volatile struct trb *l = &r->t[r->enq];
        uint32_t type = (d3 >> 10) & 0x3F;
        /* ধাপ ২৪ঙ: TD (একাধিক TRB-এর কাজ) Link পেরিয়ে চললে Link-এও Chain (বিট ৪) — xHCI
         * নিয়ম (4.11.5.1)। আগে ছিল না: আসল কন্ট্রোলার তখন কাজ মাঝপথে শেষ ধরত → timeout,
         * পেন ড্রাইভে খুব ধীর লেখা আর ২৪ঘ-তে মাউস/কিবোর্ড আটকে যাওয়া। QEMU এটা মাফ করে। */
        uint32_t chain = (type >= TRB_NORMAL && type <= TRB_STATUS) ? (d3 & (1u << 4)) : 0;
        l->d0 = (uint32_t)r->phys;
        l->d1 = (uint32_t)(r->phys >> 32);
        l->d2 = 0;
        __asm__ __volatile__("" : : : "memory");
        l->d3 = (TRB_LINK << 10) | (1u << 1) | chain | r->cycle;
        r->enq = 0;
        r->cycle ^= 1;
    }
    return at;
}

static void ring_doorbell(struct xhci *hc, int slot, int target)
{
    __asm__ __volatile__("mfence" : : : "memory");
    hc->db[slot] = (uint32_t)target;
}

/* ---------- ঘটনা ---------- */
static void au_event(struct usb_dev *d, struct au_stream *st, uint64_t trb, uint32_t cc, uint32_t residual);   /* ধাপ ৩৩ড */
static void un_event(struct usb_dev *d, int dci, uint32_t cc, uint32_t residual);   /* ধাপ ৪১ষ */
static void uv_event(struct usb_dev *d, uint64_t trb, uint32_t cc, uint32_t residual);   /* ধাপ ৪২ছ */
static int uv_is(const struct usb_dev *d, int dci);
static void handle_events(struct xhci *hc)
{
    int any = 0;
    for (;;) {
        volatile struct trb *e = &hc->ev[hc->ev_deq];
        uint32_t d3 = e->d3, type;
        if ((d3 & 1) != hc->ev_ccs) break;
        type = (d3 >> 10) & 0x3F;
        if (type == TRB_EV_CMD) {
            hc->cmd_trb = (uint64_t)e->d0 | ((uint64_t)e->d1 << 32);
            hc->cmd_cc = e->d2 >> 24;
            hc->cmd_slot = d3 >> 24;
            hc->cmd_done = 1;
        } else if (type == TRB_EV_TRANSFER) {
            uint32_t slot = d3 >> 24, dci = (d3 >> 16) & 0x1F;
            struct usb_dev *d = slot < 256 ? hc->slot_dev[slot] : NULL;
            if (d && d->uv && uv_is(d, (int)dci)) {      /* ধাপ ৪২ছ: মাইকসহ ক্যামেরার kind ৪, তাই আগে */
                uv_event(d, (uint64_t)e->d0 | ((uint64_t)e->d1 << 32), e->d2 >> 24, e->d2 & 0xFFFFFF);
            } else if (d && d->kind == 4 && dci > 1 && ((int)dci == d->aus[0].dci || (int)dci == d->aus[1].dci)) {
                /* ধাপ ৩৩ড/৩৪ঘ: isochronous — মাইক বা স্পিকারের stream */
                au_event(d, (int)dci == d->aus[0].dci ? &d->aus[0] : &d->aus[1],
                         (uint64_t)e->d0 | ((uint64_t)e->d1 << 32), e->d2 >> 24, e->d2 & 0xFFFFFF);
            } else if (d && d->kind == 10 && dci > 1) {  /* ধাপ ৪১ষ */
                un_event(d, (int)dci, e->d2 >> 24, e->d2 & 0xFFFFFF);
            } else if (d) {
                struct usb_ep *ep = dci == 1 ? &d->ep0 : &d->ep[dci];
                ep->cc = e->d2 >> 24;
                ep->residual = e->d2 & 0xFFFFFF;
                ep->done = 1;
            }
        }
        /* port-বদল (34) — port গুলো usbd নিজে দেখে */
        hc->ev_deq++;
        if (hc->ev_deq == EV_TRBS) {
            hc->ev_deq = 0;
            hc->ev_ccs ^= 1;
        }
        any = 1;
        hc->evs++;                               /* ধাপ ২০ঙ-২: ইন্টারাপ্ট-পাহারার জন্য */
    }
    if (any) w64(hc->rt, 0x20 + 0x18, (hc->ev_phys + (uint64_t)hc->ev_deq * 16) | (1u << 3));
}

/* কমান্ড পাঠিয়ে উত্তর; ফেরত completion code (১ = ঠিক), <0 = সময় শেষ */
static int command(struct xhci *hc, uint32_t d0, uint32_t d1, uint32_t d2, uint32_t d3, uint32_t *slot_out)
{
    uint64_t at, end = timer_uptime_ms() + 2000;
    hc->cmd_done = 0;
    at = ring_push(&hc->cmd, d0, d1, d2, d3);
    ring_doorbell(hc, 0, 0);
    for (;;) {
        uint64_t seen = usb_wq;                  /* ধাপ ২০ঙ-২: দেখার আগে — সংকেত হারায় না */
        handle_events(hc);
        if (hc->cmd_done && hc->cmd_trb == at) break;
        if (hc->cmd_done) hc->cmd_done = 0;      /* অন্য (পুরোনো) কমান্ডের উত্তর */
        if (timer_uptime_ms() > end) return -ETIMEDOUT;
        idle_wait(hc, seen);
    }
    if (slot_out) *slot_out = hc->cmd_slot;
    return (int)hc->cmd_cc;
}

/* ধাপ ২৫খ: পেন ড্রাইভ একটা কমান্ডেই কখনো ২-৩ সেকেন্ড আটকে থাকে (ভেতরে flash মোছা)।
 * তখনো কিবোর্ড/মাউস চলুক — scsi_rw চলাকালীন (msc_busy_hc) অপেক্ষার লুপেও HID সেবা,
 * ৮ ms পরপর। hid_in_wait: HID সেবার ভেতরের control()/wait_ep আবার HID-এ না ঢোকে। */
static void hid_service_hc(struct xhci *hc);
int kernel_cmdline_has(const char *word);        /* main.c — ধাপ ৩৬চ: "nouas" */
static uint64_t hid_last_ms, hid_gap_max_ms;
static uint64_t usbd_skips;               /* ধাপ ২৫গ: ব্যস্ত controller এড়ানো (kmon usbstat) */
static struct xhci *msc_busy_hc;
static int hid_in_wait;
static uint64_t hid_wait_ms;

/* ধাপ ৩৮ঠ: usbd নিজে এই controller ধরে নতুন ডিভাইস চেনাচ্ছে — তখনো অপেক্ষার ফাঁকে কিবোর্ড/মাউস
 * (আগে শুধু পেন ড্রাইভের কমান্ডে; চেনানো কয়েক সেকেন্ড নিলে একই controller-এর মাউস থেমে থাকত) */
static struct xhci *enum_busy_hc;

static void hc_busy(struct xhci *hc, const char *what)
{
    ksnprintf(hc->busy_what, sizeof(hc->busy_what), "%s", what);
    hc->busy_since = timer_uptime_ms();
}

static void hc_idle(struct xhci *hc)
{
    hc->busy_since = 0;
}

/* ধাপ ৩৮ঠ: ডিভাইসটা কি খুলে ফেলা হয়েছে? root port-এ আর সংযোগ নেই → সাথে সাথে gone।
 * আগে usbd-র পোর্ট দেখা (lock লাগে) পর্যন্ত অপেক্ষা হতো — কিন্তু lock তখন অপেক্ষাকারীর হাতেই,
 * তাই খোলা পেন ড্রাইভের প্রতিটা কমান্ড পুরো সময় (৫-১০ s, কয়েকবার) বসে থাকত, controller-এর
 * মাউস/কিবোর্ড/ডিস্ক সব থেমে। hub-এর পেছনের ডিভাইস: এখানে শুধু root port আর মাঝের hub-গুলো;
 * সেই hub-এর নিজের পোর্টে কী হলো তা hub_ask (ধাপ ৪১শ)। */
static int dev_unplugged(struct usb_dev *d)
{
    uint32_t v;
    if (!d) return 0;
    if (d->gone) return 1;
    if (d->port < 1 || (uint32_t)d->port > d->hc->max_ports) return 0;
    v = r32(d->hc->op, OP_PORTSC(d->port));
    if (v == 0xFFFFFFFFu || !(v & PORTSC_CCS)) {
        d->gone = 1;
        return 1;
    }
    {                                            /* ধাপ ৪১শ: মাঝের কোনো hub খোলা = এটাও */
        struct usb_dev *h;
        for (h = d->parent; h; h = h->parent)
            if (h->gone) { d->gone = 1; return 1; }
    }
    return 0;
}

/* ধাপ ৪১শ: d কোনো hub-এর পেছনে — hub-কে জিজ্ঞেস করা (GET_STATUS) পোর্টে d এখনো আছে কিনা। hc->lock ধরা।
 * আগে hub থেকে পেন ড্রাইভ কাজের মাঝে খুললে প্রতিটা কমান্ড পুরো সময়সীমা বসে থাকত (মোট ~২৭ s), কারণ
 * hub-এর পোর্ট দেখে usbd, আর তার যে lock লাগে সেটা এই অপেক্ষাকারীর হাতে। বদলের চিহ্ন (C_PORT_CONNECTION)
 * এখানে মোছা হয় না — hub_scan সেটা দেখে সরায়। hub-এর EP0 ব্যস্ত (বাইরের ডাক তার উত্তরের অপেক্ষায়) হলে
 * নয়। ফেরত ১ = খোলা (gone), ০ = আছে বা এখন জানা গেল না, <০ = hub উত্তর দেয়নি */
static int control(struct usb_dev *d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *data);
static int hub_ask(struct usb_dev *d)
{
    struct usb_dev *h = d->parent;
    uint8_t st[4];
    int r;
    if (dev_unplugged(d)) return 1;
    if (!h || !h->used || h->ctl_busy) return 0;
    r = control(h, 0xA3, 0, 0, (uint16_t)d->hub_port, 4, st);
    if (dev_unplugged(d)) return 1;              /* hub নিজেই নেই */
    if (r < 0) return -EIO;
    if (!(st[0] & 0x01) || (st[2] & 0x01)) {     /* সংযোগ নেই, বা খুলে আবার লাগানো */
        d->gone = 1;
        return 1;
    }
    return 0;
}
#define HUB_ASK_MS 200                           /* এর চেয়ে লম্বা অপেক্ষায়, এতক্ষণ পরপর */

/* ধাপ ৩৮ঠ: অপেক্ষা (ms), ৮ ms পরপর কিবোর্ড/মাউস — hc->lock হাতে থাকা অবস্থায় ডাকতে হয় */
static void hid_sleep(struct xhci *hc, uint64_t ms)
{
    uint64_t end = timer_uptime_ms() + ms;
    while (timer_uptime_ms() < end) {
        if (!hid_in_wait) {
            hid_in_wait = 1;
            hid_service_hc(hc);
            hid_in_wait = 0;
        }
        timer_sleep_ms(8);
    }
}

static int wait_ep(struct xhci *hc, struct usb_dev *d, struct usb_ep *ep, uint64_t ms)
{
    uint64_t end = timer_uptime_ms() + ms, ask = end - ms + HUB_ASK_MS;
    while (!ep->done) {
        uint64_t now, seen = usb_wq;             /* ধাপ ২০ঙ-২ */
        handle_events(hc);
        if (ep->done) break;
        if (dev_unplugged(d)) return -ENODEV;    /* ধাপ ৩৮ঠ */
        now = timer_uptime_ms();
        if (now > end) return -ETIMEDOUT;
        if (d && d->parent && now >= ask) {      /* ধাপ ৪১শ */
            int a = hub_ask(d);
            if (ep->done) break;
            if (a > 0) return -ENODEV;
            ask = a < 0 ? end + 1 : timer_uptime_ms() + HUB_ASK_MS;   /* hub চুপ: এই অপেক্ষায় আর নয় */
        }
        if ((msc_busy_hc == hc || enum_busy_hc == hc) && !hid_in_wait && now - hid_wait_ms >= 8) {
            hid_wait_ms = now;
            hid_in_wait = 1;
            hid_service_hc(hc);
            hid_in_wait = 0;
            if (ep->done) break;
        }
        idle_wait(hc, seen);
    }
    return (int)ep->cc;
}

/* ---------- context ---------- */
static uint32_t *in_ctx(struct usb_dev *d, int idx) { return (uint32_t *)(d->in_ctx + (size_t)idx * d->hc->csz); }

static int ep0_mps_for(int speed)
{
    return speed == 2 ? 8 : speed == 1 ? 8 : speed == 3 ? 64 : 512;
}

/* ---------- control transfer (EP0) ---------- */
static int control(struct usb_dev *d, uint8_t rt, uint8_t req, uint16_t val, uint16_t idx, uint16_t len, void *data)
{
    struct xhci *hc = d->hc;
    int in = (rt & 0x80) != 0, cc;
    uint32_t trt = len ? (in ? 3u : 2u) : 0u;
    if (len > (d->ctl_big ? 16384 : 2048)) return -EINVAL;
    if (len && !in && data) memcpy(d->ctl, data, len);
    d->ctl_busy++;                               /* ধাপ ৪১শ */
    d->ep0.done = 0;
    ring_push(&d->ep0.ring, (uint32_t)rt | ((uint32_t)req << 8) | ((uint32_t)val << 16),
              (uint32_t)idx | ((uint32_t)len << 16), 8, (TRB_SETUP << 10) | (1u << 6) | (trt << 16));
    if (len) ring_push(&d->ep0.ring, (uint32_t)d->ctl_phys, (uint32_t)(d->ctl_phys >> 32), len,
                       (TRB_DATA << 10) | (in ? (1u << 16) : 0));
    ring_push(&d->ep0.ring, 0, 0, 0, (TRB_STATUS << 10) | (1u << 5) | ((len && in) ? 0 : (1u << 16)));
    ring_doorbell(hc, d->slot, 1);
    cc = wait_ep(hc, d, &d->ep0, 2000);
    d->ctl_busy--;
    /* ধাপ ৩৩ড: অচেনা অনুরোধে STALL — EP0 আবার চালু (Reset EP + dequeue)। ধাপ ৪১শ: babble (৩) আর transaction
     * error-এও (৪) endpoint থামে (xHCI 4.8.3) — আগে তারপর hub-এর প্রতিটা প্রশ্ন ২ s করে বসে থাকত */
    if (cc == CC_STALL || cc == 3 || cc == 4) {
        command(hc, 0, 0, 0, (TRB_RESET_EP << 10) | ((uint32_t)d->slot << 24) | (1u << 16), NULL);
        command(hc, (uint32_t)((d->ep0.ring.phys + d->ep0.ring.enq * 16) | d->ep0.ring.cycle),
                (uint32_t)((d->ep0.ring.phys + d->ep0.ring.enq * 16) >> 32), 0,
                (TRB_SET_DEQ << 10) | ((uint32_t)d->slot << 24) | (1u << 16), NULL);
        return -EIO;
    }
    if (cc != CC_SUCCESS && cc != CC_SHORT) return cc < 0 ? cc : -EIO;
    if (len && in && data) memcpy(data, d->ctl, len);
    return 0;
}

static int get_desc(struct usb_dev *d, uint8_t type, uint8_t index, uint16_t lang, void *buf, uint16_t len)
{
    return control(d, 0x80, 6, (uint16_t)((type << 8) | index), lang, len, buf);
}

/* ---------- bulk / interrupt (Normal TRB, পেজ ধরে ভাগ) ---------- */
/* ধাপ ২৭ক-৪: একটা TRB কত বাইট — ৬৪ KiB-এর সীমা না পেরিয়ে (xHCI 4.11.7.1; বাফার পাশাপাশি
 * physical পাতায়, dma()-র pmm_alloc_contiguous)। আগে ৪ KiB পাতা ধরে ভাগ হতো: ২৭ KB লেখা = ৭ TRB */
static uint32_t trb_piece(uint64_t at, uint32_t left)
{
    uint32_t n = (uint32_t)(0x10000 - (at & 0xFFFF));
    return n > left ? left : n;
}

static int transfer(struct usb_dev *d, int dci, uint64_t phys, uint32_t len, uint64_t ms)
{
    struct usb_ep *ep = &d->ep[dci];
    uint32_t off = 0, ntrb = 0, o, mps = ep->mps ? ep->mps : 512;
    ep->done = 0;
    /* ধাপ ২৪ঙ: পুরো TD ring-এর শেষে না আঁটলে আগে No-Op TRB দিয়ে শুরুতে ঘুরে আসা —
     * তাহলে TD কখনো Link পেরোয় না (chain বিটের ওপরও পুরো নির্ভর নয়) */
    for (o = 0; o < len || (len == 0 && ntrb == 0);) {
        uint32_t n = trb_piece(phys + o, len - o);
        ntrb++;
        o += n;
        if (!n) break;
    }
    if (ntrb > 1 && ep->ring.enq + ntrb > RING_TRBS - 1) {
        while (ep->ring.enq != 0) ring_push(&ep->ring, 0, 0, 0, (TRB_NOOP << 10));
    }
    do {
        uint32_t n = trb_piece(phys + off, len - off), rest, tds;
        int last;
        last = off + n >= len;
        /* ধাপ ২৭ক-৪: TD Size (বিট ২১:১৭) = এই TRB-এর পরে আর কয়টা packet বাকি (সর্বোচ্চ ৩১),
         * শেষ TRB-এ ০। আগে সবসময় ০ ছিল — QEMU মানে না, আসল কন্ট্রোলার (B550-এর USB 2.0
         * পোর্ট) তখন বহু-TRB লেখা মাঝপথে থামিয়ে দিত: ৩ KB ফাইল কপি হতো, ২৭ KB-তে EIO */
        rest = len - off - n;
        tds = last ? 0 : (rest + mps - 1) / mps;
        if (tds > 31) tds = 31;
        ring_push(&ep->ring, (uint32_t)(phys + off), (uint32_t)((phys + off) >> 32), n | (tds << 17),
                  (TRB_NORMAL << 10) | (1u << 2) | (last ? (1u << 5) : (1u << 4)));
        off += n;
    } while (off < len);
    ring_doorbell(d->hc, d->slot, dci | (ep->stream << 16));   /* ৩৬চ: UAS-এ stream নম্বর */
    if (!ms) return 0;                           /* HID: পরে দেখা হবে */
    return wait_ep(d->hc, d, ep, ms);
}

/* endpoint আটকে গেলে (STALL): Reset Endpoint + TR Dequeue + CLEAR_FEATURE(HALT) */
/* ধাপ ৩৬চ: dequeue = এখনকার enq (stream থাকলে Stream ID আর SCT = Primary ring) */
static void set_deq(struct usb_dev *d, int dci)
{
    struct usb_ep *ep = &d->ep[dci];
    uint64_t at = ep->ring.phys + ep->ring.enq * 16;
    command(d->hc, (uint32_t)(at | ep->ring.cycle | (ep->stream ? (1u << 1) : 0)), (uint32_t)(at >> 32),
            (uint32_t)ep->stream << 16, (TRB_SET_DEQ << 10) | ((uint32_t)d->slot << 24) | ((uint32_t)dci << 16), NULL);
}

static void clear_halt(struct usb_dev *d, int dci, uint8_t addr)
{
    command(d->hc, 0, 0, 0, (TRB_RESET_EP << 10) | ((uint32_t)d->slot << 24) | ((uint32_t)dci << 16), NULL);
    set_deq(d, dci);
    control(d, 0x02, 1, 0, addr, 0, NULL);
}

/* ---------- endpoint চালু (Configure Endpoint) ---------- */
/* ধাপ ৩৬চ: ss_burst = SuperSpeed companion-এর bMaxBurst; streams = ০ নয় হলে UAS-এর stream (Primary
 * Stream Array, ৪ ঘর — শুধু stream ১ ব্যবহার, একবারে একটা কমান্ড) */
static int add_endpoint_ex(struct usb_dev *d, uint8_t addr, uint8_t attr, uint16_t mps, uint8_t interval,
                           int ss_burst, int streams);
static int big_ring_next;                        /* ধাপ ৪৩খ: au_setup_stream — পরের endpoint-এ বড় ring (hc->lock ধরা) */
static int add_endpoint(struct usb_dev *d, uint8_t addr, uint8_t attr, uint16_t mps, uint8_t interval)
{
    return add_endpoint_ex(d, addr, attr, mps, interval, 0, 0);
}

static int add_endpoint_ex(struct usb_dev *d, uint8_t addr, uint8_t attr, uint16_t mps, uint8_t interval,
                           int ss_burst, int streams)
{
    int dci = (addr & 0xF) * 2 + ((addr & 0x80) ? 1 : 0), type, ivl = 0, burst = 0;
    int xfer = attr & 3;
    uint32_t esit = 0;
    uint32_t *icc, *slot, *ep;
    if (dci < 2 || dci > 31) return -EINVAL;
    if (!(big_ring_next && ring_init_big(d->hc, &d->ep[dci].ring) == 0) &&
        ring_init(d->hc, &d->ep[dci].ring) < 0) return -ENOMEM;
    d->ep[dci].dci = dci;
    d->ep[dci].mps = mps & 0x7FF;
    {                                            /* ধাপ ৩৪ঘ: HS isochronous/interrupt-এ প্রতি টুকরোয় বাড়তি packet (১১-১২ বিট) */
        int extra = (d->speed == 3 && (xfer == 1 || xfer == 3)) ? (mps >> 11) & 3 : 0;
        burst = extra;
        esit = (uint32_t)(mps & 0x7FF) * (uint32_t)(extra + 1);
        if (d->speed >= 4 && xfer == 2 && ss_burst > 0) burst = ss_burst > 15 ? 15 : ss_burst;   /* ৩৬চ: USB 3 bulk */
    }
    type = xfer == 2 ? ((addr & 0x80) ? 6 : 2) : xfer == 3 ? ((addr & 0x80) ? 7 : 3) :
           xfer == 1 ? ((addr & 0x80) ? 5 : 1) : 0;          /* ধাপ ৩৩ড: isochronous */
    if (!type) return -EINVAL;
    if (xfer == 1) {                             /* iso: 2^(bInterval-1) frame/microframe */
        int b = interval ? interval : 1;
        if (b > 16) b = 16;
        ivl = d->speed >= 3 ? b - 1 : b - 1 + 3;
        if (ivl > 15) ivl = 15;
    } else if (xfer == 3) {
        if (d->speed >= 3) ivl = interval ? interval - 1 : 0;
        else {                                   /* FS/LS: ms → 125 µs-এর ঘাত */
            int v = (interval ? interval : 1) * 8;
            while ((1 << (ivl + 1)) <= v && ivl < 10) ivl++;
            if (ivl < 3) ivl = 3;
        }
    }
    memset(d->in_ctx, 0, VMM_PAGE_SIZE);
    icc = in_ctx(d, 0);
    icc[1] = 1u | (1u << dci);                   /* add: slot + এই endpoint */
    slot = in_ctx(d, 1);
    memcpy(slot, d->out_ctx, d->hc->csz);         /* বর্তমান slot context */
    {
        uint32_t entries = (slot[0] >> 27) & 0x1F;
        if ((uint32_t)dci > entries) entries = (uint32_t)dci;
        slot[0] = (slot[0] & ~(0x1Fu << 27)) | (entries << 27);
    }
    slot[3] = 0;                                 /* slot state ইত্যাদি (output-only) মোছা */
    ep = in_ctx(d, dci + 1);
    ep[0] = (uint32_t)ivl << 16;
    ep[1] = (xfer == 1 ? 0u : (3u << 1)) | ((uint32_t)type << 3) | ((uint32_t)burst << 8) |
            ((uint32_t)(mps & 0x7FF) << 16);     /* iso-তে CErr 0; ৩৪ঘ: HS-এ Max Burst = বাড়তি packet */
    ep[2] = (uint32_t)d->ep[dci].ring.phys | 1u;
    ep[3] = (uint32_t)(d->ep[dci].ring.phys >> 32);
    d->ep[dci].stream = 0;
    if (streams) {                               /* ধাপ ৩৬চ: UAS — Stream Context Array, stream ১ = এই ring */
        uint64_t sca = dma(d->hc, 1);
        uint32_t *sc;
        if (!sca) return -ENOMEM;
        sc = (uint32_t *)pmm_phys_to_virt(sca);
        sc[4] = (uint32_t)d->ep[dci].ring.phys | (1u << 1) | 1u;   /* ঘর ১: SCT = Primary TR, DCS = 1 */
        sc[5] = (uint32_t)(d->ep[dci].ring.phys >> 32);
        d->ep[dci].sca_phys = sca;
        d->ep[dci].stream = 1;
        ep[0] |= (1u << 10) | (1u << 15);        /* MaxPStreams = ১ (৪ ঘর), LSA = ১ */
        ep[2] = (uint32_t)sca;
        ep[3] = (uint32_t)(sca >> 32);
    }
    ep[4] = ((xfer == 3 || xfer == 1) ? (esit << 16) : 0) |
            ((xfer == 3 || xfer == 1) ? esit : 3072u);   /* ৩৪ঘ: Max ESIT payload = mps × (বাড়তি+১) */
    if (command(d->hc, (uint32_t)d->in_phys, (uint32_t)(d->in_phys >> 32), 0,
                (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL) != CC_SUCCESS) {
        return -EIO;
    }
    return dci;
}

/* ================= mass storage (পেন ড্রাইভ) ================= */

/* ধাপ ২৭ক-৩: Bulk-Only এক দফা। ফেরত: 0 ঠিক, 1 = কমান্ড ব্যর্থ (CSW status 1 — REQUEST
 * SENSE দিয়ে কারণ জানতে হবে), -EIO/-ETIMEDOUT = transport-এর গোলমাল (reset recovery লাগে),
 * -ENODEV = খুলে নেওয়া। data_phys: ডেটার জায়গা (sense আলাদা জায়গায়, যাতে লেখার ডেটা না মোছে) */
static int bot_once(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len, uint64_t data_phys)
{
    uint8_t *cbw = d->buf, *csw = d->buf + 512;
    int cc, tries, pad = 0;
    if (d->gone) return -ENODEV;
    memset(cbw, 0, 31);
    if ((d->sub == 2 || d->sub == 5) && cdblen < 12) pad = 12;   /* ধাপ ৪২চ: ATAPI-র কমান্ড সবসময় ১২ বাইট (Linux-এর pad12-এর মতো) */
    cbw[0] = 'U'; cbw[1] = 'S'; cbw[2] = 'B'; cbw[3] = 'C';
    d->tag++;
    memcpy(cbw + 4, &d->tag, 4);
    memcpy(cbw + 8, &len, 4);
    cbw[12] = in ? 0x80 : 0x00;
    cbw[13] = 0;                                 /* LUN 0 */
    cbw[14] = (uint8_t)(pad ? pad : cdblen);
    memcpy(cbw + 15, cdb, (size_t)cdblen);
    cc = transfer(d, d->bout, d->buf_phys, 31, 5000);
    if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
    if (cc == CC_STALL) { d->st_stalls++; clear_halt(d, d->bout, d->bout_addr); return -EIO; }
    if (cc != CC_SUCCESS) return -EIO;
    if (len) {
        cc = transfer(d, in ? d->bin : d->bout, data_phys, len, 10000);
        if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
        if (cc == CC_STALL) { d->st_stalls++; clear_halt(d, in ? d->bin : d->bout, in ? d->bin_addr : d->bout_addr); }
        else if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
    }
    for (tries = 0; tries < 2; tries++) {
        memset(csw, 0, 13);
        cc = transfer(d, d->bin, d->buf_phys + 512, 13, 5000);
        if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
        if (cc == CC_STALL) { d->st_stalls++; clear_halt(d, d->bin, d->bin_addr); continue; }
        break;
    }
    if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
    if (csw[0] != 'U' || csw[1] != 'S' || csw[2] != 'B' || csw[3] != 'S') return -EIO;
    if (csw[12] == 1) return 1;                 /* কমান্ড ব্যর্থ — কারণ জানতে হবে */
    if (csw[12] != 0) return -EIO;              /* ২ = phase error → reset recovery */
    return 0;
}

/* আগের মতো: 0 ঠিক, নইলে -EIO (INQUIRY ইত্যাদি — msc_setup) */
static int msc_once(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len, uint64_t data_phys);
static int bot(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len)
{
    int r = msc_once(d, cdb, cdblen, in, len, d->buf_phys + VMM_PAGE_SIZE);   /* ৩৬চ: UAS-ও */
    return r == 0 ? 0 : r == -ENODEV ? -ENODEV : -EIO;
}

/* ধাপ ২৭ক-৩: endpoint থামানো (সময় পেরোনো TD ফেলে দিতে) — তারপর dequeue এখনকার enq-এ */
static void stop_ep(struct usb_dev *d, int dci)
{
    command(d->hc, 0, 0, 0, (TRB_STOP_EP << 10) | ((uint32_t)d->slot << 24) | ((uint32_t)dci << 16), NULL);
    set_deq(d, dci);                             /* ৩৬চ: stream-সহ */
}

/* ধাপ ২৭ক-৩: Bulk-Only "Reset Recovery" (USB MSC BOT স্পেক ৫.৩.৪) — Mass Storage Reset, তারপর
 * দুই endpoint-এর halt মোছা। এটা না থাকায় একবার গোলমাল হলে পরের সব কমান্ড ব্যর্থ হত (হ্যাং) */
static void bot_reset_recovery(struct usb_dev *d)
{
    d->st_resets++;
    stop_ep(d, d->bin);
    stop_ep(d, d->bout);
    control(d, 0x21, 0xFF, 0, d->iface, 0, NULL);
    clear_halt(d, d->bin, d->bin_addr);
    clear_halt(d, d->bout, d->bout_addr);
    hid_sleep(d->hc, 50);                        /* ৩৮ঠ */
}

/* ================= ধাপ ৩৬চ: UAS (USB Attached SCSI) =================
 * চারটা pipe: command (OUT), status (IN), data-in, data-out। USB 3-এ status/data-তে stream (tag = stream ১):
 * আগে status আর data-র transfer সারিতে, তারপর Command IU; শেষে Sense IU (status ০ = ঠিক, ২ = CHECK
 * CONDITION — sense সাথেই আসে)। USB 2-এ stream নেই: Command IU → status pipe-এ READ/WRITE READY →
 * data → আবার status-এ Sense IU। একবারে একটা কমান্ড। ফেরত bot_once-এর মতো (০, ১, −errno)। */
static int uas_once(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len, uint64_t data_phys)
{
    uint8_t *ciu = d->buf, *siu = d->buf + 512;
    int cc, ddci = in ? d->bin : d->bout, rounds;
    if (d->gone) return -ENODEV;
    if (cdblen > 16) return -EINVAL;
    memset(ciu, 0, 32);
    ciu[0] = 0x01;                               /* Command IU */
    ciu[3] = 1;                                  /* tag ১ (= stream ১) */
    memcpy(ciu + 16, cdb, (size_t)cdblen);       /* LUN ০ (বাইট ৮–১৫), CDB ১৬ থেকে */
    memset(siu, 0, 64);
    if (d->uas_streams) {
        transfer(d, d->ustat, d->buf_phys + 512, 512, 0);           /* সারিতে — পরে অপেক্ষা */
        if (len) transfer(d, ddci, data_phys, len, 0);
        cc = transfer(d, d->ucmd, d->buf_phys, 32, 5000);
        if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
        if (cc == CC_STALL) { d->st_stalls++; return -EIO; }
        if (cc != CC_SUCCESS) return -EIO;
        if (len) {
            cc = wait_ep(d->hc, d, &d->ep[ddci], 10000);
            if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
            if (cc == CC_STALL) { d->st_stalls++; return -EIO; }
            if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
        }
        cc = wait_ep(d->hc, d, &d->ep[d->ustat], 5000);
        if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
        if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
    } else {
        cc = transfer(d, d->ucmd, d->buf_phys, 32, 5000);
        if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
        if (cc != CC_SUCCESS) return -EIO;
        for (rounds = 0; rounds < 3; rounds++) {
            memset(siu, 0, 16);
            cc = transfer(d, d->ustat, d->buf_phys + 512, 512, 10000);
            if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
            if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
            if ((siu[0] == 0x06 || siu[0] == 0x07) && len) {          /* READ READY / WRITE READY */
                cc = transfer(d, siu[0] == 0x06 ? d->bin : d->bout, data_phys, len, 10000);
                if (cc == -ETIMEDOUT) { d->st_timeouts++; return -ETIMEDOUT; }
                if (cc != CC_SUCCESS && cc != CC_SHORT) return -EIO;
                continue;
            }
            break;
        }
    }
    if (siu[0] == 0x03) {                        /* Sense IU */
        int st = siu[6], sl = (siu[14] << 8) | siu[15];
        if (st == 0) return 0;
        if (st == 2) {                           /* CHECK CONDITION — sense এখানেই */
            memset(d->uas_sense, 0, sizeof(d->uas_sense));
            if (sl > (int)sizeof(d->uas_sense)) sl = (int)sizeof(d->uas_sense);
            memcpy(d->uas_sense, siu + 16, (size_t)sl);
            return 1;
        }
        return -EIO;
    }
    return -EIO;                                 /* Response IU (০x০৪) ইত্যাদি — reset লাগে */
}

static void uas_reset_recovery(struct usb_dev *d)
{
    d->st_resets++;
    stop_ep(d, d->ucmd);
    stop_ep(d, d->ustat);
    stop_ep(d, d->bin);
    stop_ep(d, d->bout);
    clear_halt(d, d->ucmd, d->ucmd_addr);
    clear_halt(d, d->ustat, d->ustat_addr);
    clear_halt(d, d->bin, d->bin_addr);
    clear_halt(d, d->bout, d->bout_addr);
    hid_sleep(d->hc, 50);                        /* ৩৮ঠ */
}

/* transport যেটা চালু — UAS বা Bulk-Only */
static int msc_once(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len, uint64_t data_phys)
{
    int r = d->uas ? uas_once(d, cdb, cdblen, in, len, data_phys) : bot_once(d, cdb, cdblen, in, len, data_phys);
    if (r != 0 && d->gone) return -ENODEV;       /* ধাপ ৩৮ঠ: খুলে ফেলা — আবার চেষ্টা বা reset নয় */
    return r;
}

static void msc_reset_recovery(struct usb_dev *d)
{
    if (d->uas) uas_reset_recovery(d);
    else bot_reset_recovery(d);
}

/* ধাপ ২৭ক-৩: পড়া/লেখার কমান্ড — ব্যর্থ হলে কারণ (REQUEST SENSE) জেনে আবার চেষ্টা:
 *   NOT READY (2) — একটু থেমে; UNIT ATTENTION (6) — সাথে সাথে; MEDIUM/HARDWARE (3/4) — আরেকবার;
 *   ILLEGAL REQUEST (5), DATA PROTECT (7) — চেষ্টা বৃথা। transport-এর গোলমাল → reset recovery।
 * মোট ৪ দফা। প্রথম কয়েকটা ঘটনা বুট-লগে (kernel.log) লেখা থাকে। */
/* ধাপ ২৭ক-৪: hangwatch-এর জন্য — এখন কোন USB কমান্ড চলছে (টাইমার ইন্টারাপ্ট থেকে পড়া হয়) */
static volatile struct {
    const char *dev;
    uint32_t lba, sectors;
    int write, attempt;
    uint64_t start_ms;                           /* 0 = কিছু চলছে না */
} usb_watch;

static int hid_present(void);
int usb_watch_text(char *out, size_t size)
{
    uint64_t st = usb_watch.start_ms, now = timer_uptime_ms();
    if (!st || now < st || now - st < 5000) {
        int h;
        /* ধাপ ৩৮ঠ: কোনো controller ৩ s-এর বেশি ধরা (নতুন ডিভাইস চেনানো, ডিস্ক) — বা কিবোর্ড/মাউস
         * ৩ s সেবা পায়নি। আগে এগুলো দেখা যেত না (task switch চলতে থাকায় "stuck" নয়) */
        for (h = 0; h < nhc; h++) {
            uint64_t b = hcs[h].busy_since;
            if (b && now > b && now - b >= 3000) {
                ksnprintf(out, size, "USB controller %d busy %u s: %s (its keyboard/mouse wait)", h,
                          (unsigned)((now - b) / 1000), hcs[h].busy_what);
                return 1;
            }
        }
        if (hid_last_ms && now > hid_last_ms && now - hid_last_ms >= 3000 && hid_present()) {
            ksnprintf(out, size, "USB keyboard/mouse not served for %u s", (unsigned)((now - hid_last_ms) / 1000));
            return 1;
        }
        return 0;
    }
    ksnprintf(out, size, "USB /dev/%s: %s sector %u (%u sectors) waiting %u s, attempt %d",
              usb_watch.dev ? usb_watch.dev : "?", usb_watch.write ? "write" : "read",
              (unsigned)usb_watch.lba, (unsigned)usb_watch.sectors, (unsigned)((now - st) / 1000),
              usb_watch.attempt + 1);
    return 1;
}

static int msc_cmd(struct usb_dev *d, const uint8_t *cdb, int cdblen, int in, uint32_t len)
{
    static int reported;
    int attempt, r = -EIO, transport = 0;
    uint64_t t0 = timer_uptime_ms();
    /* ধাপ ২৭ক-৪: একটু আগেই স্টিক বারবার সাড়া দেয়নি — আবার ২০ সেকেন্ড অপেক্ষা না করে সাথে
     * সাথে EIO (cache-এর অনেকগুলো লেখা পরপর এলে আগে প্রতিটায় মিনিটখানেক আটকে থাকত) */
    if (d->sick_ms && t0 - d->sick_ms < 3000) {
        d->st_fastfail++;
        return -EIO;
    }
    usb_watch.dev = d->bdev.name;
    usb_watch.lba = (uint32_t)((cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5]);
    usb_watch.sectors = (uint32_t)((cdb[7] << 8) | cdb[8]);
    usb_watch.write = cdb[0] == 0x2A;
    usb_watch.start_ms = t0;
    for (attempt = 0; attempt < 4; attempt++) {
        usb_watch.attempt = attempt;
        if (attempt) {
            d->st_retries++;
            if (timer_uptime_ms() - t0 > 20000) break;   /* ২৭ক-৪: একটা কমান্ডে মোট ২০ s-এর বেশি নয় */
        }
        r = msc_once(d, cdb, cdblen, in, len, d->buf_phys + VMM_PAGE_SIZE);   /* ৩৬চ: UAS-ও */
        if (r == 0 || r == -ENODEV) {
            if (r == 0) d->sick_ms = 0;
            usb_watch.start_ms = 0;
            return r;
        }
        if (r == 1) {
            uint8_t sc[6] = { 0x03, 0, 0, 0, 18, 0 }, *sd = d->buf + 1024;
            int key = -1;
            d->st_sense++;
            memset(sd, 0, 18);
            if (d->uas) {                        /* ৩৬চ: UAS-এ sense কমান্ডের সাথেই এসেছে */
                memcpy(sd, d->uas_sense, 18);
                key = sd[2] & 0x0F;
                d->last_sense[0] = (uint8_t)key;
                d->last_sense[1] = sd[12];
                d->last_sense[2] = sd[13];
            } else if (bot_once(d, sc, 6, 1, 18, d->buf_phys + 1024) == 0) {
                key = sd[2] & 0x0F;
                d->last_sense[0] = (uint8_t)key;
                d->last_sense[1] = sd[12];
                d->last_sense[2] = sd[13];
            }
            if (reported < 8) {
                reported++;
                kprintf("[usb] /dev/%s: %s at sector %u failed, sense %x/%02x/%02x%s\n", d->bdev.name,
                        cdb[0] == 0x2A ? "write" : cdb[0] == 0x28 ? "read" : "command",
                        (unsigned)((cdb[2] << 24) | (cdb[3] << 16) | (cdb[4] << 8) | cdb[5]),
                        key < 0 ? 0xF : key, sd[12], sd[13], attempt < 3 ? " - trying again" : "");
            }
            if (d->optical && ((key == 6 && sd[12] == 0x28) || ((key == 2 || key == 6) && sd[12] == 0x3A))) {   /* ধাপ ৪১ল: ডিস্ক বদলেছে বা নেই */
                d->bdev.offline = 1;
                if (!d->od_gone) d->od_gone = 1;
                usb_watch.start_ms = 0;
                return -EIO;
            }
            if (d->optical && key == 3 && attempt >= 1) break;   /* ধাপ ৪১ল: আঁচড়ের দাগ — ড্রাইভ নিজেই অনেকবার চেষ্টা করেছে */
            if (key == 5) { usb_watch.start_ms = 0; return -EINVAL; }
            if (key == 7) { usb_watch.start_ms = 0; return -EROFS; }
            if (key == 2) hid_sleep(d->hc, 200);            /* ৩৮ঠ: অপেক্ষাতেও মাউস/কিবোর্ড */
            else if (key == 3 || key == 4 || key < 0) hid_sleep(d->hc, 50);
            continue;
        }
        /* transport-এর গোলমাল বা সময় পেরোনো */
        if (hub_ask(d) > 0) { usb_watch.start_ms = 0; return -ENODEV; }   /* ধাপ ৪১শ: খুলে নেওয়া — reset-এর চেষ্টা বৃথা */
        if (reported < 8) {
            reported++;
            kprintf("[usb] /dev/%s: %s (%d) - resetting the drive\n", d->bdev.name,
                    r == -ETIMEDOUT ? "no answer" : "transfer error", r);
        }
        msc_reset_recovery(d);                   /* ৩৬চ: UAS হলে তার চার pipe */
        if (d->gone) { usb_watch.start_ms = 0; return -ENODEV; }
        if (++transport >= 2) {                  /* ২৭ক-৪: দুবার সাড়া নেই — এখন আর নয় */
            d->sick_ms = timer_uptime_ms();
            if (reported < 8) {
                reported++;
                kprintf("[usb] /dev/%s: the drive is not answering - giving up on this %s\n", d->bdev.name,
                        cdb[0] == 0x2A ? "write" : "command");
            }
            break;
        }
    }
    usb_watch.start_ms = 0;
    return r == 1 ? -EIO : r < 0 ? r : -EIO;
}

static uint8_t *msc_data(struct usb_dev *d) { return d->buf + VMM_PAGE_SIZE; }

/* ধাপ ২৫ক: কিবোর্ড/মাউস — পেন ড্রাইভের লম্বা লেখার মাঝেও সাড়া দেওয়া।
 * hc->lock হাতে থাকা অবস্থায় ডাকতে হয় (usbd আর scsi_rw দুজনেই ডাকে)।
 * hid_gap_max: দুই সেবার মাঝে সবচেয়ে বড় ফাঁক (kmon usbstat) — মাউস আটকালে এটা বড় হয়। */
static void hid_service(struct usb_dev *d);
static void bt_service(struct usb_dev *d);
static void wl_service(struct usb_dev *d);            /* ধাপ ৩৬ক */
static void un_service(struct usb_dev *d);            /* ধাপ ৪১ষ */
static void wl_stat_dump(void);
static void bta_init_dev(void);                  /* ধাপ ৩৫গ: /dev/btaudio */
static void bta_stat_dump(void);           /* ধাপ ৩৫ক */
/* (hid_last_ms, hid_gap_max_ms ধাপ ২৫খ থেকে wait_ep-এর ওপরে) */
/* ধাপ ৩৮ঠ: কোনো USB কিবোর্ড/মাউস আছে কিনা (hangwatch-এর "সেবা পায়নি" শুধু তখনই) */
static int hid_present(void)
{
    int i;
    for (i = 0; i < MAX_DEVS; i++)
        if (devs[i].used && !devs[i].gone && (devs[i].kind == 2 || devs[i].kind == 3) && devs[i].queued) return 1;
    return 0;
}
static void hid_service_hc(struct xhci *hc)
{
    int i, any = 0;
    uint64_t now = timer_uptime_ms();
    handle_events(hc);
    for (i = 0; i < MAX_DEVS; i++) {
        struct usb_dev *d = &devs[i];
        if (!d->used || d->gone || d->hc != hc) continue;
        if (d->kind == 6) { bt_service(d); continue; }            /* ধাপ ৩৫ক */
        if (d->kind == 7) { wl_service(d); continue; }            /* ধাপ ৩৬ক */
        if (d->kind == 10) { un_service(d); continue; }           /* ধাপ ৪১ষ */
        if ((d->kind < 2 || d->kind > 3) && d->kind != 8) continue;   /* ৪০খ: গেমপ্যাডও */
        hid_service(d);
        any = 1;
    }
    if (any) {
        if (hid_last_ms && now - hid_last_ms > hid_gap_max_ms) hid_gap_max_ms = now - hid_last_ms;
        hid_last_ms = now;
    }
}

static int scsi_rw(struct usb_dev *d, int write, uint64_t lba, uint32_t count, uint8_t *buf)
{
    uint32_t ss = d->bdev.sector_size, max = MSC_PAGES * VMM_PAGE_SIZE / ss;
    struct xhci *hc = d->hc;
    int err = 0;
    uint64_t t0 = timer_uptime_ns(), t1;
    kmutex_lock(&hc->lock);
    t1 = timer_uptime_ns();                      /* ধাপ ২৪ঘ: lock-এর জন্য কত অপেক্ষা */
    d->st_lock_ns += t1 - t0;
    if (t1 - t0 > d->st_lock_max_ns) d->st_lock_max_ns = t1 - t0;
    msc_busy_hc = hc;                            /* ধাপ ২৫খ: wait_ep-এ HID সেবা চালু */
    /* ধাপ ৩৮ঠ: ডিস্কের কাজে hc_busy নয় — বড় কপি ঠিকভাবেই ৩ s-এর বেশি ধরে রাখে (মাউস তখন wait_ep-এ
     * সেবা পায়); একটা কমান্ড ৫ s-এর বেশি হলে usb_watch আগের মতোই দেখায় */
    while (count && !err) {
        uint32_t n = count < max ? count : max;
        uint8_t cdb[10];
        if (d->gone) { err = -ENODEV; break; }
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = write ? 0x2A : 0x28;
        cdb[2] = (uint8_t)(lba >> 24); cdb[3] = (uint8_t)(lba >> 16); cdb[4] = (uint8_t)(lba >> 8); cdb[5] = (uint8_t)lba;
        cdb[7] = (uint8_t)(n >> 8); cdb[8] = (uint8_t)n;
        if (write) memcpy(msc_data(d), buf, (size_t)n * ss);
        {
            uint64_t c0 = timer_uptime_ns(), dt;
            err = msc_cmd(d, cdb, 10, !write, n * ss);    /* ধাপ ২৭ক-৩: কারণ জেনে আবার চেষ্টা */
            dt = timer_uptime_ns() - c0;
            d->st_cmds++;
            if (write) d->st_wr++; else d->st_rd++;
            d->st_bytes += (uint64_t)n * ss;
            d->st_ns += dt;
            if (dt > d->st_max_ns) d->st_max_ns = dt;
            if (err) d->st_errors++;
            d->st_last_ms = timer_uptime_ms();
        }
        if (!err && !write) memcpy(buf, msc_data(d), (size_t)n * ss);
        buf += (size_t)n * ss;
        lba += n;
        count -= n;
        hid_service_hc(hc);                      /* ধাপ ২৫ক: কমান্ডের ফাঁকে মাউস/কিবোর্ড */
    }
    msc_busy_hc = NULL;
    kmutex_unlock_yield(&hc->lock);              /* ধাপ ২৫ক: usbd অপেক্ষায় থাকলে তার পালা */
    return err;
}

static int msc_read(struct block_device *dev, uint64_t lba, uint32_t count, void *buf)
{
    return scsi_rw((struct usb_dev *)dev->driver_data, 0, lba, count, (uint8_t *)buf);
}

static int msc_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    return scsi_rw((struct usb_dev *)dev->driver_data, 1, lba, count, (uint8_t *)(uintptr_t)buf);
}

static int msc_flush(struct block_device *dev)
{
    struct usb_dev *d = (struct usb_dev *)dev->driver_data;
    uint8_t cdb[10];
    if (d->gone) return -ENODEV;
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x35;                               /* SYNCHRONIZE CACHE(10) */
    kmutex_lock(&d->hc->lock);
    if (d->gone) { kmutex_unlock(&d->hc->lock); return -ENODEV; }   /* ধাপ ৪১শ: অপেক্ষার মাঝে খোলা — ring আর নেই */
    bot(d, cdb, 10, 0, 0);                       /* না পারলেও সমস্যা নয় (অনেক পেন ড্রাইভ জানে না) */
    kmutex_unlock(&d->hc->lock);
    return 0;
}

static const struct block_ops msc_ops = { msc_read, msc_write, msc_flush, NULL };   /* ৩৭প: প্যানিকে USB-তে লেখা নয় */

/* ================= ধাপ ৪১ল: CD/DVD ড্রাইভ =================
 * ড্রাইভ নিজে (INQUIRY ধরন ৫) সবসময় চেনা থাকে, কিন্তু /dev/cda হয় শুধু ভেতরে ডিস্ক থাকলে। usbd ২ সেকেন্ড পরপর
 * TEST UNIT READY দেয়:
 *   তৈরি            → মাপ (READ CAPACITY) আর শেষ session (READ TOC) জেনে /dev/cda, তারপর /mnt/cd-তে mount
 *   ডিস্ক নেই (3A), বা বদলেছে (UNIT ATTENTION 28) → /dev/cda offline, umount, নাম ছাড়া; তারপর নতুন ডিস্কের পালা
 *   ঘুরতে শুরু করছে (04) → আধা সেকেন্ড পরে আবার
 * ফাইল খোলা থাকলে umount হয় না: পড়া -EIO/-ENODEV, আর বন্ধ হওয়া পর্যন্ত প্রতি দেখায় আবার চেষ্টা। সব শুধু পড়া। */
#define OD_POLL_MS 2000

static int od_write(struct block_device *dev, uint64_t lba, uint32_t count, const void *buf)
{
    (void)dev; (void)lba; (void)count; (void)buf;
    return -EROFS;
}
static int od_flush(struct block_device *dev) { (void)dev; return 0; }
static const struct block_ops od_ops = { msc_read, od_write, od_flush, NULL };

/* hc->lock ধরা। একটা ডেটাহীন কমান্ড; ০ = ঠিক, ১ = না (s = sense key, ASC, ASCQ), <০ = সাড়া নেই */
static int od_cmd(struct usb_dev *d, const uint8_t *cdb, uint8_t s[3])
{
    int r = msc_once(d, cdb, 6, 0, 0, d->buf_phys + VMM_PAGE_SIZE);
    s[0] = s[1] = s[2] = 0;
    if (r == 1) {
        const uint8_t sc[6] = { 0x03, 0, 0, 0, 18, 0 };
        uint8_t *sd = d->buf + 1024;
        if (d->uas) sd = d->uas_sense;
        else {
            memset(sd, 0, 18);
            if (bot_once(d, sc, 6, 1, 18, d->buf_phys + 1024) != 0) return -EIO;
        }
        s[0] = sd[2] & 0x0F; s[1] = sd[12]; s[2] = sd[13];
    } else if (r < 0 && r != -ENODEV) {
        msc_reset_recovery(d);
    }
    return r;
}

/* hc->lock ধরা, ডিস্ক তৈরি: মাপ জেনে /dev/cda */
static void od_register(struct usb_dev *d)
{
    uint8_t cdb[10], *r = msc_data(d);
    char model[sizeof(d->bdev.model)];
    uint32_t last, bs, session = 0;
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x25;                               /* READ CAPACITY(10) */
    if (bot(d, cdb, 10, 1, 8) < 0) last = bs = 0;
    else {
        last = ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) | ((uint32_t)r[2] << 8) | r[3];
        bs = ((uint32_t)r[4] << 24) | ((uint32_t)r[5] << 16) | ((uint32_t)r[6] << 8) | r[7];
    }
    if (last == 0 || last == 0xFFFFFFFFu || (bs != 0 && (bs < 2048 || bs > 2352))) {
        d->od_blank = 1;                         /* ডিস্ক না বদলানো পর্যন্ত আর নয় */
        kprintf("[usb] %s: the disc is empty or cannot be read\n", d->bdev.model);
        return;
    }
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x43; cdb[2] = 1; cdb[8] = 12;      /* READ TOC, format 1: শেষ session-এর প্রথম track */
    memset(r, 0, 12);
    if (bot(d, cdb, 10, 1, 12) == 0 && r[3] > r[2] && (r[5] & 4))
        session = ((uint32_t)r[8] << 24) | ((uint32_t)r[9] << 16) | ((uint32_t)r[10] << 8) | r[11];
    if (session >= last) session = 0;
    memcpy(model, d->bdev.model, sizeof(model));
    memset(&d->bdev, 0, sizeof(d->bdev));
    memcpy(d->bdev.model, model, sizeof(model));
    d->bdev.sector_size = 2048;
    d->bdev.sector_count = (uint64_t)last + 1;
    d->bdev.ops = &od_ops;
    d->bdev.driver_data = d;
    d->bdev.removable = 1;
    d->bdev.read_only = 1;
    d->bdev.optical = 1;
    d->bdev.session_lba = session;
    d->mountpoint[0] = '\0';
    d->mount_tried = 0;
    if (block_register(&d->bdev, "cd") < 0) { d->od_blank = 1; return; }
    d->registered = 1;
    kprintf("[usb] /dev/%s: disc in %s, %llu MiB\n", d->bdev.name, d->bdev.model,
            (unsigned long long)(d->bdev.sector_count / 512));
}

/* lock ছাড়া (usbd): বের করা ডিস্কের mount আর নাম সরানো; ফাইল খোলা থাকলে পরের বার */
static void od_drop(struct usb_dev *d)
{
    size_t k;
    int mounted = 0;
    devfs_unregister(d->bdev.name);
    for (k = 0; d->mountpoint[0] && k < vfs_mount_count(); k++) {
        const struct mount *m = vfs_mount_at(k);
        if (m && m->active && !strcmp(m->path, d->mountpoint) && !strcmp(m->source, d->bdev.name)) mounted = 1;
    }
    if (mounted && vfs_umount(d->mountpoint) < 0) {
        if (d->od_gone == 1) kprintf("[usb] /dev/%s: the disc was taken out while files on %s were open\n", d->bdev.name, d->mountpoint);
        d->od_gone = 2;                          /* একবারই বলা */
        return;
    }
    if (block_release(&d->bdev) != 0) return;
    kprintf("[usb] /dev/%s: disc removed\n", d->bdev.name);
    d->mountpoint[0] = '\0';
    d->registered = 0;
    d->od_gone = 0;
}

static void od_poll(struct usb_dev *d)
{
    static const uint8_t tur[6];
    struct xhci *hc = d->hc;
    uint64_t now = timer_uptime_ms();
    uint8_t s[3];
    int r, i;
    if (!d->od_gone && now - d->od_ms < OD_POLL_MS) return;
    if (d->od_gone) {
        if (d->od_gone == 2 && now - d->od_ms < OD_POLL_MS) return;
        d->od_ms = now;
        od_drop(d);
        if (d->od_gone) return;
    }
    if (!kmutex_trylock(&hc->lock)) return;      /* ডিস্ক পড়া চলছে: তাহলে আছেই */
    d->od_ms = now;
    if (d->gone) { kmutex_unlock(&hc->lock); return; }
    msc_busy_hc = hc;                            /* অপেক্ষাতেও মাউস/কিবোর্ড (scsi_rw-র মতো) */
    r = od_cmd(d, tur, s);
    for (i = 0; i < 4 && r == 1 && s[0] == 6; i++) {   /* UNIT ATTENTION: প্রতিটা একবার করে আসে (কয়েকটা জমে থাকতে পারে), তারপর আসল অবস্থা */
        if (s[1] == 0x28 || s[1] == 0x3A) {
            d->od_blank = 0;
            if (d->registered) d->od_gone = 1;
        }
        r = od_cmd(d, tur, s);
    }
    if (r == 1 && s[0] == 2 && s[1] == 0x3A) {   /* ডিস্ক নেই */
        d->od_blank = 0;
        if (d->registered) d->od_gone = 1;
    } else if (r == 1 && s[0] == 2 && s[1] == 0x04) {
        d->od_ms = now - OD_POLL_MS + 500;
    } else if (r == 0 && !d->registered && !d->od_blank) {
        od_register(d);
    }
    if (d->od_gone) d->bdev.offline = 1;
    msc_busy_hc = NULL;
    kmutex_unlock_yield(&hc->lock);
}

/* rozos_diskctl EJECT (আগেই umount করা): দরজা খোলা। বাকিটা usbd পরের দেখায় করে */
int usb_optical_eject(struct block_device *dev)
{
    static const uint8_t allow[6] = { 0x1E, 0, 0, 0, 0, 0 }, eject[6] = { 0x1B, 0, 0, 0, 2, 0 };
    struct usb_dev *d;
    uint8_t s[3];
    int r, i;
    if (!dev || !dev->optical || !dev->driver_data) return -EINVAL;
    d = (struct usb_dev *)dev->driver_data;
    kmutex_lock(&d->hc->lock);
    if (d->gone) { kmutex_unlock(&d->hc->lock); return -ENODEV; }
    msc_busy_hc = d->hc;
    od_cmd(d, allow, s);                         /* না মানলেও চলে */
    r = od_cmd(d, eject, s);
    for (i = 0; i < 3 && r == 1 && s[0] == 6; i++) r = od_cmd(d, eject, s);
    if (r == 0) d->od_ms = 0;
    else d->mount_tried = 0;                     /* খোলেনি: আবার mount হোক */
    msc_busy_hc = NULL;
    kmutex_unlock_yield(&d->hc->lock);
    return r == 0 ? 0 : r == -ENODEV ? -ENODEV : -EIO;
}

static int msc_setup(struct usb_dev *d)
{
    uint8_t cdb[16], *r;
    int i, ok = 0, type = 0;
    uint32_t last, bs;
    d->buf_phys = dma(d->hc, MSC_PAGES + 1);
    if (!d->buf_phys) return -ENOMEM;
    d->buf = (uint8_t *)pmm_phys_to_virt(d->buf_phys);
    r = msc_data(d);
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x12; cdb[4] = 36;                  /* INQUIRY */
    if (bot(d, cdb, 6, 1, 36) == 0) {
        char v[9], p[17];
        int k;
        type = r[0] & 0x1F;                      /* ধাপ ৪১ল */
        memcpy(v, r + 8, 8); v[8] = '\0';
        memcpy(p, r + 16, 16); p[16] = '\0';
        for (k = 7; k >= 0 && v[k] == ' '; k--) v[k] = '\0';
        for (k = 15; k >= 0 && p[k] == ' '; k--) p[k] = '\0';
        ksnprintf(d->bdev.model, sizeof(d->bdev.model), "%s %s", v, p);
    }
    if (type == 5) {                             /* ধাপ ৪১ল: CD/DVD — ডিস্ক না থাকলেও ড্রাইভ আছে; বাকিটা od_poll */
        if (!d->bdev.model[0]) strcpy(d->bdev.model, "CD/DVD drive");
        d->optical = 1;
        kprintf("[usb] CD/DVD drive: %s\n", d->bdev.model);
        return 0;
    }
    for (i = 0; i < 20 && !ok; i++) {            /* TEST UNIT READY — কার্ড/ড্রাইভ জেগে উঠতে সময় নেয় */
        if (d->gone) return -ENODEV;             /* ধাপ ৩৮ঠ: চেনানোর মাঝে খুলে ফেলা */
        memset(cdb, 0, sizeof(cdb));
        if (bot(d, cdb, 6, 0, 0) == 0) { ok = 1; break; }
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x03; cdb[4] = 18;              /* REQUEST SENSE */
        bot(d, cdb, 6, 1, 18);
        hid_sleep(d->hc, 100);                   /* ৩৮ঠ: অপেক্ষাতেও মাউস/কিবোর্ড */
    }
    if (d->gone) return -ENODEV;
    memset(cdb, 0, sizeof(cdb));
    cdb[0] = 0x25;                               /* READ CAPACITY(10) */
    if (bot(d, cdb, 10, 1, 8) < 0) return -EIO;
    last = ((uint32_t)r[0] << 24) | ((uint32_t)r[1] << 16) | ((uint32_t)r[2] << 8) | r[3];
    bs = ((uint32_t)r[4] << 24) | ((uint32_t)r[5] << 16) | ((uint32_t)r[6] << 8) | r[7];
    if (bs != 512 && bs != 1024 && bs != 2048 && bs != 4096) return -EIO;
    if (last == 0 || last == 0xFFFFFFFFu) return -EIO;   /* খালি কার্ড রিডার / ২ TiB-এর বেশি */
    d->bdev.sector_size = bs;
    d->bdev.sector_count = (uint64_t)last + 1;
    d->bdev.ops = &msc_ops;
    d->bdev.driver_data = d;
    d->bdev.removable = 1;
    if (!d->bdev.model[0]) strcpy(d->bdev.model, "USB drive");
    if (block_register(&d->bdev, "sd") < 0) return -ENOMEM;
    d->registered = 1;
    kprintf("[usb] /dev/%s: %s, %llu MiB\n", d->bdev.name, d->bdev.model,
            (unsigned long long)(d->bdev.sector_count * bs / (1024 * 1024)));
    if (!booting) d->need_scan = 1;              /* partition পরে, usbd lock ছাড়ার পর */
    return 0;
}

/* প্রথম ext2/FAT (partition, না থাকলে পুরো ডিস্ক) → /mnt/usb (ব্যস্ত হলে /mnt/usb2 ...) */
static void msc_automount(struct usb_dev *d)
{
    size_t i;
    int n;
    d->mount_tried = 1;
    for (i = 0; i < block_device_count(); i++) {
        struct block_device *b = block_device_at(i);
        const char *fs;
        if (b != &d->bdev && b->parent != &d->bdev) continue;
        if (b == &d->bdev && d->bdev.partitions) continue;
        /* ধাপ ২৪খ: স্থায়ী জায়গা (আগেই / হিসেবে mount) বা অন্য কোথাও mount করা ডিভাইস নয় —
         * একই ext2 দুবার mount করলে নষ্ট হবে */
        if (!strcmp(b->part_label, "rozOS persist")) continue;
        {
            size_t k;
            int busy = 0;
            for (k = 0; k < vfs_mount_count(); k++) {
                const struct mount *m = vfs_mount_at(k);
                if (m && m->active && !strcmp(m->source, b->name)) busy = 1;
            }
            if (busy) continue;
        }
        fs = fs_driver_for(b);                   /* ধাপ ২৪গ: ext2, FAT, exFAT, NTFS (শুধু পড়া) */
        if (!fs && b->optical && !b->offline) kprintf("[usb] /dev/%s: no files that rozOS can read on this disc (%s)\n", b->name,
                                                      !strcmp(fs_probe_name(b), "udf") ? "UDF - not supported yet" : "music, or another format");
        if (!fs) continue;
        for (n = 1; n < 10; n++) {
            char mp[24];
            const char *stem = b->optical ? "/mnt/cd" : "/mnt/usb";      /* ধাপ ৪১ল */
            if (n == 1) strcpy(mp, stem); else ksnprintf(mp, sizeof(mp), "%s%d", stem, n);
            vfs_mkdir_p(mp);
            if (vfs_mount(mp, fs, b->name) == 0) {
                strcpy(d->mountpoint, mp);
                if (b->optical) kprintf("[usb] /dev/%s (%s) mounted on %s\n", b->name, fs, mp);   /* ধাপ ৪১ল */
                else kprintf("[usb] /dev/%s (%s) mounted on %s - run `umount %s` before pulling it out\n",
                        b->name, fs, mp, mp);
                return;
            }
        }
        return;
    }
}

/* ================= HID (কিবোর্ড, মাউস) ================= */

/* HID usage → PS/2 set-1 scancode (0xE0xx = E0 আগে) */
static const uint16_t hid2ps2[0x65] = {
    0, 0, 0, 0, 0x1E, 0x30, 0x2E, 0x20, 0x12, 0x21, 0x22, 0x23, 0x17, 0x24, 0x25, 0x26,   /* 00-0F a-l */
    0x32, 0x31, 0x18, 0x19, 0x10, 0x13, 0x1F, 0x14, 0x16, 0x2F, 0x11, 0x2D, 0x15, 0x2C,   /* 10-1D m-z */
    0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0A, 0x0B,                           /* 1E-27 1-0 */
    0x1C, 0x01, 0x0E, 0x0F, 0x39, 0x0C, 0x0D, 0x1A, 0x1B, 0x2B, 0x2B, 0x27, 0x28, 0x29,   /* 28-35 */
    0x33, 0x34, 0x35, 0x3A,                                                               /* 36-39 */
    0x3B, 0x3C, 0x3D, 0x3E, 0x3F, 0x40, 0x41, 0x42, 0x43, 0x44, 0x57, 0x58,               /* 3A-45 F1-F12 */
    0xE037, 0x46, 0,                                                                      /* 46-48 (২৭ক: Print Screen) */
    0xE052, 0xE047, 0xE049, 0xE053, 0xE04F, 0xE051, 0xE04D, 0xE04B, 0xE050, 0xE048,       /* 49-52 */
    0x45, 0xE035, 0x37, 0x4A, 0x4E, 0xE01C, 0x4F, 0x50, 0x51, 0x4B, 0x4C, 0x4D, 0x47,     /* 53-5F */
    0x48, 0x49, 0x52, 0x53, 0x56                                                          /* 60-64 */
};
static const uint16_t mod2ps2[8] = { 0x1D, 0x2A, 0x38, 0xE05B, 0xE01D, 0x36, 0xE038, 0xE05C };

static void send_sc(uint16_t sc, int release)
{
    if (!sc) return;
    if (sc & 0xFF00) keyboard_inject_scancode(0xE0);
    keyboard_inject_scancode((uint8_t)((sc & 0x7F) | (release ? 0x80 : 0)));
}

static void kbd_report(struct usb_dev *d, const uint8_t *r)
{
    int i, j;
    uint8_t changed = (uint8_t)(r[0] ^ d->last[0]);
    for (i = 0; i < 8; i++)
        if (changed & (1 << i)) send_sc(mod2ps2[i], !(r[0] & (1 << i)));
    for (i = 2; i < 8; i++) {                    /* ছাড়া */
        int still = 0;
        if (d->last[i] < 4) continue;
        for (j = 2; j < 8; j++) if (r[j] == d->last[i]) still = 1;
        if (!still) {
            if (d->last[i] < 0x65) send_sc(hid2ps2[d->last[i]], 1);
            if (d->held == d->last[i]) d->held = 0;
        }
    }
    for (i = 2; i < 8; i++) {                    /* নতুন চাপা */
        int was = 0;
        if (r[i] < 4 || r[i] >= 0x65) continue;   /* 1 = rollover error */
        for (j = 2; j < 8; j++) if (d->last[j] == r[i]) was = 1;
        if (!was) {
            send_sc(hid2ps2[r[i]], 0);
            d->held = r[i];
            d->held_at = timer_uptime_ms();
            d->repeat_at = d->held_at + 500;
        }
    }
    memcpy(d->last, r, 8);
}

/* ধাপ ২৫গ: report-এর off বিট থেকে sz বিট (LSB আগে); sgn = চিহ্নসহ */
static int hid_bits(const uint8_t *r, int len, int off, int sz, int sgn)
{
    uint32_t v = 0;
    int i;
    if (sz <= 0 || sz > 32 || off < 0 || (off + sz + 7) / 8 > len) return 0;
    for (i = 0; i < sz; i++)
        if (r[(off + i) >> 3] & (1u << ((off + i) & 7))) v |= 1u << i;
    if (sgn && sz < 32 && (v & (1u << (sz - 1)))) v |= ~0u << sz;
    return (int)v;
}

/* ধাপ ২৫গ: মাউসের report descriptor পড়ে X/Y/চাকা/বোতামের জায়গা খোঁজা। প্রথম যে report-এ
 * X আর Y আছে সেটাই (report ID সহ); না বুঝলে mlayout = 0 (boot protocol, আগের মতো) */
static void mouse_setup_layout(struct usb_dev *d)
{
    uint8_t *r;
    int n = d->hid_rlen, i = 0, nus = 0, k;
    uint32_t page = 0, rsize = 0, rcount = 0, rid = 0, umin = 0, umax = 0, usages[16];
    int have_min = 0, have_max = 0, chosen = -1, bx = -1, bn = 0, x = -1, xs = 0, y = -1, ys = 0, w = -1, ws = 0, h = -1, hs = 0;
    static int16_t off[256];
    if (n <= 0 || n > 1024) return;
    r = (uint8_t *)kmalloc((size_t)n);
    if (!r) return;
    if (control(d, 0x81, 6, 0x2200, d->iface, (uint16_t)n, r) < 0) { kfree(r); return; }
    memset(off, 0, sizeof(off));
    while (i < n) {
        uint8_t b = r[i];
        int sz = b & 3, type = (b >> 2) & 3, tag = b >> 4;
        uint32_t v = 0;
        int32_t sv;
        if (b == 0xFE) { if (i + 1 >= n) break; i += 3 + r[i + 1]; continue; }   /* long item */
        if (sz == 3) sz = 4;
        if (i + 1 + sz > n) break;
        for (k = 0; k < sz; k++) v |= (uint32_t)r[i + 1 + k] << (8 * k);
        sv = sz == 1 ? (int8_t)v : sz == 2 ? (int16_t)v : (int32_t)v;
        (void)sv;
        i += 1 + sz;
        if (type == 1) {                              /* global */
            if (tag == 0) page = v;
            else if (tag == 7) rsize = v;
            else if (tag == 8) rid = v & 255;
            else if (tag == 9) rcount = v;
        } else if (type == 2) {                       /* local */
            uint32_t u = sz == 4 ? v : (page << 16) | v;
            if (tag == 0 && nus < 16) usages[nus++] = u;
            else if (tag == 1) { umin = u; have_min = 1; }
            else if (tag == 2) { umax = u; have_max = 1; }
        } else if (type == 0) {                       /* main */
            if (tag == 8 && rsize <= 32 && rcount <= 64) {   /* Input */
                if (!(v & 1) && (v & 2)) {            /* ডেটা, variable */
                    for (k = 0; k < (int)rcount; k++) {
                        uint32_t u = nus ? usages[k < nus ? k : nus - 1]
                                         : (have_min ? umin + (uint32_t)k : 0);
                        int o = off[rid] + k * (int)rsize;
                        if (have_max && !nus && u > umax) u = 0;
                        if (chosen >= 0 && (int)rid != chosen) continue;
                        if (u == 0x10030 && x < 0) { x = o; xs = (int)rsize; chosen = (int)rid; }
                        else if (u == 0x10031 && y < 0) { y = o; ys = (int)rsize; }
                        else if (u == 0x10038 && w < 0) { w = o; ws = (int)rsize; }
                        else if (u == 0xC0238 && h < 0) { h = o; hs = (int)rsize; }   /* ধাপ ৪০থ: AC Pan */
                        else if ((u >> 16) == 9 && (u & 0xFFFF) >= 1 && (u & 0xFFFF) <= 3) {
                            if (bx < 0) bx = o - (int)((u & 0xFFFF) - 1) * (int)rsize;
                            if ((int)(u & 0xFFFF) > bn) bn = (int)(u & 0xFFFF);
                        }
                    }
                }
                off[rid] = (int16_t)(off[rid] + (int)(rsize * rcount));
            }
            nus = 0;
            have_min = have_max = 0;
        }
    }
    kfree(r);
    if (x < 0 || y < 0 || xs < 2 || ys < 2) return;   /* বোঝা গেল না — boot protocol */
    d->mrid = chosen;
    d->mx_off = x; d->mx_sz = xs;
    d->my_off = y; d->my_sz = ys;
    d->mw_off = w; d->mw_sz = w >= 0 ? ws : 0;
    d->mh_off = h; d->mh_sz = h >= 0 ? hs : 0;
    d->mbtn_off = bx < 0 ? 0 : bx;
    d->mbtn_n = bx < 0 ? 0 : bn;
    d->mlayout = 1;
}

static void hid_service(struct usb_dev *d)
{
    struct usb_ep *ep = &d->ep[d->iin];
    uint8_t *rep = d->ctl + 2048;
    uint64_t now = timer_uptime_ms();
    /* ধাপ ৩১গ: অনেকক্ষণ সেবা হয়নি (controller-এ পেনড্রাইভ/USB ডিস্কে লেখা চলছিল — যেমন Ctrl+S)?
     * তাহলে কী-ছাড়ার রিপোর্ট হয়তো জমে আছে — আগে সেটা পড়তে সময় দেওয়া, নইলে ছেড়ে দেওয়া কী
     * (Ctrl আগে ছাড়লে শুধু 's') "ধরে রাখা" ভেবে আবার আসত */
    if (d->kind == 2 && d->svc_ms && now - d->svc_ms > 60 && d->held && d->repeat_at < now + 150) d->repeat_at = now + 150;
    d->svc_ms = now;
    if (d->kind == 2 && d->held && now >= d->repeat_at) {   /* কী ধরে রাখলে পুনরাবৃত্তি */
        send_sc(hid2ps2[d->held], 0);
        d->repeat_at = now + 33;
    }
    if (!d->queued) return;
    if (!ep->done) return;
    d->queued = 0;
    if (ep->cc == CC_SUCCESS || ep->cc == CC_SHORT) {
        if (d->kind == 2) kbd_report(d, rep);
        else if (d->kind == 8) joy_hid_report(d->joy_slot, rep, d->rep_len - (int)ep->residual);   /* ধাপ ৪০খ */
        else if (d->mlayout) {                       /* ধাপ ২৫গ: report protocol */
            const uint8_t *r = rep;
            int len = d->rep_len - (int)ep->residual, b, btn = 0;
            if (d->mrid) {
                if (len < 1 || rep[0] != d->mrid) goto next;   /* অন্য report (যেমন media কী) */
                r++;
                len--;
            }
            for (b = 0; b < d->mbtn_n && b < 3; b++)
                if (hid_bits(r, len, d->mbtn_off + b, 1, 0)) btn |= 1 << b;
            mouse_inject(hid_bits(r, len, d->mx_off, d->mx_sz, 1), hid_bits(r, len, d->my_off, d->my_sz, 1), (uint8_t)btn,
                         d->mw_sz ? -hid_bits(r, len, d->mw_off, d->mw_sz, 1) : 0,
                         d->mh_sz ? hid_bits(r, len, d->mh_off, d->mh_sz, 1) : 0);
        } else {
            int8_t dx = (int8_t)rep[1], dy = (int8_t)rep[2], wh = ep->mps > 3 ? (int8_t)rep[3] : 0;
            mouse_inject(dx, dy, rep[0] & 7, -wh, 0);
        }
    } else if (ep->cc == CC_STALL) {
        clear_halt(d, d->iin, (uint8_t)(0x80 | (d->iin / 2)));
    }
next:
    memset(rep, 0, 64);
    transfer(d, d->iin, d->ctl_phys + 2048, (uint32_t)(d->rep_len > 0 ? d->rep_len : (ep->mps > 8 ? 8 : ep->mps)), 0);
    d->queued = 1;
}

/* ================= ধাপ ৩৫ক: Bluetooth — HCI over USB =================
 * কার্নেল শুধু পরিবহন: /dev/hci0-এ H4 ধাঁচের packet (প্রথম বাইট ধরন)।
 *   লেখা: 0x01 + HCI কমান্ড → EP0 class request (bmRequestType 0x20) | 0x02 + ACL → bulk OUT
 *   পড়া: প্রতি read-এ একটা packet — 0x04 + ঘটনা (interrupt IN) | 0x02 + ACL (bulk IN)
 * ঘটনা আর ACL টুকরো হয়ে আসতে পারে (mps ১৬/৬৪) — হেডারের মাপ দেখে জোড়া লাগানো (Linux btusb-এর মতো)।
 * HCI, L2CAP, pairing ইত্যাদি সব ইউজার-স্পেসে (bt, পরে rozbtd)। একটাই ডঙ্গল (/dev/hci0)। */
#define BT_RING 65536
static const char *speed_name(int s);
static struct usb_dev *bt_dev;
static uint8_t bt_ring[BT_RING];
static uint32_t bt_rh, bt_rt;                    /* head (লেখা), tail (পড়া) — বাইট, ২ বাইট মাপ + packet */
static spinlock_t bt_lock = SPINLOCK_INIT;
static volatile uint64_t bt_wq;
static uint64_t bt_st_ev, bt_st_ain, bt_st_aout, bt_st_cmd, bt_st_drop, bt_st_err;

static uint32_t bt_used(void) { return (bt_rh - bt_rt) & (BT_RING - 1); }

static void bt_push(uint8_t type, const uint8_t *p, uint32_t n)
{
    uint64_t fl = spin_lock_irqsave(&bt_lock);
    uint32_t need = n + 3, i;
    if (BT_RING - 1 - bt_used() < need) { bt_st_drop++; spin_unlock_irqrestore(&bt_lock, fl); return; }
    bt_ring[bt_rh] = (uint8_t)((n + 1) & 0xFF); bt_rh = (bt_rh + 1) & (BT_RING - 1);
    bt_ring[bt_rh] = (uint8_t)((n + 1) >> 8); bt_rh = (bt_rh + 1) & (BT_RING - 1);
    bt_ring[bt_rh] = type; bt_rh = (bt_rh + 1) & (BT_RING - 1);
    for (i = 0; i < n; i++) { bt_ring[bt_rh] = p[i]; bt_rh = (bt_rh + 1) & (BT_RING - 1); }
    spin_unlock_irqrestore(&bt_lock, fl);
    sched_wq_wake(&bt_wq);
}

static void bt_queue(struct usb_dev *d, int ev)
{
    if (ev) {
        int n = d->ep[d->bt_ev].mps > 0 && d->ep[d->bt_ev].mps <= 1024 ? d->ep[d->bt_ev].mps : 64;
        transfer(d, d->bt_ev, d->bt_buf_phys, (uint32_t)n, 0);   /* একটা packet (btusb-এর মতো) — দেরি নেই */
        d->bt_ev_q = 1;
    } else {
        transfer(d, d->bt_in, d->bt_buf_phys + 1024, 1024, 0);
        d->bt_in_q = 1;
    }
}

static void bt_take(struct usb_dev *d, int ev, const uint8_t *p, uint32_t n)
{
    if (ev) {
        uint32_t i;
        for (i = 0; i < n; i++) {
            if (d->bt_en < (int)sizeof(d->bt_eacc)) d->bt_eacc[d->bt_en++] = p[i];
            if (d->bt_en >= 2 && d->bt_en == 2 + d->bt_eacc[1]) {   /* ঘটনা: code, len, ডেটা */
                bt_push(0x04, d->bt_eacc, (uint32_t)d->bt_en);
                bt_st_ev++;
                d->bt_en = 0;
            }
        }
        if (d->bt_en >= (int)sizeof(d->bt_eacc)) d->bt_en = 0;
    } else {
        uint32_t i;
        for (i = 0; i < n; i++) {
            int want;
            if (d->bt_an < (int)sizeof(d->bt_aacc)) d->bt_aacc[d->bt_an++] = p[i];
            if (d->bt_an < 4) continue;
            want = 4 + (d->bt_aacc[2] | (d->bt_aacc[3] << 8));      /* ACL: handle(২), মাপ(২), ডেটা */
            if (want > (int)sizeof(d->bt_aacc)) { d->bt_an = 0; bt_st_err++; continue; }
            if (d->bt_an == want) {
                bt_push(0x02, d->bt_aacc, (uint32_t)want);
                bt_st_ain++;
                d->bt_an = 0;
            }
        }
    }
}

static void bt_service(struct usb_dev *d)
{
    int k;
    if (d != bt_dev || !d->bt_buf) return;
    for (k = 0; k < 2; k++) {
        int ev = k == 0, dci = ev ? d->bt_ev : d->bt_in, q = ev ? d->bt_ev_q : d->bt_in_q;
        struct usb_ep *ep = &d->ep[dci];
        if (!dci) continue;
        if (!q) { bt_queue(d, ev); continue; }
        if (!ep->done) continue;
        if (ev) d->bt_ev_q = 0; else d->bt_in_q = 0;
        if (ep->cc == CC_SUCCESS || ep->cc == CC_SHORT) {
            uint32_t asked = ev ? (uint32_t)(ep->mps > 0 && ep->mps <= 1024 ? ep->mps : 64) : 1024;
            uint32_t got = ep->residual <= asked ? asked - ep->residual : 0;
            bt_take(d, ev, d->bt_buf + (ev ? 0 : 1024), got);
        } else if (ep->cc == CC_STALL) {
            bt_st_err++;
            clear_halt(d, dci, ev ? d->bt_ev_addr : d->bt_in_addr);
        } else bt_st_err++;
        bt_queue(d, ev);
    }
}

static int64_t bt_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx; (void)off;
    for (;;) {
        uint64_t seen = bt_wq, fl = spin_lock_irqsave(&bt_lock);
        if (bt_used() >= 2) {
            uint32_t n = bt_ring[bt_rt] | ((uint32_t)bt_ring[(bt_rt + 1) & (BT_RING - 1)] << 8), i;
            uint8_t *o = (uint8_t *)buf;
            if (n > len) { spin_unlock_irqrestore(&bt_lock, fl); return -EINVAL; }   /* ৪ KiB-এর বাফার দাও */
            bt_rt = (bt_rt + 2) & (BT_RING - 1);
            for (i = 0; i < n; i++) { o[i] = bt_ring[bt_rt]; bt_rt = (bt_rt + 1) & (BT_RING - 1); }
            spin_unlock_irqrestore(&bt_lock, fl);
            return (int64_t)n;
        }
        spin_unlock_irqrestore(&bt_lock, fl);
        if (!bt_dev) return -ENODEV;
        if (sched_should_abort()) return -EINTR;
        sched_wq_wait(&bt_wq, seen, 250);
    }
}

static int64_t bt_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    struct usb_dev *d = bt_dev;
    int r = 0;
    (void)ctx; (void)off;
    if (!d) return -ENODEV;
    if (len < 4) return -EINVAL;
    kmutex_lock(&d->hc->lock);
    if (d != bt_dev || d->gone) r = -ENODEV;
    else if (p[0] == 0x01) {                        /* কমান্ড: opcode(২) plen(১) param */
        if (len != 4u + p[3]) r = -EINVAL;
        else { r = control(d, 0x20, 0, 0, d->iface, (uint16_t)(len - 1), (void *)(p + 1)); bt_st_cmd++; }
    } else if (p[0] == 0x02) {                      /* ACL */
        if (len - 1 > 4096 || len != 5u + (p[3] | (p[4] << 8)) || !d->bt_out) r = -EINVAL;
        else {
            int cc;
            memcpy(d->bt_buf + 4096, p + 1, len - 1);
            cc = transfer(d, d->bt_out, d->bt_buf_phys + 4096, (uint32_t)(len - 1), 3000);
            if (cc == CC_STALL) { clear_halt(d, d->bt_out, d->bt_out_addr); r = -EIO; }
            else if (cc != CC_SUCCESS && cc != CC_SHORT) r = cc < 0 ? cc : -EIO;
            bt_st_aout++;
        }
    } else r = -EINVAL;
    kmutex_unlock(&d->hc->lock);
    return r < 0 ? r : (int64_t)len;
}

static int bt_poll(void *ctx, int events)
{
    int r = VFS_POLLOUT;
    (void)ctx; (void)events;
    if (bt_used() >= 2 || !bt_dev) r |= VFS_POLLIN;
    return r;
}

static void bt_attach(struct usb_dev *d, const char *pl)
{
    if (bt_dev) {
        kprintf("[usb] port %s: Bluetooth %04x:%04x \"%s\" - only one adapter is used (hci0 is taken)\n", pl, d->vid, d->pid, d->product);
        return;
    }
    if (!d->bt_ev || !d->bt_in || !d->bt_out) {
        kprintf("[usb] port %s: Bluetooth %04x:%04x has missing endpoints\n", pl, d->vid, d->pid);
        return;
    }
    d->bt_buf_phys = dma(d->hc, 3);
    if (!d->bt_buf_phys) return;
    d->bt_buf = (uint8_t *)pmm_phys_to_virt(d->bt_buf_phys);
    d->bt_en = d->bt_an = 0;
    bt_rh = bt_rt = 0;
    bt_dev = d;
    bt_queue(d, 1);
    bt_queue(d, 0);
    devfs_register("hci0", bt_read, bt_write, NULL);
    devfs_set_poll("hci0", bt_poll);
    bta_init_dev();                                  /* ধাপ ৩৫গ: /dev/btaudio */
    kprintf("[usb] port %s: Bluetooth adapter %04x:%04x \"%s\" (%s) - /dev/hci0%s\n", pl, d->vid, d->pid,
            d->product[0] ? d->product : "?", speed_name(d->speed),
            d->vid == 0x0A12 && d->pid == 0x0001 ? " (CSR - maybe a clone)" : "");
}

static void bt_detach(struct usb_dev *d)
{
    if (d != bt_dev) return;
    bt_dev = NULL;
    devfs_unregister("hci0");
    sched_wq_wake(&bt_wq);
    kprintf("[usb] Bluetooth adapter \"%s\" removed\n", d->product[0] ? d->product : "?");
}

static void bt_stat_dump(void)
{
    if (!bt_dev && !bt_st_ev) return;
    kprintf("bluetooth: %s, events %lu, ACL in %lu, ACL out %lu, commands %lu, dropped %lu, errors %lu\n",
            bt_dev ? "hci0" : "removed", (unsigned long)bt_st_ev, (unsigned long)bt_st_ain, (unsigned long)bt_st_aout,
            (unsigned long)bt_st_cmd, (unsigned long)bt_st_drop, (unsigned long)bt_st_err);
    bta_stat_dump();                                 /* ধাপ ৩৫গ */
    wl_stat_dump();                                  /* ধাপ ৩৬ক */
}

/* ================= ধাপ ৩৬ক: USB WiFi (Realtek RTL8188EU) — কাঁচা পথ /dev/rtw0 =================
 * চিপের সব বুদ্ধি userland-এ (rozwifid, FreeBSD rtwn থেকে নেওয়া); কার্নেল শুধু রাস্তা:
 *   pread(fd, buf, n, REG)          রেজিস্টার পড়া  (vendor request 0x05, n ≤ 254, REG < 0x10000)
 *   pwrite(fd, buf, n, REG)         রেজিস্টার লেখা
 *   pread(fd, buf, 32768, 0x10000)  bulk IN-এর একটা টুকরো (RX descriptor + frame, কয়েকটা জোড়া থাকতে পারে);
 *                                   কিছু না থাকলে অপেক্ষা (poll-এ POLLIN), ডোঙ্গল খুলে নিলে -ENODEV
 *   pwrite(fd, buf, n, 0x10000+E)   bulk OUT endpoint E-তে (TX descriptor + frame), n ≤ 16 KiB
 *   pread(fd, buf, 8, 0x20000)      uint16 vid, pid, bulk OUT-এর সংখ্যা, USB গতি
 * একটাই ডোঙ্গল। ring 256 KiB (প্রতি টুকরো: ৪ বাইট দৈর্ঘ্য + ডেটা); কেউ না পড়লে পুরোনো বাদ। */
#define WL_RING   262144u
#define WL_RXBUF  16384u
static struct usb_dev *volatile wl_dev;
static uint8_t wl_ring[WL_RING];
static volatile uint32_t wl_rh, wl_rt;
static spinlock_t wl_lock = SPINLOCK_INIT;
static volatile uint64_t wl_wq;
static uint64_t wl_st_rx, wl_st_rxb, wl_st_tx, wl_st_txb, wl_st_reg, wl_st_drop, wl_st_err;

static uint32_t wl_used(void) { return (wl_rh - wl_rt) % WL_RING; }

static void wl_push(const uint8_t *p, uint32_t n)
{
    uint64_t fl = spin_lock_irqsave(&wl_lock);
    uint32_t i;
    while (WL_RING - 1 - wl_used() < n + 4) {              /* জায়গা নেই — পুরোনো টুকরো বাদ */
        uint32_t m = 0;
        for (i = 0; i < 4; i++) m |= (uint32_t)wl_ring[(wl_rt + i) % WL_RING] << (i * 8);
        wl_rt = (wl_rt + 4 + m) % WL_RING;
        wl_st_drop++;
    }
    for (i = 0; i < 4; i++) { wl_ring[wl_rh] = (uint8_t)(n >> (i * 8)); wl_rh = (wl_rh + 1) % WL_RING; }
    for (i = 0; i < n; i++) { wl_ring[wl_rh] = p[i]; wl_rh = (wl_rh + 1) % WL_RING; }
    spin_unlock_irqrestore(&wl_lock, fl);
    sched_wq_wake(&wl_wq);
}

static void wl_service(struct usb_dev *d)
{
    struct usb_ep *ep;
    if (d != wl_dev || !d->wl_buf || !d->wl_in) return;
    ep = &d->ep[d->wl_in];
    if (!d->wl_q) {
        transfer(d, d->wl_in, d->wl_buf_phys, WL_RXBUF, 0);
        d->wl_q = 1;
        return;
    }
    if (!ep->done) return;
    d->wl_q = 0;
    if (ep->cc == CC_SUCCESS || ep->cc == CC_SHORT) {
        uint32_t got = ep->residual <= WL_RXBUF ? WL_RXBUF - ep->residual : 0;
        if (got) { wl_push(d->wl_buf, got); wl_st_rx++; wl_st_rxb += got; }
    } else if (ep->cc == CC_STALL) {
        wl_st_err++;
        clear_halt(d, d->wl_in, d->wl_in_addr);
    } else wl_st_err++;
    transfer(d, d->wl_in, d->wl_buf_phys, WL_RXBUF, 0);
    d->wl_q = 1;
}

static int64_t wl_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    struct usb_dev *d = wl_dev;
    (void)ctx;
    if (!d) return -ENODEV;
    if (off == 0x20000) {                                    /* তথ্য: vid, pid, bulk OUT সংখ্যা, USB গতি */
        uint16_t inf[4];
        inf[0] = d->vid; inf[1] = d->pid; inf[2] = (uint16_t)d->wl_nout; inf[3] = (uint16_t)d->speed;
        if (len < sizeof inf) return -EINVAL;
        memcpy(buf, inf, sizeof inf);
        return (int64_t)sizeof inf;
    }
    if (off < 0x10000) {                                     /* রেজিস্টার */
        int r;
        if (len == 0 || len > 254) return -EINVAL;
        kmutex_lock(&d->hc->lock);
        r = d != wl_dev || d->gone ? -ENODEV : control(d, 0xC0, 0x05, (uint16_t)off, 0, (uint16_t)len, buf);
        kmutex_unlock(&d->hc->lock);
        wl_st_reg++;
        return r < 0 ? r : (int64_t)len;
    }
    for (;;) {                                               /* RX টুকরো */
        uint64_t seen = wl_wq, fl = spin_lock_irqsave(&wl_lock);
        if (wl_used() >= 4) {
            uint32_t n = 0, i;
            uint8_t *o = (uint8_t *)buf;
            for (i = 0; i < 4; i++) n |= (uint32_t)wl_ring[(wl_rt + i) % WL_RING] << (i * 8);
            if (n > len) { spin_unlock_irqrestore(&wl_lock, fl); return -EINVAL; }
            wl_rt = (wl_rt + 4) % WL_RING;
            for (i = 0; i < n; i++) { o[i] = wl_ring[wl_rt]; wl_rt = (wl_rt + 1) % WL_RING; }
            spin_unlock_irqrestore(&wl_lock, fl);
            return (int64_t)n;
        }
        spin_unlock_irqrestore(&wl_lock, fl);
        if (!wl_dev) return -ENODEV;
        if (sched_should_abort()) return -EINTR;
        sched_wq_wait(&wl_wq, seen, 250);
    }
}

static int64_t wl_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    struct usb_dev *d = wl_dev;
    int r = 0;
    (void)ctx;
    if (!d) return -ENODEV;
    kmutex_lock(&d->hc->lock);
    if (d != wl_dev || d->gone) r = -ENODEV;
    else if (off < 0x10000) {
        if (len == 0 || len > 254) r = -EINVAL;
        else { r = control(d, 0x40, 0x05, (uint16_t)off, 0, (uint16_t)len, (void *)buf); wl_st_reg++; }
    } else {
        unsigned e = (unsigned)(off - 0x10000);
        if (e >= (unsigned)d->wl_nout || len == 0 || len > 16384) r = -EINVAL;
        else {
            int cc;
            memcpy(d->wl_buf + WL_RXBUF, buf, len);
            cc = transfer(d, d->wl_out[e], d->wl_buf_phys + WL_RXBUF, (uint32_t)len, 2000);
            if (cc == CC_STALL) { clear_halt(d, d->wl_out[e], d->wl_out_addr[e]); r = -EIO; wl_st_err++; }
            else if (cc != CC_SUCCESS && cc != CC_SHORT) { r = cc < 0 ? cc : -EIO; wl_st_err++; }
            else { wl_st_tx++; wl_st_txb += len; }
        }
    }
    kmutex_unlock(&d->hc->lock);
    return r < 0 ? r : (int64_t)len;
}

static int wl_poll(void *ctx, int events)
{
    int r = VFS_POLLOUT;
    (void)ctx; (void)events;
    if (wl_used() >= 4 || !wl_dev) r |= VFS_POLLIN;
    return r;
}

static void wl_attach(struct usb_dev *d, const char *pl)
{
    if (wl_dev) {
        kprintf("[usb] port %s: WiFi %04x:%04x - only one WiFi dongle is used (rtw0 is taken)\n", pl, d->vid, d->pid);
        return;
    }
    if (!d->wl_in || !d->wl_nout) {
        kprintf("[usb] port %s: WiFi %04x:%04x has missing endpoints\n", pl, d->vid, d->pid);
        return;
    }
    d->wl_buf_phys = dma(d->hc, (WL_RXBUF + 16384) / 4096);
    if (!d->wl_buf_phys) return;
    d->wl_buf = (uint8_t *)pmm_phys_to_virt(d->wl_buf_phys);
    d->wl_q = 0;
    wl_rh = wl_rt = 0;
    wl_dev = d;
    devfs_register("rtw0", wl_read, wl_write, NULL);
    devfs_set_poll("rtw0", wl_poll);
    kprintf("[usb] port %s: WiFi %04x:%04x \"%s\" (Realtek %s, %s, %d bulk out) - /dev/rtw0\n", pl, d->vid, d->pid,
            d->product[0] ? d->product : "?", d->vid == 0x0BDA && d->pid == 0xF179 ? "RTL8188FU" : "RTL8188EU", speed_name(d->speed), d->wl_nout);
}

static void wl_detach(struct usb_dev *d)
{
    if (d != wl_dev) return;
    wl_dev = NULL;
    devfs_unregister("rtw0");
    sched_wq_wake(&wl_wq);
    kprintf("[usb] WiFi dongle \"%s\" removed\n", d->product[0] ? d->product : "?");
}

static void wl_stat_dump(void)
{
    if (!wl_dev && !wl_st_reg) return;
    kprintf("wifi: %s, register calls %lu, rx %lu (%lu KiB), tx %lu (%lu KiB), dropped %lu, errors %lu\n",
            wl_dev ? "rtw0" : "removed", (unsigned long)wl_st_reg, (unsigned long)wl_st_rx, (unsigned long)(wl_st_rxb / 1024),
            (unsigned long)wl_st_tx, (unsigned long)(wl_st_txb / 1024), (unsigned long)wl_st_drop, (unsigned long)wl_st_err);
}

/* ================= ধাপ ৪১ভ: ফোন আর ক্যামেরা (MTP/PTP) — কাঁচা পথ /dev/mtp0 =================
 * প্রোটোকল userland-এ (userland/lib/rozmtp.c, `phone`); কার্নেল শুধু রাস্তা:
 *   pread(fd, buf, n, MS)        একটা bulk IN transfer, n ≤ 64 KiB (packet-এর গুণিতক); MS = সর্বোচ্চ অপেক্ষা
 *                                (০ = ৬০ s, সীমা 0xFFFF)। ছোট বা শূন্য packet-এ আগেই ফেরে
 *   pread(fd, buf, 16, 0x20000)  uint16 vid, pid, USB গতি, IN packet, OUT packet, ০, ০, ০
 *   pread(fd, buf, 4, 0x20001)   class request 0x67: যন্ত্রের অবস্থা
 *   pwrite(fd, buf, n, 0 বা 1)   bulk OUT, n ≤ 64 KiB; 1 = ডেটার শেষ (packet-এর গুণিতক হলে শূন্য packet-ও)
 *   pwrite(fd, buf, 1, 2)        শুধু শূন্য packet
 *   pwrite(fd, buf, 6, 0x100)    class request 0x64: চলতি কাজ বাতিল
 * ফোন উত্তর দিতে কয়েক সেকেন্ড নিতে পারে — অপেক্ষায় controller-এর lock ছাড়া থাকে, তাই একই
 * controller-এর কিবোর্ড, মাউস আর ডিস্ক চলে। একটাই যন্ত্র। */
#define MTP_BUF 65536u
static struct usb_dev *volatile mtp_dev;          /* hc->lock ধরে বদলায় */
static struct xhci *volatile mtp_hc;
static volatile uint32_t mtp_gen;                 /* প্রতি লাগানোয় বাড়ে: অপেক্ষার মাঝে খুলে আবার লাগানো ধরতে */
static struct kmutex mtp_op;                      /* একবারে একটা কাজ (বাফার) */
static uint64_t mtp_phys;                         /* IN আর OUT, প্রতিটা ৬৪ KiB-এ সাজানো (এক TRB = ঠিক residual) */

/* mtp_op ধরা। ফেরত বাইট বা -ERRNO */
static int64_t mtp_xfer(int in, const void *out, uint32_t len, uint64_t ms, int zlp)
{
    struct xhci *hc = mtp_hc;
    struct usb_dev *d;
    struct usb_ep *ep;
    uint32_t gen;
    uint64_t end = timer_uptime_ms() + ms;
    int64_t r;
    int dci;
    if (!hc) return -ENODEV;
    kmutex_lock(&hc->lock);
    d = mtp_dev;
    if (!d || mtp_hc != hc || d->gone) { kmutex_unlock(&hc->lock); return -ENODEV; }
    gen = mtp_gen;
    dci = in ? d->mtp_in : d->mtp_out;
    ep = &d->ep[dci];
    if (out && len) memcpy(pmm_phys_to_virt(mtp_phys + MTP_BUF), out, len);
again:
    transfer(d, dci, in ? mtp_phys : mtp_phys + MTP_BUF, len, 0);
    for (;;) {
        uint64_t seen = usb_wq;
        handle_events(hc);
        if (ep->done) break;
        if (dev_unplugged(d)) { r = -ENODEV; goto out; }
        if (timer_uptime_ms() > end || sched_should_abort()) {
            r = sched_should_abort() ? -EINTR : -ETIMEDOUT;
            stop_ep(d, dci);
            goto out;
        }
        kmutex_unlock(&hc->lock);
        sched_wq_wait(&usb_wq, seen, hc->irq_vec ? 20 : 2);
        kmutex_lock(&hc->lock);
        if (!mtp_dev || mtp_gen != gen) { r = -ENODEV; goto out; }
    }
    if (ep->cc != CC_SUCCESS && ep->cc != CC_SHORT) {
        clear_halt(d, dci, in ? d->mtp_in_addr : d->mtp_out_addr);
        r = -EIO;
        goto out;
    }
    if (zlp && len && ep->mps && len % (uint32_t)ep->mps == 0) {
        r = len;
        zlp = 0;
        len = 0;
        out = NULL;
        goto again;
    }
    r = in ? (int64_t)(ep->residual <= len ? len - ep->residual : 0) : (int64_t)len;
out:
    kmutex_unlock(&hc->lock);
    return r;
}

static int64_t mtp_ctl(int in, uint8_t req, void *buf, uint16_t len)
{
    struct xhci *hc = mtp_hc;
    int64_t r;
    if (!hc) return -ENODEV;
    kmutex_lock(&hc->lock);
    if (!mtp_dev || mtp_hc != hc || mtp_dev->gone) r = -ENODEV;
    else r = control(mtp_dev, in ? 0xA1 : 0x21, req, 0, mtp_dev->iface, len, buf);
    kmutex_unlock(&hc->lock);
    return r < 0 ? r : len;
}

static int64_t mtp_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    int64_t r;
    (void)ctx;
    kmutex_lock(&mtp_op);
    if (off == 0x20000) {
        uint16_t inf[8];
        struct xhci *hc = mtp_hc;
        memset(inf, 0, sizeof(inf));
        r = len < sizeof(inf) ? -EINVAL : -ENODEV;
        if (hc && r == -ENODEV) {
            kmutex_lock(&hc->lock);
            if (mtp_dev && mtp_hc == hc) {
                struct usb_dev *d = mtp_dev;
                inf[0] = d->vid; inf[1] = d->pid; inf[2] = (uint16_t)d->speed;
                inf[3] = (uint16_t)d->ep[d->mtp_in].mps; inf[4] = (uint16_t)d->ep[d->mtp_out].mps;
                memcpy(buf, inf, sizeof(inf));
                r = (int64_t)sizeof(inf);
            }
            kmutex_unlock(&hc->lock);
        }
    } else if (off == 0x20001) {
        r = len < 4 ? -EINVAL : mtp_ctl(1, 0x67, buf, 4);
    } else if (off > 0xFFFF || !len || len > MTP_BUF || (len & 511)) {
        r = -EINVAL;
    } else {
        r = mtp_xfer(1, NULL, (uint32_t)len, off ? off : 60000, 0);
        if (r > 0) memcpy(buf, pmm_phys_to_virt(mtp_phys), (size_t)r);
    }
    kmutex_unlock(&mtp_op);
    return r;
}

static int64_t mtp_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    int64_t r;
    (void)ctx;
    kmutex_lock(&mtp_op);
    if (off == 0x100) r = len != 6 ? -EINVAL : mtp_ctl(0, 0x64, (void *)buf, 6);
    else if (off == 2) { r = mtp_xfer(0, NULL, 0, 2000, 0); if (r >= 0) r = (int64_t)len; }
    else if (off > 1 || !len || len > MTP_BUF) r = -EINVAL;
    else { r = mtp_xfer(0, buf, (uint32_t)len, 60000, off == 1); if (r >= 0) r = (int64_t)len; }
    kmutex_unlock(&mtp_op);
    return r;
}

static void mtp_attach(struct usb_dev *d, const char *pl)
{
    if (mtp_dev) {
        kprintf("[usb] port %s: phone %04x:%04x - only one phone is used (mtp0 is taken)\n", pl, d->vid, d->pid);
        return;
    }
    if (!d->mtp_in || !d->mtp_out) {
        kprintf("[usb] port %s: phone %04x:%04x has missing endpoints\n", pl, d->vid, d->pid);
        return;
    }
    if (!mtp_phys || (!d->hc->ac64 && mtp_phys >= 0x100000000ULL)) {   /* একবারই; পরের ফোনেও এটাই */
        uint64_t p = dma(d->hc, 48);
        if (!p) return;
        mtp_phys = (p + MTP_BUF - 1) & ~(uint64_t)(MTP_BUF - 1);
    }
    mtp_gen++;
    mtp_hc = d->hc;
    mtp_dev = d;
    devfs_register("mtp0", mtp_read, mtp_write, NULL);
    kprintf("[usb] port %s: phone or camera %04x:%04x \"%s\" (MTP, %s) - /dev/mtp0, try `phone`\n", pl, d->vid, d->pid,
            d->product[0] ? d->product : "?", speed_name(d->speed));
}

static void mtp_detach(struct usb_dev *d)
{
    if (d != mtp_dev) return;
    mtp_dev = NULL;
    devfs_unregister("mtp0");
    sched_wq_wake(&usb_wq);
    kprintf("[usb] phone \"%s\" removed\n", d->product[0] ? d->product : "?");
}

/* ================= ধাপ ৪১ষ: USB নেটওয়ার্ক — ফোনের "USB tethering" (RNDIS, NCM), CDC ECM =================
 * usb0 (net/wltap.c) ↔ দুটো bulk pipe। চেনা আর বার্তার হিসাব usbnet.h-এ।
 * RX: UN_RXBUF মাপের কয়েকটা transfer একসাথে অপেক্ষায় (প্রতিটা এক TRB); ঘটনা এলে handle_events-ই ফ্রেম
 * lwIP-এর সারিতে দেয় আর বাফারটা আবার সারিতে বসায় — তাই ডিস্কের কাজ চললেও নেট চলে। একটা endpoint-এর
 * transfer ক্রমেই শেষ হয়, তাই সবচেয়ে পুরোনোটাই শেষ হয়েছে ধরা যায়।
 * TX: usb_net_kick usbd-কে জাগায় → un_service → un_pump: প্রতি ফ্রেম এক transfer, একসাথে UN_TXN-টা পর্যন্ত।
 * মাপ packet-এর গুণিতক হলে এক বাইট বাড়তি (শূন্য packet-এর বদলে, Linux-এর মতো)।
 * একবারে একটাই যন্ত্র। হাতে hc->lock (সব un_*); lwIP-এর দিকে শুধু spinlock-এর সারি। */
#define UN_RXBUF 16384u                          /* কিছু ফোন কয়েকটা packet জুড়ে পাঠায়, এর কমে নেয় না */
#define UN_TXBUF 2048u
#define UN_TXN   16
static struct usb_dev *volatile un_dev;

static const char *un_name(const struct usb_dev *d)
{
    return d->un.proto == UN_RNDIS ? "RNDIS" : d->un.proto == UN_NCM ? "CDC NCM" : "CDC ECM";
}

void usb_net_kick(void) { sched_wq_wake(&usb_wq); }

static void un_queue_rx(struct usb_dev *d)
{
    while (d->un_rxq < d->un_rxn && !d->un_rxerr) {
        transfer(d, d->un_in, d->un_buf_phys + (uint64_t)((d->un_rxi + d->un_rxq) % d->un_rxn) * UN_RXBUF, UN_RXBUF, 0);
        d->un_rxq++;
    }
}

static void un_pump(struct usb_dev *d)
{
    int ncm = d->un.proto == UN_NCM;             /* ধাপ ৪২ঠ */
    uint32_t hdr = d->un.proto == UN_RNDIS ? RNDIS_HDR : ncm ? d->un_ncm.data : 0, mps = (uint32_t)d->ep[d->un_out].mps;
    while (d->un_txq < UN_TXN && !d->un_txerr) {
        uint32_t at = (uint32_t)d->un_rxn * UN_RXBUF + (uint32_t)d->un_txi * UN_TXBUF, n;
        uint8_t *b = d->un_buf + at;
        n = usbtap_tx(b + hdr, UN_FRAME + 4);
        if (!n) break;
        if (ncm) ncm_put_header(b, &d->un_ncm, n, d->un_seq++);
        else if (hdr) rndis_put_header(b, n);
        n += hdr;
        if (mps && n % mps == 0) {
            b[n++] = 0;
            if (ncm) un_put16(b + 8, n);
            else if (hdr) un_put32(b + 4, n);         /* বার্তার মাপেও ধরা: নইলে QEMU ওই বাইটকে পরের বার্তার শুরু ভাবে */
        }
        transfer(d, d->un_out, d->un_buf_phys + at, n, 0);
        d->un_txi = (d->un_txi + 1) % UN_TXN;
        d->un_txq++;
    }
}

/* handle_events থেকে: un_in, un_out বা un_int-এর একটা transfer শেষ। এখানে কোনো অপেক্ষা নয় */
static void un_event(struct usb_dev *d, int dci, uint32_t cc, uint32_t residual)
{
    int ok = cc == CC_SUCCESS || cc == CC_SHORT;
    if (!d->un_on) return;
    if (dci == d->un_in) {
        const uint8_t *b = d->un_buf + (size_t)d->un_rxi * UN_RXBUF, *fr;
        uint32_t len = residual <= UN_RXBUF ? UN_RXBUF - residual : 0, off = 0;
        int n;
        if (!ok) { d->un_rxerr = 1; return; }
        if (d->un_rxq) d->un_rxq--;
        d->un_rxi = (d->un_rxi + 1) % d->un_rxn;
        if (d->un.proto == UN_ECM) {
            if (len) usbtap_rx(b, len);
        } else if (d->un.proto == UN_NCM) {      /* ধাপ ৪২ঠ */
            struct ncm_it it = { 0 };
            if (len) {
                int k = 0;                       /* ১৬ KiB-এ এর বেশি ফ্রেম আঁটে না: ভাঙা তালিকায় আটকে না থাকা */
                while (k++ < 1200 && (n = ncm_next(b, len, &it, &fr)) > 0) usbtap_rx(fr, (uint32_t)n);
                if (n < 0) d->un_bad++;
            }
        } else {
            while ((n = rndis_next(b, len, &off, &fr)) > 0) usbtap_rx(fr, (uint32_t)n);
            if (n < 0) d->un_bad++;
        }
        if (len) usbtap_rx_done();
        un_queue_rx(d);
    } else if (dci == d->un_out) {
        if (!ok) { d->un_txerr = 1; return; }
        if (d->un_txq) d->un_txq--;
        un_pump(d);
    } else if (dci == d->un_int) {               /* ECM, NCM: NETWORK_CONNECTION — তার লাগানো/খোলা */
        const uint8_t *b = d->un_buf + (size_t)d->un_rxn * UN_RXBUF + UN_TXN * UN_TXBUF;
        if (!ok) return;                         /* আর নয়: শেষ জানা অবস্থাই থাকে */
        if (residual <= 8 && b[1] == 0) d->un_link = b[2] & 1;
        transfer(d, d->un_int, d->un_buf_phys + (uint64_t)d->un_rxn * UN_RXBUF + UN_TXN * UN_TXBUF, 16, 0);
    }
}

/* usbd (আর ডিস্কের অপেক্ষার ফাঁক) থেকে: পাঠানো, link জানানো, আটকে যাওয়া endpoint আবার চালু */
static void un_service(struct usb_dev *d)
{
    uint64_t now = timer_uptime_ms();
    if (!d->un_on || d->un_busy) return;         /* un_busy: নিচের clear_halt-এর অপেক্ষার ভেতর থেকে আবার নয় */
    if (d->un_told != d->un_link && usbtap_ready()) {
        d->un_told = d->un_link;
        usbtap_link(d->un_link ? d->un_mac : NULL);
    }
    if ((d->un_rxerr || d->un_txerr) && now - d->un_errms >= 200 && !dev_unplugged(d)) {
        d->un_errms = now;
        d->un_errs++;
        d->un_busy = 1;
        if (d->un_rxerr) {
            clear_halt(d, d->un_in, d->un_in_addr);
            d->un_rxq = d->un_rxi = d->un_rxerr = 0;
        }
        if (d->un_txerr) {
            clear_halt(d, d->un_out, d->un_out_addr);
            d->un_txq = d->un_txi = d->un_txerr = 0;
        }
        d->un_busy = 0;
        if (d->gone) return;
        un_queue_rx(d);
    }
    un_pump(d);
}

/* একটা RNDIS বার্তা (d->un_msg-এ, n বাইট) পাঠিয়ে উত্তর একই জায়গায়; ফেরত ০ বা -ERRNO */
#define UN_REPLY 1025                            /* নিয়মে উত্তরের জায়গা অন্তত এতটা চাওয়া */
static int rndis_ask(struct usb_dev *d, int n)
{
    uint32_t want = un_get32(d->un_msg) | RNDIS_DONE, id = un_get32(d->un_msg + 8);
    int i, r = control(d, 0x21, 0, 0, d->un.cif, (uint16_t)n, d->un_msg);
    if (r < 0) return r;
    for (i = 0; i < 12; i++) {
        hid_sleep(d->hc, i ? 40 : 5);
        if (d->gone) return -ENODEV;
        memset(d->ctl, 0, UN_REPLY);             /* ছোট উত্তরের পরে আগের লেখা না থাকে */
        if (control(d, 0xA1, 1, 0, d->un.cif, UN_REPLY, d->un_msg) < 0) continue;   /* এখনো তৈরি নয় (STALL) */
        if (un_get32(d->un_msg) == want && un_get32(d->un_msg + 8) == id) return un_get32(d->un_msg + 12) ? -EIO : 0;
        if (un_get32(d->un_msg) == RNDIS_KEEPALIVE) {
            un_put32(d->un_msg, RNDIS_KEEPALIVE | RNDIS_DONE);
            un_put32(d->un_msg + 4, 16);
            un_put32(d->un_msg + 12, 0);
            control(d, 0x21, 0, 0, d->un.cif, 16, d->un_msg);
        }
    }
    return -ETIMEDOUT;
}

static int hexval(int c)
{
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* ধাপ ৪২ঠ: NCM চালু — সব হয় ডেটা interface-এর alt 0-তে, তারপর un_setup alt বদলায়। ক্রম Linux-এর cdc_ncm-এর মতো */
static int ncm_setup(struct usb_dev *d)
{
    uint8_t *m = d->un_msg;
    uint32_t in, out;
    control(d, 0x01, 11, 0, d->un.dif, 0, NULL);
    hid_sleep(d->hc, 10);                        /* কিছু যন্ত্রের একটু সময় লাগে */
    memset(m, 0, 28);
    if (control(d, 0xA1, 0x80, 0, d->un.cif, 28, m) < 0) return -EIO;              /* GET_NTB_PARAMETERS */
    in = un_get32(m + 4);
    out = un_get32(m + 16);
    ncm_tx_layout(m, &d->un_ncm);
    if (out < d->un_ncm.data + UN_FRAME + 1) return -EINVAL;                       /* পুরো ফ্রেম নেয় না */
    if ((d->un.ncm_caps & 0x10) && control(d, 0x21, 0x8A, 0, d->un.cif, 0, NULL) < 0)   /* SET_CRC_MODE: ছাড়া */
        kprintf("[usb] NCM: CRC mode refused\n");
    if ((m[2] & 2) && control(d, 0x21, 0x84, 0, d->un.cif, 0, NULL) < 0)           /* SET_NTB_FORMAT: ১৬-বিট */
        kprintf("[usb] NCM: 16-bit format refused\n");
    if (in > UN_RXBUF) {                         /* তার বাফার আমাদেরটার চেয়ে বড়: এর বেশি একসাথে না পাঠাক */
        un_put32(m, UN_RXBUF);
        if (control(d, 0x21, 0x86, 0, d->un.cif, 4, m) < 0) return -EIO;           /* SET_NTB_INPUT_SIZE */
    }
    d->un_seq = 0;
    return 0;
}

static int un_setup(struct usb_dev *d)
{
    int r, i;
    if (d->un.proto == UN_RNDIS) {
        uint8_t f[4];
        r = rndis_ask(d, rndis_init_msg(d->un_msg, 1, UN_RXBUF));
        if (r < 0) return r;
        if (un_get32(d->un_msg + 36) < UN_FRAME + RNDIS_HDR) return -EINVAL;   /* পুরো ফ্রেম নেয় না */
        if (rndis_ask(d, rndis_oid_msg(d->un_msg, RNDIS_QUERY, 2, OID_PERM_MAC, NULL, 6)) == 0 &&
            (i = rndis_query_value(d->un_msg, UN_REPLY, 6)) > 0) memcpy(d->un_mac, d->un_msg + i, 6);
        un_put32(f, RNDIS_FILTER);
        r = rndis_ask(d, rndis_oid_msg(d->un_msg, RNDIS_SET, 3, OID_PACKET_FILTER, f, 4));
        if (r < 0) return r;
    } else {
        uint8_t s[64];
        if (d->un.proto == UN_NCM && (r = ncm_setup(d)) < 0) return r;                       /* ধাপ ৪২ঠ */
        if (d->un.mac_str && get_desc(d, 3, d->un.mac_str, 0x0409, s, 2) == 0 && s[0] >= 26 && s[0] <= 64 &&
            get_desc(d, 3, d->un.mac_str, 0x0409, s, s[0]) == 0) {
            for (i = 0; i < 12; i++) {
                int v = hexval(s[2 + i * 2]);
                if (v < 0) { memset(d->un_mac, 0, 6); break; }
                d->un_mac[i / 2] = (uint8_t)(d->un_mac[i / 2] << 4 | v);
            }
        }
        if (d->un.dalt && control(d, 0x01, 11, d->un.dalt, d->un.dif, 0, NULL) < 0) return -EIO;   /* SET_INTERFACE */
        if (d->un.proto == UN_ECM || (d->un.ncm_caps & 1))   /* ধাপ ৪২ঠ: NCM শুধু বললে তবেই */
            control(d, 0x21, 0x43, 0x0E, d->un.cif, 0, NULL);   /* packet filter: নিজের, broadcast, multicast (না মানলেও চলে) */
    }
    if ((d->un_mac[0] & 1) || !(d->un_mac[0] | d->un_mac[1] | d->un_mac[2] | d->un_mac[3] | d->un_mac[4] | d->un_mac[5])) {
        uint64_t t = timer_uptime_ns();          /* ভুল বা নেই: নিজের বানানো (locally administered) */
        d->un_mac[0] = 0x02; d->un_mac[1] = 0x52;
        for (i = 2; i < 6; i++) d->un_mac[i] = (uint8_t)(t >> (8 * (i - 2) + 4));
    }
    return 0;
}

static void un_attach(struct usb_dev *d, const char *pl)
{
    int r, n;
    if (un_dev) {
        kprintf("[usb] port %s: network %04x:%04x - only one is used (usb0 is taken)\n", pl, d->vid, d->pid);
        return;
    }
    if (!d->un_in || !d->un_out) {
        kprintf("[usb] port %s: network %04x:%04x has missing endpoints\n", pl, d->vid, d->pid);
        return;
    }
    for (n = 16; n >= 2 && !d->un_mem; n /= 2) { /* একটানা মেমোরি কম থাকলে কম বাফার; ১৬ KiB-এ সাজানো (TRB ৬৪ KiB পেরোয় না) */
        d->un_rxn = n;
        d->un_pages = ((uint64_t)n * UN_RXBUF + UN_TXN * UN_TXBUF) / VMM_PAGE_SIZE + 1 + 3;
        d->un_mem = dma(d->hc, d->un_pages);
    }
    if (!d->un_mem) {
        kprintf("[usb] port %s: network: not enough memory\n", pl);
        return;
    }
    d->un_buf_phys = (d->un_mem + UN_RXBUF - 1) & ~(uint64_t)(UN_RXBUF - 1);
    d->un_buf = (uint8_t *)pmm_phys_to_virt(d->un_buf_phys);
    d->un_msg = d->un_buf;                       /* চালুর আগে RX বাফার খালি — বার্তার জায়গা */
    r = un_setup(d);
    if (r < 0) {
        kprintf("[usb] port %s: network %04x:%04x \"%s\" did not start (%d) - switch USB tethering off and on\n", pl,
                d->vid, d->pid, d->product, r);
        return;
    }
    un_dev = d;
    d->un_link = 1;
    d->un_on = 1;
    un_queue_rx(d);
    if (d->un.proto != UN_RNDIS && d->un_int)
        transfer(d, d->un_int, d->un_buf_phys + (uint64_t)d->un_rxn * UN_RXBUF + UN_TXN * UN_TXBUF, 16, 0);
    kprintf("[usb] port %s: network \"%s\" (%s, %s) - usb0, asking for an address\n", pl,
            d->product[0] ? d->product : "?", un_name(d), speed_name(d->speed));
}

static void un_detach(struct usb_dev *d)
{
    if (d != un_dev) return;
    un_dev = NULL;
    d->un_on = 0;
    if (usbtap_ready()) usbtap_link(NULL);
    kprintf("[usb] network \"%s\" removed - usb0 is down\n", d->product[0] ? d->product : "?");
}

static int un_match(struct usb_dev *d, const uint8_t *cfg, int total)
{
    if (!usbnet_parse(cfg, total, &d->un)) return 0;
    d->cls = d->un.cls; d->sub = d->un.sub; d->proto = d->un.prot;
    d->iface = d->un.cif;
    return 1;
}

static void un_stat_dump(void)
{
    struct usb_dev *d = un_dev;
    if (d) kprintf("usb0: \"%s\" (%s), link %s, waiting: in %d of %d, out %d; restarts %u, bad packets %u\n", d->product,
                   un_name(d), d->un_link ? "up" : "down", d->un_rxq, d->un_rxn,
                   d->un_txq, d->un_errs, d->un_bad);
}

/* ================= ধাপ ৩৫গ: Bluetooth স্পিকার — /dev/btaudio =================
 * rozbtd A2DP stream খুললে "on RATE DELAYMS" লেখে; তখন /dev/dsp-এর write (uaudio_write-এর পথ, hda.c বদলায়নি)
 * এখানকার ring-এ আসে (RATE-এ বদলে, ১৬-বিট stereo) আর rozbtd read করে নিজের ঘড়িতে নেয় (খালি হলে read = 0)।
 * "off" বা ৩ s কেউ না পড়লে আবার আগের মতো (USB স্পিকার বা HD Audio)। */
#define BTA_RING_FRAMES 16384u
static int16_t bta_ring[BTA_RING_FRAMES * 2];
static volatile uint64_t bta_wr, bta_rd, bta_last_read, bta_last_write;
static volatile int bta_on;
static int bta_rate = 44100, bta_delay_ms = 150, bta_have_prev, bta_src_rate, bta_src_ch;
static volatile int bta_absvol;                  /* ধাপ ৩৮ম: স্পিকার নিজে ভলিউম বদলায় (AVRCP absolute volume) — এখানে পুরো জোরে */
static uint32_t bta_limit = BTA_RING_FRAMES / 2, bta_pos;
static int32_t bta_prev[2];
static volatile int bta_gl = 32768, bta_gr = 32768;   /* ধাপ ৪৩খ: ভলিউম rozbtd নেওয়ার সময় — জমা বেশি হলেও বদল দ্রুত শোনা যায় */
static uint64_t bta_underrun_reads, bta_frames_total;
static uint64_t bti_keys, bti_moves;              /* ধাপ ৩৫ঙ: /dev/btinput */

static int bta_live(void)
{
    if (!bta_on) return 0;
    if (timer_uptime_ms() - bta_last_read > 3000) {
        bta_on = 0;
        kprintf("[bt] Bluetooth speaker stopped taking sound - playing on this computer again\n");
        return 0;
    }
    return 1;
}

static int64_t bta_dev_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    uint64_t have = bta_wr - bta_rd, n = len / 4, i;
    int16_t *o = (int16_t *)buf;
    (void)ctx; (void)off;
    bta_last_read = timer_uptime_ms();
    if (n > have) n = have;
    if (!n) { bta_underrun_reads++; return 0; }
    for (i = 0; i < n; i++) {
        uint32_t r = (uint32_t)((bta_rd + i) % BTA_RING_FRAMES);
        o[i * 2] = (int16_t)((int32_t)bta_ring[r * 2] * bta_gl >> 15);
        o[i * 2 + 1] = (int16_t)((int32_t)bta_ring[r * 2 + 1] * bta_gr >> 15);
    }
    bta_rd = bta_rd + n;
    bta_frames_total += n;
    return (int64_t)(n * 4);
}

static int64_t bta_dev_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    char c[48];
    size_t n = len < sizeof c - 1 ? len : sizeof c - 1;
    (void)ctx; (void)off;
    memcpy(c, buf, n);
    c[n] = 0;
    if (!strncmp(c, "on", 2)) {
        int r = 0, dl = 0;
        const char *p = c + 2;
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') r = r * 10 + (*p++ - '0');
        while (*p == ' ') p++;
        while (*p >= '0' && *p <= '9') dl = dl * 10 + (*p++ - '0');
        bta_rate = r >= 8000 && r <= 48000 ? r : 44100;
        bta_delay_ms = dl > 0 && dl < 2000 ? dl : 150;
        bta_rd = bta_wr;
        bta_have_prev = 0;
        bta_limit = BTA_RING_FRAMES / 2;
        bta_last_read = timer_uptime_ms();
        hda_dsp_for_usb_mic();                       /* HD Audio না থাকলেও /dev/dsp */
        bta_on = 1;
        kprintf("[bt] sound now goes to the Bluetooth speaker (%d Hz)\n", bta_rate);
    } else if (!strncmp(c, "off", 3)) {
        if (bta_on) kprintf("[bt] Bluetooth speaker off - playing on this computer again\n");
        bta_on = 0;
    } else if (!strncmp(c, "absvol ", 7)) {          /* ধাপ ৩৮ম: rozbtd — "absvol 1" = ভলিউম স্পিকারে, "absvol 0" = এখানে (আগের মতো) */
        bta_absvol = c[7] == '1';
    } else return -EINVAL;
    return (int64_t)len;
}

static uint64_t bta_space(int rate, int channels)
{
    uint64_t fill = bta_wr - bta_rd, fr;
    unsigned fb = channels == 1 ? 2u : 4u;
    if (rate <= 0) return 0;
    fr = fill + 64 >= bta_limit ? 0 : bta_limit - fill - 64;
    return fr * (uint64_t)rate / (uint64_t)bta_rate * fb;
}

static uint64_t bta_delay(int rate, int channels)
{
    unsigned fb = channels == 1 ? 2u : 4u;
    uint64_t rd = bta_rd, fr = bta_wr - rd + (uint64_t)bta_rate * (uint64_t)bta_delay_ms / 1000;   /* ধাপ ৪১গ: আগে rd */
    if (rate <= 0) return 0;
    return fr * (uint64_t)rate / (uint64_t)bta_rate * fb;
}

static uint64_t bta_played(int rate, int channels)
{
    unsigned fb = channels == 1 ? 2u : 4u;
    if (rate <= 0) return 0;
    return bta_rd * (uint64_t)rate / (uint64_t)bta_rate * fb;
}

static void bta_latency(uint32_t bytes, int rate, int channels)
{
    unsigned fb = channels == 1 ? 2u : 4u;
    uint64_t fr, minf;
    if (rate <= 0) return;
    fr = (uint64_t)bytes / fb * (uint64_t)bta_rate / (uint64_t)rate;
    minf = (uint64_t)bta_rate * 120 / 1000;          /* rozbtd ~২০ ms পরপর নেয় — একটু বেশি জমা */
    if (fr < minf) fr = minf;
    if (fr > BTA_RING_FRAMES - 256) fr = BTA_RING_FRAMES - 256;
    bta_limit = (uint32_t)fr;
}

static int64_t bta_write(const void *buf, size_t len, int rate, int channels, int vol_l, int vol_r)
{
    const uint8_t *src = (const uint8_t *)buf;
    size_t done = 0;
    unsigned fb = channels == 1 ? 2u : 4u;
    uint32_t step, maxout;
    int gl = vol_l * vol_l * 32768 / 10000, gr = vol_r * vol_r * 32768 / 10000;
    if (bta_absvol) { gl = 32768; gr = 32768; }      /* ধাপ ৩৮ম: স্পিকারই কমায় (AVRCP absolute volume) — দুবার কমানো নয় */
    bta_gl = gl;                                     /* ৪৩খ: লাগানো হয় bta_dev_read-এ */
    bta_gr = gr;
    uint64_t moved_at = timer_uptime_ms(), last_rd = bta_rd;
    if (rate < 4000) rate = 48000;
    len -= len % fb;
    if (rate != bta_src_rate || channels != bta_src_ch) { bta_have_prev = 0; bta_src_rate = rate; bta_src_ch = channels; }
    step = (uint32_t)(((uint64_t)rate << 16) / (uint64_t)bta_rate);
    if (!step) step = 1;
    maxout = 65536 / step + 2;
    while (done < len) {
        int16_t in[2] = { 0, 0 };
        int32_t l, r;
        if (!bta_on) break;
        if (bta_wr - bta_rd + maxout > bta_limit) {
            uint64_t now = timer_uptime_ms();
            if (bta_rd != last_rd) { last_rd = bta_rd; moved_at = now; }
            if (sched_should_abort()) return done ? (int64_t)done : -EINTR;
            if (now - moved_at > 2500) return done ? (int64_t)done : -EIO;
            sched_sleep_ms(4);
            continue;
        }
        memcpy(in, src + done, fb);
        l = in[0];
        r = channels == 1 ? in[0] : in[1];
        done += fb;
        if (!bta_have_prev) { bta_prev[0] = l; bta_prev[1] = r; bta_have_prev = 1; bta_pos = 0; continue; }
        while (bta_pos < 65536) {
            uint32_t w = (uint32_t)(bta_wr % BTA_RING_FRAMES);
            bta_ring[w * 2] = (int16_t)(bta_prev[0] + (((int64_t)(l - bta_prev[0]) * bta_pos) >> 16));
            bta_ring[w * 2 + 1] = (int16_t)(bta_prev[1] + (((int64_t)(r - bta_prev[1]) * bta_pos) >> 16));
            bta_wr = bta_wr + 1;
            bta_pos += step;
        }
        bta_pos -= 65536;
        bta_prev[0] = l;
        bta_prev[1] = r;
    }
    bta_last_write = timer_uptime_ms();
    return (int64_t)done;
}

static void bta_drain(void)
{
    uint64_t end = timer_uptime_ms() + 3000;
    while (bta_on && bta_rd < bta_wr && timer_uptime_ms() < end && !sched_should_abort()) sched_sleep_ms(5);
}

static void bta_stat_dump(void)
{
    if (bti_keys || bti_moves)                       /* ধাপ ৩৫ঙ */
        kprintf("bluetooth input: %lu keyboard reports, %lu mouse moves\n", (unsigned long)bti_keys, (unsigned long)bti_moves);
    if (bta_on || bta_frames_total)
        kprintf("bluetooth sound: %s, %d Hz, taken %lu frames, waiting now %lu, empty reads %lu%s\n",
                bta_on ? "on" : "off", bta_rate, (unsigned long)bta_frames_total, (unsigned long)(bta_wr - bta_rd),
                (unsigned long)bta_underrun_reads, bta_absvol ? ", volume set on the speaker (AVRCP)" : "");   /* ৩৮ম */
}

/* ধাপ ৩৫ঙ: /dev/btinput — rozbtd Bluetooth কিবোর্ড/মাউসের boot report এখানে লেখে, USB HID-এর একই পথে যায়:
 *   'K' + ৮ বাইট কিবোর্ড report (modifier, reserved, ৬টা কী)  → kbd_report (PS/2 scancode)
 *   'M' + বোতাম, dx (int16 LE), dy (int16 LE), চাকা (int8) [, পাশের চাকা (int8), ৪০থ] → mouse_inject
 *   'T' = সময় দেখে ধরে রাখা কীর পুনরাবৃত্তি (rozbtd ~৩০ ms পরপর লেখে)   'R' = সব কী ছাড়া (সংযোগ গেলে) */
static struct usb_dev bti_kbd;

static int64_t bti_write(void *ctx, uint64_t off, const void *buf, size_t len)
{
    const uint8_t *p = (const uint8_t *)buf;
    uint64_t now = timer_uptime_ms();
    (void)ctx; (void)off;
    if (len < 1) return -EINVAL;
    if (p[0] == 'K' && len >= 9) { kbd_report(&bti_kbd, p + 1); bti_keys++; }
    else if (p[0] == 'M' && len >= 7) {
        int dx = (int16_t)(p[2] | (p[3] << 8)), dy = (int16_t)(p[4] | (p[5] << 8));
        mouse_inject(dx, dy, (uint8_t)(p[1] & 7), (int8_t)p[6], len >= 8 ? (int8_t)p[7] : 0);
        bti_moves++;
    } else if (p[0] == 'T') {
        if (bti_kbd.held && now >= bti_kbd.repeat_at && bti_kbd.held < 0x65) {
            send_sc(hid2ps2[bti_kbd.held], 0);
            bti_kbd.repeat_at = now + 33;
        }
    } else if (p[0] == 'R') {
        static const uint8_t zero[8];
        kbd_report(&bti_kbd, zero);
        bti_kbd.held = 0;
    } else return -EINVAL;
    return (int64_t)len;
}

/* ধাপ ৩৭প: read = ১ বাইট — কিবোর্ডের আলো (HID ক্রমে: Num 1, Caps 2, Scroll 4); rozbtd কিবোর্ডে পাঠায় */
static int64_t bti_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx; (void)off;
    if (len < 1) return 0;
    *(uint8_t *)buf = keyboard_led_bits();
    return 1;
}

static void bta_init_dev(void)
{
    static int done;
    if (done) return;
    done = 1;
    devfs_register("btaudio", bta_dev_read, bta_dev_write, NULL);
    devfs_register("btinput", bti_read, bti_write, NULL);   /* ধাপ ৩৫ঙ; ৩৭প: read = আলোর অবস্থা (আগে NULL) */
}

/* ================= ধাপ ৩৩ড + ৩৪ঘ: USB অডিও (USB Audio Class 1 আর 2) =================
 * প্রতি ডিভাইসে দুটো stream: aus[0] = মাইক (isochronous IN) → /dev/dsp-এর read; aus[1] = স্পিকার
 * (isochronous OUT) ← /dev/dsp-এর write (route usb হলে; হেডসেটে দুটো একসাথে চলে)।
 * ring-এর প্রতিটা ঘরের নিজের বাফার; প্রতিটা Isoch TRB একটা সময়-টুকরো (FS-এ ১ ms, HS-এ 125 µs × 2^n)।
 * IN-এ ISP সব TRB-এ (ছোট packet-এর ঘটনায় আসল মাপ জানা), IOC প্রতি ~১ ms-এ একটায় (FS-এ প্রতিটায়,
 * HS-এ ৮টায় একটা) — IOC-এর ঘটনায় তার আগের সব ঘর শেষ: ডেটা নেওয়া, নতুন TRB (~৬৪ ms সামনে, ≤২০০)।
 * চালু হয় প্রথম read/write-এ (usbd: UAC1 = SET_INTERFACE তারপর endpoint-এ rate; UAC2 = clock-এ rate
 * তারপর SET_INTERFACE), ৩ s কাজ না থাকলে থামে। kmon `uaudio tone` (৪৪০ Hz), `uaudio route usb|hda`। */
#define AU_RING_FRAMES 32768u                    /* মাইকের ring: ১৬-বিট stereo, ডিভাইসের rate-এ */
static int16_t au_ring[AU_RING_FRAMES * 2];
static volatile uint64_t au_wr;                  /* মাইক থেকে আসা মোট ফ্রেম */
static volatile uint64_t au_rpos;                /* পড়ার অবস্থান: ফ্রেম << 16 (rate বদলের ভগ্নাংশ) */
static volatile uint64_t au_last_read;
static uint64_t au_overruns;
static struct usb_dev *volatile au_mic;          /* রেকর্ডের USB মাইক */
static struct usb_dev *volatile au_spk;          /* বাজানোর USB স্পিকার/হেডসেট */
static volatile int au_need_dsp;                 /* usbd lock-এর বাইরে /dev/dsp নিশ্চিত করবে */
/* ধাপ ৩৪ঘ: বাজানো — /dev/dsp write ডিভাইসের rate-এ বদলে এখানে রাখে, স্পিকারের TRB এখান থেকে নেয় */
#define AO_RING_FRAMES 16384u
static int16_t ao_ring[AO_RING_FRAMES * 2];
static volatile uint64_t ao_wr, ao_rd;           /* ডিভাইসের rate-এর ফ্রেম: লেখা মোট, নেওয়া মোট */
static volatile uint64_t ao_last_write;
static uint64_t ao_underruns;
static uint32_t ao_limit = AO_RING_FRAMES - 256; /* জমার সীমা (SETFRAGMENT — কম দেরি) */
static int ao_route_usb = 1;                     /* 1 = USB স্পিকার থাকলে বাজানো সেখানে */
static int ao_have_prev, ao_src_rate, ao_src_ch;
static int32_t ao_prev[2];
static uint32_t ao_pos;                          /* rate বদলের অবস্থান (১৬.১৬) */
/* ধাপ ৪৩খ: ভলিউম TRB ভরার সময় (জমা বেশি হলেও বদল দ্রুত শোনা যায়); ao_deep = শুধু গান বাজছে, ring-এ বেশি আগে থেকে;
 * ao_hush = RESET হয়েছে: ring-এ দেওয়া অথচ না-বাজা শব্দও চুপ (pause সাথে সাথে) */
static volatile int ao_gl = 32768, ao_gr = 32768, ao_deep, ao_hush;

static int au_sample(const uint8_t *p, int sub)  /* স্যাম্পলের ওপরের ১৬ বিট (LE, ২/৩/৪ বাইট) */
{
    if (sub == 2) return (int16_t)(p[0] | (p[1] << 8));
    if (sub == 3) return (int16_t)(p[1] | (p[2] << 8));
    return (int16_t)(p[2] | (p[3] << 8));
}

static void au_put(uint8_t *o, int sub, int v)   /* ১৬-বিট মান → ২/৩/৪ বাইটের স্যাম্পল (নিচে শূন্য) */
{
    memset(o, 0, (size_t)sub);
    o[sub - 2] = (uint8_t)v;
    o[sub - 1] = (uint8_t)((unsigned)v >> 8);
}

/* ring.enq ঘরে একটা Isoch TRB (সেই ঘরের বাফার) */
static void au_queue_one(struct usb_dev *d, struct au_stream *s)
{
    struct usb_ep *ep = &d->ep[s->dci];
    uint32_t idx = ep->ring.enq, len;
    uint64_t at = s->buf_phys + (uint64_t)idx * s->stride;
    if (s->in) {
        len = (uint32_t)s->mps;
    } else {                                     /* OUT: এই টুকরোয় কয় ফ্রেম — ভগ্নাংশ জমিয়ে (৪৪১০০ ইত্যাদি) */
        uint32_t per = (uint32_t)s->rate << s->ivl;              /* ÷ ৮০০০ = ফ্রেম */
        uint32_t fr = (per + s->acc) / 8000, fb = (uint32_t)(s->ch * s->sub), i, c, got = 0;
        uint8_t *b = s->buf + (size_t)idx * s->stride;
        uint64_t now = timer_uptime_ms();
        int feed = d == au_spk && ao_route_usb;
        s->acc = (per + s->acc) % 8000;
        if (fr * fb > (uint32_t)s->mps) fr = (uint32_t)s->mps / fb;
        for (i = 0; i < fr; i++) {
            int l = 0, r = 0;
            if (now < d->au_tone_until) {        /* ৪৪০ Hz ত্রিভুজ-ঢেউ (পরীক্ষা) */
                uint32_t ph = (uint32_t)((d->au_tone_ph * 440ull * 65536ull) / (uint64_t)s->rate) & 0xFFFF;
                int v = ph < 32768 ? (int)ph - 16384 : 49152 - (int)ph;
                l = r = v * 3 / 4;
                d->au_tone_ph++;
            } else if (feed && ao_rd < ao_wr) {  /* ৩৪ঘ: /dev/dsp-এর শব্দ */
                uint32_t k = (uint32_t)(ao_rd % AO_RING_FRAMES);
                l = (int32_t)ao_ring[k * 2] * ao_gl >> 15;
                r = (int32_t)ao_ring[k * 2 + 1] * ao_gr >> 15;
                ao_rd = ao_rd + 1;
                got++;
            }
            for (c = 0; c < (uint32_t)s->ch; c++)
                au_put(b + i * fb + c * (uint32_t)s->sub, s->sub, s->ch == 1 ? (l + r) / 2 : (c & 1) ? r : l);
        }
        if (feed && got < fr && now >= d->au_tone_until && now - ao_last_write < 200) ao_underruns++;
        len = fr * fb;
        s->qframes += fr;
    }
    s->slen[idx] = (uint16_t)len;
    s->qioc[idx] = (uint8_t)(++s->ioc_ctr % (uint32_t)s->ioc_every == 0);
    ring_push(&ep->ring, (uint32_t)at, (uint32_t)(at >> 32), len,
              (TRB_ISOCH << 10) | (1u << 31) | (s->in ? (1u << 2) : 0) | (s->qioc[idx] ? (1u << 5) : 0));
    s->inflight++;                               /* SIA (যত তাড়াতাড়ি সম্ভব); IN-এ ISP; কিছু ঘরে IOC */
}

static void au_topup(struct usb_dev *d, struct au_stream *s)
{
    int n = 0;
    if (ao_hush && !s->in && d == au_spk) {      /* ৪৩খ: RESET — ring-এর বাকি শব্দ চুপ (সব ঘরে ০, ঘরগুলো যেমন আছে) */
        ao_hush = 0;
        memset(s->buf, 0, (size_t)s->slots * s->stride);
    }
    while (s->inflight < s->target) { au_queue_one(d, s); n++; }
    /* ৪৩খ: গান — target-এর পরেও, কিন্তু শুধু আসল শব্দ থাকলে (নইলে ঘরগুলো চুপ দিয়ে ভরে শুরুতে ফাঁক পড়ত) */
    while (!s->in && ao_deep && d == au_spk && ao_route_usb && s->inflight < s->deep &&
           ao_wr - ao_rd > (uint64_t)s->rate / 50) { au_queue_one(d, s); n++; }
    if (n) ring_doorbell(d->hc, d->slot, s->dci);
}

/* মাইকের একটা ঘরের ডেটা → au_ring (১৬-বিট stereo) */
static void au_take_in(struct usb_dev *d, struct au_stream *s, int j)
{
    uint32_t fb = (uint32_t)(s->ch * s->sub), n = s->slen[j] / fb, i;
    const uint8_t *b = s->buf + (size_t)j * s->stride;
    if (d == au_mic) {
        for (i = 0; i < n; i++) {
            int l = au_sample(b + i * fb, s->sub);
            int r = s->ch > 1 ? au_sample(b + i * fb + (uint32_t)s->sub, s->sub) : l;
            uint32_t w = (uint32_t)(au_wr % AU_RING_FRAMES);
            au_ring[w * 2] = (int16_t)l;
            au_ring[w * 2 + 1] = (int16_t)r;
            au_wr = au_wr + 1;
        }
    }
    s->frames += n;
}

/* handle_events থেকে: একটা Isoch TRB-এর ঘটনা (ছোট packet, IOC বা গোলমাল) */
static void au_event(struct usb_dev *d, struct au_stream *s, uint64_t trb, uint32_t cc, uint32_t residual)
{
    struct usb_ep *ep = &d->ep[s->dci];
    int idx, k, steps;
    if (!s->running) return;                     /* থামানোর পরের "Stopped" ঘটনা */
    s->last_ev = timer_uptime_ms();
    if (!(trb >= ep->ring.phys && trb < ep->ring.phys + (uint64_t)s->slots * 16)) {
        if (cc == 14 || cc == 15) {              /* ring ফাঁকা (underrun/overrun) — সব শেষ হয়ে গেছে */
            s->inflight = 0;
            s->qframes = 0;
            s->deq = (int)ep->ring.enq;
            s->err++;
            au_topup(d, s);
        }
        return;
    }
    idx = (int)((trb - ep->ring.phys) / 16);
    if (cc == CC_SHORT) {                        /* IN: আসল মাপ = চাওয়া − residual */
        s->slen[idx] = (uint16_t)(residual < s->slen[idx] ? s->slen[idx] - residual : 0);
        s->nshort++;
    } else if (cc != CC_SUCCESS) {
        if (s->in) s->slen[idx] = 0;
        if (cc == 23) s->missed++;               /* Missed Service: সময়মতো সেবা পায়নি */
        else s->err++;
    }
    if (!s->qioc[idx] && (cc == CC_SHORT || cc == CC_SUCCESS)) return;   /* শুধু মাপ জানা — IOC-এ নেওয়া হবে */
    steps = (idx - s->deq + s->slots) % s->slots + 1;   /* এই ঘর পর্যন্ত সব শেষ */
    if (steps > s->inflight) steps = s->inflight;
    for (k = 0; k < steps; k++) {
        int j = (s->deq + k) % s->slots;
        s->pkts++;
        if (s->in) {
            au_take_in(d, s, j);
        } else {
            uint32_t fr = s->slen[j] / (uint32_t)(s->ch * s->sub);
            s->qframes = s->qframes > fr ? s->qframes - fr : 0;
            s->frames += fr;
        }
    }
    s->inflight -= steps;
    if (s->inflight < 0) s->inflight = 0;
    s->deq = (idx + 1) % s->slots;
    au_topup(d, s);
}

/* Feature Unit: mute বন্ধ, volume ০ dB (ডিভাইসের সীমার ভেতরে) — master আর চ্যানেল ১-২
 * UAC1: GET_MIN/GET_MAX (0x82/0x83); UAC2: RANGE (0x02 — সংখ্যা, min, max, res) */
/* ধাপ ৩৬থ: মাইকের নিজের volume (Windows-এর "Microphone level"-এর মতো) — Mic স্লাইডার ০..১০০:
 * ৫০ (ডিফল্ট) = সীমার ৭৫%, ৬৭+ = সর্বোচ্চ। আগে সবসময় 0 dB বসত — অনেক মাইকে খুব আস্তে। */
static volatile int au_mic_level = 50, au_mic_dirty;

static void au_apply_mic(struct usb_dev *d, int log)
{
    int i, c, f = au_mic_level * 3 / 2;
    if (f > 100) f = 100;
    for (i = 0; i < d->au_nfu; i++) {
        uint16_t wi = (uint16_t)((d->au_fu[i] << 8) | d->au_ac_if);
        int v;
        uint8_t mm[2];
        if (d->au_fu_kind[i] != 1 || !d->au_fu_vch[i]) continue;
        v = d->au_fu_min[i] + (int)(((long)d->au_fu_max[i] - d->au_fu_min[i]) * f / 100);
        mm[0] = (uint8_t)v;
        mm[1] = (uint8_t)((uint16_t)v >> 8);
        for (c = 0; c <= 2; c++)
            if (d->au_fu_vch[i] & (1u << c)) control(d, 0x21, 0x01, (uint16_t)(0x0200 | c), wi, 2, mm);
        if (log)
            kprintf("[usb] microphone volume: %d..%d dB, set %d dB (Mic level %d)\n", d->au_fu_min[i] / 256,
                    d->au_fu_max[i] / 256, v / 256, au_mic_level);
    }
}

void uaudio_set_mic_level(int level)              /* hda.c: Mic স্লাইডার — usbd-তে বসানো হয় */
{
    au_mic_level = level < 0 ? 0 : level > 100 ? 100 : level;
    au_mic_dirty = 1;
    sched_wq_wake(&usb_wq);
}

static void au_setup_controls(struct usb_dev *d)
{
    int i, c;
    for (i = 0; i < d->au_nfu; i++) {
        uint16_t wi = (uint16_t)((d->au_fu[i] << 8) | d->au_ac_if);
        d->au_fu_vch[i] = 0;
        for (c = 0; c <= 2; c++) {
            uint8_t z = 0, mm[8];
            int16_t mn, mx, v = 0;
            control(d, 0x21, 0x01, (uint16_t)(0x0100 | c), wi, 1, &z);             /* SET_CUR MUTE = 0 */
            if (d->au_uac2) {
                if (control(d, 0xA1, 0x02, (uint16_t)(0x0200 | c), wi, 8, mm) < 0 || !(mm[0] | mm[1])) continue;
                mn = (int16_t)(mm[2] | (mm[3] << 8));
                mx = (int16_t)(mm[4] | (mm[5] << 8));
            } else {
                if (control(d, 0xA1, 0x82, (uint16_t)(0x0200 | c), wi, 2, mm) < 0) continue;   /* GET_MIN VOLUME */
                mn = (int16_t)(mm[0] | (mm[1] << 8));
                if (control(d, 0xA1, 0x83, (uint16_t)(0x0200 | c), wi, 2, mm) < 0) continue;   /* GET_MAX */
                mx = (int16_t)(mm[0] | (mm[1] << 8));
            }
            if (d->au_fu_kind[i] == 1 && mx > mn) {           /* ৩৬থ: মাইক — সীমা রাখা, নিচে au_apply_mic */
                d->au_fu_min[i] = mn; d->au_fu_max[i] = mx; d->au_fu_vch[i] |= (uint8_t)(1u << c);
                continue;
            }
            if (v < mn) v = mn;
            if (v > mx) v = mx;
            mm[0] = (uint8_t)v;
            mm[1] = (uint8_t)((uint16_t)v >> 8);
            control(d, 0x21, 0x01, (uint16_t)(0x0200 | c), wi, 2, mm);
        }
    }
    for (i = 0; i < d->au_nfu; i++)              /* ৩৬থ: লগে পথ (মাইক/স্পিকার চেনা গেল কিনা) */
        kprintf("[usb] audio: feature unit %d = %s\n", d->au_fu[i],
                d->au_fu_kind[i] == 1 ? (d->au_fu_vch[i] ? "microphone (volume)" : "microphone (no volume)") :
                d->au_fu_kind[i] == 2 ? "speaker" : "unknown path (0 dB)");
    au_apply_mic(d, 1);                          /* ৩৬থ */
}

static void au_set_rate(struct usb_dev *d, struct au_stream *s)
{
    if (d->au_uac2) {                            /* UAC2: clock source-এ (AudioControl interface), ৪ বাইট */
        uint8_t f[4] = { (uint8_t)s->rate, (uint8_t)(s->rate >> 8), (uint8_t)(s->rate >> 16), (uint8_t)(s->rate >> 24) };
        if (s->clock) control(d, 0x21, 0x01, 0x0100, (uint16_t)((s->clock << 8) | d->au_ac_if), 4, f);
    } else if (s->freqctl) {                     /* UAC1: SET_CUR SAMPLING_FREQ (endpoint), ৩ বাইট */
        uint8_t f[3] = { (uint8_t)s->rate, (uint8_t)(s->rate >> 8), (uint8_t)(s->rate >> 16) };
        control(d, 0x22, 0x01, 0x0100, s->ep_addr, 3, f);
    }
}

static void au_start(struct usb_dev *d, struct au_stream *s)
{
    struct usb_ep *ep = &d->ep[s->dci];
    if (d->au_uac2) au_set_rate(d, s);
    if (control(d, 0x01, 11, (uint16_t)s->alt, (uint16_t)s->as_if, 0, NULL) < 0) {   /* SET_INTERFACE */
        s->err++;
        s->want = 0;
        kprintf("[usb] audio: the device refused interface %d alt %d\n", s->as_if, s->alt);
        return;
    }
    if (!d->au_uac2) au_set_rate(d, s);
    s->deq = (int)ep->ring.enq;
    s->inflight = 0;
    s->acc = 0;
    s->qframes = 0;
    if (s->in && d == au_mic) au_rpos = au_wr << 16;
    s->last_ev = timer_uptime_ms();
    s->running = 1;
    s->starts++;
    au_topup(d, s);
}

static void au_stop(struct usb_dev *d, struct au_stream *s)
{
    s->running = 0;
    stop_ep(d, s->dci);                          /* Stop Endpoint + dequeue = enq */
    s->inflight = 0;
    s->qframes = 0;
    s->deq = (int)d->ep[s->dci].ring.enq;
    control(d, 0x01, 11, 0, (uint16_t)s->as_if, 0, NULL);   /* alt 0 = bandwidth ছেড়ে দেওয়া */
}

/* usbd (hc->lock ধরা): চালু/থামা, আর ঘটনা না এলে আবার শুরু */
static void au_service_hc(struct xhci *hc)
{
    int i, k;
    uint64_t now = timer_uptime_ms();
    for (i = 0; i < MAX_DEVS; i++) {
        struct usb_dev *d = &devs[i];
        if (!d->used || d->gone || d->hc != hc || d->kind != 4) continue;
        if (au_mic_dirty && d == au_mic) { au_mic_dirty = 0; au_apply_mic(d, 0); }   /* ৩৬থ: Mic স্লাইডার */
        for (k = 0; k < 2; k++) {
            struct au_stream *s = &d->aus[k];
            if (!s->dci) continue;
            if (s->running && s->in && now - au_last_read > 3000) s->want = 0;      /* কেউ পড়ছে না */
            if (s->running && !s->in && now > d->au_tone_until + 300 &&
                (d != au_spk || !ao_route_usb || (ao_rd >= ao_wr && now - ao_last_write > 3000)))
                s->want = 0;                                                       /* কিছু বাজানোর নেই */
            if (s->want && !s->running) au_start(d, s);
            else if (!s->want && s->running) au_stop(d, s);
            else if (s->running && now - s->last_ev > 250) {   /* ঘটনা আসছে না — নতুন করে */
                s->err++;
                au_stop(d, s);
                au_start(d, s);
            }
        }
    }
}

/* UAC1-এর rate তালিকা থেকে বাছাই: ৪৮০০০ > ৪৪১০০ > ৪৮০০০-এর নিচে সবচেয়ে বড় */
static uint32_t au_pick_rate(const uint32_t *r, int n, int cont, uint32_t rmin, uint32_t rmax)
{
    int k;
    uint32_t best = 0;
    if (cont) return 48000 < rmin ? rmin : 48000 > rmax ? rmax : 48000;
    for (k = 0; k < n; k++) if (r[k] == 48000) return 48000;
    for (k = 0; k < n; k++) if (r[k] == 44100) return 44100;
    for (k = 0; k < n; k++) if (r[k] <= 48000 && r[k] > best) best = r[k];
    return best ? best : (n ? r[0] : 0);
}

/* UAC2: clock-এর RANGE (wNumSubRanges, তারপর প্রতিটায় min/max/res ৪ বাইট করে) থেকে বাছাই */
static uint32_t au2_pick_rate(struct usb_dev *d, int clock)
{
    uint8_t b[2 + 12 * 8];
    uint16_t wi = (uint16_t)((clock << 8) | d->au_ac_if);
    uint32_t mn[8], mx[8], rs[8], best = 0, want[2] = { 48000, 44100 };
    int n, k, w;
    if (!clock || control(d, 0xA1, 0x02, 0x0100, wi, 2, b) < 0) return 48000;
    n = b[0] | (b[1] << 8);
    if (n < 1) return 48000;
    if (n > 8) n = 8;
    if (control(d, 0xA1, 0x02, 0x0100, wi, (uint16_t)(2 + 12 * n), b) < 0) return 48000;
    for (k = 0; k < n; k++) {
        const uint8_t *q = b + 2 + 12 * k;
        mn[k] = (uint32_t)(q[0] | (q[1] << 8) | (q[2] << 16) | ((uint32_t)q[3] << 24));
        mx[k] = (uint32_t)(q[4] | (q[5] << 8) | (q[6] << 16) | ((uint32_t)q[7] << 24));
        rs[k] = (uint32_t)(q[8] | (q[9] << 8) | (q[10] << 16) | ((uint32_t)q[11] << 24));
    }
    for (w = 0; w < 2; w++)
        for (k = 0; k < n; k++)
            if (want[w] >= mn[k] && want[w] <= mx[k] && (!rs[k] || (want[w] - mn[k]) % rs[k] == 0)) return want[w];
    for (k = 0; k < n; k++) if (mn[k] <= 48000 && mn[k] > best) best = mn[k];
    return best ? best : mn[0];
}

/* config descriptor থেকে দুই দিকের সবচেয়ে ভালো AudioStreaming alt (১৬-বিট, ৪৮/৪৪.১ kHz, ≤২ চ্যানেল)।
 * UAC2-তে terminal → clock (selector/multiplier পেরিয়ে আসল clock source) */
static int au_parse(struct usb_dev *d, const uint8_t *cfg, int total)
{
    int off, cur_if = -1, cur_alt = 0, cur_cls = 0, cur_sub = 0, k, best[2] = { -1, -1 };
    int pcm = 0, ch = 0, sub = 0, bits = 0, epaddr = 0, epattr = 0, mpsr = 0, ivl = 0, fctl = 0, nr = 0, cont = 0, link = 0;
    uint32_t rates[16], rmin = 0, rmax = 0;
    uint8_t term_id[16], term_clk[16], ent_id[16], ent_type[16], ent_src[16];
    int nterm = 0, nent = 0;
    uint8_t it_id[8], ot_src[8], fu_src[4];   /* ৩৬থ: কোন Feature Unit মাইকের, কোনটা স্পিকারের */
    uint16_t it_type[8], ot_type[8];
    int nit = 0, not_ = 0;
    for (off = 0;; off += cfg[off]) {
        int end = off + 2 > total || cfg[off] < 2 || off + cfg[off] > total;
        const uint8_t *p = end ? NULL : cfg + off;
        if (end || p[1] == 4) {                  /* আগের alt শেষ — বিচার */
            if (cur_cls == 1 && cur_sub == 2 && cur_alt > 0 && pcm && epaddr && (epattr & 3) == 1 &&
                ch >= 1 && ch <= 8 && sub >= 2 && sub <= 4 && mpsr > 0) {
                uint32_t rate = d->au_uac2 ? 48000 : au_pick_rate(rates, nr, cont, rmin, rmax);
                int in = (epaddr & 0x80) != 0, di = in ? 0 : 1;
                int score = (sub == 2 ? 100 : 0) + (rate == 48000 ? 50 : rate == 44100 ? 40 : 0) + (ch <= 2 ? 20 : 0);
                if (rate && score > best[di]) {
                    struct au_stream *s = &d->aus[di];
                    best[di] = score;
                    s->as_if = cur_if; s->alt = cur_alt; s->in = in; s->link = link;
                    s->ep_addr = (uint8_t)epaddr; s->mps_raw = (uint16_t)mpsr; s->ivl_b = ivl;
                    s->ch = ch; s->sub = sub; s->bits = bits; s->rate = (int)rate;
                    s->freqctl = fctl || nr > 1 || cont;
                }
            }
            if (end) break;
            cur_if = p[2]; cur_alt = p[3]; cur_cls = p[5]; cur_sub = p[6];
            if (cur_cls == 1 && (cur_sub == 1 || cur_sub == 2) && p[7] == 0x20) d->au_uac2 = 1;
            if (cur_cls == 1 && cur_sub == 1) d->au_ac_if = cur_if;
            pcm = ch = sub = bits = epaddr = epattr = mpsr = ivl = fctl = nr = cont = link = 0;
            continue;
        }
        if (cur_cls != 1) continue;
        if (p[1] == 0x24 && cur_sub == 1) {      /* ৩৬থ: terminal-এর ধরন (UAC1 আর UAC2-তে একই জায়গায়) */
            if (p[2] == 2 && p[0] >= 8 && nit < 8) { it_id[nit] = p[3]; it_type[nit++] = (uint16_t)(p[4] | (p[5] << 8)); }
            else if (p[2] == 3 && p[0] >= 8 && not_ < 8) {
                ot_type[not_] = (uint16_t)(p[4] | (p[5] << 8)); ot_src[not_++] = p[7];
            } else if (p[2] == 6 && p[0] >= 6 && d->au_nfu < 4) fu_src[d->au_nfu] = p[4];
        }
        if (p[1] == 0x24 && cur_sub == 1) {      /* AudioControl-এর অংশ */
            if (p[2] == 6 && p[0] >= 6) {        /* FEATURE_UNIT */
                if (d->au_nfu < 4) d->au_fu[d->au_nfu++] = p[3];
            } else if (p[2] == 2 && d->au_uac2 && p[0] >= 17 && nterm < 16) {    /* UAC2 INPUT_TERMINAL */
                term_id[nterm] = p[3]; term_clk[nterm++] = p[7];
            } else if (p[2] == 3 && d->au_uac2 && p[0] >= 12 && nterm < 16) {    /* UAC2 OUTPUT_TERMINAL */
                term_id[nterm] = p[3]; term_clk[nterm++] = p[8];
            } else if (d->au_uac2 && p[2] >= 0x0A && p[2] <= 0x0C && p[0] >= 6 && nent < 16) {   /* clock */
                ent_id[nent] = p[3];
                ent_type[nent] = p[2];
                ent_src[nent++] = p[2] == 0x0B ? p[5] : p[2] == 0x0C ? p[4] : 0;   /* selector: প্রথম পিন */
            }
        } else if (p[1] == 0x24 && cur_sub == 2 && p[2] == 1) {                   /* AS_GENERAL */
            if (d->au_uac2 && p[0] >= 16) {
                link = p[3];
                pcm = p[5] == 1 && (p[6] & 1);   /* Format Type I, bmFormats-এ PCM */
                ch = p[10];
            } else if (!d->au_uac2 && p[0] >= 7) {
                link = p[3];
                pcm = (p[5] | (p[6] << 8)) == 1;
            }
        } else if (p[1] == 0x24 && cur_sub == 2 && p[2] == 2 && p[3] == 1) {      /* FORMAT_TYPE I */
            if (d->au_uac2 && p[0] >= 6) {
                sub = p[4]; bits = p[5];
            } else if (!d->au_uac2 && p[0] >= 8) {
                ch = p[4]; sub = p[5]; bits = p[6];
                if (p[7] == 0 && p[0] >= 14) {
                    cont = 1;
                    rmin = (uint32_t)(p[8] | (p[9] << 8) | (p[10] << 16));
                    rmax = (uint32_t)(p[11] | (p[12] << 8) | (p[13] << 16));
                } else {
                    for (k = 0; k < p[7] && nr < 16 && 8 + 3 * k + 2 < p[0]; k++)
                        rates[nr++] = (uint32_t)(p[8 + 3 * k] | (p[9 + 3 * k] << 8) | (p[10 + 3 * k] << 16));
                }
            }
        } else if (p[1] == 5 && cur_sub == 2 && p[0] >= 7 && (p[3] & 3) == 1 && ((p[3] >> 4) & 3) != 1 && !epaddr) {
            epaddr = p[2]; epattr = p[3]; mpsr = p[4] | (p[5] << 8); ivl = p[6];   /* data endpoint */
        } else if (p[1] == 0x25 && cur_sub == 2 && p[2] == 1 && p[0] >= 4) {
            fctl = p[3] & 1;                     /* UAC1 CS endpoint: sampling frequency control */
        }
    }
    for (k = 0; k < 2 && d->au_uac2; k++) {      /* UAC2: stream-এর terminal → clock source */
        struct au_stream *s = &d->aus[k];
        int t, hop, c = 0;
        if (best[k] < 0) continue;
        for (t = 0; t < nterm; t++) if (term_id[t] == s->link) c = term_clk[t];
        for (hop = 0; hop < 4 && c; hop++) {
            int e, found = 0;
            for (e = 0; e < nent; e++) {
                if (ent_id[e] != c) continue;
                found = 1;
                if (ent_type[e] == 0x0A) hop = 4;          /* আসল clock source */
                else c = ent_src[e];
            }
            if (!found) break;
        }
        s->clock = c;
    }
    for (k = 0; k < d->au_nfu; k++) {            /* ৩৬থ: মাইক (Input Terminal মাইক / USB streaming-এ যায়) না স্পিকার */
        int t;
        d->au_fu_kind[k] = 0;
        for (t = 0; t < nit; t++)
            if (it_id[t] == fu_src[k]) d->au_fu_kind[k] = it_type[t] == 0x0101 ? 2 : 1;
        for (t = 0; t < not_; t++)
            if (ot_src[t] == d->au_fu[k]) d->au_fu_kind[k] = ot_type[t] == 0x0101 ? 1 : 2;
    }
    return best[0] >= 0 || best[1] >= 0;
}

/* একটা stream-এর endpoint আর বাফার */
static int au_setup_stream(struct usb_dev *d, struct au_stream *s)
{
    uint32_t pages, us;
    uint64_t bytes;
    int dci, b = s->ivl_b ? s->ivl_b : 1;
    big_ring_next = !s->in && d->speed >= 3 && b <= 3;     /* ৪৩খ: এক ঘর ১ ms-এর কম */
    dci = add_endpoint(d, s->ep_addr, 1, s->mps_raw, (uint8_t)s->ivl_b);
    big_ring_next = 0;
    if (dci < 0) return dci;
    s->slots = (int)d->ep[dci].ring.trbs - 1;
    s->dci = dci;
    s->ivl = d->speed >= 3 ? b - 1 : b - 1 + 3;           /* 125 µs-এর ঘাত (add_endpoint-এর মতো) */
    if (s->ivl > 15) s->ivl = 15;
    s->mps = (s->mps_raw & 0x7FF) * (d->speed == 3 ? ((s->mps_raw >> 11) & 3) + 1 : 1);
    s->stride = 64;
    while (s->stride < (uint32_t)s->mps) s->stride <<= 1;
    bytes = (uint64_t)s->slots * s->stride;
    pages = (uint32_t)((bytes + (uint64_t)s->slots * 3 + VMM_PAGE_SIZE - 1) / VMM_PAGE_SIZE);   /* ৪৩খ: শেষে slen, qioc */
    s->buf_phys = dma(d->hc, pages);
    s->buf_pages = pages;                                  /* ধাপ ৪১শ */
    if (!s->buf_phys) return -ENOMEM;
    s->buf = (uint8_t *)pmm_phys_to_virt(s->buf_phys);
    s->slen = (uint16_t *)(void *)(s->buf + bytes);        /* stride ৬৪-এর গুণ — সাজানো */
    s->qioc = (uint8_t *)(s->slen + s->slots);
    us = 125u << s->ivl;                                   /* একটা TRB কত µs */
    s->target = (int)(AU_AHEAD_MS * 1000 / us);            /* ~৬৪ ms সামনে */
    s->deep = (int)(AU_DEEP_MS * 1000 / us);               /* ৪৩খ: গান — ~২০০ ms (125 µs-এর ঘরে ~১২০) */
    if (s->target < 8) s->target = 8;
    if (s->deep < 8) s->deep = 8;
    b = s->slots - s->slots / 16;                          /* ৪৩খ: আগে সবসময় ২০০ */
    if (s->target > b) s->target = b;
    if (s->deep > b) s->deep = b;
    s->ioc_every = us >= 1000 ? 1 : (int)(1000 / us);      /* ~১ ms-এ একটা ঘটনা */
    return 0;
}

/* বাছাই করা মাইক/স্পিকার আর নেই — অন্য কোনো USB অডিও ডিভাইস থাকলে সেটা */
static void au_pick_default(void)
{
    int i;
    if (!au_mic) for (i = 0; i < MAX_DEVS && !au_mic; i++)
        if (devs[i].used && !devs[i].gone && devs[i].kind == 4 && devs[i].aus[0].dci) au_mic = &devs[i];
    if (!au_spk) for (i = 0; i < MAX_DEVS && !au_spk; i++)
        if (devs[i].used && !devs[i].gone && devs[i].kind == 4 && devs[i].aus[1].dci) au_spk = &devs[i];
}

/* enumerate থেকে (SET_CONFIGURATION-এর পরে) */
static int au_setup(struct usb_dev *d)
{
    int k, ok = 0;
    if (d->au_uac2) {                            /* UAC2: rate clock থেকে; একই clock হলে একই rate */
        for (k = 0; k < 2; k++) {
            struct au_stream *s = &d->aus[k];
            if (!s->ep_addr) continue;
            if (k == 1 && d->aus[0].ep_addr && d->aus[0].clock == s->clock) s->rate = d->aus[0].rate;
            else s->rate = (int)au2_pick_rate(d, s->clock);
        }
    }
    for (k = 0; k < 2; k++) {
        struct au_stream *s = &d->aus[k];
        if (!s->ep_addr) continue;
        if (au_setup_stream(d, s) < 0) {
            kprintf("[usb] audio: %s stream could not be set up\n", k ? "speaker" : "microphone");
            s->dci = 0;
            continue;
        }
        ok = 1;
    }
    if (!ok) return -EIO;
    au_setup_controls(d);
    if (d->aus[0].dci && !au_mic) { au_mic = d; au_need_dsp = 1; }
    if (d->aus[1].dci && !au_spk) { au_spk = d; au_need_dsp = 1; }
    return 0;
}

/* ---- hda.c (/dev/dsp) আর kmon-এর জন্য: রেকর্ড ---- */
int uaudio_mic_present(void) { return au_mic != NULL; }

void uaudio_flush(void)
{
    au_rpos = au_wr << 16;
}

uint64_t uaudio_avail_bytes(int rate, int channels)
{
    uint64_t rp = au_rpos;
    return uaudio_avail_at(&rp, rate, channels);
}

uint64_t uaudio_pos_now(void) { return au_wr << 16; }   /* ধাপ ৩৬ষ: নতুন পাঠক এখান থেকে */

uint64_t uaudio_avail_at(const uint64_t *rp, int rate, int channels)
{
    struct usb_dev *d = au_mic;
    uint64_t wr = au_wr, i = *rp >> 16;
    if (!d || !d->aus[0].running || rate <= 0 || wr <= i + 1) return 0;
    return (wr - i - 1) * (uint64_t)rate / (uint64_t)d->aus[0].rate * (channels == 1 ? 2u : 4u);
}

/* /dev/dsp read: মাইকের ring থেকে চাওয়া rate/channels-এ (রৈখিক interpolation), gain ৫০ = ১× */
int64_t uaudio_read(void *buf, size_t len, int rate, int channels, int gain)
{
    uint64_t rp = au_rpos;
    int64_t r = uaudio_read_at(&rp, buf, len, rate, channels, gain);
    au_rpos = rp;
    return r;
}

/* ধাপ ৩৬ষ: একই, কিন্তু পাঠকের নিজের অবস্থান rp থেকে (আগে সবার একটাই au_rpos — দুজন পড়লে অর্ধেক-অর্ধেক) */
int64_t uaudio_read_at(uint64_t *rpp, void *buf, size_t len, int rate, int channels, int gain)
{
    uint64_t au_rpos = *rpp;                     /* নিচের কোড আগের মতোই এই নামে পড়ে */
    uint8_t *dst = (uint8_t *)buf;
    size_t done = 0;
    unsigned fb = channels == 1 ? 2u : 4u;
    struct usb_dev *d = au_mic;
    struct au_stream *s;
    uint64_t wait0, step;
    if (!d) return -ENODEV;
    s = &d->aus[0];
    if (rate < 4000) rate = 48000;
    len -= len % fb;
    if (!len) return 0;
    au_last_read = timer_uptime_ms();
    if (!s->running && !s->want) {
        s->want = 1;
        sched_wq_wake(&usb_wq);                  /* usbd জাগুক — চালু করবে */
    }
    step = ((uint64_t)s->rate << 16) / (uint64_t)rate;
    wait0 = timer_uptime_ms();
    while (done < len) {
        uint64_t wr = au_wr;
        if (au_mic != d) break;                  /* খুলে নেওয়া হলো */
        if ((au_rpos >> 16) > wr) au_rpos = wr << 16;          /* ৩৬ষ: stream আবার শুরু হয়েছে */
        if (wr > (au_rpos >> 16) + AU_RING_FRAMES - 2048) {    /* পিছিয়ে পড়েছে — পুরোনোটা বাদ */
            au_rpos = (wr - AU_RING_FRAMES / 2) << 16;
            au_overruns++;
        }
        if ((au_rpos >> 16) + 1 >= wr) {
            if (done >= 4096) break;             /* যতটা আছে দিয়ে দেওয়া */
            if (sched_should_abort()) { *rpp = au_rpos; return done ? (int64_t)done : -EINTR; }
            if (timer_uptime_ms() - wait0 > 2500) {
                kprintf("[usb] microphone \"%s\" sends no sound\n", d->product[0] ? d->product : "?");
                *rpp = au_rpos;
                return done ? (int64_t)done : -EIO;
            }
            au_last_read = timer_uptime_ms();
            if (!s->want) { s->want = 1; sched_wq_wake(&usb_wq); }
            sched_sleep_ms(4);
            continue;
        }
        wait0 = timer_uptime_ms();
        while (done < len && (au_rpos >> 16) + 1 < wr) {
            uint64_t k = au_rpos >> 16;
            int64_t fr = (int64_t)(au_rpos & 0xFFFF);
            const int16_t *a = &au_ring[(k % AU_RING_FRAMES) * 2], *b = &au_ring[((k + 1) % AU_RING_FRAMES) * 2];
            int32_t l = (int32_t)(a[0] + (((int64_t)b[0] - a[0]) * fr >> 16));
            int32_t r = (int32_t)(a[1] + (((int64_t)b[1] - a[1]) * fr >> 16));
            l = l * gain / 50;
            r = r * gain / 50;
            if (l > 32767) l = 32767;
            if (l < -32768) l = -32768;
            if (r > 32767) r = 32767;
            if (r < -32768) r = -32768;
            if (channels == 1) {
                int16_t m = (int16_t)((l + r) / 2);
                memcpy(dst + done, &m, 2);
                done += 2;
            } else {
                int16_t lr[2] = { (int16_t)l, (int16_t)r };
                memcpy(dst + done, lr, 4);
                done += 4;
            }
            au_rpos += step;
        }
    }
    au_last_read = timer_uptime_ms();
    *rpp = au_rpos;
    return (int64_t)done;
}

/* ---- ধাপ ৩৪ঘ: বাজানো (/dev/dsp write → USB স্পিকার/হেডসেট) ---- */
int uaudio_out_active(void) { return bta_live() || (au_spk != NULL && ao_route_usb); }   /* ৩৫গ: Bluetooth আগে */

int uaudio_route(int usb)                        /* kmon: 1 = USB, 0 = HDA, −1 = শুধু জানা */
{
    if (usb >= 0) ao_route_usb = usb ? 1 : 0;
    return ao_route_usb;
}

static int ao_dev_rate(void)
{
    struct usb_dev *d = au_spk;
    int r = d ? *(volatile int *)&d->aus[1].rate : 0;   /* ধাপ ৪১গ: একবার পড়া (BKL ছাড়াও ডাকা হয়) */
    return r > 0 ? r : 48000;
}

uint64_t uaudio_out_space(int rate, int channels)
{
    uint64_t fill = ao_wr - ao_rd, fr;
    unsigned fb = channels == 1 ? 2u : 4u;
    if (bta_on) return bta_space(rate, channels);   /* ধাপ ৩৫গ */
    if (!au_spk || rate <= 0) return 0;
    fr = fill + 64 >= ao_limit ? 0 : ao_limit - fill - 64;
    return fr * (uint64_t)rate / (uint64_t)ao_dev_rate() * fb;
}

uint64_t uaudio_out_delay(int rate, int channels)  /* GETODELAY: জমা + যন্ত্রে পাঠানো অথচ না-বাজা */
{
    struct usb_dev *d = au_spk;
    unsigned fb = channels == 1 ? 2u : 4u;
    uint64_t rd;
    if (bta_on) return bta_delay(rate, channels);   /* ধাপ ৩৫গ */
    if (!d || rate <= 0) return 0;
    rd = ao_rd;                                  /* ধাপ ৪১গ: আগে rd — উল্টো হলে BKL ছাড়া বিয়োগফল ঋণাত্মক হতে পারত */
    return (ao_wr - rd + d->aus[1].qframes) * (uint64_t)rate / (uint64_t)ao_dev_rate() * fb;
}

uint64_t uaudio_out_played(int rate, int channels)  /* GETOPTR */
{
    unsigned fb = channels == 1 ? 2u : 4u;
    if (bta_on) return bta_played(rate, channels);  /* ধাপ ৩৫গ */
    if (!au_spk || rate <= 0) return 0;
    return ao_rd * (uint64_t)rate / (uint64_t)ao_dev_rate() * fb;
}

void uaudio_out_flush(void)                      /* RESET: জমা শব্দ বাদ, দেরির সীমা আগের মতো */
{
    ao_rd = ao_wr;
    ao_hush = 1;                                 /* ৪৩খ: যন্ত্রের ring-এ দেওয়া অংশও (পরের ঘটনায়, ~১ ms) */
    ao_have_prev = 0;
    ao_limit = AO_RING_FRAMES - 256;
    if (bta_on) { bta_rd = bta_wr; bta_have_prev = 0; bta_limit = BTA_RING_FRAMES / 2; }   /* ধাপ ৩৫গ */
}

void uaudio_out_latency(uint32_t bytes, int rate, int channels)   /* SETFRAGMENT */
{
    unsigned fb = channels == 1 ? 2u : 4u;
    uint64_t fr, minf;
    if (rate <= 0) return;
    bta_latency(bytes, rate, channels);              /* ধাপ ৩৫গ: Bluetooth-এর নিজের সীমাও */
    fr = (uint64_t)bytes / fb * (uint64_t)ao_dev_rate() / (uint64_t)rate;
    minf = (uint64_t)ao_dev_rate() * 85 / 1000;  /* hda-র মতো: ৮৫ ms-এর কম নয় */
    if (fr < minf) fr = minf;
    if (fr > AO_RING_FRAMES - 256) fr = AO_RING_FRAMES - 256;
    ao_limit = (uint32_t)fr;
}

/* ধাপ ৪৩খ: যন্ত্রে এখন কত ms শব্দ জমা (Bluetooth-এ স্পিকারের নিজের দেরি বাদে) */
uint32_t uaudio_out_queued_ms(void)
{
    uint64_t rd;
    if (bta_on) { rd = bta_rd; return (uint32_t)((bta_wr - rd) * 1000 / (uint64_t)bta_rate); }
    rd = ao_rd;
    return au_spk ? (uint32_t)((ao_wr - rd + au_spk->aus[1].qframes) * 1000 / (uint64_t)ao_dev_rate()) : 0;
}

void uaudio_out_deep(int on) { ao_deep = on; }   /* ধাপ ৪৩খ: sndmix — এখন শুধু গান (লম্বা জমা চাওয়া প্রোগ্রাম) বাজছে */

void uaudio_out_drain(void)                      /* SYNC: জমা সব বাজা পর্যন্ত (৩ s সীমা) */
{
    uint64_t end = timer_uptime_ms() + 3000;
    if (bta_on) { bta_drain(); return; }             /* ধাপ ৩৫গ */
    while (au_spk && ao_rd < ao_wr && timer_uptime_ms() < end && !sched_should_abort()) sched_sleep_ms(5);
    if (au_spk && au_spk->aus[1].qframes) sched_sleep_ms(ao_deep ? AU_DEEP_MS + 6 : 70);   /* যন্ত্রের ~৬৪ ms (৪৩খ: গানে বেশি) */
}

/* /dev/dsp write: চাওয়া rate/channels থেকে ডিভাইসের rate-এ (রৈখিক interpolation), volume hda-র মতো */
int64_t uaudio_write(const void *buf, size_t len, int rate, int channels, int vol_l, int vol_r)
{
    const uint8_t *src = (const uint8_t *)buf;
    size_t done = 0;
    unsigned fb = channels == 1 ? 2u : 4u;
    struct usb_dev *d = au_spk;
    struct au_stream *s;
    uint32_t step, maxout;
    int gl = vol_l * vol_l * 32768 / 10000, gr = vol_r * vol_r * 32768 / 10000;
    uint64_t moved_at = timer_uptime_ms(), last_rd = ao_rd;
    if (bta_live()) return bta_write(buf, len, rate, channels, vol_l, vol_r);   /* ধাপ ৩৫গ */
    if (!d) return -ENODEV;
    s = &d->aus[1];
    ao_gl = gl;                                  /* ৪৩খ: লাগানো হয় au_queue_one-এ */
    ao_gr = gr;
    if (rate < 4000) rate = 48000;
    len -= len % fb;
    if (rate != ao_src_rate || channels != ao_src_ch) {
        ao_have_prev = 0;
        ao_src_rate = rate;
        ao_src_ch = channels;
    }
    step = (uint32_t)(((uint64_t)rate << 16) / (uint64_t)s->rate);
    if (!step) step = 1;
    maxout = 65536 / step + 2;
    ao_last_write = timer_uptime_ms();
    if (!s->running && !s->want) { s->want = 1; sched_wq_wake(&usb_wq); }
    while (done < len) {
        int16_t in[2] = { 0, 0 };
        int32_t l, r;
        if (au_spk != d) break;                  /* খুলে নেওয়া হলো — পরের write HDA-তে */
        if (ao_wr - ao_rd + maxout > ao_limit) { /* ভরা — স্পিকার নেওয়া পর্যন্ত অপেক্ষা */
            uint64_t now = timer_uptime_ms();
            if (ao_rd != last_rd) { last_rd = ao_rd; moved_at = now; }
            if (sched_should_abort()) return done ? (int64_t)done : -EINTR;
            if (now - moved_at > 2500) {
                kprintf("[usb] speaker \"%s\" takes no sound\n", d->product[0] ? d->product : "?");
                return done ? (int64_t)done : -EIO;
            }
            ao_last_write = now;
            if (!s->want) { s->want = 1; sched_wq_wake(&usb_wq); }
            sched_sleep_ms(4);
            continue;
        }
        memcpy(in, src + done, fb);
        l = in[0];
        r = channels == 1 ? in[0] : in[1];
        done += fb;
        if (!ao_have_prev) {
            ao_prev[0] = l;
            ao_prev[1] = r;
            ao_have_prev = 1;
            ao_pos = 0;
            continue;
        }
        while (ao_pos < 65536) {                 /* আগের আর এই ফ্রেমের মাঝে ডিভাইসের ফ্রেমগুলো */
            uint32_t w = (uint32_t)(ao_wr % AO_RING_FRAMES);
            ao_ring[w * 2] = (int16_t)(ao_prev[0] + (((int64_t)(l - ao_prev[0]) * ao_pos) >> 16));
            ao_ring[w * 2 + 1] = (int16_t)(ao_prev[1] + (((int64_t)(r - ao_prev[1]) * ao_pos) >> 16));
            ao_wr = ao_wr + 1;
            ao_pos += step;
        }
        ao_pos -= 65536;
        ao_prev[0] = l;
        ao_prev[1] = r;
    }
    ao_last_write = timer_uptime_ms();
    return (int64_t)done;
}

/* kmon uaudio tone [ms]: USB স্পিকারে ৪৪০ Hz (পরীক্ষা) */
int uaudio_tone(int ms)
{
    struct usb_dev *d = au_spk;
    if (!d) return -ENODEV;
    d->au_tone_ph = 0;
    d->au_tone_until = timer_uptime_ms() + (uint64_t)(ms > 0 ? ms : 1000);
    d->aus[1].want = 1;
    sched_wq_wake(&usb_wq);
    return 0;
}

static void au_stat_dump(void)
{
    int i, k;
    for (i = 0; i < MAX_DEVS; i++) {
        struct usb_dev *d = &devs[i];
        if (!d->used || d->gone || d->kind != 4) continue;
        kprintf("audio \"%s\" (USB Audio Class %d):\n", d->product[0] ? d->product : "?", d->au_uac2 ? 2 : 1);
        for (k = 0; k < 2; k++) {
            struct au_stream *s = &d->aus[k];
            if (!s->dci) continue;
            kprintf("  %s%s: %d Hz, %d ch, %d-bit, interface %d alt %d, %s\n", k ? "speaker" : "microphone",
                    (k ? d == au_spk : d == au_mic) ? " (in use)" : "", s->rate, s->ch, s->bits, s->as_if, s->alt,
                    s->running ? "running" : "stopped");
            kprintf("    starts %llu, packets %llu (short %llu), frames %llu, missed %llu, errors %llu, %s %llu\n",
                    (unsigned long long)s->starts, (unsigned long long)s->pkts, (unsigned long long)s->nshort,
                    (unsigned long long)s->frames, (unsigned long long)s->missed, (unsigned long long)s->err,
                    k ? "underruns" : "overruns",
                    (unsigned long long)(k ? (d == au_spk ? ao_underruns : 0) : (d == au_mic ? au_overruns : 0)));
            kprintf("    one packet %u us, sound kept ahead: %u ms, for music %u ms, now %u ms\n", 125u << s->ivl,   /* ৪৩খ */
                    (unsigned)s->target * (125u << s->ivl) / 1000, (unsigned)s->deep * (125u << s->ivl) / 1000,
                    (unsigned)s->inflight * (125u << s->ivl) / 1000);
        }
    }
    if (au_spk) kprintf("  playback goes to: %s (kmon: uaudio route usb|hda)\n", ao_route_usb ? "USB" : "HD Audio");
}

/* ================= ডিভাইস চেনা ================= */

static const char *speed_name(int s)
{
    return s == 1 ? "12 Mb/s" : s == 2 ? "1.5 Mb/s" : s == 3 ? "480 Mb/s" : s == 4 ? "5 Gb/s" : s >= 5 ? "10 Gb/s" : "?";
}

static int port_reset(struct xhci *hc, int p)
{
    uint32_t v = r32(hc->op, OP_PORTSC(p));
    uint64_t end;
    if (!(v & PORTSC_CCS)) return -ENODEV;
    if (v & PORTSC_PED) return 0;                /* USB 3: নিজেই চালু */
    w32(hc->op, OP_PORTSC(p), (v & ~(PORTSC_CHANGE | PORTSC_PED)) | PORTSC_PR);
    end = timer_uptime_ms() + 500;
    while (!(r32(hc->op, OP_PORTSC(p)) & PORTSC_PRC)) {
        if (timer_uptime_ms() > end) return -ETIMEDOUT;
        cpu_pause();
    }
    v = r32(hc->op, OP_PORTSC(p));
    w32(hc->op, OP_PORTSC(p), (v & ~(PORTSC_CHANGE | PORTSC_PED)) | PORTSC_PRC);
    timer_sleep_ms(20);
    return (r32(hc->op, OP_PORTSC(p)) & PORTSC_PED) ? 0 : -EIO;
}

static void utf16_to_ascii(char *out, size_t size, const uint8_t *s, int bytes)
{
    size_t o = 0;
    int i;
    for (i = 2; i + 1 < bytes && o + 1 < size; i += 2) {
        if (!s[i] && !s[i + 1]) break;           /* ধাপ ৩৮ণ: কিছু ডিভাইস নামের পরে শূন্য দিয়ে ভরায় */
        out[o++] = (s[i + 1] || s[i] < 32 || s[i] > 126) ? '?' : (char)s[i];
    }
    /* ধাপ ৩৮ণ: শেষের অচেনা অক্ষর আর ফাঁকা বাদ ("USB Hub 2.0????" → "USB Hub 2.0"); মাঝখানেরগুলো থাকে */
    while (o && (out[o - 1] == '?' || out[o - 1] == ' ')) o--;
    out[o] = '\0';
}

/* ধাপ ৩৪ক: "3" (root port) বা "3.2" (hub 3-এর পোর্ট 2), "3.2.1" … */
static void port_label(const struct usb_dev *d, char *out, size_t n)
{
    if (d->parent) {
        char up[24];
        port_label(d->parent, up, sizeof(up));
        ksnprintf(out, n, "%s.%d", up, d->hub_port);
    } else {
        ksnprintf(out, n, "%d", d->port);
    }
}

static int hub_setup(struct usb_dev *d);
static void detach_dev(struct xhci *hc, struct usb_dev *d);

/* ধাপ ৪১শ: খোলা যন্ত্রের context, ring আর বাফার ফেরত (আগে প্রতিবার খুললে এগুলো হারাত)। hc->lock ধরা, d->gone,
 * আর Disable Slot সফল হওয়ার পরেই — নইলে controller তখনো এখানে লিখতে পারে, তখন হারানোই নিরাপদ।
 * পেন ড্রাইভের ডেটার বাফার (buf) এখানে নয়: সেটা ডিস্কের নাম ছাড়ার সময় */
static void free_dma(uint64_t *phys, uint64_t pages)
{
    if (*phys) pmm_free_pages(*phys, pages);
    *phys = 0;
}

static void free_ring(struct ring *r)            /* ধাপ ৪৩খ: বড় ring-এর আসল জায়গা আলাদা */
{
    free_dma(&r->mem, r->pages);
    r->phys = 0;
}

static void dev_free_dma(struct usb_dev *d)
{
    int i;
    free_ring(&d->ep0.ring);
    for (i = 0; i < 32; i++) {
        free_ring(&d->ep[i].ring);
        free_dma(&d->ep[i].sca_phys, 1);
    }
    free_dma(&d->out_phys, 1);
    free_dma(&d->in_phys, 1);
    free_dma(&d->ctl_phys, 1);
    free_dma(&d->bt_buf_phys, 3);
    free_dma(&d->wl_buf_phys, (WL_RXBUF + 16384) / 4096);
    for (i = 0; i < 2; i++) free_dma(&d->aus[i].buf_phys, d->aus[i].buf_pages);
    free_dma(&d->un_mem, d->un_pages);           /* ধাপ ৪১ষ */
    d->un_buf = d->un_msg = NULL;
    d->bt_buf = d->wl_buf = d->aus[0].buf = d->aus[1].buf = NULL;
}

/* ================= ধাপ ৪২ছ: USB ক্যামেরা (UVC) → /dev/video0 =================
 * descriptor আর ছবি জোড়া uvc.h-এ। এক যন্ত্রে ক্যামেরা আর মাইক দুটোই থাকে, তাই ক্যামেরা d->kind-এর পাশাপাশি চলে
 * (d->uv): মাইক আগের মতোই kind 4; আর কোনো ড্রাইভার না থাকলে kind 11 "camera"।
 * প্রোগ্রামের দিক V4L2 (Video4Linux2)-এর একটা অংশ: ধরন আর মাপ জানা/বাছা, USERPTR দিয়ে ছবি নেওয়া (DQBUF ছবিটা
 * প্রোগ্রামের বাফারে কপি করে)। mmap আর read() নেই।
 * STREAMON → PROBE/COMMIT, যথেষ্ট বড় alt, endpoint চালু; থামালে endpoint বাদ আর alt ০ (USB-র জায়গা ছাড়া)।
 * ৩ s কেউ ছবি না নিলে নিজে থামে (প্রোগ্রাম মরলেও ক্যামেরার আলো জ্বলে থাকে না), আবার চাইলে আবার চলে।
 * তালা: uv_mu (ioctl, বাফার দেওয়া-নেওয়া) → hc->lock (যন্ত্র); ঘটনার দিক শুধু uv_sl (কোন বাফার কার)। */
#define UV_TRBS  (RING_TRBS - 1)
#define UV_BULK  16384u
#define UV_NBULK 16
#define UV_QBUFS 8
static struct {
    struct usb_dev *volatile dev;                /* hc->lock ধরে বদলায় */
    struct uvc_cfg cfg;
    int mode;                                    /* বাছা মাপ আর গতি */
    uint32_t ivl;
    int dci, bulk, target, ioc, inflight, deq;
    uint32_t ctr, bytes;                         /* bytes: এক TRB-এর মাপ */
    uint8_t alt, addr;
    uint64_t page[UV_TRBS];                      /* iso: প্রতি TRB-এর এক পাতা */
    uint64_t bulk_phys;                          /* bulk: UV_NBULK × ১৬ KiB (সাজানো), bulk_mem ফেরত দিতে */
    uint64_t bulk_mem;
    uint16_t slen[UV_TRBS];
    uint8_t qioc[UV_TRBS], qbad[UV_TRBS];
    uint32_t pay_max, pay_got;                   /* bulk: এক payload-এর সীমা, কতটা এসেছে */
    int pay_on;
    struct uvc_asm a;
    uint8_t *fb[3];                              /* ছবি: এক ভরছে, এক নতুনতম, এক পড়া হচ্ছে */
    uint32_t fblen[3], fbcap;
    int w, latest, rd;
    uint64_t seq, taken;                         /* কত নম্বর ছবি এসেছে; শেষ নেওয়া */
    uint64_t t_ns[3], fseq[3];
    volatile int running, stall;
    uint64_t last_ev, last_use, starts, missed, errs;
    int on, owner;                               /* STREAMON হয়েছে; কোন প্রসেস */
    struct { uint64_t ptr; uint32_t len, idx; } q[UV_QBUFS];
    int nq, nreq;
} uv;
static struct uvc_cfg uv_tmp;                    /* enumerate আর attach-এর মাঝে */
static struct kmutex uv_mu = KMUTEX_INIT("video0");
static spinlock_t uv_sl = SPINLOCK_INIT;
static volatile uint64_t uv_wq;

static void uv_frame_done(struct uvc_asm *a)
{
    uint64_t f = spin_lock_irqsave(&uv_sl);
    int i;
    uv.fblen[uv.w] = a->len;
    uv.t_ns[uv.w] = timer_uptime_ns();
    uv.fseq[uv.w] = ++uv.seq;
    uv.latest = uv.w;
    for (i = 0; i < 3; i++) if (i != uv.latest && i != uv.rd) { uv.w = i; break; }
    a->buf = uv.fb[uv.w];
    spin_unlock_irqrestore(&uv_sl, f);
    sched_wq_wake(&uv_wq);
    sched_event();                               /* poll() */
}

static void uv_topup(struct usb_dev *d)
{
    struct usb_ep *ep = &d->ep[uv.dci];
    int n = 0;
    while (uv.inflight < uv.target && !uv.stall) {
        if (uv.bulk) {
            transfer(d, uv.dci, uv.bulk_phys + (uint64_t)((uv.deq + uv.inflight) % UV_NBULK) * UV_BULK, UV_BULK, 0);
        } else {
            uint32_t idx = ep->ring.enq, mps = (uint32_t)ep->mps, pk = (uv.bytes + mps - 1) / mps;
            uint32_t tlb = r32(d->hc->base, 0) >> 16 >= 0x100 ? (pk - 1) << 16 : 0;   /* শেষ burst-এ কয় packet − ১ */
            uv.slen[idx] = (uint16_t)uv.bytes;
            uv.qbad[idx] = 0;
            uv.qioc[idx] = (uint8_t)(++uv.ctr % (uint32_t)uv.ioc == 0);
            ring_push(&ep->ring, (uint32_t)uv.page[idx], (uint32_t)(uv.page[idx] >> 32), uv.bytes,
                      (TRB_ISOCH << 10) | (1u << 31) | (1u << 2) | tlb | (uv.qioc[idx] ? (1u << 5) : (1u << 9)));
        }                                        /* SIA, ISP; IOC কয়েকটা পরপর, বাকিগুলোয় BEI (ঘটনা আসে, interrupt নয়) */
        uv.inflight++;
        n++;
    }
    if (n && !uv.bulk) ring_doorbell(d->hc, d->slot, uv.dci);
}

/* handle_events থেকে (hc->lock ধরা); অপেক্ষা নয় */
static void uv_event(struct usb_dev *d, uint64_t trb, uint32_t cc, uint32_t residual)
{
    struct usb_ep *ep = &d->ep[uv.dci];
    int idx, k, steps;
    if (!uv.running) return;
    uv.last_ev = timer_uptime_ms();
    if (uv.bulk) {
        const uint8_t *b = (const uint8_t *)pmm_phys_to_virt(uv.bulk_phys + (uint64_t)uv.deq * UV_BULK);
        uint32_t len = residual <= UV_BULK ? UV_BULK - residual : 0;
        if (cc != CC_SUCCESS && cc != CC_SHORT) { uv.stall = 1; uv.errs++; uv.a.bad = 1; return; }   /* uv_service সারায় */
        if (uv.inflight) uv.inflight--;
        uv.deq = (uv.deq + 1) % UV_NBULK;
        if (!uv.pay_on) { uvc_begin(&uv.a, b, len); uv.pay_got = 0; uv.pay_on = 1; }
        else uvc_more(&uv.a, b, len);
        uv.pay_got += len;
        if (len < UV_BULK || (uv.pay_max && uv.pay_got >= uv.pay_max)) { uvc_end(&uv.a); uv.pay_on = 0; }
        uv_topup(d);
        return;
    }
    if (!(trb >= ep->ring.phys && trb < ep->ring.phys + (uint64_t)UV_TRBS * 16)) {
        if (cc == 14 || cc == 15) {              /* ring ফাঁকা হয়ে গেছে */
            uv.inflight = 0;
            uv.deq = (int)ep->ring.enq;
            uv.errs++;
            uv.a.bad = 1;
            uv_topup(d);
        }
        return;
    }
    idx = (int)((trb - ep->ring.phys) / 16);
    if (cc == CC_SHORT) uv.slen[idx] = (uint16_t)(residual < uv.slen[idx] ? uv.slen[idx] - residual : 0);
    else if (cc != CC_SUCCESS) {
        uv.slen[idx] = 0;
        uv.qbad[idx] = 1;
        if (cc == 23) uv.missed++; else uv.errs++;
    }
    if (!uv.qioc[idx] && cc != 23) return;       /* মাপ জানা হলো — IOC-এ একসাথে নেওয়া */
    steps = (idx - uv.deq + UV_TRBS) % UV_TRBS + 1;
    if (steps > uv.inflight) return;             /* আগেই নেওয়া (missed-এর পরের দেরিতে আসা ঘটনা) */
    for (k = 0; k < steps; k++) {
        int j = (uv.deq + k) % UV_TRBS;
        if (uv.qbad[j]) uv.a.bad = 1;
        uvc_begin(&uv.a, (const uint8_t *)pmm_phys_to_virt(uv.page[j]), uv.slen[j]);
        uvc_end(&uv.a);
    }
    uv.inflight -= steps;
    uv.deq = (idx + 1) % UV_TRBS;
    uv_topup(d);
}

static void uv_free_dma(void)
{
    int i;
    for (i = 0; i < UV_TRBS; i++) free_dma(&uv.page[i], 1);
    if (uv.bulk_mem) free_dma(&uv.bulk_mem, UV_NBULK * UV_BULK / VMM_PAGE_SIZE + 3);
    uv.bulk_phys = 0;
}

/* endpoint বাদ দেওয়া (Configure Endpoint, Drop) — পরের alt-এ packet-এর মাপ আলাদা */
static void drop_endpoint(struct usb_dev *d, int dci)
{
    uint32_t *slot, i, top = 1;
    if (!d->ep[dci].ring.phys) return;
    for (i = 2; i < 32; i++) if ((int)i != dci && d->ep[i].ring.phys) top = i;
    memset(d->in_ctx, 0, VMM_PAGE_SIZE);
    in_ctx(d, 0)[0] = 1u << dci;
    in_ctx(d, 0)[1] = 1u;
    slot = in_ctx(d, 1);
    memcpy(slot, d->out_ctx, d->hc->csz);
    slot[0] = (slot[0] & ~(0x1Fu << 27)) | (top << 27);
    slot[3] = 0;
    if (command(d->hc, (uint32_t)d->in_phys, (uint32_t)(d->in_phys >> 32), 0,
                (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL) == CC_SUCCESS)
        pmm_free_pages(d->ep[dci].ring.phys, 1);
    memset(&d->ep[dci], 0, sizeof(d->ep[dci]));  /* না পারলে ring হারায়, ভুল জায়গায় লেখা হয় না */
}

static void uv_stop(struct usb_dev *d)           /* hc->lock ধরা */
{
    if (!uv.running) return;
    uv.running = 0;
    if (d->gone) return;                         /* detach_dev বাকিটা করে */
    stop_ep(d, uv.dci);
    drop_endpoint(d, uv.dci);
    uv.dci = 0;
    if (uv.bulk) control(d, 0x02, 1, 0, uv.addr, 0, NULL);          /* bulk: থামার সংকেত CLEAR_FEATURE(HALT) */
    else control(d, 0x01, 11, 0, uv.cfg.sif, 0, NULL);              /* alt ০ */
    uv_free_dma();
}

static int uv_start(struct usb_dev *d)           /* hc->lock ধরা */
{
    const struct uvc_mode *m = &uv.cfg.mode[uv.mode];
    const struct uvc_alt *a;
    uint8_t p[48];
    uint16_t n = uv.cfg.bcd >= 0x150 ? 48 : uv.cfg.bcd >= 0x110 ? 34 : 26, vs = uv.cfg.sif;
    uint32_t need;
    int i, r;
    if (uv.running) return 0;
    if (!uv.fb[0]) return -ENOMEM;
    memset(p, 0, sizeof(p));
    p[0] = 1;                                    /* bmHint: গতি ঠিক রাখো */
    p[2] = m->fmt; p[3] = m->frame;
    memcpy(p + 4, &uv.ivl, 4);
    if (control(d, 0x21, 0x01, 0x0100, vs, n, p) < 0 ||            /* SET_CUR(PROBE) */
        control(d, 0xA1, 0x81, 0x0100, vs, n, p) < 0) return d->gone ? -ENODEV : -EIO;   /* GET_CUR: কী দেবে */
    if (p[2] != m->fmt || p[3] != m->frame) return -EINVAL;
    if (control(d, 0x21, 0x01, 0x0200, vs, n, p) < 0) return -EIO; /* COMMIT */
    need = uvc_g32(p + 22);
    a = uvc_pick_alt(&uv.cfg, need);
    uv.bulk = a->bulk;
    uv.addr = a->addr; uv.alt = a->alt;
    r = add_endpoint_ex(d, a->addr, a->bulk ? 2 : 1, a->mps_raw, a->ivl, a->burst, 0);
    if (r < 0) {
        i = (a->addr & 0xF) * 2 + 1;
        free_dma(&d->ep[i].ring.phys, 1);
        memset(&d->ep[i], 0, sizeof(d->ep[i]));
        return r == -EIO ? -ENOSPC : r;          /* USB-তে এত জায়গা নেই (অন্য যন্ত্রও চলছে) */
    }
    uv.dci = r;
    uv.bytes = a->bytes;
    if (uv.bulk) {
        uv.target = UV_NBULK;
        uv.pay_max = need;
        uv.bulk_mem = dma(d->hc, UV_NBULK * UV_BULK / VMM_PAGE_SIZE + 3);
        uv.bulk_phys = (uv.bulk_mem + UV_BULK - 1) & ~(uint64_t)(UV_BULK - 1);
        r = uv.bulk_mem ? 0 : -ENOMEM;
    } else {
        int b = a->ivl ? a->ivl : 1, us;
        us = 125 << (d->speed >= 3 ? (b > 8 ? 7 : b - 1) : 3);
        uv.target = 64000 / us;                  /* ~৬৪ ms সামনে, ring যত ধরে */
        if (uv.target > UV_TRBS - 8) uv.target = UV_TRBS - 8;
        if (uv.target < 8) uv.target = 8;
        uv.ioc = us >= 1000 ? 1 : 1000 / us;
        for (i = 0, r = 0; i < UV_TRBS && !r; i++) if (!(uv.page[i] = dma(d->hc, 1))) r = -ENOMEM;
        if (!r && control(d, 0x01, 11, a->alt, vs, 0, NULL) < 0) r = -EIO;   /* SET_INTERFACE */
    }
    if (r < 0) {
        drop_endpoint(d, uv.dci);
        uv_free_dma();
        return r;
    }
    uv.inflight = uv.stall = uv.pay_on = 0;
    uv.deq = uv.bulk ? 0 : (int)d->ep[uv.dci].ring.enq;
    uv.ctr = 0;
    uv.w = 0; uv.latest = uv.rd = -1;
    uv.a.buf = uv.fb[0];
    uv.a.cap = uv.fbcap;
    uv.a.len = 0; uv.a.bad = uv.a.eof = 0; uv.a.fid = -1;
    uv.a.type = m->type;
    uv.a.want = (uint32_t)m->w * m->h * 2;
    uv.a.done = uv_frame_done;
    uv.last_ev = uv.last_use = timer_uptime_ms();
    uv.starts++;
    uv.running = 1;
    uv_topup(d);
    return 0;
}

/* usbd (hc->lock ধরা): কেউ না নিলে থামা, আটকে গেলে আবার শুরু */
static void uv_service_hc(struct xhci *hc)
{
    struct usb_dev *d = uv.dev;
    uint64_t now = timer_uptime_ms();
    if (!d || d->hc != hc || d->gone || !uv.running) return;
    if (now > uv.last_use + 3000) uv_stop(d);
    else if (uv.stall) {
        clear_halt(d, uv.dci, uv.addr);
        uv.inflight = uv.deq = uv.stall = uv.pay_on = 0;
        uv_topup(d);
    } else if (now > uv.last_ev + 1500) {        /* কোনো ঘটনা নেই: নতুন করে */
        uv.errs++;
        uv_stop(d);
        uv_start(d);
    }
}

static void uv_free_frames(void)                 /* uv_mu ধরা, running ০ */
{
    int i;
    for (i = 0; i < 3; i++) { if (uv.fb[i]) kfree(uv.fb[i]); uv.fb[i] = NULL; }
    uv.fbcap = 0;
}

/* usbd, lock-এর বাইরে: থেমে থাকলে ছবির বাফার ফেরত */
static void uv_idle(void)
{
    if (uv.running || !uv.fb[0] || timer_uptime_ms() < uv.last_use + 5000 || !kmutex_trylock(&uv_mu)) return;
    if (!uv.running) uv_free_frames();
    kmutex_unlock(&uv_mu);
}

static uint32_t uv_size(const struct uvc_mode *m) { return (uint32_t)m->w * m->h * 2 + 65536; }   /* MJPEG-ও এর কমে */

/* uv_mu ধরা */
static int uv_run(void)
{
    struct usb_dev *d = uv.dev;
    struct xhci *hc;
    int i, r;
    if (!d) return -ENODEV;
    uv.last_use = timer_uptime_ms();
    if (uv.running) return 0;
    if (uv.fbcap != uv_size(&uv.cfg.mode[uv.mode])) {
        uint32_t cap = uv_size(&uv.cfg.mode[uv.mode]);
        uv_free_frames();
        for (i = 0; i < 3; i++) if (!(uv.fb[i] = (uint8_t *)kmalloc(cap))) { uv_free_frames(); return -ENOMEM; }
        uv.fbcap = cap;
    }
    hc = d->hc;
    kmutex_lock(&hc->lock);
    r = uv.dev == d && !d->gone ? uv_start(d) : -ENODEV;
    kmutex_unlock(&hc->lock);
    if (r < 0 && r != -ENODEV) kprintf("[usb] camera: could not start %ux%u (%d)%s\n", uv.cfg.mode[uv.mode].w, uv.cfg.mode[uv.mode].h, r,
                       r == -ENOSPC ? " - not enough USB bandwidth, try a smaller picture" : "");
    return r;
}

static void uv_halt(void)                        /* uv_mu ধরা */
{
    struct usb_dev *d = uv.dev;
    struct xhci *hc = d ? d->hc : NULL;
    if (hc) {
        kmutex_lock(&hc->lock);
        if (uv.dev == d && !d->gone) uv_stop(d);
        kmutex_unlock(&hc->lock);
    }
    uv.on = 0; uv.nq = 0; uv.owner = 0;
    if (!uv.running) uv_free_frames();
}

/* ---------- V4L2 (linux/videodev2.h-এর সাথে হুবহু মেলে) ---------- */
#define V4_MJPG 0x47504A4Du
#define V4_YUYV 0x56595559u
struct v4_cap { uint8_t driver[16], card[32], bus[32]; uint32_t version, caps, devcaps, res[3]; };
struct v4_fmtdesc { uint32_t index, type, flags; uint8_t desc[32]; uint32_t pixfmt, mbus, res[3]; };
struct v4_fmt { uint32_t type, pad; uint32_t w, h, pixfmt, field, bpl, size, colorspace, priv, flags, enc, quant, xfer; uint8_t rest[152]; };
struct v4_req { uint32_t count, type, memory, caps; uint8_t flags, res[3]; };
struct v4_buf {
    uint32_t index, type, used, flags, field, pad;
    int64_t sec, usec;
    uint32_t tc[4], sequence, memory;
    uint64_t ptr;
    uint32_t length, res2, res, pad2;
};
struct v4_parm { uint32_t type, cap, mode, num, den, ext, readbufs, res[4]; uint8_t rest[160]; };
struct v4_input { uint32_t index; uint8_t name[32]; uint32_t type, audioset, tuner; uint64_t std; uint32_t status, caps, res[3], pad; };
struct v4_fsize { uint32_t index, pixfmt, type, w, h, rest[4], res[2]; };
struct v4_fival { uint32_t index, pixfmt, w, h, type, num, den, rest[4], res[2]; };
typedef char v4_sizes_ok[sizeof(struct v4_cap) == 104 && sizeof(struct v4_fmtdesc) == 64 && sizeof(struct v4_fmt) == 208 &&
                         sizeof(struct v4_req) == 20 && sizeof(struct v4_buf) == 88 && sizeof(struct v4_parm) == 204 &&
                         sizeof(struct v4_input) == 80 && sizeof(struct v4_fsize) == 44 && sizeof(struct v4_fival) == 52 ? 1 : -1];

static uint32_t uv_fourcc(int type) { return type == UVC_MJPG ? V4_MJPG : V4_YUYV; }

/* চাওয়া ধরন আর মাপের সবচেয়ে কাছেরটা */
static int uv_find(uint32_t pixfmt, uint32_t w, uint32_t h)
{
    int i, best = 0;
    uint64_t bd = ~0ull;
    for (i = 0; i < uv.cfg.nmodes; i++) {
        const struct uvc_mode *m = &uv.cfg.mode[i];
        uint64_t dw = m->w > w ? m->w - w : w - m->w, dh = m->h > h ? m->h - h : h - m->h;
        uint64_t s = dw + dh + (uv_fourcc(m->type) == pixfmt ? 0 : 1u << 20);
        if (s < bd) { bd = s; best = i; }
    }
    return best;
}

static uint32_t uv_find_ivl(const struct uvc_mode *m, uint64_t want)
{
    uint32_t best = m->def;
    uint64_t bd = ~0ull;
    int i;
    for (i = 0; want && i < m->niv; i++) {
        uint64_t df = m->iv[i] > want ? m->iv[i] - want : want - m->iv[i];
        if (df < bd) { bd = df; best = m->iv[i]; }
    }
    return best;
}

static void uv_fill_fmt(struct v4_fmt *f, const struct uvc_mode *m)
{
    memset(f, 0, sizeof(*f));
    f->type = 1;
    f->w = m->w; f->h = m->h;
    f->pixfmt = uv_fourcc(m->type);
    f->field = 1;                                /* progressive */
    f->bpl = m->type == UVC_YUY2 ? m->w * 2u : 0;
    f->size = m->type == UVC_YUY2 ? (uint32_t)m->w * m->h * 2 : uv_size(m);
    f->colorspace = 8;                           /* sRGB */
}

/* n-তম ভিন্ন ধরন (MJPG/YUYV); ০ = আর নেই */
static int uv_nth_type(uint32_t n)
{
    int i, seen = 0;
    for (i = 0; i < uv.cfg.nmodes; i++) {
        int t = uv.cfg.mode[i].type;
        if (seen & (1 << t)) continue;
        seen |= 1 << t;
        if (n-- == 0) return t;
    }
    return 0;
}

static int uv_ready(void) { return uv.latest >= 0 && uv.fseq[uv.latest] > uv.taken; }

/* একটা নতুন ছবির অপেক্ষা আর কপি; uv_mu ধরা অবস্থায় আসে আর যায় (অপেক্ষায় ছাড়ে) */
static int uv_take(struct v4_buf *b, int nonblock, int (*out)(void *, const void *, size_t))
{
    uint64_t end = timer_uptime_ms() + 5000, f;
    int i, me = uv.owner, r;
    for (;;) {
        uint64_t seen = uv_wq;
        if (!uv.on || uv.owner != me) return -EINVAL;
        r = uv_run();
        if (r < 0) return r;
        if (uv_ready()) break;
        if (nonblock) return -EAGAIN;
        if (timer_uptime_ms() > end) return -EIO;   /* ক্যামেরা কিছু পাঠাচ্ছে না */
        kmutex_unlock(&uv_mu);
        sched_wq_wait(&uv_wq, seen, 100);
        r = sched_should_abort();
        kmutex_lock(&uv_mu);
        if (r) return -EINTR;
    }
    if (!uv.nq) return -EINVAL;
    f = spin_lock_irqsave(&uv_sl);
    i = uv.rd = uv.latest;
    spin_unlock_irqrestore(&uv_sl, f);
    r = 0;
    b->index = uv.q[0].idx;
    b->ptr = uv.q[0].ptr;
    b->length = uv.q[0].len;
    b->used = uv.fblen[i];
    b->flags = 0x2000;                           /* TIMESTAMP_MONOTONIC */
    if (b->used > b->length) { b->used = b->length; b->flags |= 0x40; }   /* জায়গা কম: ERROR */
    if (out((void *)(uintptr_t)b->ptr, uv.fb[i], b->used) < 0) r = -EFAULT;
    b->field = 1;
    b->sec = (int64_t)(uv.t_ns[i] / 1000000000u);
    b->usec = (int64_t)(uv.t_ns[i] % 1000000000u / 1000);
    b->sequence = (uint32_t)(uv.fseq[i] - 1);
    b->memory = 2;
    uv.taken = uv.fseq[i];
    f = spin_lock_irqsave(&uv_sl);
    uv.rd = -1;
    spin_unlock_irqrestore(&uv_sl, f);
    for (i = 1; i < uv.nq; i++) uv.q[i - 1] = uv.q[i];
    uv.nq--;
    return r;
}

static int64_t uv_ioctl_l(uint32_t req, void *k, int nonblock, int (*out)(void *, const void *, size_t))
{
    int me = proc_current() ? proc_current()->pid : 0, i, n;
    if (!uv.dev) return -ENODEV;
    if (uv.on && uv.owner != me && !uv.running) uv_halt();         /* আগের প্রোগ্রাম আর নেই (বা থেমে আছে) */
    switch (req) {
    case 0x80685600u: {                          /* QUERYCAP */
        struct v4_cap *c = k;
        ksnprintf((char *)c->driver, sizeof(c->driver), "uvcvideo");
        ksnprintf((char *)c->card, sizeof(c->card), "%s", uv.dev->product[0] ? uv.dev->product : "USB camera");
        ksnprintf((char *)c->bus, sizeof(c->bus), "usb-%d-%d", uv.dev->hc->index, uv.dev->port);
        c->version = 0x060000;
        c->devcaps = 0x04000001u;                /* STREAMING | VIDEO_CAPTURE */
        c->caps = c->devcaps | 0x80000000u;
        return 0;
    }
    case 0xC0405602u: {                          /* ENUM_FMT */
        struct v4_fmtdesc *d = k;
        int t = d->type == 1 ? uv_nth_type(d->index) : 0;
        if (!t) return -EINVAL;
        d->flags = t == UVC_MJPG;                /* COMPRESSED */
        ksnprintf((char *)d->desc, sizeof(d->desc), "%s", t == UVC_MJPG ? "Motion-JPEG" : "YUYV 4:2:2");
        d->pixfmt = uv_fourcc(t);
        return 0;
    }
    case 0xC02C564Au: {                          /* ENUM_FRAMESIZES */
        struct v4_fsize *s = k;
        for (i = 0, n = (int)s->index; i < uv.cfg.nmodes; i++) {
            if (uv_fourcc(uv.cfg.mode[i].type) != s->pixfmt || n-- != 0) continue;
            s->type = 1; s->w = uv.cfg.mode[i].w; s->h = uv.cfg.mode[i].h;
            return 0;
        }
        return -EINVAL;
    }
    case 0xC034564Bu: {                          /* ENUM_FRAMEINTERVALS */
        struct v4_fival *s = k;
        for (i = 0; i < uv.cfg.nmodes; i++) {
            const struct uvc_mode *m = &uv.cfg.mode[i];
            if (uv_fourcc(m->type) != s->pixfmt || m->w != s->w || m->h != s->h) continue;
            if (s->index >= m->niv) return -EINVAL;
            s->type = 1; s->num = m->iv[s->index]; s->den = 10000000;
            return 0;
        }
        return -EINVAL;
    }
    case 0xC0D05604u:                            /* G_FMT */
        if (((struct v4_fmt *)k)->type != 1) return -EINVAL;
        uv_fill_fmt(k, &uv.cfg.mode[uv.mode]);
        return 0;
    case 0xC0D05640u:                            /* TRY_FMT */
    case 0xC0D05605u: {                          /* S_FMT */
        struct v4_fmt *f = k;
        if (f->type != 1) return -EINVAL;
        n = uv_find(f->pixfmt, f->w, f->h);
        if (req == 0xC0D05605u) {
            if (uv.on) return -EBUSY;
            uv.mode = n;
            uv.ivl = uv_find_ivl(&uv.cfg.mode[n], 0);
        }
        uv_fill_fmt(f, &uv.cfg.mode[n]);
        return 0;
    }
    case 0xC0CC5615u:                            /* G_PARM */
    case 0xC0CC5616u: {                          /* S_PARM: গতি */
        struct v4_parm *p = k;
        if (p->type != 1) return -EINVAL;
        if (req == 0xC0CC5616u) {
            if (uv.on) return -EBUSY;
            uv.ivl = uv_find_ivl(&uv.cfg.mode[uv.mode], p->den ? (uint64_t)p->num * 10000000u / p->den : 0);
        }
        memset(p, 0, sizeof(*p));
        p->type = 1; p->cap = 0x1000; p->num = uv.ivl; p->den = 10000000;
        return 0;
    }
    case 0xC050561Au: {                          /* ENUMINPUT */
        struct v4_input *in = k;
        if (in->index) return -EINVAL;
        memset(in, 0, sizeof(*in));
        ksnprintf((char *)in->name, sizeof(in->name), "Camera 1");
        in->type = 2;
        return 0;
    }
    case 0x80045626u: *(uint32_t *)k = 0; return 0;                /* G_INPUT */
    case 0xC0045627u: return *(uint32_t *)k ? -EINVAL : 0;         /* S_INPUT */
    case 0xC0145608u: {                          /* REQBUFS: শুধু USERPTR */
        struct v4_req *q = k;
        if (q->type != 1 || q->memory != 2) return -EINVAL;
        if (uv.on && uv.owner != me) return -EBUSY;
        if (uv.on && uv.running && q->count) return -EBUSY;
        if (!q->count) uv_halt();
        if (q->count > UV_QBUFS) q->count = UV_QBUFS;
        uv.nreq = (int)q->count;
        uv.nq = 0;
        q->caps = 2;                             /* SUPPORTS_USERPTR */
        return 0;
    }
    case 0xC058560Fu: {                          /* QBUF */
        struct v4_buf *b = k;
        if (b->type != 1 || b->memory != 2 || (int)b->index >= uv.nreq || uv.nq >= UV_QBUFS || !b->length) return -EINVAL;
        if (uv.on && uv.owner != me) return -EBUSY;
        for (i = 0; i < uv.nq; i++) if (uv.q[i].idx == b->index) return -EINVAL;
        uv.q[uv.nq].ptr = b->ptr; uv.q[uv.nq].len = b->length; uv.q[uv.nq].idx = b->index;
        uv.nq++;
        b->flags = 0x2002;                       /* QUEUED */
        return 0;
    }
    case 0xC0585611u: {                          /* DQBUF */
        struct v4_buf *b = k;
        if (b->type != 1 || b->memory != 2 || !uv.on || uv.owner != me) return -EINVAL;
        return uv_take(b, nonblock, out);
    }
    case 0x40045612u:                            /* STREAMON */
        if (*(uint32_t *)k != 1) return -EINVAL;
        if (uv.on) return uv.owner == me ? 0 : -EBUSY;
        i = uv_run();
        if (i < 0) return i;
        uv.on = 1; uv.owner = me;
        uv.taken = uv.seq;
        return 0;
    case 0x40045613u:                            /* STREAMOFF */
        if (uv.on && uv.owner != me) return -EBUSY;
        uv_halt();
        return 0;
    }
    return -ENOTTY;
}

int usb_video_ioctl(uint64_t req, uint64_t arg, int nonblock,
                    int (*in)(void *, const void *, size_t), int (*out)(void *, const void *, size_t))
{
    uint64_t k[26];                              /* সবচেয়ে বড় v4_fmt, ২০৮ বাইট */
    uint32_t n = (uint32_t)(req >> 16) & 0x3FFF, dir = (uint32_t)(req >> 30) & 3;
    int64_t r;
    if (((req >> 8) & 0xFF) != 'V' || n > sizeof(k)) return -ENOTTY;
    memset(k, 0, sizeof(k));
    if ((dir & 1) && n && in(k, (const void *)(uintptr_t)arg, n) < 0) return -EFAULT;
    kmutex_lock(&uv_mu);
    r = uv_ioctl_l((uint32_t)req, k, nonblock, out);
    kmutex_unlock(&uv_mu);
    if (r >= 0 && (dir & 2) && out((void *)(uintptr_t)arg, k, n) < 0) return -EFAULT;
    return (int)r;
}

static int uv_poll(void *ctx, int events)
{
    (void)ctx; (void)events;
    if (!uv.dev) return VFS_POLLERR | VFS_POLLIN;
    if (uv.on) uv.last_use = timer_uptime_ms();
    return uv_ready() || (uv.on && !uv.running) ? VFS_POLLIN : 0;   /* নিজে থেমে থাকলে DQBUF-ই আবার চালায় */
}

static void uv_attach(struct usb_dev *d, const char *pl)
{
    int i, best = 0;
    if (uv.dev) {
        kprintf("[usb] port %s: camera %04x:%04x - only one is used (/dev/video0 is taken)\n", pl, d->vid, d->pid);
        d->uv = 0;
        return;
    }
    uv.cfg = uv_tmp;
    uv.on = uv.nq = uv.nreq = uv.owner = 0;
    uv.starts = uv.missed = uv.errs = uv.a.good = uv.a.dropped = 0;
    uv.dci = 0;
    for (i = 0; i < uv.cfg.nmodes; i++) {        /* শুরুর মাপ: ৬৪০x৪৮০-র কাছে, MJPEG আগে */
        if (uv.cfg.mode[i].type == UVC_MJPG) { best = uv_find(V4_MJPG, 640, 480); break; }
        best = uv_find(V4_YUYV, 640, 480);
    }
    uv.mode = best;
    uv.ivl = uv.cfg.mode[best].def;
    uv.dev = d;
    devfs_register("video0", NULL, NULL, NULL);
    devfs_set_poll("video0", uv_poll);
    devfs_set_nobkl("video0");
    kprintf("[usb] port %s: camera \"%s\" (%s, UVC %x.%02x, %d picture sizes) - /dev/video0\n", pl,
            d->product[0] ? d->product : "?", speed_name(d->speed), uv.cfg.bcd >> 8, uv.cfg.bcd & 0xFF, uv.cfg.nmodes);
}

static void uv_detach(struct usb_dev *d)         /* hc->lock ধরা, d->gone */
{
    if (d != uv.dev) return;
    uv.running = 0;
    devfs_unregister("video0");
    kprintf("[usb] camera \"%s\" removed\n", d->product[0] ? d->product : "?");
    sched_wq_wake(&uv_wq);
    sched_event();
}

static void uv_gone(struct usb_dev *d, int freed)   /* Disable Slot-এর পরে */
{
    if (d != uv.dev) return;
    if (freed) uv_free_dma();
    else { memset(uv.page, 0, sizeof(uv.page)); uv.bulk_mem = uv.bulk_phys = 0; }   /* controller এখনো ধরে থাকতে পারে */
    uv.dci = 0;
    uv.dev = NULL;
}

static void uv_row_attach(struct usb_dev *d, const char *pl) { (void)d; (void)pl; }   /* আসল কাজ uv_attach/uv_detach-এ */
static void uv_row_detach(struct usb_dev *d) { (void)d; }

static void uv_stat_dump(void)
{
    const struct uvc_mode *m = &uv.cfg.mode[uv.mode];
    if (!uv.dev) return;
    kprintf("video0: \"%s\", %ux%u %s, %s; pictures %llu, dropped %llu; started %llu times, missed %llu, errors %llu\n",
            uv.dev->product, m->w, m->h, m->type == UVC_MJPG ? "MJPEG" : "YUY2", uv.running ? "running" : "stopped",
            (unsigned long long)uv.a.good, (unsigned long long)uv.a.dropped, (unsigned long long)uv.starts,
            (unsigned long long)uv.missed, (unsigned long long)uv.errs);
    if (uv.running) kprintf("  %s, %u bytes, alt %u, waiting %d of %d\n", uv.bulk ? "bulk" : "isochronous", uv.bytes, uv.alt,
                            uv.inflight, uv.target);
}

static int uv_is(const struct usb_dev *d, int dci) { return d == uv.dev && uv.dci && dci == uv.dci; }

/* ================= ধাপ ৪১ব: USB ড্রাইভারের টেবিল =================
 * কোন যন্ত্র কোন ড্রাইভার পায় — সব এক জায়গায়, আর কে আগে সেটাও। match_pass ০ থেকে ৩ পর্যন্ত, প্রতি দফায়
 * configuration-এর interface-গুলো ক্রমে, প্রতি interface-এ টেবিলের ক্রমে; প্রথম মিলটাই থাকে:
 *   ০  পুরো configuration দেখে (অডিও — কয়েকটা interface মিলে একটা যন্ত্র)
 *   ১  যেকোনো alt setting (UAS প্রায়ই alt ১-এ)
 *   ২  alt ০, vendor:product বা class
 *   ৩  আর কিছু না মিললে (ফোন; গেমপ্যাড — report descriptor দেখে attach-এ ঠিক হয়)
 *  −১  তালিকায় খোঁজা হয় না: ক্যামেরা (ধাপ ৪২ছ), অন্য ড্রাইভারের পাশাপাশি চলে, একা হলে এই সারি
 * নতুন ড্রাইভার = একটা তালিকা, attach, detach, আর টেবিলে একটা সারি (আর endpoint, enumerate_dev-এ)। */
#define USB_ANY_ID 0xFFFF
#define USB_ANY    0xFF
struct usb_match {
    uint16_t vid, pid;
    uint8_t cls, sub, proto;
};
#define USB_ID(v, p)       { (v), (p), USB_ANY, USB_ANY, USB_ANY }
#define USB_CLASS(c, s, p) { USB_ANY_ID, USB_ANY_ID, (c), (s), (p) }

struct usb_driver {
    int kind;                                    /* usb_dev.kind */
    const char *name;                            /* lsusb-এর Type */
    int match_pass;
    const struct usb_match *ids;
    int nids;
    int (*accept)(struct usb_dev *d, const uint8_t *intf);              /* বাড়তি শর্ত (NULL = নেই) */
    int (*parse)(struct usb_dev *d, const uint8_t *cfg, int total);     /* শুধু দফা ০ */
    void (*attach)(struct usb_dev *d, const char *pl);
    void (*detach)(struct usb_dev *d);
};

static const struct usb_match wl_ids[] = {              /* RTL8188EU/EUS/ETV (FreeBSD rtwn_usb, Linux rtl8xxxu) */
    USB_ID(0x0BDA, 0xF179),                             /* ধাপ ৪২ঠ: RTL8188FU/FTV (OpenBSD urtwn) */
    USB_ID(0x0BDA, 0x8179), USB_ID(0x0BDA, 0x0179), USB_ID(0x0BDA, 0x0169), USB_ID(0x056E, 0x4008),
    USB_ID(0x07B8, 0x8179), USB_ID(0x0DF6, 0x0076), USB_ID(0x2001, 0x3310), USB_ID(0x2001, 0x3311),
    USB_ID(0x2001, 0x330F), USB_ID(0x2001, 0x3315), USB_ID(0x2001, 0x3316), USB_ID(0x2357, 0x010C),
    USB_ID(0x2357, 0x0111), USB_ID(0x7392, 0xA811), USB_ID(0x7392, 0xB811), USB_ID(0x0B05, 0x18F0),
    USB_ID(0x0B05, 0x18F1), USB_ID(0x13B1, 0x0045), USB_ID(0x2C4E, 0x0102),
};
static const struct usb_match uas_ids[] = { USB_CLASS(8, 6, 0x62) };
/* SCSI, Bulk-Only। ধাপ ৪২চ: subclass 2 (MMC/ATAPI) আর 5 (SFF-8070i)-ও — অনেক CD/DVD ড্রাইভ 6-এর বদলে এটা বলে */
static const struct usb_match msc_ids[] = { USB_CLASS(8, 6, 0x50), USB_CLASS(8, 2, 0x50), USB_CLASS(8, 5, 0x50) };
static const struct usb_match kbd_ids[] = { USB_CLASS(3, 1, 1) };
static const struct usb_match mouse_ids[] = { USB_CLASS(3, 1, 2) };
static const struct usb_match hub_ids[] = { USB_CLASS(9, USB_ANY, USB_ANY) };
static const struct usb_match bt_ids[] = { USB_CLASS(0xE0, 1, 1) };
static const struct usb_match joy_ids[] = { USB_CLASS(3, 0, USB_ANY) };
static const struct usb_match mtp_ids[] = { USB_CLASS(6, 1, 1), USB_CLASS(USB_ANY, 0xFF, 0) };   /* দ্বিতীয়টা mtp_accept দেখে */

/* ধাপ ৪১ভ: PTP/MTP (class 6/1/1), অথবা vendor class (FF/FF/00) যার interface-এর নাম "MTP" — অনেক Android ফোন */
static int mtp_accept(struct usb_dev *d, const uint8_t *p)
{
    uint8_t s[64];
    char name[32];
    if (p[5] == 6) return 1;
    if (p[5] != 0xFF || p[6] != 0xFF || p[0] < 9 || !p[8]) return 0;
    if (get_desc(d, 3, p[8], 0x0409, s, 2) < 0 || s[0] < 4 || s[0] > 64 || get_desc(d, 3, p[8], 0x0409, s, s[0]) < 0) return 0;
    utf16_to_ascii(name, sizeof(name), s, s[0]);
    return !strcmp(name, "MTP");
}

/* ধাপ ৩৩ড: USB অডিও (মাইক/হেডসেট) আগে */
static int au_match(struct usb_dev *d, const uint8_t *cfg, int total)
{
    if (!au_parse(d, cfg, total)) return 0;
    d->cls = 1; d->sub = 2; d->proto = 0;
    d->iface = (uint8_t)(d->aus[0].ep_addr ? d->aus[0].as_if : d->aus[1].as_if);
    return 1;
}

/* ধাপ ৩৬চ: UAS (class 8/6, protocol 0x62; প্রায়ই alt ১-এ, alt ০ = Bulk-Only) — USB 3-এ controller-এর
 * stream লাগে; না থাকলে আগের মতো Bulk-Only। cmdline "nouas" = সবসময় Bulk-Only */
static int uas_accept(struct usb_dev *d, const uint8_t *p)
{
    if (kernel_cmdline_has("nouas") || (d->speed >= 4 && d->hc->max_psa == 0)) return 0;
    d->uas = 1; d->uas_alt = p[3]; d->uas_streams = d->speed >= 4;
    return 1;
}

static int hub_accept(struct usb_dev *d, const uint8_t *p)
{
    (void)p;
    return d->depth < 5;                         /* ধাপ ৩৪ক */
}

static void hub_attach(struct usb_dev *d, const char *pl)       /* পোর্ট চালু, পরে usbd দেখে */
{
    if (hub_setup(d) < 0) kprintf("[usb] port %s: hub %04x:%04x could not be set up\n", pl, d->vid, d->pid);
}

static void au_attach(struct usb_dev *d, const char *pl)
{
    int k;
    if (au_setup(d) < 0) {
        kprintf("[usb] port %s: audio %04x:%04x could not set up its stream\n", pl, d->vid, d->pid);
        return;
    }
    for (k = 0; k < 2; k++) {
        struct au_stream *s = &d->aus[k];
        if (!s->dci) continue;
        kprintf("[usb] port %s: USB %s \"%s\" (%s, Audio Class %d): %d Hz, %d channel(s), %d-bit%s\n", pl,
                k ? "speaker" : "microphone", d->product[0] ? d->product : "?", speed_name(d->speed),
                d->au_uac2 ? 2 : 1, s->rate, s->ch, s->bits,
                k ? (au_spk == d ? " - playback (/dev/dsp) uses it" : "")
                  : (au_mic == d ? " - recording (/dev/dsp) uses it" : ""));
    }
}

static void msc_attach(struct usb_dev *d, const char *pl)
{
    if (d->uas && (!d->ucmd || !d->ustat)) {
        kprintf("[usb] port %s: UAS pipes missing - storage %04x:%04x not used\n", pl, d->vid, d->pid);
        return;
    }
    if (d->uas) kprintf("[usb] port %s: UAS (USB Attached SCSI%s)\n", pl, d->uas_streams ? ", streams" : "");
    if (!d->bin || !d->bout || msc_setup(d) < 0) {
        kprintf("[usb] port %s: storage %04x:%04x did not answer (no medium?)\n", pl, d->vid, d->pid);
        return;
    }
}

static void joy_attach(struct usb_dev *d, const char *pl)       /* ধাপ ৪০খ: report descriptor বুঝলে /dev/jsN */
{
    uint8_t *rd = NULL;
    int n = d->hid_rlen, bytes = 0;
    d->joy_slot = -1;
    if (n > 0 && n <= 4096 && d->iin && (rd = (uint8_t *)kmalloc((size_t)n)) != NULL &&
        control(d, 0x81, 6, 0x2200, d->iface, (uint16_t)n, rd) >= 0)
        d->joy_slot = joy_hid_attach(rd, n, d->product, d->vid, d->pid, d->bcd_dev, &bytes);
    if (rd) kfree(rd);
    if (d->joy_slot < 0) {
        kprintf("[usb] port %s: %04x:%04x \"%s\" (HID, not a gamepad) - no driver yet\n", pl, d->vid, d->pid,
                d->product);
        d->kind = 0;
        d->drv = NULL;
        return;
    }
    control(d, 0x21, 0x0A, 0, d->iface, 0, NULL);   /* SET_IDLE(0) — না মানলেও চলে */
    d->rep_len = d->ep[d->iin].mps > 64 ? 64 : d->ep[d->iin].mps;
    if (bytes > d->rep_len) kprintf("[usb] port %s: gamepad report %d bytes > endpoint %d\n", pl, bytes, d->rep_len);
    transfer(d, d->iin, d->ctl_phys + 2048, (uint32_t)d->rep_len, 0);
    d->queued = 1;
    kprintf("[usb] port %s: USB gamepad \"%s\" (%s) -> /dev/js%d\n", pl, d->product[0] ? d->product : "?",
            speed_name(d->speed), d->joy_slot);
}

static void hid_attach(struct usb_dev *d, const char *pl)
{
    /* ধাপ ২৫গ: মাউস — report descriptor বুঝতে পারলে report protocol (চাকা সহ), নইলে boot */
    if (d->kind == 3) mouse_setup_layout(d);
    control(d, 0x21, 0x0B, d->mlayout ? 1 : 0, d->iface, 0, NULL);   /* SET_PROTOCOL(report/boot) */
    control(d, 0x21, 0x0A, 0, d->iface, 0, NULL);   /* SET_IDLE(0) */
    d->rep_len = d->ep[d->iin].mps > 8 ? 8 : d->ep[d->iin].mps;
    if (d->mlayout) d->rep_len = d->ep[d->iin].mps > 64 ? 64 : d->ep[d->iin].mps;
    if (d->iin) {
        transfer(d, d->iin, d->ctl_phys + 2048, (uint32_t)d->rep_len, 0);
        d->queued = 1;
    }
    kprintf("[usb] port %s: USB %s \"%s\" (%s)%s\n", pl, d->kind == 2 ? "keyboard" : "mouse",
            d->product[0] ? d->product : "?", speed_name(d->speed),
            d->kind != 3 ? "" : d->mlayout ? (d->mw_sz ? ", wheel" : ", no wheel") : ", boot protocol");
}

static void hub_detach(struct usb_dev *d)        /* আগে পেছনের সব */
{
    int p;
    for (p = 1; p < 16; p++) {
        struct usb_dev *c = d->child[p];
        d->child[p] = NULL;
        if (c) detach_dev(d->hc, c);
    }
    kprintf("[usb] hub \"%s\" removed\n", d->product[0] ? d->product : "?");
}

static void msc_detach(struct usb_dev *d)
{
    if (d->registered) {
        size_t k;
        int still = 0;
        d->bdev.offline = 1;
        /* /dev থেকে ডিস্ক আর তার partition সরানো */
        for (k = 0; k < block_device_count(); k++) {
            struct block_device *b = block_device_at(k);
            if (b == &d->bdev || b->parent == &d->bdev) devfs_unregister(b->name);
        }
        (void)still;
        d->need_umount = 1;                      /* usbd: lock-এর বাইরে umount */
    }
}

static void au_detach(struct usb_dev *d)
{
    d->aus[0].running = d->aus[1].running = 0;
    d->aus[0].want = d->aus[1].want = 0;
    if (au_mic == d) au_mic = NULL;
    if (au_spk == d) au_spk = NULL;
    au_pick_default();                       /* আরেকটা USB অডিও থাকলে সেটা */
    kprintf("[usb] audio device \"%s\" removed\n", d->product[0] ? d->product : "?");
}

static void hid_detach(struct usb_dev *d)
{
    kprintf("[usb] %s removed\n", d->kind == 2 ? "keyboard" : "mouse");
}

static void joy_detach_dev(struct usb_dev *d)    /* ধাপ ৪০খ */
{
    joy_detach(d->joy_slot);
    kprintf("[usb] gamepad \"%s\" removed (/dev/js%d)\n", d->product[0] ? d->product : "?", d->joy_slot);
}

#define IDS(a) a, (int)(sizeof(a) / sizeof(a[0]))
static const struct usb_driver usb_drivers[] = {
    /* kind  Type        দফা  তালিকা          বাড়তি শর্ত  পুরো config  লাগালে      খুললে */
    { 4, "audio",     0, NULL, 0,         NULL,       au_match, au_attach,  au_detach },
    { 10, "network",  0, NULL, 0,         NULL,       un_match, un_attach,  un_detach },     /* ধাপ ৪১ষ: ফোনে MTP-ও থাকলে এটা আগে */
    { 1, "storage",   1, IDS(uas_ids),    uas_accept, NULL,     msc_attach, msc_detach },
    { 7, "wifi",      2, IDS(wl_ids),     NULL,       NULL,     wl_attach,  wl_detach },
    { 1, "storage",   2, IDS(msc_ids),    NULL,       NULL,     msc_attach, msc_detach },
    { 2, "keyboard",  2, IDS(kbd_ids),    NULL,       NULL,     hid_attach, hid_detach },
    { 3, "mouse",     2, IDS(mouse_ids),  NULL,       NULL,     hid_attach, hid_detach },
    { 5, "hub",       2, IDS(hub_ids),    hub_accept, NULL,     hub_attach, hub_detach },
    { 6, "bluetooth", 2, IDS(bt_ids),     NULL,       NULL,     bt_attach,  bt_detach },
    { 9, "phone",     3, IDS(mtp_ids),    mtp_accept, NULL,     mtp_attach, mtp_detach },   /* ধাপ ৪১ভ */
    { 8, "gamepad",   3, IDS(joy_ids),    NULL,       NULL,     joy_attach, joy_detach_dev },
    { 11, "camera",  -1, NULL, 0,         NULL,       NULL,     uv_row_attach, uv_row_detach },   /* ধাপ ৪২ছ: অন্য কেউ না নিলে (enumerate_dev) */
};
#undef IDS
#define USB_NDRIVERS ((int)(sizeof(usb_drivers) / sizeof(usb_drivers[0])))

static int usb_id_match(const struct usb_driver *u, const struct usb_dev *d, const uint8_t *p)
{
    int i;
    for (i = 0; i < u->nids; i++) {
        const struct usb_match *m = &u->ids[i];
        if ((m->vid == USB_ANY_ID || m->vid == d->vid) && (m->pid == USB_ANY_ID || m->pid == d->pid) &&
            (m->cls == USB_ANY || m->cls == p[5]) && (m->sub == USB_ANY || m->sub == p[6]) &&
            (m->proto == USB_ANY || m->proto == p[7])) return 1;
    }
    return 0;
}

/* d-এর ড্রাইভার খোঁজা: d->drv, kind, cls/sub/proto, iface বসায় (না মিললে সব আগের মতো) */
static void usb_find_driver(struct usb_dev *d, const uint8_t *cfg, int total)
{
    int pass, off, i;
    for (i = 0; i < USB_NDRIVERS; i++) {
        const struct usb_driver *u = &usb_drivers[i];
        if (u->match_pass == 0 && u->parse(d, cfg, total)) {
            d->drv = u;
            d->kind = u->kind;
            return;
        }
    }
    for (pass = 1; pass <= 3; pass++) {
        for (off = 0; off + 2 <= total && cfg[off] >= 2; off += cfg[off]) {
            const uint8_t *p = cfg + off;
            if (p[1] != 4 || (pass > 1 && p[3] != 0)) continue;   /* interface descriptor; ২, ৩: alt ০ */
            for (i = 0; i < USB_NDRIVERS; i++) {
                const struct usb_driver *u = &usb_drivers[i];
                if (u->match_pass != pass || !usb_id_match(u, d, p) || (u->accept && !u->accept(d, p))) continue;
                d->drv = u;
                d->kind = u->kind;
                d->cls = p[5]; d->sub = p[6]; d->proto = p[7]; d->iface = p[2];
                return;
            }
        }
    }
}

/* ধাপ ৪২ছ: ২ KiB-এর বড় configuration descriptor — সাময়িক বড় বাফারে (ctl-এর দ্বিতীয় অর্ধেক HID-এর) */
static int get_config(struct usb_dev *d, uint8_t *cfg, uint16_t total)
{
    uint8_t *old = d->ctl;
    uint64_t oldp = d->ctl_phys, mem;
    int r;
    if (total <= 2048) return get_desc(d, 2, 0, 0, cfg, total);
    mem = dma(d->hc, 7);                         /* ১৬ KiB, ১৬ KiB-এ সাজানো (৬৪ KiB না পেরোয়) */
    if (!mem) return -ENOMEM;
    d->ctl_phys = (mem + 16383) & ~(uint64_t)16383;
    d->ctl = (uint8_t *)pmm_phys_to_virt(d->ctl_phys);
    d->ctl_big = 1;
    r = get_desc(d, 2, 0, 0, cfg, total);
    d->ctl_big = 0;
    d->ctl = old;
    d->ctl_phys = oldp;
    if (r != -ETIMEDOUT) pmm_free_pages(mem, 7); /* সময় শেষ হলে controller এখনো লিখতে পারে */
    return r;
}

static const struct usb_driver *usb_driver_row(int kind)
{
    int k;
    for (k = 0; k < USB_NDRIVERS; k++) if (usb_drivers[k].kind == kind) return &usb_drivers[k];
    return NULL;
}

/* একটা ডিভাইস চেনা — root port-এ (parent NULL) বা hub-এর পোর্টে (ধাপ ৩৪ক); port = root port।
 * পোর্ট আগেই reset করা, speed জানা। *out-এ তৈরি ডিভাইস (driver না থাকলেও) */
static int enumerate_dev(struct xhci *hc, int port, struct usb_dev *parent, int hub_port, int speed,
                         struct usb_dev **out)
{
    struct usb_dev *d = NULL;
    uint32_t slot = 0, *ctx;
    uint8_t desc[18], cfg9[9], *cfg;
    uint16_t total;
    int i, cc, off;
    uint8_t cfgval;
    char pl[32];

    for (i = 0; i < MAX_DEVS; i++) if (!devs[i].used) { d = &devs[i]; break; }
    if (!d) return -ENOMEM;
    memset(d, 0, sizeof(*d));
    d->hc = hc;
    d->port = port;
    d->speed = speed;
    d->parent = parent;                          /* ধাপ ৩৪ক */
    d->hub_port = hub_port;
    if (parent) {
        d->depth = parent->depth + 1;
        d->route = parent->route | ((uint32_t)(hub_port > 15 ? 15 : hub_port) << (4 * parent->depth));
    }
    port_label(d, pl, sizeof(pl));
    cc = command(hc, 0, 0, 0, TRB_ENABLE_SLOT << 10, &slot);
    if (cc != CC_SUCCESS || !slot || slot > hc->max_slots) return -EIO;
    d->slot = (int)slot;
    d->used = 1;
    d->out_phys = dma(hc, 1);
    d->in_phys = dma(hc, 1);
    d->ctl_phys = dma(hc, 1);
    if (!d->out_phys || !d->in_phys || !d->ctl_phys || ring_init(hc, &d->ep0.ring) < 0) goto fail;
    d->out_ctx = (uint8_t *)pmm_phys_to_virt(d->out_phys);
    d->in_ctx = (uint8_t *)pmm_phys_to_virt(d->in_phys);
    d->ctl = (uint8_t *)pmm_phys_to_virt(d->ctl_phys);
    hc->dcbaa[slot] = d->out_phys;
    hc->slot_dev[slot] = d;
    d->ep0.dci = 1;
    d->ep0.mps = ep0_mps_for(d->speed);

    /* Address Device */
    ctx = in_ctx(d, 0);
    ctx[1] = 3;                                  /* add: slot + EP0 */
    ctx = in_ctx(d, 1);
    ctx[0] = d->route | ((uint32_t)d->speed << 20) | (1u << 27);   /* ৩৪ক: route string */
    ctx[1] = (uint32_t)port << 16;
    if (parent && (d->speed == 1 || d->speed == 2)) {   /* ৩৪ক: HS hub-এর পেছনে FS/LS — সেই hub-এর TT */
        struct usb_dev *h = parent;
        int via = hub_port;
        while (h) {
            if (h->speed == 3) {
                ctx[2] = (uint32_t)h->slot | ((uint32_t)via << 8);
                break;
            }
            via = h->hub_port;
            h = h->parent;
        }
    }
    ctx = in_ctx(d, 2);
    ctx[1] = (3u << 1) | (4u << 3) | ((uint32_t)d->ep0.mps << 16);
    ctx[2] = (uint32_t)d->ep0.ring.phys | 1u;
    ctx[3] = (uint32_t)(d->ep0.ring.phys >> 32);
    ctx[4] = 8;
    if (command(hc, (uint32_t)d->in_phys, (uint32_t)(d->in_phys >> 32), 0,
                (TRB_ADDRESS << 10) | (slot << 24), NULL) != CC_SUCCESS) goto fail;
    timer_sleep_ms(10);

    /* প্রথম ৮ বাইট — EP0-র আসল packet মাপ */
    if (get_desc(d, 1, 0, 0, desc, 8) < 0) goto fail;
    {
        int mps = d->speed >= 4 ? (1 << desc[7]) : desc[7];
        if (mps >= 8 && mps != d->ep0.mps) {     /* Evaluate Context */
            d->ep0.mps = mps;
            memset(d->in_ctx, 0, VMM_PAGE_SIZE);
            in_ctx(d, 0)[1] = 2;
            ctx = in_ctx(d, 2);
            ctx[1] = (3u << 1) | (4u << 3) | ((uint32_t)mps << 16);
            command(hc, (uint32_t)d->in_phys, (uint32_t)(d->in_phys >> 32), 0, (TRB_EVAL_CTX << 10) | (slot << 24), NULL);
        }
    }
    if (get_desc(d, 1, 0, 0, desc, 18) < 0) goto fail;
    d->vid = (uint16_t)(desc[8] | (desc[9] << 8));
    d->bcd_dev = (uint16_t)(desc[12] | (desc[13] << 8));   /* ধাপ ৪০খ */
    d->pid = (uint16_t)(desc[10] | (desc[11] << 8));
    if (desc[15]) {                              /* নাম (string descriptor) */
        uint8_t s[64];
        if (get_desc(d, 3, desc[15], 0x0409, s, 2) == 0 && s[0] >= 4 && s[0] <= 64 &&
            get_desc(d, 3, desc[15], 0x0409, s, s[0]) == 0)
            utf16_to_ascii(d->product, sizeof(d->product), s, s[0]);
    }
    if (get_desc(d, 2, 0, 0, cfg9, 9) < 0) goto fail;
    total = (uint16_t)(cfg9[2] | (cfg9[3] << 8));
    if (total > 16384) total = 16384;            /* ধাপ ৪২ছ: আগে ২০৪৮ — ক্যামেরার descriptor প্রায়ই ৩-৪ KiB */
    cfg = (uint8_t *)kmalloc(total);
    if (!cfg) goto fail;
    if (get_config(d, cfg, total) < 0) { kfree(cfg); goto fail; }
    cfgval = cfg[5];

    /* কোন ড্রাইভারের */
    {
        usb_find_driver(d, cfg, total);          /* ধাপ ৪১ব: usb_drivers টেবিল */
        /* ধাপ ৪১ষ: প্রথম configuration-এ কারও ড্রাইভার নেই — পরেরগুলোর কোনোটায় নেটওয়ার্ক (ECM) আছে কিনা
         * (অনেক USB LAN adapter-এ প্রথমটা কোম্পানির নিজের, দ্বিতীয়টা ECM) */
        for (i = 1; !d->kind && i < desc[17] && i < 4; i++) {
            uint8_t *c2;
            int t2, k;
            if (get_desc(d, 2, (uint8_t)i, 0, cfg9, 9) < 0) break;
            t2 = cfg9[2] | (cfg9[3] << 8);
            if (t2 < 9 || t2 > 2048 || !(c2 = (uint8_t *)kmalloc((size_t)t2))) continue;
            if (get_desc(d, 2, (uint8_t)i, 0, c2, (uint16_t)t2) == 0 && un_match(d, c2, t2)) {
                for (k = 0; k < USB_NDRIVERS; k++) if (usb_drivers[k].kind == 10) d->drv = &usb_drivers[k];
                d->kind = 10;
                kfree(cfg);
                cfg = c2;
                total = (uint16_t)t2;
                cfgval = cfg[5];
            } else kfree(c2);
        }
        if (d->kind != 5 && uvc_parse(cfg, total, d->speed, &uv_tmp)) {   /* ধাপ ৪২ছ: ক্যামেরা (মাইকের পাশাপাশিও) */
            d->uv = 1;
            if (!d->kind) { d->kind = 11; d->drv = usb_driver_row(11); d->cls = 14; d->iface = uv_tmp.cif; }
        }
        if (!d->kind) {
            for (i = 0; i + 9 <= total && cfg[i] >= 2; i += cfg[i])   /* ধাপ ৪২চ: কেন চেনা গেল না বোঝার জন্য */
                if (cfg[i + 1] == 4 && cfg[i + 3] == 0)
                    kprintf("[usb] port %s: interface %d is class %02x/%02x/%02x\n", pl, cfg[i + 2], cfg[i + 5], cfg[i + 6], cfg[i + 7]);
            d->cls = desc[4];
            kfree(cfg);
            control(d, 0x00, 9, cfgval, 0, 0, NULL);
            kprintf("[usb] port %s: %04x:%04x \"%s\" (class %02x) - no driver yet\n", pl, d->vid, d->pid,
                    d->product, d->cls);
            *out = d;
            return 0;
        }
        if (control(d, 0x00, 9, cfgval, 0, 0, NULL) < 0) { kfree(cfg); goto fail; }
        if (d->uas && d->uas_alt && control(d, 0x01, 11, (uint16_t)d->uas_alt, d->iface, 0, NULL) < 0) {   /* SET_INTERFACE */
            kprintf("[usb] port %s: UAS alt %d refused - Bulk-Only\n", pl, d->uas_alt);
            d->uas = 0; d->uas_alt = 0; d->proto = 0x50;
        }
        /* ঐ interface-এর endpoint চালু */
        {
            int in_if = 0;
            for (off = 0; off + 2 <= total && cfg[off] >= 2; off += cfg[off]) {
                uint8_t *p = cfg + off;
                if (p[1] == 4 && d->kind == 10)  /* ধাপ ৪১ষ: control interface আর ডেটার interface দুটোই */
                    in_if = (p[2] == d->un.cif && p[3] == 0) || (p[2] == d->un.dif && p[3] == d->un.dalt);
                else if (p[1] == 4) in_if = p[2] == d->iface && p[3] == (d->uas ? d->uas_alt : 0);
                else if (p[1] == 0x21 && in_if && p[0] >= 9 && p[6] == 0x22)   /* ধাপ ২৫গ: HID descriptor */
                    d->hid_rlen = p[7] | (p[8] << 8);
                else if (p[1] == 5 && in_if) {
                    uint8_t addr = p[2], attr = p[3], ivl = p[6];
                    uint16_t mps = (uint16_t)(p[4] | (p[5] << 8));
                    int dci;
                    if (d->kind == 1 && (attr & 3) == 2) {
                        /* ৩৬চ: পরের descriptor — SS companion (০x৩০: burst, streams), UAS pipe usage (০x২৪) */
                        int burst = 0, pipe = 0, q;
                        for (q = off + p[0]; q + 2 <= total && cfg[q] >= 2 && cfg[q + 1] != 4 && cfg[q + 1] != 5; q += cfg[q]) {
                            if (cfg[q + 1] == 0x30 && cfg[q] >= 4) burst = cfg[q + 2];
                            else if (cfg[q + 1] == 0x24 && cfg[q] >= 3) pipe = cfg[q + 2];
                        }
                        if (d->uas && pipe == 1) {                       /* command (stream নয়) */
                            dci = add_endpoint_ex(d, addr, attr, mps, 0, burst, 0);
                            if (dci < 0) { kfree(cfg); goto fail; }
                            d->ucmd = dci; d->ucmd_addr = addr;
                            continue;
                        }
                        dci = add_endpoint_ex(d, addr, attr, mps, 0, burst, d->uas && d->uas_streams && pipe >= 2);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        if (d->uas && pipe == 2) { d->ustat = dci; d->ustat_addr = addr; }
                        else if (d->uas && pipe != 3 && pipe != 4) { }   /* অচেনা pipe */
                        else if (addr & 0x80) { d->bin = dci; d->bin_addr = addr; }
                        else { d->bout = dci; d->bout_addr = addr; }
                    } else if (d->kind == 7 && (attr & 3) == 2) {                       /* ধাপ ৩৬ক: WiFi bulk */
                        dci = add_endpoint(d, addr, attr, mps, 0);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        if ((addr & 0x80) && !d->wl_in) { d->wl_in = dci; d->wl_in_addr = addr; }
                        else if (!(addr & 0x80) && d->wl_nout < 3) { d->wl_out_addr[d->wl_nout] = addr; d->wl_out[d->wl_nout++] = dci; }
                    } else if (d->kind == 9 && (attr & 3) == 2) {                       /* ধাপ ৪১ভ: ফোন, bulk দুটো */
                        if ((addr & 0x80) ? d->mtp_in : d->mtp_out) continue;
                        dci = add_endpoint(d, addr, attr, mps, 0);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        if (addr & 0x80) { d->mtp_in = dci; d->mtp_in_addr = addr; }
                        else { d->mtp_out = dci; d->mtp_out_addr = addr; }
                    } else if (d->kind == 10 && ((attr & 3) == 2 || ((attr & 3) == 3 && (addr & 0x80)))) {   /* ধাপ ৪১ষ */
                        if ((attr & 3) == 3 ? d->un_int || d->un.proto == UN_RNDIS : (addr & 0x80) ? d->un_in : d->un_out) continue;
                        dci = add_endpoint(d, addr, attr, mps, ivl);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        if ((attr & 3) == 3) d->un_int = dci;
                        else if (addr & 0x80) { d->un_in = dci; d->un_in_addr = addr; }
                        else { d->un_out = dci; d->un_out_addr = addr; }
                    } else if (d->kind == 6 && ((attr & 3) == 2 || (attr & 3) == 3)) {   /* ধাপ ৩৫ক */
                        dci = add_endpoint(d, addr, attr, mps, ivl);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        if ((attr & 3) == 3 && (addr & 0x80) && !d->bt_ev) { d->bt_ev = dci; d->bt_ev_addr = addr; }
                        else if ((attr & 3) == 2 && (addr & 0x80) && !d->bt_in) { d->bt_in = dci; d->bt_in_addr = addr; }
                        else if ((attr & 3) == 2 && !(addr & 0x80) && !d->bt_out) { d->bt_out = dci; d->bt_out_addr = addr; }
                    } else if ((d->kind == 2 || d->kind == 3 || d->kind == 8) && (attr & 3) == 3 && (addr & 0x80) && !d->iin) {
                        dci = add_endpoint(d, addr, attr, mps, ivl);
                        if (dci < 0) { kfree(cfg); goto fail; }
                        d->iin = dci;
                    }
                }
            }
        }
    }
    kfree(cfg);
    *out = d;
    if (d->drv) d->drv->attach(d, pl);           /* ধাপ ৪১ব */
    if (d->uv) {                                 /* ধাপ ৪২ছ */
        uv_attach(d, pl);
        if (d->uv && !d->drv) { d->kind = 11; d->drv = usb_driver_row(11); }   /* বোতামের HID অংশ গেমপ্যাড নয় */
    }
    return 0;
fail:
    kprintf("[usb] port %s: device did not set up (speed %s)\n", pl, speed_name(d->speed));
    if (d->slot) {
        cc = command(hc, 0, 0, 0, (TRB_DISABLE_SLOT << 10) | ((uint32_t)d->slot << 24), NULL);
        hc->slot_dev[d->slot] = NULL;
        hc->dcbaa[d->slot] = 0;
        if (cc == CC_SUCCESS) dev_free_dma(d);   /* ধাপ ৪১শ */
    }
    d->used = 0;
    return -EIO;
}

/* root port-এ: reset, speed, তারপর enumerate_dev */
static int enumerate(struct xhci *hc, int port)
{
    struct usb_dev *d = NULL;
    int r;
    {                                            /* ধাপ ৩৮ঠ: hangwatch */
        char w[64];
        ksnprintf(w, sizeof(w), "setting up a new device on port %d", port);
        hc_busy(hc, w);
    }
    if (port_reset(hc, port) < 0) return -EIO;
    r = enumerate_dev(hc, port, NULL, 0, (int)((r32(hc->op, OP_PORTSC(port)) >> 10) & 0xF), &d);
    if (d && d->used) hc->port_dev[port] = d;
    return r;
}

/* ================= ধাপ ৩৪ক: USB hub (USB 2.0 hub class) =================
 * hub descriptor → slot context-এ Hub = 1, পোর্টের সংখ্যা, TT think time (Configure Endpoint, শুধু slot)
 * → সব পোর্টে power। usbd ৩০০ ms পরপর প্রতিটা পোর্টের GET_STATUS দেখে: নতুন লাগানো = ১০০ ms অপেক্ষা,
 * PORT_RESET, speed (LS/FS/HS) → enumerate_dev (route string, HS hub-এর পেছনে FS/LS হলে TT);
 * খোলা = পেছনের সব (hub হলে তার পেছনেরও) detach। USB 3 hub-এর SuperSpeed দিকটা এখনো নয় —
 * তার USB 2 দিকটা আলাদা HS hub হিসেবে আসে, সেটা চলে। */
#define HUB_PORT_RESET          4
#define HUB_PORT_POWER          8
#define HUB_C_PORT_CONNECTION   16
#define HUB_C_PORT_RESET        20

static int hub_port_status(struct usb_dev *h, int p, uint16_t *ps, uint16_t *pc)
{
    uint8_t st[4];
    if (control(h, 0xA3, 0, 0, (uint16_t)p, 4, st) < 0) return -EIO;   /* GET_STATUS (port) */
    *ps = (uint16_t)(st[0] | (st[1] << 8));
    *pc = (uint16_t)(st[2] | (st[3] << 8));
    return 0;
}

static int hub_setup(struct usb_dev *d)
{
    uint8_t hd[9];
    uint32_t *icc, *slot;
    uint16_t chr;
    int p, n, cc;
    char pl[32];
    port_label(d, pl, sizeof(pl));
    if (d->speed >= 4) {
        kprintf("[usb] port %s: USB 3 hub \"%s\" - its USB 3 side is not supported yet (its USB 2 side works)\n",
                pl, d->product);
        return -EOPNOTSUPP;
    }
    if (control(d, 0xA0, 6, 0x2900, 0, 9, hd) < 0) return -EIO;          /* GET_DESCRIPTOR (hub) */
    n = hd[2];
    if (n < 1) return -EIO;
    if (n > 15) n = 15;
    chr = (uint16_t)(hd[3] | (hd[4] << 8));
    d->hub_nports = n;
    d->hub_tt = (chr >> 5) & 3;
    d->hub_pwr_ms = hd[5] * 2;
    memset(d->in_ctx, 0, VMM_PAGE_SIZE);         /* slot context: এটা hub */
    icc = in_ctx(d, 0);
    icc[1] = 1u;                                 /* add: শুধু slot */
    slot = in_ctx(d, 1);
    memcpy(slot, d->out_ctx, d->hc->csz);
    slot[0] |= 1u << 26;                         /* Hub */
    slot[1] = (slot[1] & 0x00FFFFFFu) | ((uint32_t)n << 24);
    if (d->speed == 3) slot[2] = (slot[2] & ~(3u << 16)) | ((uint32_t)d->hub_tt << 16);
    slot[3] = 0;
    cc = command(d->hc, (uint32_t)d->in_phys, (uint32_t)(d->in_phys >> 32), 0,
                 (TRB_CONFIG_EP << 10) | ((uint32_t)d->slot << 24), NULL);
    if (cc != CC_SUCCESS) kprintf("[usb] port %s: hub slot update failed (cc %d)\n", pl, cc);
    for (p = 1; p <= n; p++) control(d, 0x23, 3, HUB_PORT_POWER, (uint16_t)p, 0, NULL);   /* SET_FEATURE */
    timer_sleep_ms(d->hub_pwr_ms > 100 ? (uint64_t)d->hub_pwr_ms : 100);
    kprintf("[usb] port %s: USB hub \"%s\" (%s), %d ports\n", pl, d->product[0] ? d->product : "?",
            speed_name(d->speed), n);
    return 0;
}

static int hub_port_reset(struct usb_dev *h, int p, int *speed)
{
    uint16_t ps = 0, pc = 0;
    uint64_t end;
    if (control(h, 0x23, 3, HUB_PORT_RESET, (uint16_t)p, 0, NULL) < 0) return -EIO;
    end = timer_uptime_ms() + 500;
    for (;;) {
        timer_sleep_ms(10);
        if (hub_port_status(h, p, &ps, &pc) < 0) return -EIO;
        if ((pc & 0x10) && !(ps & 0x10)) break;  /* C_PORT_RESET, reset শেষ */
        if (timer_uptime_ms() > end) return -ETIMEDOUT;
    }
    control(h, 0x23, 1, HUB_C_PORT_RESET, (uint16_t)p, 0, NULL);
    if (!(ps & 0x02)) return -EIO;               /* চালু হয়নি */
    *speed = (ps & 0x200) ? 2 : (ps & 0x400) ? 3 : 1;   /* LS / HS / FS (xHCI speed id) */
    timer_sleep_ms(10);                          /* reset recovery */
    return 0;
}

static void hub_scan(struct usb_dev *h)
{
    int p;
    char pl[32];
    port_label(h, pl, sizeof(pl));
    for (p = 1; p <= h->hub_nports; p++) {
        uint16_t ps, pc;
        if (h->gone || !h->used) return;
        if (hub_port_status(h, p, &ps, &pc) < 0) continue;
        if (pc & 0x01) control(h, 0x23, 1, HUB_C_PORT_CONNECTION, (uint16_t)p, 0, NULL);
        if (pc & 0x01) h->child_failed[p] = 0;   /* ধাপ ৪১শ: আবার লাগানো — আবার চেষ্টা */
        if (pc & 0x02) control(h, 0x23, 1, 17, (uint16_t)p, 0, NULL);       /* C_PORT_ENABLE */
        if (pc & 0x04) control(h, 0x23, 1, 18, (uint16_t)p, 0, NULL);       /* C_PORT_SUSPEND */
        if (pc & 0x08) {
            control(h, 0x23, 1, 19, (uint16_t)p, 0, NULL);                  /* C_PORT_OVER_CURRENT */
            if (ps & 0x08) kprintf("[usb] port %s.%d: over-current! (the device draws too much power)\n", pl, p);
        }
        if (pc & 0x10) control(h, 0x23, 1, HUB_C_PORT_RESET, (uint16_t)p, 0, NULL);
        if (h->child[p] && (!(ps & 0x01) || (pc & 0x01))) {   /* খোলা (বা খুলে আবার লাগানো) */
            struct usb_dev *c = h->child[p];
            h->child[p] = NULL;
            detach_dev(h->hc, c);
        }
        if (!(ps & 0x01)) {
            h->child_failed[p] = 0;
            continue;
        }
        if (!h->child[p] && !h->child_failed[p]) {
            int sp = 1;
            struct usb_dev *c = NULL;
            hid_sleep(h->hc, 100);               /* লাগানোর ঝাঁকুনি থামুক (৩৮ঠ: মাউস/কিবোর্ড চলে) */
            if (h->gone) return;
            if (hub_port_reset(h, p, &sp) < 0) {
                h->child_failed[p] = 1;
                kprintf("[usb] port %s.%d: reset failed\n", pl, p);
                continue;
            }
            if (enumerate_dev(h->hc, h->port, h, p, sp, &c) < 0 || !c || !c->used) {
                h->child_failed[p] = 1;
                control(h, 0x23, 1, 1, (uint16_t)p, 0, NULL);               /* PORT_ENABLE বন্ধ */
            } else {
                h->child[p] = c;
            }
        }
    }
}

static void detach(struct xhci *hc, int port)
{
    struct usb_dev *d = hc->port_dev[port];
    hc->port_dev[port] = NULL;
    detach_dev(hc, d);
}

/* একটা ডিভাইস সরানো (hub হলে আগে তার পেছনের সব) */
static void detach_dev(struct xhci *hc, struct usb_dev *d)
{
    int cc;
    if (!d) return;
    /* ধাপ ৪১ব: hub-এর detach আগে তার পেছনের সব সরায় */
    d->gone = 1;
    if (d->drv) d->drv->detach(d);
    if (d->uv) uv_detach(d);                     /* ধাপ ৪২ছ */
    cc = command(hc, 0, 0, 0, (TRB_DISABLE_SLOT << 10) | ((uint32_t)d->slot << 24), NULL);
    hc->slot_dev[d->slot] = NULL;
    hc->dcbaa[d->slot] = 0;
    /* usb_dev আর bdev থেকে যায় (block স্তর এখনো pointer রাখে) — ঘর আবার ব্যবহার হয় না
     * শুধু HID-এর জন্য */
    if (d->uv) uv_gone(d, cc == CC_SUCCESS);     /* ধাপ ৪২ছ */
    if (cc == CC_SUCCESS) dev_free_dma(d);       /* ধাপ ৪১শ */
    else d->buf_phys = 0;                        /* controller এখনো ধরে থাকতে পারে: বাফার আর কাউকে নয় */
    if (d->kind == 1 && !d->registered) {        /* ধাপ ৪১ল: ভেতরে ডিস্ক নেই, কেউ ধরে নেই — ঘর আর বাফার ফেরত
                                                  * (৪১শ: খালি কার্ড রিডার আর সাড়া না দেওয়া ড্রাইভও) */
        free_dma(&d->buf_phys, MSC_PAGES + 1);
        d->used = 0;
    }
    if (d->kind != 1) d->used = 0;
}

/* ধাপ ৩৮ঠ: লাগানোর পর সংযোগ ২৫০ ms স্থির থাকলে তবেই চেনানো (আধা-ঢোকানো অবস্থায় শুরু নয়)।
 * এর মধ্যে আবার নড়লে গোনা নতুন করে, সব মিলিয়ে ২ s-এর বেশি নয় (তখন পরের বারের দেখায়) */
static int port_stable(struct xhci *hc, uint32_t p)
{
    int i, good = 0;
    for (i = 0; i < 40 && good < 5; i++) {
        uint32_t v;
        hid_sleep(hc, 50);
        v = r32(hc->op, OP_PORTSC(p));
        if (!(v & PORTSC_CCS)) return 0;
        if (v & PORTSC_CSC) {
            w32(hc->op, OP_PORTSC(p), (v & ~(PORTSC_CHANGE | PORTSC_PED)) | PORTSC_CSC);
            good = 0;
            continue;
        }
        good++;
    }
    return good >= 5;
}

static void scan_ports(struct xhci *hc)
{
    uint32_t p;
    for (p = 1; p <= hc->max_ports; p++) {
        uint32_t v = r32(hc->op, OP_PORTSC(p));
        uint64_t now = timer_uptime_ms();
        if (v & PORTSC_CHANGE) w32(hc->op, OP_PORTSC(p), (v & ~(PORTSC_CHANGE | PORTSC_PED)) | (v & PORTSC_CHANGE));
        /* ধাপ ৩৮ঠ: দুই দেখার মাঝে (৩০০ ms) খুলে আবার লাগানো — CCS তখনো ১ কিন্তু CSC আছে: আগে পুরোনোটা
         * সরানো (আগে পুরোনো ডিভাইসই থেকে যেত, নতুনটার কমান্ড তার নামে গিয়ে আটকাত) */
        if ((v & PORTSC_CSC) && (v & PORTSC_CCS) && hc->port_dev[p]) {
            detach(hc, (int)p);
            hc->port_failed[p] = 0;
        }
        if ((v & PORTSC_CCS) && !hc->port_dev[p] && !hc->port_failed[p]) {
            if (hc->flap_quiet_until[p] > now) continue;   /* ৩৮ঠ: খুব বেশি আসা-যাওয়া — একটু থামা */
            if (!booting && !port_stable(hc, p)) continue;  /* ৩৮ঠ: সংযোগ স্থির হোক (বুটে আগেই স্থির) */
            if (enumerate(hc, (int)p) < 0) hc->port_failed[p] = 1;
        } else if (!(v & PORTSC_CCS)) {
            hc->port_failed[p] = 0;
            if (hc->port_dev[p]) {
                detach(hc, (int)p);
                /* ৩৮ঠ: ১০ সেকেন্ডে ৬ বারের বেশি খোলা = সংযোগ ঢিলা — ১০ সেকেন্ড এই পোর্ট উপেক্ষা */
                if (now - hc->flap_ms[p] > 10000) hc->flaps[p] = 0;
                hc->flap_ms[p] = now;
                if (++hc->flaps[p] > 6) {
                    hc->flaps[p] = 0;
                    hc->flap_quiet_until[p] = now + 10000;
                    kprintf("[usb] port %u: the device keeps disconnecting - waiting 10 s (loose plug or cable?)\n", (unsigned)p);
                }
            }
        }
    }
    {                                            /* ধাপ ৩৪ক: hub-এর পোর্টগুলো */
        int i;
        for (i = 0; i < MAX_DEVS; i++) {
            struct usb_dev *h = &devs[i];
            if (h->used && !h->gone && h->hc == hc && h->kind == 5 && h->hub_nports) hub_scan(h);
        }
    }
}

/* ================= কন্ট্রোলার চালু ================= */

static void bios_handoff(struct xhci *hc)
{
    uint32_t off = (r32(hc->base, CAP_HCCP1) >> 16) * 4;
    while (off) {
        uint32_t v = r32(hc->base, off);
        if ((v & 0xFF) == 1) {                   /* USB Legacy Support */
            uint64_t end = timer_uptime_ms() + 1000;
            w32(hc->base, off, v | (1u << 24));  /* OS owned */
            while ((r32(hc->base, off) & (1u << 16)) && timer_uptime_ms() < end) cpu_pause();
            w32(hc->base, off + 4, 0);           /* BIOS-এর SMI বন্ধ */
            return;
        }
        if (!((v >> 8) & 0xFF)) return;
        off += ((v >> 8) & 0xFF) * 4;
    }
}

/* ---------- ধাপ ২০ঙ-২: ইন্টারাপ্ট (MSI) ----------
 * ISR শুধু জানায় (IMAN.IP আর USBSTS.EINT মোছা, EOI, sched_event) — event ring আগের মতো থ্রেডে,
 * hc->lock ধরে পড়া হয় (handle_events), তাই নতুন race নেই। cmdline `usbpoll` = আগের polling। */
#define XHCI_MSI_VECTOR 0x48                     /* 0x48 + controller নম্বর */
int kernel_cmdline_has(const char *word);        /* main.c */

static void xhci_isr(struct interrupt_frame *f)
{
    int h = (int)f->vector - XHCI_MSI_VECTOR;
    if (h >= 0 && h < nhc && hcs[h].irq_vec) {
        struct xhci *hc = &hcs[h];
        hc->irqs++;
        w32(hc->rt, 0x20 + 0x00, 0x3);           /* IMAN: IP মোছা (RW1C), IE চালু থাকে */
        w32(hc->op, OP_USBSTS, 1u << 3);         /* EINT মোছা (RW1C) */
    }
    lapic_eoi();
    /* শুধু USB-র অপেক্ষমাণ (wait_ep/command, usbd) — সবাইকে নয়; কী/মাউসের ডেটা বাফারে ঢুকলে
     * push_key/handle_packet নিজেরাই sched_event ডাকে */
    sched_wq_wake(&usb_wq);
}

static void xhci_irq_off(struct xhci *hc)
{
    hc->irq_vec = 0;
    w32(hc->rt, 0x20 + 0x00, 0x1);               /* IE বন্ধ, IP মোছা */
    w32(hc->op, OP_USBCMD, r32(hc->op, OP_USBCMD) & ~(1u << 2));
    if (hc->pci) pci_disable_msi(hc->pci);
}

static void xhci_irq_on(struct xhci *hc)
{
    uint8_t vec = (uint8_t)(XHCI_MSI_VECTOR + hc->index);
    if (!hc->pci || hc->index >= 8) return;
    idt_register_handler(vec, xhci_isr);
    hc->chk_ms = timer_uptime_ms();
    hc->chk_evs = hc->evs;
    hc->chk_irqs = hc->irqs;
    {
        int kind = pci_enable_msi_any(hc->pci, vec, lapic_id());
        if (kind < 0) {
            kprintf("[usb] controller %d: no MSI - polling\n", hc->index);
            return;
        }
        kprintf("[usb] controller %d: interrupts on (%s vector 0x%x)\n", hc->index, kind == 2 ? "MSI-X" : "MSI", vec);
    }
    hc->irq_vec = vec;
    w32(hc->rt, 0x20 + 0x04, 0);                 /* IMOD 0 — জমানো নয় (QEMU-তে জমালে কমান্ড-প্রতি ~১ ms দেরি) */
    w32(hc->rt, 0x20 + 0x00, 0x3);               /* IMAN: IP মোছা + IE */
    w32(hc->op, OP_USBCMD, r32(hc->op, OP_USBCMD) | (1u << 2));   /* INTE */
}

/* usbd থেকে: ২ s-এ ≥৫০ ঘটনা অথচ একটাও ইন্টারাপ্ট নয় → polling-এ ফেরা */
static void xhci_check_irq(struct xhci *hc)
{
    uint64_t now = timer_uptime_ms();
    if (!hc->irq_vec || now - hc->chk_ms < 2000) return;
    if (hc->evs - hc->chk_evs >= 50 && hc->irqs == hc->chk_irqs) {
        xhci_irq_off(hc);
        kprintf("[WARN] usb: controller %d sends no interrupts - polling it\n", hc->index);
    }
    hc->chk_ms = now;
    hc->chk_evs = hc->evs;
    hc->chk_irqs = hc->irqs;
}

uint64_t usb_irq_total(void)
{
    uint64_t s = 0;
    int h;
    for (h = 0; h < nhc; h++) s += hcs[h].irqs;
    return s;
}

static int hc_setup(struct xhci *hc, struct pci_device *pd)
{
    uint32_t hcs1, hcs2, hcc1, nsp, i;
    uint64_t end, sp_arr;
    pci_enable_device(pd);
    hc->pci = pd;                                /* ধাপ ২০ঙ-২ */
    hc->base = (volatile uint8_t *)vmm_map_mmio(pd->bar[0], 0x10000);
    if (!hc->base) return -EIO;
    hcs1 = r32(hc->base, CAP_HCSP1);
    hcs2 = r32(hc->base, CAP_HCSP2);
    hcc1 = r32(hc->base, CAP_HCCP1);
    hc->op = hc->base + (r32(hc->base, CAP_CAPLENGTH) & 0xFF);
    hc->rt = hc->base + (r32(hc->base, CAP_RTSOFF) & ~0x1Fu);
    hc->db = (volatile uint32_t *)(hc->base + (r32(hc->base, CAP_DBOFF) & ~0x3u));
    hc->max_slots = hcs1 & 0xFF;
    if (hc->max_slots > 64) hc->max_slots = 64;
    hc->max_ports = (hcs1 >> 24) & 0xFF;
    hc->csz = (hcc1 & 4) ? 64 : 32;
    hc->ac64 = hcc1 & 1;
    hc->max_psa = (hcc1 >> 12) & 0xF;           /* ধাপ ৩৬চ: UAS-এর stream */
    bios_handoff(hc);

    /* থামানো, তারপর reset */
    w32(hc->op, OP_USBCMD, r32(hc->op, OP_USBCMD) & ~1u);
    end = timer_uptime_ms() + 1000;
    while (!(r32(hc->op, OP_USBSTS) & 1) && timer_uptime_ms() < end) cpu_pause();
    w32(hc->op, OP_USBCMD, 2);
    end = timer_uptime_ms() + 1000;
    while ((r32(hc->op, OP_USBCMD) & 2) || (r32(hc->op, OP_USBSTS) & (1u << 11))) {
        if (timer_uptime_ms() > end) return -ETIMEDOUT;
        cpu_pause();
    }
    w32(hc->op, OP_CONFIG, hc->max_slots);

    hc->dcbaa_phys = dma(hc, 1);
    if (!hc->dcbaa_phys) return -ENOMEM;
    hc->dcbaa = (uint64_t *)pmm_phys_to_virt(hc->dcbaa_phys);
    nsp = ((hcs2 >> 27) & 0x1F) | (((hcs2 >> 21) & 0x1F) << 5);
    if (nsp) {                                   /* scratchpad: কন্ট্রোলারের নিজের মেমোরি */
        uint64_t *arr;
        sp_arr = dma(hc, 1);
        if (!sp_arr) return -ENOMEM;
        arr = (uint64_t *)pmm_phys_to_virt(sp_arr);
        for (i = 0; i < nsp && i < 512; i++) {
            arr[i] = dma(hc, 1);
            if (!arr[i]) return -ENOMEM;
        }
        hc->dcbaa[0] = sp_arr;
    }
    w64(hc->op, OP_DCBAAP, hc->dcbaa_phys);

    if (ring_init(hc, &hc->cmd) < 0) return -ENOMEM;
    w64(hc->op, OP_CRCR, hc->cmd.phys | 1u);

    hc->ev_phys = dma(hc, 1);
    hc->erst_phys = dma(hc, 1);
    if (!hc->ev_phys || !hc->erst_phys) return -ENOMEM;
    hc->ev = (volatile struct trb *)pmm_phys_to_virt(hc->ev_phys);
    {
        uint32_t *erst = (uint32_t *)pmm_phys_to_virt(hc->erst_phys);
        erst[0] = (uint32_t)hc->ev_phys;
        erst[1] = (uint32_t)(hc->ev_phys >> 32);
        erst[2] = EV_TRBS;
    }
    hc->ev_deq = 0;
    hc->ev_ccs = 1;
    w32(hc->rt, 0x20 + 0x08, 1);                 /* ERSTSZ */
    w64(hc->rt, 0x20 + 0x18, hc->ev_phys);       /* ERDP */
    w64(hc->rt, 0x20 + 0x10, hc->erst_phys);     /* ERSTBA (শেষে) */
    w32(hc->rt, 0x20 + 0x00, 0);                 /* IMAN: ইন্টারাপ্ট বন্ধ — polling */

    w32(hc->op, OP_USBCMD, 1);                   /* চালু */
    end = timer_uptime_ms() + 1000;
    while (r32(hc->op, OP_USBSTS) & 1) {
        if (timer_uptime_ms() > end) return -ETIMEDOUT;
        cpu_pause();
    }
    for (i = 1; i <= hc->max_ports; i++) {       /* port-এ বিদ্যুৎ */
        uint32_t v = r32(hc->op, OP_PORTSC(i));
        if (!(v & PORTSC_PP)) w32(hc->op, OP_PORTSC(i), (v & ~(PORTSC_CHANGE | PORTSC_PED)) | PORTSC_PP);
    }
    hc->lock = (struct kmutex)KMUTEX_INIT("xhci");
    return 0;
}

/* ধাপ ২৪ঘ: kmon "usbstat" — পেন ড্রাইভ/USB ডিস্কের কমান্ড, সময়, ভুল; reset = শূন্য থেকে */
/* ধাপ ৩৮ঢ: kmon usbports — প্রতিটা controller-এর প্রতিটা root port, এক লাইনে:
 *   "<controller> <port> usb<2|3> <in-use|free> <removable|built-in>"
 * USB 2/3 আসে Supported Protocol capability থেকে (একটা USB 3 সকেট দুটো port: একটা USB 2,
 * একটা USB 3)। শুধু PORTSC পড়া — কিছুই লেখে না, lock লাগে না। */
void usb_ports_dump(void)
{
    int h;
    for (h = 0; h < nhc; h++) {
        struct xhci *hc = &hcs[h];
        uint8_t major[256];
        uint32_t off, p;
        if (!hc->base || !hc->op) continue;
        memset(major, 0, sizeof(major));
        off = (r32(hc->base, CAP_HCCP1) >> 16) * 4;
        while (off && off < 0x10000) {
            uint32_t v = r32(hc->base, off);
            if ((v & 0xFF) == 2) {                       /* Supported Protocol */
                uint32_t w2 = r32(hc->base, off + 8), first = w2 & 0xFF, cnt = (w2 >> 8) & 0xFF, k;
                for (k = 0; k < cnt && first + k < 256; k++) major[first + k] = (uint8_t)(v >> 24);
            }
            if (!((v >> 8) & 0xFF)) break;
            off += ((v >> 8) & 0xFF) * 4;
        }
        for (p = 1; p <= hc->max_ports && p < 256; p++) {
            uint32_t v = r32(hc->op, OP_PORTSC(p));
            if (v == 0xFFFFFFFFu) continue;
            kprintf("%d %u usb%u %s %s\n", h, (unsigned)p, major[p] ? (unsigned)major[p] : 0u,
                    (v & PORTSC_CCS) ? "in-use" : "free", (v & (1u << 30)) ? "built-in" : "removable");
        }
    }
}

void usb_stat_dump(int reset)
{
    int i, any = 0;
    for (i = 0; i < MAX_DEVS; i++) {
        struct usb_dev *d = &devs[i];
        if (!d->used || d->kind != 1) continue;
        any = 1;
        if (reset) {
            d->st_cmds = d->st_rd = d->st_wr = d->st_bytes = d->st_ns = d->st_max_ns = 0;
            d->st_lock_ns = d->st_lock_max_ns = d->st_timeouts = d->st_stalls = d->st_errors = 0;
            d->st_sense = d->st_retries = d->st_resets = 0;   /* ধাপ ২৭ক-৩ */
            d->st_fastfail = 0;                             /* ধাপ ২৭ক-৪ */
            continue;
        }
        kprintf("/dev/%s  %s  (%s, %s)\n", d->bdev.name, d->product,
                d->speed == 4 ? "5 Gb/s" : d->speed == 3 ? "480 Mb/s" : d->speed == 1 ? "12 Mb/s" : "slow",
                d->uas ? (d->uas_streams ? "UAS with streams" : "UAS") : "Bulk-Only");   /* ৩৬চ */
        kprintf("  commands %llu (read %llu, write %llu), %llu KiB\n", (unsigned long long)d->st_cmds,
                (unsigned long long)d->st_rd, (unsigned long long)d->st_wr, (unsigned long long)(d->st_bytes / 1024));
        kprintf("  time in commands %llu ms, average %llu us, longest %llu ms\n",
                (unsigned long long)(d->st_ns / 1000000),
                (unsigned long long)(d->st_cmds ? d->st_ns / d->st_cmds / 1000 : 0),
                (unsigned long long)(d->st_max_ns / 1000000));
        kprintf("  speed %llu KiB/s while busy\n",
                (unsigned long long)(d->st_ns ? d->st_bytes * 1000000000ull / d->st_ns / 1024 : 0));
        kprintf("  waiting for the USB lock %llu ms (longest %llu ms)\n", (unsigned long long)(d->st_lock_ns / 1000000),
                (unsigned long long)(d->st_lock_max_ns / 1000000));
        kprintf("  timeouts %llu, stalls %llu, failed commands %llu\n", (unsigned long long)d->st_timeouts,
                (unsigned long long)d->st_stalls, (unsigned long long)d->st_errors);
        /* ধাপ ২৭ক-৩ */
        kprintf("  drive said no %llu times (last sense %x/%02x/%02x), tried again %llu, resets %llu\n",
                (unsigned long long)d->st_sense, d->last_sense[0], d->last_sense[1], d->last_sense[2],
                (unsigned long long)d->st_retries, (unsigned long long)d->st_resets);
        if (d->st_fastfail) kprintf("  gave up at once %llu times (drive was not answering)\n",
                                    (unsigned long long)d->st_fastfail);   /* ধাপ ২৭ক-৪ */
    }
    /* ধাপ ২৫ক: কিবোর্ড/মাউস কতক্ষণ সেবা পায়নি (বড় হলে = তখন মাউস আটকে ছিল) */
    if (reset) hid_gap_max_ms = usbd_skips = 0;
    else if (hid_last_ms) kprintf("keyboard/mouse: longest pause %llu ms (busy controller skipped %llu times)\n",
                                  (unsigned long long)hid_gap_max_ms, (unsigned long long)usbd_skips);
    if (!reset) {                                /* ধাপ ২০ঙ-২ */
        int h;
        for (h = 0; h < nhc; h++) {
            if (hcs[h].irq_vec)
                kprintf("controller %d: interrupts (MSI vector 0x%x): %llu, events %llu\n", h, hcs[h].irq_vec,
                        (unsigned long long)hcs[h].irqs, (unsigned long long)hcs[h].evs);
            else
                kprintf("controller %d: polled (no interrupts), events %llu\n", h, (unsigned long long)hcs[h].evs);
        }
    }
    /* ধাপ ২৫খ: write-back cache — কতগুলো ছোট লেখা জমে কয়টা বড় কমান্ড হলো */
    if (reset) {
        block_wb_reset_stats();
    } else {
        struct block_wb_stats w;
        block_wb_get_stats(&w);
        kprintf("write cache: %s, %llu small writes cached (%llu merged), not yet written %llu KiB\n",
                w.enabled ? "on" : "off (early boot)", (unsigned long long)w.cached_writes,
                (unsigned long long)w.absorbed, (unsigned long long)w.dirty_kib);
        kprintf("  flushed %llu KiB in %llu commands (average %llu KiB), %llu flushes, %llu forced\n",
                (unsigned long long)(w.chunks * 4), (unsigned long long)w.commands,
                (unsigned long long)(w.commands ? w.chunks * 4 / w.commands : 0),
                (unsigned long long)w.flushes, (unsigned long long)w.forced);
        if (w.errors || w.lost_chunks) {
            kprintf("  errors %llu, lost %llu KiB\n", (unsigned long long)w.errors,
                    (unsigned long long)(w.lost_chunks * 4));
        }
        {                                        /* ধাপ ৩৬ণ */
            struct block_ra_stats r;
            block_ra_get_stats(&r);
            kprintf("read cache: %llu of %llu MiB used; read-ahead %llu KiB in %llu commands (average %llu KiB)\n",
                    (unsigned long long)(r.cache_bytes >> 20), (unsigned long long)(r.cache_max_bytes >> 20),
                    (unsigned long long)(r.chunks * 4), (unsigned long long)r.commands,
                    (unsigned long long)(r.commands ? r.chunks * 4 / r.commands : 0));
            if (r.reclaimed_pages) kprintf("  %llu MiB given back to programs (RAM was low)\n",
                                           (unsigned long long)(r.reclaimed_pages * 4 / 1024));
        }
    }
    if (!reset) au_stat_dump();                  /* ধাপ ৩৩ড */
    if (!reset) bt_stat_dump();                  /* ধাপ ৩৫ক */
    if (!reset) un_stat_dump();                  /* ধাপ ৪১ষ */
    if (!reset) uv_stat_dump();                  /* ধাপ ৪২ছ */
    if (reset) kprintf("usbstat: counters cleared\n");
    else if (!any) kprintf("no USB storage\n");
}

/* usbd: ২০ ms পরপর (কিবোর্ড/মাউস থাকলে ৮ ms) — রিপোর্ট, লাগানো/খোলা, auto-mount */
static int usbd(void *arg)
{
    uint64_t last_scan = 0;
    (void)arg;
    for (;;) {
        int h, i, hid = 0;
        uint64_t now = timer_uptime_ms(), seen = usb_wq;   /* ধাপ ২০ঙ-২ */
        for (h = 0; h < nhc; h++) {
            struct xhci *hc = &hcs[h];
            /* ধাপ ২৫গ: পেন ড্রাইভ এই controller ধরে আছে (একটা কমান্ডই কখনো ২-৩ সেকেন্ড) —
             * অপেক্ষা না করে পরেরটায়; এর মাউস/কিবোর্ড scsi_rw/wait_ep-এর ভেতরেই সেবা পায়।
             * আগে এখানে আটকে থাকত, তাই অন্য controller-এর মাউসও থেমে যেত। */
            if (!kmutex_trylock(&hc->lock)) {
                usbd_skips++;
                for (i = 0; i < MAX_DEVS; i++)
                    if (devs[i].used && !devs[i].gone && devs[i].hc == hc && devs[i].kind >= 2) hid = 1;
                continue;
            }
            for (i = 0; i < MAX_DEVS; i++) {
                struct usb_dev *d = &devs[i];
                if (d->used && !d->gone && d->hc == hc && d->kind >= 2) hid = 1;
            }
            hid_service_hc(hc);                      /* ধাপ ২৫ক: একই কাজ, এক জায়গায় (handle_events সহ) */
            au_service_hc(hc);                       /* ধাপ ৩৩ড: USB অডিও চালু/থামা */
            uv_service_hc(hc);                       /* ধাপ ৪২ছ */
            if (now - last_scan >= 300) {
                hc_busy(hc, "checking the USB ports");   /* ৩৮ঠ: hangwatch */
                enum_busy_hc = hc;                       /* ৩৮ঠ: চেনানোর অপেক্ষাতেও HID */
                scan_ports(hc);
                enum_busy_hc = NULL;
                hc_idle(hc);
            }
            xhci_check_irq(hc);                      /* ধাপ ২০ঙ-২ */
            kmutex_unlock(&hc->lock);
        }
        if (now - last_scan >= 300) last_scan = now;
        uv_idle();                                   /* ধাপ ৪২ছ */
        if (au_need_dsp) {                           /* ধাপ ৩৩ড: HDA না থাকলেও রেকর্ড (devfs — lock-এর বাইরে) */
            au_need_dsp = 0;
            hda_dsp_for_usb_mic();
        }
        for (i = 0; i < MAX_DEVS; i++) {             /* lock-এর বাইরের কাজ */
            struct usb_dev *d = &devs[i];
            if (d->used && d->need_scan) {
                int parts;
                d->need_scan = 0;
                parts = partition_scan(&d->bdev);
                if (parts > 0) kprintf("[usb] /dev/%s: %d partition(s)\n", d->bdev.name, parts);
            }
            if (d->used && (d->need_umount == 1 || (d->need_umount == 2 && now - d->umount_ms >= 2000))) {
                size_t k;
                int still = 0, first = d->need_umount == 1;
                d->need_umount = 0;
                for (k = 0; d->mountpoint[0] && k < vfs_mount_count(); k++) {
                    const struct mount *m = vfs_mount_at(k);
                    if (m && m->active && !strcmp(m->path, d->mountpoint) && !strncmp(m->source, d->bdev.name, strlen(d->bdev.name))) still = 1;
                }
                if (!still) { if (first) kprintf("[usb] /dev/%s removed\n", d->bdev.name); }
                else if (vfs_umount(d->mountpoint) == 0) {
                    kprintf("[usb] /dev/%s removed - %s unmounted\n", d->bdev.name, d->mountpoint);
                    still = 0;
                } else if (first)
                    kprintf("[usb] /dev/%s removed while files were open on %s! (umount it next time)\n",
                            d->bdev.name, d->mountpoint);
                /* ধাপ ৩৮ণ: কিছু mount না থাকলে ডিস্কের নাম আর এই ঘর ছেড়ে দেওয়া — আবার লাগালে
                 * একই নাম (sdb), ৩২টা লাগানোর পরেও কাজ করে। mount থেকে গেলে আগের মতো রাখা */
                if (!still && d->gone && block_release(&d->bdev) == 0) {
                    kprintf("[usb] /dev/%s: name and slot free again\n", d->bdev.name);
                    if (d->buf_phys) pmm_free_pages(d->buf_phys, MSC_PAGES + 1);
                    d->buf_phys = 0;
                    d->registered = 0;
                    d->used = 0;
                } else if (d->gone) {            /* ধাপ ৪১শ: ফাইল বন্ধ হলে (২ s পরপর দেখা) তখন — আগে ঘর আর বাফার থেকেই যেত */
                    d->need_umount = 2;
                    d->umount_ms = now;
                }
            }
        }
        if (fs_ready) {
            for (i = 0; i < MAX_DEVS; i++) {
                struct usb_dev *d = &devs[i];
                if (d->used && !d->gone && d->optical) od_poll(d);   /* ধাপ ৪১ল */
                if (d->od_gone) continue;
                if (d->used && !d->gone && d->kind == 1 && d->registered && !d->mount_tried && !d->need_scan) msc_automount(d);
            }
        }
        /* ধাপ ২০ঙ-২: সব controller ইন্টারাপ্টে থাকলে কিবোর্ড/মাউসের রিপোর্ট, লাগানো/খোলা — সবই
         * ঘটনা হয়ে জাগায়; তাই ১০০ ms পর্যন্ত ঘুম (port দেখা তবু ৩০০ ms পরপর)। নইলে আগের মতো */
        {
            int all_irq = nhc > 0, held = 0;
            for (h = 0; h < nhc; h++) if (!hcs[h].irq_vec) all_irq = 0;
            /* কী চেপে ধরা থাকলে পুনরাবৃত্তি (৩৩ ms) usbd নিজে বানায় — তখন আগের মতো ৮ ms */
            for (i = 0; i < MAX_DEVS; i++)
                if (devs[i].used && !devs[i].gone && devs[i].kind == 2 && devs[i].held) held = 1;
            if (all_irq && msc_busy_hc && ((un_dev && un_dev->hc != msc_busy_hc) || uv.running)) sched_sleep_ms(1);   /* ৪১ষ: অন্য controller-এর ফোনের নেট বসে না থাকে; ৪২ছ: ক্যামেরাও */
            else if (all_irq && msc_busy_hc) sched_sleep_ms(8);   /* পেন ড্রাইভ চলছে: HID wait_ep-এর ভেতরে সেবা পায় */
            else if (all_irq) sched_wq_wait(&usb_wq, seen, held ? 8 : 100);
            else timer_sleep_ms(hid ? 8 : 20);
        }
    }
    return 0;
}

void usb_storage_ready(void)
{
    fs_ready = 1;
}

/* ধাপ ৪১ব: probe table থেকে, প্রতিটা xHCI controller-এ একবার (পোর্ট দেখা usb_init-এ, সবগুলোর পরে) */
static int xhci_probe(struct pci_device *pd)
{
    static unsigned seen;
    unsigned n = seen++;
    struct xhci *hc;
    if (n >= MAX_HC || !pd->bar[0] || pd->bar_is_io[0]) return -ENODEV;
    hc = &hcs[nhc];
    memset(hc, 0, sizeof(*hc));
    hc->index = nhc;
    if (hc_setup(hc, pd) < 0) {
        kprintf("[usb] xHCI controller %u did not start\n", n);
        return -EIO;
    }
    nhc++;
    return 0;
}

static const struct pci_match xhci_ids[] = { PCI_MATCH_CLASS(0x0C, 0x03, 0x30) };
static struct pci_driver xhci_driver = { .name = "xhci", .ids = xhci_ids, .nids = 1, .probe = xhci_probe };

int usb_init(void)
{
    int i;
    nhc = 0;
    joy_init();                                  /* ধাপ ৪০খ: /dev/js0..3 (কন্ট্রোলার না থাকলেও — kmon joytest) */
    pci_driver_register(&xhci_driver);           /* ধাপ ৪১ব */
    if (!nhc) return 0;
    timer_sleep_ms(150);                         /* port-এর link তৈরি হতে সময় */
    for (i = 0; i < nhc; i++) {
        kmutex_lock(&hcs[i].lock);
        scan_ports(&hcs[i]);
        hc_idle(&hcs[i]);                        /* ৩৮ঠ: enumerate-এর busy চিহ্ন মোছা */
        kmutex_unlock(&hcs[i].lock);
    }
    booting = 0;
    if (!kernel_cmdline_has("usbpoll")) {        /* ধাপ ২০ঙ-২ */
        for (i = 0; i < nhc; i++) xhci_irq_on(&hcs[i]);
    }
    sched_create_kthread("usbd", usbd, NULL);
    return nhc;
}

int64_t usb_list(char *buf, size_t len)
{
    size_t o = 0;
    int i;
    if (!len) return 0;
    buf[0] = '\0';
    for (i = 0; i < MAX_DEVS && o + 1 < len; i++) {
        struct usb_dev *d = &devs[i];
        const char *k;
        if (!d->used || d->gone) continue;
        k = d->drv ? d->drv->name : "other";     /* ধাপ ৪১ব */
        {
            char pl[32] = "";
            if (d->parent) {                     /* ধাপ ৩৪ক: hub-এর পেছনে — নামের আগে "[3.2] " */
                char t[28];
                port_label(d, t, sizeof(t));
                ksnprintf(pl, sizeof(pl), "[%s] ", t);
            }
            o += (size_t)ksnprintf(buf + o, len - o, "%d %d %04x:%04x %s %s %s %s%s\n", d->hc->index, d->port, d->vid,
                                   d->pid, speed_name(d->speed), k,
                                   d->kind == 1 && d->registered ? d->bdev.name : "-", pl,
                                   d->product[0] ? d->product : (d->kind == 1 ? d->bdev.model : "?"));
        }
    }
    if (o >= len) o = len - 1;
    return (int64_t)o;
}

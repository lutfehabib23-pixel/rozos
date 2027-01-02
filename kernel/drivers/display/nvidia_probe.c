/* rozOS — NVIDIA কার্ড চেনা (ধাপ ৪২aw), শুধু পড়া: কার্ডে বা PCI-তে কিছু লেখা হয় না → /dev/gpuinfo
 *
 * এটা ড্রাইভার নয়, পরের ধাপের (GSP চালু করা) আগে জানা: কোন চিপ, VRAM কত, FSP (কার্ডের নিরাপত্তা-প্রসেসর) ঠিকমতো
 * উঠেছে কিনা, কোন PCIe গতিতে। BAR0-র মাত্র চারটা রেজিস্টার। PCI-তে memory decoding বন্ধ থাকলে BAR0 ধরাই হয় না।
 * রেজিস্টারের ঠিকানা: Linux-এর nouveau (MIT লাইসেন্সের অংশ) আর NVIDIA open-gpu-kernel-modules (MIT)। */

#include <stdint.h>
#include <stddef.h>
#include <rozos/display.h>
#include <rozos/devfs.h>
#include <rozos/pci.h>
#include <rozos/vmm.h>
#include <rozos/string.h>
#include <rozos/printf.h>

#define NV_BOOT_0        0x000000                /* বিট 20-28 চিপ, 0-7 revision */
#define NV_BOOT_1        0x000004                /* বিট 16-17: ভাগ করা (virtual) GPU */
#define NV_USABLE_FB_MB  0x1183a4                /* GA102 থেকে: VRAM, MiB */
#define NV_GB20X_FSP     0xad00bc                /* GB20x: 0xFF = FSP ঠিকমতো উঠেছে */

static char text[768];
static size_t text_len;

static int64_t gpuinfo_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    if (off >= text_len) return 0;
    if (len > text_len - off) len = (size_t)(text_len - off);
    memcpy(buf, text + off, len);
    return (int64_t)len;
}

static int rd(const struct pci_device *d, uint32_t reg, uint32_t *v)
{
    volatile uint8_t *m = (volatile uint8_t *)vmm_map_mmio(d->bar[0] + (reg & ~0xFFFu), 4096);
    if (!m) return 0;
    *v = *(volatile uint32_t *)(m + (reg & 0xFFF));
    return *v != 0xFFFFFFFFu && (*v & 0xFFFF0000u) != 0xBADF0000u;       /* যন্ত্র নেই / পড়া বারণ */
}

static const char *chip_name(uint32_t c)
{
    static const struct { uint16_t id; const char *name; } t[] = {
        { 0x172, "GA102" }, { 0x173, "GA103" }, { 0x174, "GA104" }, { 0x176, "GA106" }, { 0x177, "GA107" },
        { 0x192, "AD102" }, { 0x193, "AD103" }, { 0x194, "AD104" }, { 0x196, "AD106" }, { 0x197, "AD107" },
        { 0x1b2, "GB202" }, { 0x1b3, "GB203" }, { 0x1b5, "GB205" }, { 0x1b6, "GB206" }, { 0x1b7, "GB207" },
    };
    size_t i;
    for (i = 0; i < sizeof(t) / sizeof(t[0]); i++) if (t[i].id == c) return t[i].name;
    return "unknown";
}

static void add(const char *key, const char *val)
{
    int n = ksnprintf(text + text_len, sizeof(text) - text_len, "%s=%s\n", key, val);
    if (n > 0 && (size_t)n < sizeof(text) - text_len) text_len += (size_t)n;
}

void nvidia_probe_init(void)
{
    struct pci_device *d = NULL;
    uint32_t v, chip = 0;
    uint8_t cap;
    char b[64];
    size_t i;
    for (i = 0; i < pci_device_count(); i++) {
        struct pci_device *p = pci_device_at(i);
        if (p && p->vendor_id == 0x10DE && p->class_code == 0x03) { d = p; break; }
    }
    if (!d) return;
    ksnprintf(b, sizeof(b), "%02x:%02x.%x %04x:%04x", d->bus, d->slot, d->func, d->vendor_id, d->device_id);
    add("pci", b);
    cap = pci_find_cap(d, 0x10);                 /* PCI Express: +12 পারে, +18 এখন */
    if (cap) {
        uint32_t can = pci_read32(d, (uint8_t)(cap + 12)), now = pci_read16(d, (uint8_t)(cap + 18));
        ksnprintf(b, sizeof(b), "gen%u x%u (can do gen%u x%u)", (unsigned)(now & 15), (unsigned)(now >> 4 & 63), (unsigned)(can & 15), (unsigned)(can >> 4 & 63));
        add("pcie", b);
    }
    for (i = 0; i < 6; i++) {
        char k[8];
        if (!d->bar[i]) continue;
        ksnprintf(k, sizeof(k), "bar%u", (unsigned)i);
        ksnprintf(b, sizeof(b), "%s 0x%llx", d->bar_is_io[i] ? "io" : "mem", (unsigned long long)d->bar[i]);
        add(k, b);
    }
    if (!(pci_read16(d, PCI_COMMAND) & PCI_CMD_MEMORY) || !d->bar[0] || d->bar_is_io[0]) add("chip", "not read (the card's memory is switched off)");
    else if (!rd(d, NV_BOOT_0, &v)) add("chip", "not read (the card does not answer)");
    else {
        chip = v >> 20 & 0x1FF;
        ksnprintf(b, sizeof(b), "%s (0x%x), revision %x%x", chip_name(chip), (unsigned)chip, (unsigned)(v >> 4 & 15), (unsigned)(v & 15));
        add("chip", b);
        ksnprintf(b, sizeof(b), "0x%08x", (unsigned)v);
        add("boot0", b);
        if (rd(d, NV_BOOT_1, &v) && (v & 0x30000)) add("virtual", "yes");
        if (chip >= 0x172 && chip <= 0x1b7 && rd(d, NV_USABLE_FB_MB, &v) && v >= 1024 && v <= 131072) {
            ksnprintf(b, sizeof(b), "%u", (unsigned)v);
            add("vram_mb", b);
        }
        if (chip >= 0x1b2 && chip <= 0x1b7) {
            if (!rd(d, NV_GB20X_FSP, &v)) add("fsp", "not readable");
            else {
                ksnprintf(b, sizeof(b), "%s (0x%x)", v == 0xFF ? "started" : "not started", (unsigned)v);
                add("fsp", b);
            }
        }
    }
    add("driver", "none yet (only identified; the boot framebuffer shows the picture)");
    devfs_register("gpuinfo", gpuinfo_read, NULL, NULL);
    for (i = 0; i < text_len; ) {                /* লগে এক লাইনে একটা */
        size_t e = i;
        while (e < text_len && text[e] != '\n') e++;
        kprintf("nvidia: %.*s\n", (int)(e - i), text + i);
        i = e + 1;
    }
}

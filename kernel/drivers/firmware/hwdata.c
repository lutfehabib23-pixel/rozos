/* rozOS — ধাপ ৩৮ঢ: /dev/smbios আর /dev/edid (Hardware Information-এর জন্য)
 *
 * দুটোই শুধু পড়ার। কার্নেল টেবিলটা একবার কপি করে রাখে, পার্স করে না — মানে বোঝার কাজ
 * userland/gfx/hwinfo.c-র। SMBIOS-এ সিরিয়াল নম্বরও থাকে (ফার্মওয়্যার যেমন দেয়); hwinfo
 * সেগুলো কখনো পড়ে না। বিন্যাস rozos/hwdata.h-এ। */
#include <stdint.h>
#include <stddef.h>
#include <rozos/hwdata.h>
#include <rozos/bootinfo.h>
#include <rozos/devfs.h>
#include <rozos/heap.h>
#include <rozos/vmm.h>
#include <rozos/string.h>
#include <rozos/printf.h>

static uint8_t *smb_buf;          /* 32 বাইট entry point + table */
static uint32_t smb_len;

static int64_t smbios_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    (void)ctx;
    if (off >= smb_len) return 0;
    if (len > smb_len - off) len = (size_t)(smb_len - off);
    memcpy(buf, smb_buf + off, len);
    return (int64_t)len;
}

static int64_t edid_read(void *ctx, uint64_t off, void *buf, size_t len)
{
    const uint8_t *e;
    uint32_t n = fb_edid(&e);
    (void)ctx;
    if (off >= n) return 0;
    if (len > n - off) len = (size_t)(n - off);
    memcpy(buf, e + off, len);
    return (int64_t)len;
}

static int sum_ok(const uint8_t *p, unsigned n)
{
    uint8_t s = 0;
    unsigned i;
    for (i = 0; i < n; i++) s = (uint8_t)(s + p[i]);
    return s == 0;
}

/* entry point পড়ে টেবিলের ঠিকানা আর মাপ; 0 = চেনা গেল না */
static int smbios_entry(uint64_t phys, uint8_t ep[32], uint64_t *tab, uint32_t *tlen)
{
    const volatile uint8_t *p = (const volatile uint8_t *)vmm_map_mmio(phys, 32);
    unsigned i, n;
    if (!p) return 0;
    for (i = 0; i < 32; i++) ep[i] = p[i];
    if (!memcmp(ep, "_SM3_", 5)) {                    /* SMBIOS 3: 64-বিট, মাপ = সর্বোচ্চ */
        n = ep[6];
        if (n < 0x18 || n > 32 || !sum_ok(ep, n)) return 0;
        memset(ep + n, 0, 32 - n);
        *tlen = (uint32_t)ep[12] | (uint32_t)ep[13] << 8 | (uint32_t)ep[14] << 16 | (uint32_t)ep[15] << 24;
        *tab = 0;
        for (i = 0; i < 8; i++) *tab |= (uint64_t)ep[16 + i] << (8 * i);
        return 1;
    }
    if (!memcmp(ep, "_SM_", 4)) {                     /* SMBIOS 2.x: 32-বিট */
        n = ep[5];
        if (n < 0x1E || n > 32 || !sum_ok(ep, n) || memcmp(ep + 16, "_DMI_", 5)) return 0;
        memset(ep + n, 0, 32 - n);
        *tlen = (uint32_t)ep[22] | (uint32_t)ep[23] << 8;
        *tab = (uint64_t)ep[24] | (uint64_t)ep[25] << 8 | (uint64_t)ep[26] << 16 | (uint64_t)ep[27] << 24;
        return 1;
    }
    return 0;
}

void hwdata_init(void)
{
    const struct bootinfo *bi = bootinfo();
    const uint8_t *e;
    uint8_t ep[32];
    uint64_t tab = 0;
    uint32_t tlen = 0, i;
    int ok = 0;

    if (bi->smbios64_phys) ok = smbios_entry(bi->smbios64_phys, ep, &tab, &tlen);
    if (!ok && bi->smbios32_phys) ok = smbios_entry(bi->smbios32_phys, ep, &tab, &tlen);
    if (ok && tab && tlen >= 4) {
        const volatile uint8_t *t;
        if (tlen > HWDATA_SMBIOS_MAX - 32) tlen = HWDATA_SMBIOS_MAX - 32;
        t = (const volatile uint8_t *)vmm_map_mmio(tab, tlen);
        smb_buf = t ? (uint8_t *)kmalloc(32 + tlen) : NULL;
        if (smb_buf) {
            memcpy(smb_buf, ep, 32);
            for (i = 0; i < tlen; i++) smb_buf[32 + i] = t[i];
            smb_len = 32 + tlen;
            devfs_register("smbios", smbios_read, NULL, NULL);
            kprintf("hwdata: SMBIOS %u.%u, %u byte table -> /dev/smbios\n",
                    (unsigned)(ep[0] == '_' && ep[3] == '3' ? ep[7] : ep[6]),
                    (unsigned)(ep[0] == '_' && ep[3] == '3' ? ep[8] : ep[7]), (unsigned)tlen);
        }
    } else {
        kprintf("hwdata: no SMBIOS table from the firmware\n");
    }
    if (fb_edid(&e) >= 128) {
        devfs_register("edid", edid_read, NULL, NULL);
        kprintf("hwdata: monitor EDID, %u bytes -> /dev/edid\n", (unsigned)fb_edid(&e));
    } else {
        kprintf("hwdata: no monitor EDID from the boot loader\n");
    }
}

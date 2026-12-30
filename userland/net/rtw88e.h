/* rozOS — RTL8188EU চালানো (ধাপ ৩৬ক), userland-এ /dev/rtw0 দিয়ে
 *
 * ধাপগুলো FreeBSD rtwn(4)-এর (if_rtwn.c rtwn_init, r88eu_init.c, r92c_init.c, r92c_chan.c, r88e_chan.c,
 * r92c_llt.c, if_rtwn_fw.c, r88e_fw.c, if_rtwn_efuse.c, r88e_rom.c, r92c_calib.c lc_calib, r88e_rx.c) থেকে
 * C-তে সরাসরি নেওয়া, net80211 ছাড়া। লাইসেন্স ISC — rtw88e_regs.h-এর মাথায় পুরো লেখা আর নাম।
 * শুধু header (rozwifid.c #include করে)। ৩৬খ: IQ calibration (r88e_calib.c), TX descriptor (r92c_tx.c, r88e_tx.c,
 * r92cu_tx.c), firmware command (r88e_fw.c), যুক্ত অবস্থার রেজিস্টার (if_rtwn.c rtwn_run)। */
#ifndef ROZOS_RTW88E_H
#define ROZOS_RTW88E_H
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <time.h>
#include "rtw88e_regs.h"

#define RTW_DEV     "/dev/rtw0"
#define RTW_FW      "/lib/firmware/rtlwifi/rtl8188eufw.bin"
#define RTW_FW_88F  "/lib/firmware/rtlwifi/rtl8188fufw.bin"
#define RTW_RXOFF   0x10000
enum { RTW_88E, RTW_88F };                                   /* ধাপ ৪২ঠ: sc->chip — RTL8188EU, RTL8188FU (rtw88f.h) */

struct rtw {
    int fd, ntx, err, fwver, fwsub, ready;
    uint8_t mac[6], rom[R88E_EFUSE_MAP_LEN];
    uint8_t cck_tx_pwr[R88E_GROUP_2G], ht40_tx_pwr[R88E_GROUP_2G - 1];
    int8_t ofdm_diff, bw20_diff;
    uint8_t crystalcap, regulatory, board_type, thermal;
    uint32_t rf_chnlbw, rcr;
    int nhq, nnq, nlq, chan, next_rom;
    int maxpkt, fwcur;                                       /* ধাপ ৩৬খ: USB bulk-এর সর্বোচ্চ প্যাকেট, firmware বাক্স */
    int chip;                                                /* ধাপ ৪২ঠ: RTW_88E বা RTW_88F, rtw_read_rom-এর আগে ঠিক করতে হয় */
    char name[40];
    void (*log)(const char *fmt, ...);
};

/* ---------- রেজিস্টার (USB vendor request, কার্নেল /dev/rtw0) ---------- */
static void rtw_delay(int us)
{
    struct timespec ts;
    if (us < 20) return;                                     /* USB-র নিজের দেরিই যথেষ্ট */
    ts.tv_sec = us / 1000000;
    ts.tv_nsec = (long)(us % 1000000) * 1000;
    nanosleep(&ts, NULL);
}

static uint32_t rtw_rd(struct rtw *sc, uint16_t a, int n)
{
    uint8_t b[4] = { 0, 0, 0, 0 };
    int k;
    for (k = 0; k < 3; k++) if (pread(sc->fd, b, (size_t)n, a) == n) break;
    if (k == 3) sc->err++;
    return (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
}

static int rtw_wr(struct rtw *sc, uint16_t a, uint32_t v, int n)
{
    uint8_t b[4];
    int k;
    b[0] = (uint8_t)v; b[1] = (uint8_t)(v >> 8); b[2] = (uint8_t)(v >> 16); b[3] = (uint8_t)(v >> 24);
    for (k = 0; k < 3; k++) if (pwrite(sc->fd, b, (size_t)n, a) == n) return 0;
    sc->err++;
    return -1;
}

#define rtwn_read_1(sc, a)       ((uint8_t)rtw_rd(sc, (uint16_t)(a), 1))
#define rtwn_read_2(sc, a)       ((uint16_t)rtw_rd(sc, (uint16_t)(a), 2))
#define rtwn_read_4(sc, a)       rtw_rd(sc, (uint16_t)(a), 4)
#define rtwn_write_1(sc, a, v)   rtw_wr(sc, (uint16_t)(a), (uint32_t)(v), 1)
#define rtwn_write_2(sc, a, v)   rtw_wr(sc, (uint16_t)(a), (uint32_t)(v), 2)
#define rtwn_write_4(sc, a, v)   rtw_wr(sc, (uint16_t)(a), (uint32_t)(v), 4)
#define rtwn_bb_write            rtwn_write_4
#define rtwn_bb_read             rtwn_read_4
#define rtwn_bb_setbits          rtwn_setbits_4

static int rtwn_setbits_1(struct rtw *sc, uint16_t a, uint8_t clr, uint8_t set)
{ return rtwn_write_1(sc, a, (rtwn_read_1(sc, a) & ~clr) | set); }
static int rtwn_setbits_1_shift(struct rtw *sc, uint16_t a, uint32_t clr, uint32_t set, int shift)
{ return rtwn_setbits_1(sc, (uint16_t)(a + shift), (uint8_t)(clr >> shift * 8), (uint8_t)(set >> shift * 8)); }
static int rtwn_setbits_2(struct rtw *sc, uint16_t a, uint16_t clr, uint16_t set)
{ return rtwn_write_2(sc, a, (rtwn_read_2(sc, a) & ~clr) | set); }
static int rtwn_setbits_4(struct rtw *sc, uint16_t a, uint32_t clr, uint32_t set)
{ return rtwn_write_4(sc, a, (rtwn_read_4(sc, a) & ~clr) | set); }

/* ---------- RF (r88e_rf_write, r92c_rf_read) ---------- */
static void rtw_rf_write(struct rtw *sc, int chain, uint8_t addr, uint32_t val)
{
    rtwn_bb_write(sc, R92C_LSSI_PARAM(chain), SM(R88E_LSSI_PARAM_ADDR, addr) | SM(R92C_LSSI_PARAM_DATA, val));
}

static uint32_t rtw_rf_read(struct rtw *sc, int chain, uint8_t addr)
{
    uint32_t reg0, regc, val;
    reg0 = rtwn_bb_read(sc, R92C_HSSI_PARAM2(0));
    regc = chain ? rtwn_bb_read(sc, R92C_HSSI_PARAM2(chain)) : reg0;
    rtwn_bb_write(sc, R92C_HSSI_PARAM2(0), reg0 & ~R92C_HSSI_PARAM2_READ_EDGE);
    rtw_delay(10);
    rtwn_bb_write(sc, R92C_HSSI_PARAM2(chain), RW(regc, R92C_HSSI_PARAM2_READ_ADDR, addr) | R92C_HSSI_PARAM2_READ_EDGE);
    rtw_delay(100);
    rtwn_bb_write(sc, R92C_HSSI_PARAM2(0), reg0 | R92C_HSSI_PARAM2_READ_EDGE);
    rtw_delay(10);
    if (rtwn_bb_read(sc, R92C_HSSI_PARAM1(chain)) & R92C_HSSI_PARAM1_PI)
        val = rtwn_bb_read(sc, R92C_HSPI_READBACK(chain));
    else
        val = rtwn_bb_read(sc, R92C_LSSI_READBACK(chain));
    return MS(val, R92C_LSSI_READBACK_DATA);
}

/* ---------- eFuse → ROM (if_rtwn_efuse.c, r88e_rom.c) ---------- */
static int rtw_efuse_next(struct rtw *sc, uint8_t *val)
{
    uint32_t reg;
    int n;
    if (sc->next_rom >= (sc->chip == RTW_88F ? 512 : R88E_EFUSE_MAX_LEN)) return -1;   /* ৪২ঠ: 88F-এর eFuse ৫১২ বাইট */
    reg = rtwn_read_4(sc, R92C_EFUSE_CTRL);
    reg = RW(reg, R92C_EFUSE_CTRL_ADDR, sc->next_rom);
    reg &= ~R92C_EFUSE_CTRL_VALID;
    rtwn_write_4(sc, R92C_EFUSE_CTRL, reg);
    for (n = 0; n < 100; n++) {
        reg = rtwn_read_4(sc, R92C_EFUSE_CTRL);
        if (reg & R92C_EFUSE_CTRL_VALID) break;
        rtw_delay(10);
    }
    if (n == 100) return -1;
    *val = (uint8_t)MS(reg, R92C_EFUSE_CTRL_DATA);
    sc->next_rom++;
    return 0;
}

static int rtw_read_rom(struct rtw *sc)
{
    uint8_t reg, off, msk, *rom = sc->rom;
    uint32_t r;
    int i, err = 0;
    rtwn_write_1(sc, R92C_EFUSE_ACCESS, R92C_EFUSE_ACCESS_ON);
    r = rtwn_read_2(sc, R92C_SYS_FUNC_EN);
    if (!(r & R92C_SYS_FUNC_EN_ELDR)) rtwn_write_2(sc, R92C_SYS_FUNC_EN, r | R92C_SYS_FUNC_EN_ELDR);
    r = rtwn_read_2(sc, R92C_SYS_CLKR);
    if ((r & (R92C_SYS_CLKR_LOADER_EN | R92C_SYS_CLKR_ANA8M)) != (R92C_SYS_CLKR_LOADER_EN | R92C_SYS_CLKR_ANA8M))
        rtwn_write_2(sc, R92C_SYS_CLKR, r | R92C_SYS_CLKR_LOADER_EN | R92C_SYS_CLKR_ANA8M);
    if (sc->chip == RTW_88F) rtwn_setbits_4(sc, R92C_EFUSE_TEST, R92C_EFUSE_TEST_SEL_M, 0);   /* ৪২ঠ: WiFi-র ভাগ */
    sc->next_rom = 0;
    memset(rom, 0xff, R88E_EFUSE_MAP_LEN);
    if (rtw_efuse_next(sc, &reg) < 0) err = -1;
    while (!err && reg != 0xff) {
        if ((reg & 0x1f) == 0x0f) {                          /* RTWN_FLAG_EXT_HDR */
            off = reg >> 5;
            if (rtw_efuse_next(sc, &reg) < 0) { err = -1; break; }
            if ((reg & 0x0f) != 0x0f) off = (uint8_t)(((reg & 0xf0) >> 1) | off);
            else continue;
        } else off = reg >> 4;
        msk = reg & 0xf;
        for (i = 0; i < 4 && !err; i++) {
            int addr;
            if (msk & (1 << i)) continue;
            addr = off * 8 + i * 2;
            if (addr + 1 >= R88E_EFUSE_MAP_LEN) { err = -1; break; }
            if (rtw_efuse_next(sc, &rom[addr]) < 0 || rtw_efuse_next(sc, &rom[addr + 1]) < 0) err = -1;
        }
        if (!err && rtw_efuse_next(sc, &reg) < 0) err = -1;
    }
    rtwn_write_1(sc, R92C_EFUSE_ACCESS, R92C_EFUSE_ACCESS_OFF);
    /* r88e_parse_rom */
    sc->bw20_diff = (int8_t)RTWN_SIGN4TO8(MS(rom[R88E_ROM_TX_PWR_DIFF], HIGH_PART));
    sc->ofdm_diff = (int8_t)RTWN_SIGN4TO8(MS(rom[R88E_ROM_TX_PWR_DIFF], LOW_PART));
    memcpy(sc->cck_tx_pwr, rom + R88E_ROM_CCK_TX_PWR, sizeof sc->cck_tx_pwr);
    memcpy(sc->ht40_tx_pwr, rom + R88E_ROM_HT40_TX_PWR, sizeof sc->ht40_tx_pwr);
    sc->crystalcap = RTWN_GET_ROM_VAR(rom[R88E_ROM_CRYSTALCAP], R88E_ROM_CRYSTALCAP_DEF);
    sc->regulatory = MS(rom[R88E_ROM_RF_BOARD_OPT], R92C_ROM_RF1_REGULATORY);
    sc->board_type = MS(RTWN_GET_ROM_VAR(rom[R88E_ROM_RF_BOARD_OPT], R92C_BOARD_TYPE_DONGLE), R92C_ROM_RF1_BOARD_TYPE);
    sc->thermal = rom[R88E_ROM_THERMAL];
    if (sc->chip == RTW_88F) {                               /* ৪২ঠ: ঘরগুলো 88E-র জায়গাতেই, ফাঁকা ঘরে সাধারণ মান */
        for (i = 0; i < (int)sizeof sc->cck_tx_pwr; i++) if (sc->cck_tx_pwr[i] > R92C_MAX_TX_PWR) sc->cck_tx_pwr[i] = 0x22;
        for (i = 0; i < (int)sizeof sc->ht40_tx_pwr; i++) if (sc->ht40_tx_pwr[i] > R92C_MAX_TX_PWR) sc->ht40_tx_pwr[i] = 0x27;
    }
    memcpy(sc->mac, rom + R88E_ROM_MACADDR, 6);
    for (i = 0; i < 32 && rom[R88E_ROM_STRING + i] >= 32 && rom[R88E_ROM_STRING + i] < 127; i++) sc->name[i] = (char)rom[R88E_ROM_STRING + i];
    sc->name[i] = 0;
    return err;
}

/* ---------- চালু করা (r88eu_power_on) ---------- */
static int rtw_power_on(struct rtw *sc)
{
    int n;
    for (n = 0; n < 5000; n++) {
        if (rtwn_read_4(sc, R92C_APS_FSMCO) & R92C_APS_FSMCO_SUS_HOST) break;
        rtw_delay(10);
    }
    if (n == 5000) { sc->log("timeout waiting for chip power up"); return -1; }
    rtwn_setbits_1(sc, R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_BBRSTB | R92C_SYS_FUNC_EN_BB_GLB_RST, 0);
    rtwn_setbits_1(sc, R92C_AFE_XTAL_CTRL + 2, 0, 0x80);
    rtwn_setbits_1_shift(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_APDM_HPDN, 0, 1);
    rtwn_setbits_1_shift(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_AFSM_HSUS | R92C_APS_FSMCO_AFSM_PCIE, 0, 1);
    rtwn_setbits_1_shift(sc, R92C_APS_FSMCO, 0, R92C_APS_FSMCO_APFM_ONMAC, 1);
    for (n = 0; n < 5000; n++) {
        if (!(rtwn_read_2(sc, R92C_APS_FSMCO) & R92C_APS_FSMCO_APFM_ONMAC)) break;
        rtw_delay(10);
    }
    if (n == 5000) { sc->log("timeout waiting for MAC power on"); return -1; }
    rtwn_setbits_1(sc, R92C_LPLDO_CTRL, R92C_LPLDO_CTRL_SLEEP, 0);
    rtwn_write_2(sc, R92C_CR, 0);
    rtwn_setbits_2(sc, R92C_CR, 0, R92C_CR_HCI_TXDMA_EN | R92C_CR_TXDMA_EN | R92C_CR_HCI_RXDMA_EN |
                   R92C_CR_RXDMA_EN | R92C_CR_PROTOCOL_EN | R92C_CR_SCHEDULE_EN | R92C_CR_ENSEC | R92C_CR_CALTMR_EN);
    return 0;
}

/* ---------- firmware (if_rtwn_fw.c, r88e_fw.c) ---------- */
static void rtw88f_fw_reset(struct rtw *sc);
static void rtw_fw_reset(struct rtw *sc, int shutdown)
{
    if (sc->chip == RTW_88F) { rtw88f_fw_reset(sc); return; }   /* ৪২ঠ */
    {
    uint16_t reg = rtwn_read_2(sc, R92C_SYS_FUNC_EN);
    rtwn_write_2(sc, R92C_SYS_FUNC_EN, reg & ~R92C_SYS_FUNC_EN_CPUEN);
    if (!shutdown) rtwn_write_2(sc, R92C_SYS_FUNC_EN, reg | R92C_SYS_FUNC_EN_CPUEN);
    }
}

static void rtw_fw_dl_enable(struct rtw *sc, int on)
{
    if (on) {
        rtwn_setbits_1(sc, R92C_MCUFWDL, 0, R92C_MCUFWDL_EN);
        rtwn_setbits_1_shift(sc, R92C_MCUFWDL, R92C_MCUFWDL_ROM_DLEN, 0, 2);
    } else {
        rtwn_setbits_1(sc, R92C_MCUFWDL, R92C_MCUFWDL_EN, 0);
        if (sc->chip != RTW_88F) rtwn_write_1(sc, R92C_MCUFWDL + 1, 0);
    }
}

static int rtw_fw_page(struct rtw *sc, int page, const uint8_t *buf, int len)
{
    uint32_t reg = rtwn_read_4(sc, R92C_MCUFWDL);
    uint16_t off = R92C_FW_START_ADDR;
    rtwn_write_4(sc, R92C_MCUFWDL, RW(reg, R92C_MCUFWDL_PAGE, page));
    while (len > 0) {
        int m = len > R92C_FW_MAX_BLOCK_SIZE ? R92C_FW_MAX_BLOCK_SIZE : len > 4 ? 4 : 1;
        int k;
        for (k = 0; k < 3; k++) if (pwrite(sc->fd, buf, (size_t)m, off) == m) break;
        if (k == 3) return -1;
        off = (uint16_t)(off + m); buf += m; len -= m;
    }
    return 0;
}

static int rtw_load_fw(struct rtw *sc)
{
    static uint8_t fw[2 * R92C_MAX_FW_SIZE + 64];            /* ৪২ঠ: 88F-এরটা ২১ KB (৮ পাতা পর্যন্ত) */
    const char *fwname = sc->chip == RTW_88F ? RTW_FW_88F : RTW_FW;
    int maxlen = sc->chip == RTW_88F ? 2 * R92C_MAX_FW_SIZE : R92C_MAX_FW_SIZE;
    FILE *f = fopen(fwname, "rb");
    const uint8_t *p = fw;
    int len, tries, n;
    if (!f) { sc->log("firmware %s is missing", fwname); return -1; }
    len = (int)fread(fw, 1, sizeof fw, f);
    fclose(f);
    if (len < R92C_FW_HDR_SIZE || len > maxlen) { sc->log("firmware has a wrong size (%d)", len); return -1; }
    if (((fw[0] | fw[1] << 8) >> 4) == (sc->chip == RTW_88F ? 0x88f : 0x88e)) {               /* header বাদ */
        sc->fwver = fw[4] | fw[5] << 8;
        sc->fwsub = fw[6] | fw[7] << 8;
        p += R92C_FW_HDR_SIZE; len -= R92C_FW_HDR_SIZE;
    }
    if (rtwn_read_1(sc, R92C_MCUFWDL) & R92C_MCUFWDL_RAM_DL_SEL) {
        rtwn_write_1(sc, R92C_MCUFWDL, 0);
        rtw_fw_reset(sc, 0);
    }
    if (sc->chip == RTW_88F) rtwn_setbits_2(sc, R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_CPUEN);   /* ৪২ঠ */
    rtw_fw_dl_enable(sc, 1);
    for (tries = 0; tries < 3; tries++) {
        const uint8_t *cp = p;
        int maxp = len / R92C_FW_PAGE_SIZE, page, bad = 0;
        rtwn_setbits_1(sc, R92C_MCUFWDL, 0, R92C_MCUFWDL_CHKSUM_RPT);
        for (page = 0; page < maxp && !bad; page++, cp += R92C_FW_PAGE_SIZE)
            if (rtw_fw_page(sc, page, cp, R92C_FW_PAGE_SIZE) < 0) bad = 1;
        if (bad) continue;
        if (len % R92C_FW_PAGE_SIZE && rtw_fw_page(sc, page, cp, len % R92C_FW_PAGE_SIZE) < 0) continue;
        for (n = 0; n < 25; n++) {
            if (rtwn_read_4(sc, R92C_MCUFWDL) & R92C_MCUFWDL_CHKSUM_RPT) break;
            rtw_delay(10000);
        }
        if (n < 25) break;
        sc->log("firmware checksum not reported (try %d)", tries + 1);
    }
    if (tries == 3) { sc->log("could not upload the firmware"); return -1; }
    rtw_fw_dl_enable(sc, 0);
    rtwn_setbits_4(sc, R92C_MCUFWDL, R92C_MCUFWDL_WINTINI_RDY, R92C_MCUFWDL_RDY);
    rtw_fw_reset(sc, 0);
    for (n = 0; n < 20; n++) {
        if (rtwn_read_4(sc, R92C_MCUFWDL) & R92C_MCUFWDL_WINTINI_RDY) break;
        rtw_delay(10000);
    }
    if (n == 20) { sc->log("timeout waiting for firmware readiness"); return -1; }
    return 0;
}

/* ---------- DMA, LLT (rtwn_dma_init, r92c_llt_init) ---------- */
static int rtw_llt_write(struct rtw *sc, uint32_t addr, uint32_t data)
{
    int n;
    rtwn_write_4(sc, R92C_LLT_INIT, SM(R92C_LLT_INIT_OP, R92C_LLT_INIT_OP_WRITE) |
                 SM(R92C_LLT_INIT_ADDR, addr) | SM(R92C_LLT_INIT_DATA, data));
    for (n = 0; n < 20; n++) {
        if (MS(rtwn_read_4(sc, R92C_LLT_INIT), R92C_LLT_INIT_OP) == R92C_LLT_INIT_OP_NO_ACTIVE) return 0;
        rtw_delay(10);
    }
    return -1;
}

static int rtw_dma_init(struct rtw *sc)
{
    int i, hasnq = 0, haslq = 0, nq, qp, rem;
    uint8_t bnd = R88EU_TX_PAGE_COUNT + 1;
    for (i = 0; i < R88EU_TX_PAGE_COUNT; i++) if (rtw_llt_write(sc, (uint32_t)i, (uint32_t)(i + 1)) < 0) return -1;
    if (rtw_llt_write(sc, (uint32_t)i, 0xff) < 0) return -1;
    for (++i; i < R88E_TXPKTBUF_COUNT - 1; i++) if (rtw_llt_write(sc, (uint32_t)i, (uint32_t)(i + 1)) < 0) return -1;
    if (rtw_llt_write(sc, (uint32_t)i, R88EU_TX_PAGE_COUNT + 1) < 0) return -1;
    if (sc->ntx >= 3) haslq = 1;
    if (sc->ntx >= 2) hasnq = 1;
    nq = 1 + hasnq + haslq;
    qp = (R88EU_TX_PAGE_COUNT - R88EU_PUBQ_NPAGES) / nq;
    rem = (R88EU_TX_PAGE_COUNT - R88EU_PUBQ_NPAGES) % nq;
    sc->nhq = qp + rem; sc->nnq = hasnq ? qp : 0; sc->nlq = haslq ? qp : 0;
    rtwn_write_1(sc, R92C_RQPN_NPQ, sc->nnq);
    rtwn_write_4(sc, R92C_RQPN, SM(R92C_RQPN_PUBQ, R88EU_PUBQ_NPAGES) | SM(R92C_RQPN_HPQ, sc->nhq) |
                 SM(R92C_RQPN_LPQ, sc->nlq) | R92C_RQPN_LD);
    rtwn_write_1(sc, R92C_TXPKTBUF_BCNQ_BDNY, bnd);
    rtwn_write_1(sc, R92C_TXPKTBUF_MGQ_BDNY, bnd);
    rtwn_write_1(sc, R92C_TXPKTBUF_WMAC_LBK_BF_HD, bnd);
    rtwn_write_1(sc, R92C_TRXFF_BNDY, bnd);
    rtwn_write_1(sc, R92C_TDECTRL + 1, bnd);
    rtwn_write_2(sc, R92C_TRXDMA_CTRL, sc->ntx == 1 ? R92C_TRXDMA_CTRL_QMAP_HQ :
                 sc->ntx == 2 ? R92C_TRXDMA_CTRL_QMAP_HQ_NQ : R92C_TRXDMA_CTRL_QMAP_3EP);
    rtwn_write_2(sc, R92C_TRXFF_BNDY + 2, R88E_RX_DMA_BUFFER_SIZE - 1);
    rtwn_write_1(sc, R92C_PBP, SM(R92C_PBP_PSRX, R92C_PBP_128) | SM(R92C_PBP_PSTX, R92C_PBP_128));
    return 0;
}

/* ---------- BB, RF (r88eu_init_bb, r92c_init_bb_common, r92c_init_rf) ---------- */
static void rtw_init_bb(struct rtw *sc)
{
    unsigned i;
    uint32_t reg;
    uint8_t v;
    rtwn_setbits_2(sc, R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_BBRSTB | R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_DIO_RF);
    rtwn_write_1(sc, R92C_RF_CTRL, R92C_RF_CTRL_EN | R92C_RF_CTRL_RSTB | R92C_RF_CTRL_SDMRSTB);
    rtwn_write_1(sc, R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_USBA | R92C_SYS_FUNC_EN_USBD |
                 R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_BBRSTB);
    for (i = 0; i < sizeof rtl8188e_bb_regs / sizeof rtl8188e_bb_regs[0]; i++) {
        rtwn_bb_write(sc, rtl8188e_bb_regs[i], rtl8188e_bb_vals[i]);
        rtw_delay(1);
    }
    for (i = 0; i < sizeof rtl8188e_agc_vals / sizeof rtl8188e_agc_vals[0]; i++) {
        rtwn_bb_write(sc, R92C_OFDM0_AGCRSSITABLE, rtl8188e_agc_vals[i]);
        rtw_delay(1);
    }
    /* r88e_init_bb_common-এর বাকিটা */
    rtwn_bb_write(sc, R92C_OFDM0_AGCCORE1(0), 0x69553422);
    rtw_delay(1);
    rtwn_bb_write(sc, R92C_OFDM0_AGCCORE1(0), 0x69553420);
    rtw_delay(1);
    v = sc->crystalcap & 0x3f;
    reg = rtwn_bb_read(sc, R92C_AFE_XTAL_CTRL);
    rtwn_bb_write(sc, R92C_AFE_XTAL_CTRL, RW(reg, R92C_AFE_XTAL_CTRL_ADDR, v | v << 6));
}

static void rtw_init_rf(struct rtw *sc)
{
    uint32_t reg, type;
    unsigned j;
    reg = rtwn_bb_read(sc, R92C_FPGA0_RFIFACESW(0));
    type = reg & 0x10;
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(0), 0, 0x100000);
    rtw_delay(1);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(0), 0, 0x10);
    rtw_delay(1);
    rtwn_bb_setbits(sc, R92C_HSSI_PARAM2(0), R92C_HSSI_PARAM2_ADDR_LENGTH, 0);
    rtw_delay(1);
    rtwn_bb_setbits(sc, R92C_HSSI_PARAM2(0), R92C_HSSI_PARAM2_DATA_LENGTH, 0);
    rtw_delay(1);
    for (j = 0; j < sizeof rtl8188e_rf_regs; j++) {
        if (rtl8188e_rf_regs[j] > 0xf8) { rtw_delay((int)rtl8188e_rf_vals[j]); continue; }   /* দেরির চিহ্ন */
        rtw_rf_write(sc, 0, rtl8188e_rf_regs[j], rtl8188e_rf_vals[j]);
        rtw_delay(1);
    }
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACESW(0), 0x10, type);
    sc->rf_chnlbw = rtw_rf_read(sc, 0, R92C_RF_CHNLBW);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, 0, R92C_RFMOD_CCK_EN);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, 0, R92C_RFMOD_OFDM_EN);
}

/* ---------- চ্যানেল (r92c_set_chan, r88e_get_txpower, r92c_write_txpower, r88e_set_bw20) ---------- */
static void rtw88f_set_bw20(struct rtw *sc, int chan);
static void rtw_set_chan(struct rtw *sc, int chan)
{
    uint8_t power[RTWN_RIDX_COUNT];
    int ridx, group, max_mcs = RTWN_RIDX_HT_MCS(7);
    uint8_t cckpow, ofdmpow, bw20pow, htpow = 0, lim = 63;
    uint32_t reg;
    group = chan <= 2 ? 0 : chan <= 5 ? 1 : chan <= 8 ? 2 : chan <= 11 ? 3 : chan <= 13 ? 4 : 5;
    memset(power, 0, sizeof power);
    for (ridx = RTWN_RIDX_CCK1; ridx <= RTWN_RIDX_CCK11; ridx++) {
        cckpow = sc->cck_tx_pwr[group];
        if (cckpow > lim) cckpow = lim;
        if (ridx == RTWN_RIDX_CCK2 && sc->chip != RTW_88F) cckpow = cckpow < 9 ? 0 : (uint8_t)(cckpow - 9);
        power[ridx] = cckpow;
    }
    if (group < 5) htpow = sc->ht40_tx_pwr[group];
    else if (sc->chip == RTW_88F) htpow = sc->ht40_tx_pwr[4];
    ofdmpow = (uint8_t)(htpow + sc->ofdm_diff);
    if (ofdmpow > lim) ofdmpow = lim;
    for (ridx = RTWN_RIDX_OFDM6; ridx <= RTWN_RIDX_OFDM54; ridx++) power[ridx] = ofdmpow;
    bw20pow = (uint8_t)(htpow + sc->bw20_diff);
    if (bw20pow > lim) bw20pow = lim;
    for (ridx = RTWN_RIDX_HT_MCS(0); ridx <= max_mcs; ridx++) power[ridx] = bw20pow;
    for (ridx = RTWN_RIDX_CCK1; ridx <= max_mcs; ridx++) if (power[ridx] > R92C_MAX_TX_PWR) power[ridx] = R92C_MAX_TX_PWR;
    reg = rtwn_bb_read(sc, R92C_TXAGC_A_CCK1_MCS32);
    rtwn_bb_write(sc, R92C_TXAGC_A_CCK1_MCS32, RW(reg, R92C_TXAGC_A_CCK1, power[RTWN_RIDX_CCK1]));
    reg = rtwn_bb_read(sc, R92C_TXAGC_B_CCK11_A_CCK2_11);
    reg = RW(reg, R92C_TXAGC_A_CCK2, power[RTWN_RIDX_CCK2]);
    reg = RW(reg, R92C_TXAGC_A_CCK55, power[RTWN_RIDX_CCK55]);
    reg = RW(reg, R92C_TXAGC_A_CCK11, power[RTWN_RIDX_CCK11]);
    rtwn_bb_write(sc, R92C_TXAGC_B_CCK11_A_CCK2_11, reg);
    rtwn_bb_write(sc, R92C_TXAGC_RATE18_06(0), SM(R92C_TXAGC_RATE06, power[RTWN_RIDX_OFDM6]) |
                  SM(R92C_TXAGC_RATE09, power[RTWN_RIDX_OFDM9]) | SM(R92C_TXAGC_RATE12, power[RTWN_RIDX_OFDM12]) |
                  SM(R92C_TXAGC_RATE18, power[RTWN_RIDX_OFDM18]));
    rtwn_bb_write(sc, R92C_TXAGC_RATE54_24(0), SM(R92C_TXAGC_RATE24, power[RTWN_RIDX_OFDM24]) |
                  SM(R92C_TXAGC_RATE36, power[RTWN_RIDX_OFDM36]) | SM(R92C_TXAGC_RATE48, power[RTWN_RIDX_OFDM48]) |
                  SM(R92C_TXAGC_RATE54, power[RTWN_RIDX_OFDM54]));
    rtwn_bb_write(sc, R92C_TXAGC_MCS03_MCS00(0), SM(R92C_TXAGC_MCS00, power[RTWN_RIDX_HT_MCS(0)]) |
                  SM(R92C_TXAGC_MCS01, power[RTWN_RIDX_HT_MCS(1)]) | SM(R92C_TXAGC_MCS02, power[RTWN_RIDX_HT_MCS(2)]) |
                  SM(R92C_TXAGC_MCS03, power[RTWN_RIDX_HT_MCS(3)]));
    rtwn_bb_write(sc, R92C_TXAGC_MCS07_MCS04(0), SM(R92C_TXAGC_MCS04, power[RTWN_RIDX_HT_MCS(4)]) |
                  SM(R92C_TXAGC_MCS05, power[RTWN_RIDX_HT_MCS(5)]) | SM(R92C_TXAGC_MCS06, power[RTWN_RIDX_HT_MCS(6)]) |
                  SM(R92C_TXAGC_MCS07, power[RTWN_RIDX_HT_MCS(7)]));
    rtw_rf_write(sc, 0, R92C_RF_CHNLBW, RW(sc->rf_chnlbw, R92C_RF_CHNLBW_CHNL, (uint32_t)chan));
    if (sc->chip == RTW_88F) { rtw88f_set_bw20(sc, chan); sc->chan = chan; return; }   /* ৪২ঠ */
    /* r88e_set_bw20 */
    rtwn_setbits_1(sc, R92C_BWOPMODE, 0, R92C_BWOPMODE_20MHZ);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, R92C_RFMOD_40MHZ, 0);
    rtwn_bb_setbits(sc, R92C_FPGA1_RFMOD, R92C_RFMOD_40MHZ, 0);
    rtw_rf_write(sc, 0, R92C_RF_CHNLBW, (sc->rf_chnlbw & ~0xfffu) | (uint32_t)chan | R88E_RF_CHNLBW_BW20);
    sc->chan = chan;
}

static void rtw_set_gain(struct rtw *sc, uint8_t gain)
{
    rtwn_bb_setbits(sc, R92C_OFDM0_AGCCORE1(0), R92C_OFDM0_AGCCORE1_GAIN_M, gain);
}

static void rtw_lc_calib(struct rtw *sc)
{
    uint32_t rf_ac = 0;
    uint8_t txmode = rtwn_read_1(sc, R92C_OFDM1_LSTF + 3);
    if (txmode & 0x70) {
        rtwn_write_1(sc, R92C_OFDM1_LSTF + 3, txmode & ~0x70);
        rf_ac = rtw_rf_read(sc, 0, R92C_RF_AC);
        rtw_rf_write(sc, 0, R92C_RF_AC, RW(rf_ac, R92C_RF_AC_MODE, R92C_RF_AC_MODE_STANDBY));
    } else rtwn_write_1(sc, R92C_TXPAUSE, R92C_TX_QUEUE_ALL);
    rtw_rf_write(sc, 0, R92C_RF_CHNLBW, rtw_rf_read(sc, 0, R92C_RF_CHNLBW) | R92C_RF_CHNLBW_LCSTART);
    rtw_delay(100000);
    if (txmode & 0x70) {
        rtwn_write_1(sc, R92C_OFDM1_LSTF + 3, txmode);
        rtw_rf_write(sc, 0, R92C_RF_AC, rf_ac);
    } else rtwn_write_1(sc, R92C_TXPAUSE, 0x00);
}

/* ---------- IQ calibration (FreeBSD r88e_calib.c, ISC — rtw88e_regs.h-এর নোটিস) ---------- */
#define NITEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))
/* Registers to save and restore during IQ calibration. */
struct r88e_iq_cal_reg_vals {
	uint32_t	adda[16];
	uint8_t		txpause;
	uint8_t		bcn_ctrl[2];
	uint32_t	gpio_muxcfg;
	uint32_t	cck0_afesetting;
	uint32_t	ofdm0_trxpathena;
	uint32_t	ofdm0_trmuxpar;
	uint32_t	fpga0_rfifacesw0;
	uint32_t	fpga0_rfifacesw1;
	uint32_t	fpga0_rfifaceoe0;
	uint32_t	fpga0_rfifaceoe1;
	uint32_t	config_ant0;
	uint32_t	config_ant1;
};

static int
r88e_iq_calib_chain(struct rtw *sc, uint16_t tx[2], uint16_t rx[2])
{
	uint32_t status;

	/* Set Rx IQ calibration mode table. */
	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0);
	rtw_rf_write(sc, 0, R88E_RF_WE_LUT, 0x800a0);
	rtw_rf_write(sc, 0, R92C_RF_RCK_OS, 0x30000);
	rtw_rf_write(sc, 0, R92C_RF_TXPA_G(0), 0xf);
	rtw_rf_write(sc, 0, R92C_RF_TXPA_G(1), 0xf117b);
	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0x80800000);

	/* IQ calibration settings. */
	rtwn_bb_write(sc, R92C_TX_IQK, 0x01007c00);
	rtwn_bb_write(sc, R92C_RX_IQK, 0x81004800);

	/* IQ calibration settings for chain 0. */
	rtwn_bb_write(sc, R92C_TX_IQK_TONE(0), 0x10008c1c);
	rtwn_bb_write(sc, R92C_RX_IQK_TONE(0), 0x30008c1c);
	rtwn_bb_write(sc, R92C_TX_IQK_PI(0), 0x82160804);
	rtwn_bb_write(sc, R92C_RX_IQK_PI(0), 0x28160000);

	/* LO calibration settings. */
	rtwn_bb_write(sc, R92C_IQK_AGC_RSP, 0x0046a911);

	/* We're doing LO and IQ calibration in one shot. */
	rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf9000000);
	rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf8000000);

	/* Give LO and IQ calibrations the time to complete. */
	rtw_delay(10000);

	/* Read IQ calibration status. */
	status = rtwn_bb_read(sc, R92C_RX_POWER_IQK_AFTER(0));
	if (status & (1 << 28))
		return (0);	/* Tx failed. */

	/* Read Tx IQ calibration results. */
	tx[0] = MS(rtwn_bb_read(sc, R92C_TX_POWER_IQK_BEFORE(0)),
	    R92C_POWER_IQK_RESULT);
	tx[1] = MS(rtwn_bb_read(sc, R92C_TX_POWER_IQK_AFTER(0)),
	    R92C_POWER_IQK_RESULT);
	if (tx[0] == 0x142 || tx[1] == 0x042)
		return (0);	/* Tx failed. */

	rtwn_bb_write(sc, R92C_TX_IQK, 0x80007c00 | (tx[0] << 16) | tx[1]);

	/* Set Rx IQ calibration mode table. */
	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0);
	rtw_rf_write(sc, 0, R88E_RF_WE_LUT, 0x800a0);
	rtw_rf_write(sc, 0, R92C_RF_RCK_OS, 0x30000);
	rtw_rf_write(sc, 0, R92C_RF_TXPA_G(0), 0xf);
	rtw_rf_write(sc, 0, R92C_RF_TXPA_G(1), 0xf7ffa);
	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0x80800000);

	/* IQ calibration settings. */
	rtwn_bb_write(sc, R92C_RX_IQK, 0x01004800);

	/* IQ calibration settings for chain 0. */
	rtwn_bb_write(sc, R92C_TX_IQK_TONE(0), 0x30008c1c);
	rtwn_bb_write(sc, R92C_RX_IQK_TONE(0), 0x10008c1c);
	rtwn_bb_write(sc, R92C_TX_IQK_PI(0), 0x82160c05);
	rtwn_bb_write(sc, R92C_RX_IQK_PI(0), 0x28160c05);

	/* LO calibration settings. */
	rtwn_bb_write(sc, R92C_IQK_AGC_RSP, 0x0046a911);

	/* We're doing LO and IQ calibration in one shot. */
	rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf9000000);
	rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf8000000);

	/* Give LO and IQ calibrations the time to complete. */
	rtw_delay(10000);

	/* Read IQ calibration status. */
	status = rtwn_bb_read(sc, R92C_RX_POWER_IQK_AFTER(0));
	if (status & (1 << 27))
		return (1);	/* Rx failed. */

	/* Read Rx IQ calibration results. */
	rx[0] = MS(rtwn_bb_read(sc, R92C_RX_POWER_IQK_BEFORE(0)),
	    R92C_POWER_IQK_RESULT);
	rx[1] = MS(status, R92C_POWER_IQK_RESULT);
	if (rx[0] == 0x132 || rx[1] == 0x036)
		return (1);	/* Rx failed. */

	return (3);	/* Both Tx and Rx succeeded. */
}

static void
r88e_iq_calib_run(struct rtw *sc, int n, uint16_t tx[2],
     uint16_t rx[2], struct r88e_iq_cal_reg_vals *vals)
{
	/* Registers to save and restore during IQ calibration. */
	static const uint16_t reg_adda[16] = {
		0x85c, 0xe6c, 0xe70, 0xe74,
		0xe78, 0xe7c, 0xe80, 0xe84,
		0xe88, 0xe8c, 0xed0, 0xed4,
		0xed8, 0xedc, 0xee0, 0xeec
	};
	int i;
	uint32_t hssi_param1;

	if (n == 0) {
		for (i = 0; i < NITEMS(reg_adda); i++)
			vals->adda[i] = rtwn_bb_read(sc, reg_adda[i]);

		vals->txpause = rtwn_read_1(sc, R92C_TXPAUSE);
		vals->bcn_ctrl[0] = rtwn_read_1(sc, R92C_BCN_CTRL(0));
		vals->bcn_ctrl[1] = rtwn_read_1(sc, R92C_BCN_CTRL(1));
		vals->gpio_muxcfg = rtwn_read_4(sc, R92C_GPIO_MUXCFG);
	}

	rtwn_bb_write(sc, reg_adda[0], 0x0b1b25a0);
	for (i = 1; i < NITEMS(reg_adda); i++)
		rtwn_bb_write(sc, reg_adda[i], 0x0bdb25a0);

	hssi_param1 = rtwn_bb_read(sc, R92C_HSSI_PARAM1(0));
	if (!(hssi_param1 & R92C_HSSI_PARAM1_PI)) {
		rtwn_bb_write(sc, R92C_HSSI_PARAM1(0),
		    hssi_param1 | R92C_HSSI_PARAM1_PI);
		rtwn_bb_write(sc, R92C_HSSI_PARAM1(1),
		    hssi_param1 | R92C_HSSI_PARAM1_PI);
	}

	if (n == 0) {
		vals->cck0_afesetting = rtwn_bb_read(sc, R92C_CCK0_AFESETTING);
		vals->ofdm0_trxpathena =
		    rtwn_bb_read(sc, R92C_OFDM0_TRXPATHENA);
		vals->ofdm0_trmuxpar = rtwn_bb_read(sc, R92C_OFDM0_TRMUXPAR);
		vals->fpga0_rfifacesw0 =
		    rtwn_bb_read(sc, R92C_FPGA0_RFIFACESW(0));
		vals->fpga0_rfifacesw1 =
		    rtwn_bb_read(sc, R92C_FPGA0_RFIFACESW(1));
		vals->fpga0_rfifaceoe0 =
		    rtwn_bb_read(sc, R92C_FPGA0_RFIFACEOE(0));
		vals->fpga0_rfifaceoe1 =
		    rtwn_bb_read(sc, R92C_FPGA0_RFIFACEOE(1));
		vals->config_ant0 = rtwn_bb_read(sc, R92C_CONFIG_ANT(0));
		vals->config_ant1 = rtwn_bb_read(sc, R92C_CONFIG_ANT(1));
	}

	rtwn_bb_setbits(sc, R92C_CCK0_AFESETTING, 0, 0x0f000000);
	rtwn_bb_write(sc, R92C_OFDM0_TRXPATHENA, 0x03a05600);
	rtwn_bb_write(sc, R92C_OFDM0_TRMUXPAR, 0x000800e4);
	rtwn_bb_write(sc, R92C_FPGA0_RFIFACESW(1), 0x22204000);
	rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACESW(0), 0, 0x04000400);
	rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(0), 0x400, 0);
	rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(1), 0x400, 0);

	rtwn_write_1(sc, R92C_TXPAUSE,
	    R92C_TX_QUEUE_AC | R92C_TX_QUEUE_MGT | R92C_TX_QUEUE_HIGH);
	rtwn_write_1(sc, R92C_BCN_CTRL(0),
	    vals->bcn_ctrl[0] & ~R92C_BCN_CTRL_EN_BCN);
	rtwn_write_1(sc, R92C_BCN_CTRL(1),
	    vals->bcn_ctrl[1] & ~R92C_BCN_CTRL_EN_BCN);
	rtwn_write_1(sc, R92C_GPIO_MUXCFG,
	    vals->gpio_muxcfg & ~R92C_GPIO_MUXCFG_ENBT);

	rtwn_bb_write(sc, R92C_CONFIG_ANT(0), 0x0f600000);

	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0x80800000);
	rtwn_bb_write(sc, R92C_TX_IQK, 0x01007c00);
	rtwn_bb_write(sc, R92C_RX_IQK, 0x01004800);

	/* Run IQ calibration twice. */
	for (i = 0; i < 2; i++) {
		int ret;

		ret = r88e_iq_calib_chain(sc, tx, rx);
		if (ret == 0) { 
			tx[0] = 0xff;
			tx[1] = 0xff;
			rx[0] = 0xff;
			rx[1] = 0xff;
		} else if (ret == 1) { 
			rx[0] = 0xff;
			rx[1] = 0xff;
		} 
	} 

	rtwn_bb_write(sc, R92C_CCK0_AFESETTING, vals->cck0_afesetting);
	rtwn_bb_write(sc, R92C_OFDM0_TRXPATHENA, vals->ofdm0_trxpathena);
	rtwn_bb_write(sc, R92C_FPGA0_RFIFACESW(0), vals->fpga0_rfifacesw0);
	rtwn_bb_write(sc, R92C_FPGA0_RFIFACESW(1), vals->fpga0_rfifacesw1);
	rtwn_bb_write(sc, R92C_OFDM0_TRMUXPAR, vals->ofdm0_trmuxpar);
	rtwn_bb_write(sc, R92C_FPGA0_RFIFACEOE(0), vals->fpga0_rfifaceoe0);
	rtwn_bb_write(sc, R92C_FPGA0_RFIFACEOE(1), vals->fpga0_rfifaceoe1);
	rtwn_bb_write(sc, R92C_CONFIG_ANT(0), vals->config_ant0);
	rtwn_bb_write(sc, R92C_CONFIG_ANT(1), vals->config_ant1);

	rtwn_bb_write(sc, R92C_FPGA0_IQK, 0);
	rtwn_bb_write(sc, R92C_LSSI_PARAM(0), 0x00032ed3);

	if (n != 0) {
		if (!(hssi_param1 & R92C_HSSI_PARAM1_PI)) {
			rtwn_bb_write(sc, R92C_HSSI_PARAM1(0), hssi_param1);
			rtwn_bb_write(sc, R92C_HSSI_PARAM1(1), hssi_param1);
		}

		for (i = 0; i < NITEMS(reg_adda); i++)
			rtwn_bb_write(sc, reg_adda[i], vals->adda[i]);

		rtwn_write_1(sc, R92C_TXPAUSE, vals->txpause);
		rtwn_write_1(sc, R92C_BCN_CTRL(0), vals->bcn_ctrl[0]);
		rtwn_write_1(sc, R92C_BCN_CTRL(1), vals->bcn_ctrl[1]);
		rtwn_write_4(sc, R92C_GPIO_MUXCFG, vals->gpio_muxcfg);
	}
}

#define RTWN_IQ_CAL_MAX_TOLERANCE 5
static int
r88e_iq_calib_compare_results(struct rtw *sc, uint16_t tx1[2],
    uint16_t rx1[2], uint16_t tx2[2], uint16_t rx2[2])
{
	int i, tx_ok, rx_ok;
	(void)sc;

	tx_ok = rx_ok = 0;
	for (i = 0; i < 2; i++)	{
		if (tx1[i] == 0xff || tx2[i] == 0xff ||
		    rx1[i] == 0xff || rx2[i] == 0xff)
			continue;

		tx_ok = (abs((int)tx1[i] - (int)tx2[i]) <= RTWN_IQ_CAL_MAX_TOLERANCE);
		rx_ok = (abs((int)rx1[i] - (int)rx2[i]) <= RTWN_IQ_CAL_MAX_TOLERANCE);
	}

	return (tx_ok && rx_ok);
}
#undef RTWN_IQ_CAL_MAX_TOLERANCE

static void
r88e_iq_calib_write_results(struct rtw *sc, uint16_t tx[2],
    uint16_t rx[2])
{
	uint32_t reg, val, x;
	long y, tx_c;

	if (tx[0] == 0xff || tx[1] == 0xff)
		return;

	reg = rtwn_bb_read(sc, R92C_OFDM0_TXIQIMBALANCE(0));
	val = ((reg >> 22) & 0x3ff);
	x = tx[0];
	if (x & 0x00000200)
		x |= 0xfffffc00;
	reg = (((x * val) >> 8) & 0x3ff);
	rtwn_bb_setbits(sc, R92C_OFDM0_TXIQIMBALANCE(0), 0x3ff, reg);
	rtwn_bb_setbits(sc, R92C_OFDM0_ECCATHRESHOLD, 0x80000000,
	    ((x * val) & 0x80) << 24);

	y = tx[1];
	if (y & 0x00000200)
		y |= 0xfffffc00;
	tx_c = (y * val) >> 8;
	rtwn_bb_setbits(sc, R92C_OFDM0_TXAFE(0), 0xf0000000,
	    (tx_c & 0x3c0) << 22);
	rtwn_bb_setbits(sc, R92C_OFDM0_TXIQIMBALANCE(0), 0x003f0000,
	    (tx_c & 0x3f) << 16);
	rtwn_bb_setbits(sc, R92C_OFDM0_ECCATHRESHOLD, 0x20000000,
	    ((y * val) & 0x80) << 22);

	if (rx[0] == 0xff || rx[1] == 0xff)
		return;

	rtwn_bb_setbits(sc, R92C_OFDM0_RXIQIMBALANCE(0), 0x3ff,
	    rx[0] & 0x3ff);
	rtwn_bb_setbits(sc, R92C_OFDM0_RXIQIMBALANCE(0), 0xfc00,
	    (rx[1] & 0x3f) << 10);
	rtwn_bb_setbits(sc, R92C_OFDM0_RXIQEXTANTA, 0xf0000000,
	    (rx[1] & 0x3c0) << 22);
}

#define RTWN_IQ_CAL_NRUN	3
static void
r88e_iq_calib(struct rtw *sc)
{
	struct r88e_iq_cal_reg_vals vals;
	uint16_t tx[RTWN_IQ_CAL_NRUN][2], rx[RTWN_IQ_CAL_NRUN][2];
	int n, valid; 

	valid = 0;
	for (n = 0; n < RTWN_IQ_CAL_NRUN; n++) {
		r88e_iq_calib_run(sc, n, tx[n], rx[n], &vals);

		if (n == 0)
			continue;

		/* Valid results remain stable after consecutive runs. */
		valid = r88e_iq_calib_compare_results(sc, tx[n - 1],
		    rx[n - 1], tx[n], rx[n]);
		if (valid)
			break;
	}

	if (valid)
		r88e_iq_calib_write_results(sc, tx[n], rx[n]);
}
#undef RTWN_IQ_CAL_NRUN

/* ---------- পুরো init (rtwn_init-এর ক্রম, STA মোড) ---------- */
#define RTW_STEP(s) do { if (sc->err) { sc->log("USB register errors before \"%s\"", s); return -1; } } while (0)
/* RX filter — ধাপ ৪২ঠ: rtw_init থেকে আলাদা করা, দুই chip-এর এক */
static void rtw_init_rxfilter(struct rtw *sc)
{
    /* rx filter (rtwn_rxfilter_init + update_mgt + set_promisc, STA মোড) */
    rtwn_write_4(sc, R92C_MAR + 0, 0xffffffff);
    rtwn_write_4(sc, R92C_MAR + 4, 0xffffffff);
    rtwn_write_2(sc, R92C_RXFLTMAP1, 0x0000);
    rtwn_write_2(sc, R92C_RXFLTMAP2, 0x0000);
    rtwn_write_2(sc, R92C_RXFLTMAP0, 0x7f7f & ~(1 | 4 | 16));   /* assoc/reassoc/probe request বাদ */
    sc->rcr = R92C_RCR_AM | R92C_RCR_AB | R92C_RCR_APM | R92C_RCR_HTC_LOC_CTRL | R92C_RCR_APP_PHYSTS |
              R92C_RCR_APP_ICV | R92C_RCR_APP_MIC | R92C_RCR_APPFCS | R92C_RCR_CBSSID_BCN | R92C_RCR_CBSSID_DATA;
    rtwn_write_4(sc, R92C_RCR, sc->rcr);
}

static int rtw88f_init(struct rtw *sc);
static int rtw_init(struct rtw *sc)
{
    unsigned i;
    if (sc->chip == RTW_88F) return rtw88f_init(sc);         /* ৪২ঠ */
    sc->err = 0;
    sc->ready = 0;
    if (rtw_power_on(sc) < 0) return -1;
    RTW_STEP("firmware");
    if (rtw_load_fw(sc) < 0) return -1;
    sc->log("firmware %d.%d running", sc->fwver, sc->fwsub);
    for (i = 0; i < sizeof rtl8188e_mac / sizeof rtl8188e_mac[0]; i++) rtwn_write_1(sc, rtl8188e_mac[i].reg, rtl8188e_mac[i].val);
    RTW_STEP("dma");
    if (rtw_dma_init(sc) < 0) { sc->log("LLT/DMA set-up failed"); return -1; }
    rtwn_setbits_1_shift(sc, R92C_TXDMA_OFFSET_CHK, 0, R92C_TXDMA_OFFSET_DROP_DATA_EN, 1);
    rtwn_write_1(sc, R92C_RX_DRVINFO_SZ, R92C_RX_DRVINFO_SZ_DEF);
    /* r88eu_init_intr */
    rtwn_write_4(sc, R88E_HISR, 0xffffffff);
    rtwn_write_4(sc, R88E_HIMR, R88E_HIMR_CPWM | R88E_HIMR_CPWM2 | R88E_HIMR_TBDER | R88E_HIMR_PSTIMEOUT);
    rtwn_write_4(sc, R88E_HIMRE, R88E_HIMRE_RXFOVW | R88E_HIMRE_TXFOVW | R88E_HIMRE_RXERR | R88E_HIMRE_TXERR);
    rtwn_setbits_1(sc, R92C_USB_SPECIAL_OPTION, 0, R92C_USB_SPECIAL_OPTION_INT_BULK_SEL);
    for (i = 0; i < 2; i++) rtwn_setbits_1(sc, R92C_MSR, (uint8_t)(R92C_MSR_MASK << i * 2), (uint8_t)(R92C_MSR_NOLINK << i * 2));
    rtwn_write_4(sc, R92C_MACID(0), (uint32_t)sc->mac[0] | sc->mac[1] << 8 | sc->mac[2] << 16 | (uint32_t)sc->mac[3] << 24);
    rtwn_write_2(sc, R92C_MACID(0) + 4, sc->mac[4] | sc->mac[5] << 8);
    rtw_init_rxfilter(sc);
    rtwn_write_2(sc, R92C_RL, SM(R92C_RL_SRL, 0x30) | SM(R92C_RL_LRL, 0x30));
    /* r92c_init_edca */
    rtwn_write_2(sc, R92C_SPEC_SIFS, 0x100a);
    rtwn_write_2(sc, R92C_MAC_SPEC_SIFS, 0x100a);
    rtwn_write_2(sc, R92C_SIFS_CCK, 0x100a);
    rtwn_write_2(sc, R92C_SIFS_OFDM, 0x100a);
    rtwn_write_4(sc, R92C_EDCA_BE_PARAM, 0x005ea42b);
    rtwn_write_4(sc, R92C_EDCA_BK_PARAM, 0x0000a44f);
    rtwn_write_4(sc, R92C_EDCA_VI_PARAM, 0x005ea324);
    rtwn_write_4(sc, R92C_EDCA_VO_PARAM, 0x002fa226);
    rtwn_setbits_1(sc, R92C_FWHW_TXQ_CTRL, 0, R92C_FWHW_TXQ_CTRL_AMPDU_RTY_NEW);
    rtwn_write_1(sc, R92C_ACKTO, 0x40);
    rtwn_write_4(sc, R92C_TDECTRL, RW(rtwn_read_4(sc, R92C_TDECTRL), R92C_TDECTRL_BLK_DESC_NUM, 6));   /* r92cu_init_tx_agg */
    rtwn_setbits_1(sc, R92C_TRXDMA_CTRL, 0, R92C_TRXDMA_CTRL_RXDMA_AGG_EN);   /* r88eu_init_rx_agg */
    rtwn_write_1(sc, R92C_RXDMA_AGG_PG_TH, 48);
    rtwn_write_1(sc, R92C_RXDMA_AGG_PG_TH + 1, 4);
    /* rtwn_init_beacon_reg */
    rtwn_write_1(sc, R92C_BCN_CTRL(0), R92C_BCN_CTRL_DIS_TSF_UDT0);
    rtwn_write_1(sc, R92C_BCN_CTRL(1), R92C_BCN_CTRL_DIS_TSF_UDT0);
    rtwn_write_2(sc, R92C_TBTT_PROHIBIT, 0x6404);
    rtwn_write_1(sc, R92C_DRVERLYINT, 0x05);
    rtwn_write_1(sc, R92C_BCNDMATIM, 0x02);
    rtwn_write_2(sc, R92C_BCNTCFG, 0x660f);
    rtwn_setbits_1(sc, R92C_CR, 0, R92C_CR_MACTXEN | R92C_CR_MACRXEN);
    RTW_STEP("baseband");
    rtw_init_bb(sc);
    RTW_STEP("radio");
    rtw_init_rf(sc);
    rtw_set_chan(sc, 1);
    rtwn_write_1(sc, R92C_HWSEQ_CTRL, R92C_TX_QUEUE_ALL);
    rtwn_write_4(sc, R92C_BAR_MODE_CTRL, 0x0201ffff);
    rtwn_write_1(sc, R92C_NAV_UPPER, 0);
    rtwn_setbits_1(sc, R92C_GPIO_MUXCFG, R92C_GPIO_MUXCFG_ENBT, 0);
    for (i = 0; i < R92C_DARFRC_SIZE; i++) {                 /* rtwn_mrr_init */
        rtwn_write_1(sc, R92C_DARFRC + i, i + 1);
        rtwn_write_1(sc, R92C_RARFRC + i, i + 1);
    }
    /* r88eu_post_init */
    rtwn_setbits_1(sc, R88E_TX_RPT_CTRL, 0, R88E_TX_RPT1_ENA);
    rtwn_setbits_1(sc, R88E_TX_RPT_CTRL, 0, R88E_TX_RPT2_ENA);
    rtwn_write_1(sc, R88E_TX_RPT_MACID_MAX, 2);
    rtwn_write_2(sc, R88E_TX_RPT_TIME, 0xcdf0);
    rtwn_write_4(sc, R88E_MACID_NO_LINK, 0xffffffff);
    rtwn_write_4(sc, R88E_MACID_NO_LINK + 4, 0xffffffff);
    rtwn_setbits_4(sc, R88E_MACID_NO_LINK + 4, 1u << (63 % 32), 0);   /* broadcast macid (RTWN_MACID_BC = 63) */
    r88e_iq_calib(sc);                                       /* ধাপ ৩৬খ: LO আর IQ calibration (r88eu_post_init) */
    rtw_lc_calib(sc);
    rtwn_write_1(sc, R92C_USB_HRPWM, 0);
    RTW_STEP("finish");
    sc->ready = 1;
    return 0;
}

/* খোঁজার সময় সব BSSID-এর beacon নেওয়া (rtwn_set_rx_bssid_all) আর gain (r92c_scan_start/end) */
static void rtw_scan_mode(struct rtw *sc, int on)
{
    rtw_set_gain(sc, on ? 0x20 : 0x32);
    if (on) sc->rcr &= ~(uint32_t)R92C_RCR_CBSSID_BCN; else sc->rcr |= R92C_RCR_CBSSID_BCN;
    rtwn_write_4(sc, R92C_RCR, sc->rcr);
}

/* ---------- RX (rtwn_usb_rx: descriptor ২৪ বাইট + drvinfo + frame, ১২৮-এ সাজানো) ---------- */
struct rtw_rx { const uint8_t *frame; int len, rssi, rate, crcerr; };

static int rtw88f_rssi_cck(uint8_t agc);
static int rtw_rssi(const struct rtw *sc, const uint8_t *phy, int rate)
{
    if (sc->chip == RTW_88F && rate <= RTWN_RIDX_CCK11) return rtw88f_rssi_cck(phy[5]);   /* ৪২ঠ */
    if (rate <= RTWN_RIDX_CCK11) {                            /* r88e_get_rssi_cck */
        int lna = (phy[5] & 0xe0) >> 5, vga = phy[5] & 0x1f, r = 6 - 2 * vga;
        switch (lna) {
        case 7: r = vga > 27 ? -100 + 6 : r - 100 + 2 * 27; break;
        case 6: r += -48 + 2 * 2; break;
        case 5: r += -42 + 2 * 7; break;
        case 4: r += -36 + 2 * 7; break;
        case 3: r += -24 + 2 * 7; break;
        case 2: r += -6 + 2 * 5; break;
        case 1: r += 8; break;
        default: r += 14; break;
        }
        return r;
    }
    return ((phy[4] >> 1) & 0x7f) - 110;                      /* r88e_get_rssi_ofdm */
}

/* একটা RX টুকরো থেকে পরের frame; ফেরত = পরের অবস্থান, -1 = শেষ */
static int rtw_rx_next(const struct rtw *sc, const uint8_t *buf, int len, int off, struct rtw_rx *out)
{
    int al = sc->chip == RTW_88F ? 7 : 127;                  /* ৪২ঠ: 88F-এ ফ্রেম ৮ বাইটে সাজানো */
    while (off + 24 <= len) {
        const uint8_t *d = buf + off;
        uint32_t w0 = (uint32_t)d[0] | d[1] << 8 | d[2] << 16 | (uint32_t)d[3] << 24;
        uint32_t w3 = (uint32_t)d[12] | d[13] << 8 | d[14] << 16 | (uint32_t)d[15] << 24;
        int pktlen = (int)MS(w0, R92C_RXDW0_PKTLEN), info = (int)MS(w0, R92C_RXDW0_INFOSZ) * 8;
        int shift = (int)MS(w0, R92C_RXDW0_SHIFT), tot = 24 + info + shift + pktlen;
        int next = off + ((24 + info + (al == 7 ? shift : 0) + pktlen + al) & ~al);
        if (pktlen == 0 || off + tot > len) return -1;
        if (sc->chip == RTW_88F) { if (d[11] & 0x10) { off = next; continue; } }   /* ৪২ঠ: firmware-এর বার্তা (C2H), ফ্রেম নয় */
        else if (MS(w3, R88E_RXDW3_RPT) != R88E_RXDW3_RPT_RX) { off = next; continue; }   /* TX report ইত্যাদি */
        out->frame = d + 24 + shift + info;                   /* rtwn_rx_common: physt = shift-এ, frame = shift + info */
        out->len = pktlen;
        out->crcerr = (w0 & R92C_RXDW0_CRCERR) != 0;
        out->rate = sc->chip == RTW_88F ? (int)(w3 & 0x7f) : (int)MS(w3, R92C_RXDW3_RATE);
        out->rssi = (w0 & R92C_RXDW0_PHYST) && info >= 8 ? rtw_rssi(sc, d + 24 + shift, out->rate) : -100;
        return next;
    }
    return -1;
}
/* ---------- ধাপ ৩৬খ: পাঠানো (rtwn_usb_tx_start, r92c_fill_tx_desc(_raw), r88e_tx_enable_seqnum, r92cu_tx) ---------- */
/* হারের সূচক (RTWN_RIDX): 0–3 = CCK 1/2/5.5/11, 4–11 = OFDM 6/9/12/18/24/36/48/54 Mb/s — ৫০০ kb/s এককে
 * (৩৭ধ: 12–19 = HT MCS 0–7 — rtw_ridx_mbps দেখো) */
static const uint8_t rtw_ridx_rate[12] = { 2, 4, 11, 22, 12, 18, 24, 36, 48, 72, 96, 108 };

/* ৩৭ধ: যেকোনো হারের সূচক → Mb/s (HT MCS 0–7, 20 MHz, long GI: 6.5 13 19.5 26 39 52 58.5 65 — পূর্ণ সংখ্যায়) */
static int rtw_ridx_mbps(int ridx)
{
    static const uint8_t mcs[8] = { 6, 13, 19, 26, 39, 52, 58, 65 };
    if (ridx >= RTWN_RIDX_HT_MCS(0) && ridx <= RTWN_RIDX_HT_MCS(7)) return mcs[ridx - RTWN_RIDX_HT_MCS(0)];
    if (ridx >= 0 && ridx < 12) return rtw_ridx_rate[ridx] / 2;
    return 0;
}

static int rtw_rate2ridx(int r500)
{
    int i;
    for (i = 0; i < 12; i++) if (rtw_ridx_rate[i] == (r500 & 0x7f)) return i;
    return -1;
}

/* একটা 802.11 ফ্রেম (FCS ছাড়া) পাঠানো। mgmt = management (high queue, MGNT), নইলে data (BE)।
 * ridx = হার, macid = 63 (broadcast/যুক্ত হওয়ার আগে) বা 0 (AP, যুক্ত হওয়ার পরে) */
/* ধাপ ৩৭ধ: 802.11n — rtw_tx2: ridx ≥ RTWN_RIDX_HT_MCS(0) হলে HT হার (RAID 11BGN); seq ≥ 0 হলে sequence নম্বর আমরা দিই
 * (QoS data — rtwn-ও তাই করে, হার্ডওয়্যারের sequence শুধু non-QoS-এর), নইলে হার্ডওয়্যার; qos = TXDW4_QOS।
 * rtw_tx আগের মতোই (rtw_tx2(…, -1, 0)) */
static int rtw_tx2(struct rtw *sc, const uint8_t *frame, int len, int mgmt, int ridx, int macid, int seq, int qos);
static int rtw_tx(struct rtw *sc, const uint8_t *frame, int len, int mgmt, int ridx, int macid)
{
    return rtw_tx2(sc, frame, len, mgmt, ridx, macid, -1, 0);
}

static int rtw88f_txdesc(uint8_t *b, int len, int mcast, int mgmt, int ridx, int macid, int seq, int pad);
static int rtw_tx2(struct rtw *sc, const uint8_t *frame, int len, int mgmt, int ridx, int macid, int seq, int qos)
{
    uint8_t buf[2400];
    uint32_t w1, w5;
    uint16_t sum = 0;
    int off = 32, i, ep;
    if (len <= 0 || len > (int)sizeof buf - 48) return -1;   /* ৪২ঠ: ৪০ → ৪৮ */
    if (sc->chip == RTW_88F) {                               /* ৪২ঠ: ৪০ বাইটের descriptor */
        off = rtw88f_txdesc(buf, len, frame[4] & 1, mgmt, ridx, macid, seq, sc->maxpkt > 0 && (40 + len) % sc->maxpkt == 0);
        goto send;
    }
    if (sc->maxpkt > 0 && (32 + len) % sc->maxpkt == 0) off = 40;   /* zero-length packet এড়ানো: ৮ বাইট ফাঁক (Realtek-এর নিয়ম) */
    memset(buf, 0, (size_t)off);
    buf[0] = (uint8_t)len; buf[1] = (uint8_t)(len >> 8);
    buf[2] = (uint8_t)off;
    buf[3] = R92C_FLAGS0_FSG | R92C_FLAGS0_LSG | R92C_FLAGS0_OWN | ((frame[4] & 1) ? R92C_FLAGS0_BMCAST : 0);
    /* ৩৭ধ: HT হারে RAID 11BGN (আগে: CCK হলে 11B, নইলে 11BG — এখনো তাই) */
    w1 = SM(R88E_TXDW1_MACID, (uint32_t)macid) | SM(R92C_TXDW1_QSEL, mgmt ? R92C_TXDW1_QSEL_MGNT : R92C_TXDW1_QSEL_BE) |
         SM(R92C_TXDW1_RAID, ridx <= RTWN_RIDX_CCK11 ? R92C_RAID_11B : ridx >= RTWN_RIDX_HT_MCS(0) ? R92C_RAID_11BGN : R92C_RAID_11BG);
    if (off == 40) w1 |= SM(R92C_TXDW1_PKTOFF, 1);
    buf[4] = (uint8_t)w1; buf[5] = (uint8_t)(w1 >> 8); buf[6] = (uint8_t)(w1 >> 16); buf[7] = (uint8_t)(w1 >> 24);
    if (!mgmt) buf[10] = (uint8_t)(R88E_TXDW2_AGGBK >> 16);
    if (seq < 0) buf[15] = (uint8_t)(R88E_TXDSEQ_HWSEQ_EN >> 8);   /* sequence নম্বর হার্ডওয়্যার দেয় */
    else { buf[14] = (uint8_t)seq; buf[15] = (uint8_t)((seq >> 8) & 0x0f); }   /* ৩৭ধ: QoS data — আমাদের নম্বর */
    buf[17] = (uint8_t)(R92C_TXDW4_DRVRATE >> 8);            /* হার আমরা ঠিক করি (88E-তে firmware rate control নেই) */
    if (qos) buf[16] |= (uint8_t)R92C_TXDW4_QOS;             /* ৩৭ধ */
    w5 = SM(R92C_TXDW5_DATARATE, (uint32_t)ridx) | SM(R92C_TXDW5_DATARATE_FB_LMT, 0x1f) | R92C_TXDW5_RTY_LMT_ENA |
         SM(R92C_TXDW5_RTY_LMT, mgmt ? 8 : 12);
    buf[20] = (uint8_t)w5; buf[21] = (uint8_t)(w5 >> 8); buf[22] = (uint8_t)(w5 >> 16); buf[23] = (uint8_t)(w5 >> 24);
send:
    for (i = 0; i < 16; i++) sum ^= (uint16_t)(buf[2 * i] | buf[2 * i + 1] << 8);   /* rtwn_usb_calc_tx_checksum */
    buf[28] = (uint8_t)sum; buf[29] = (uint8_t)(sum >> 8);
    memcpy(buf + off, frame, (size_t)len);
    ep = mgmt ? 0 : sc->ntx >= 3 ? 2 : sc->chip == RTW_88F && sc->ntx == 2 ? 1 : 0;                    /* rtwn_usb_setup_endpoints-এর wme2qid */
    if (ep >= sc->ntx) ep = 0;
    for (i = 0; i < 2; i++)
        if (pwrite(sc->fd, buf, (size_t)(off + len), RTW_RXOFF + ep) == off + len) return 0;
    sc->err++;
    return -1;
}

/* firmware-কে বার্তা (r88e_fw_cmd) */
static int rtw_fw_cmd(struct rtw *sc, uint8_t id, const uint8_t *msg, int len)
{
    uint8_t c[8];
    int n;
    for (n = 0; n < 100; n++) {
        if (!(rtwn_read_1(sc, R92C_HMETFR) & (1 << sc->fwcur))) break;
        rtw_delay(2000);
    }
    if (n == 100) { sc->log("firmware command %d: mailbox busy", id); return -1; }
    memset(c, 0, sizeof c);
    c[0] = id;
    memcpy(c + 1, msg, (size_t)(len > 7 ? 7 : len));
    if (len > 3) rtwn_write_4(sc, R88E_HMEBOX_EXT(sc->fwcur), (uint32_t)c[4] | c[5] << 8 | c[6] << 16 | (uint32_t)c[7] << 24);
    rtwn_write_4(sc, R92C_HMEBOX(sc->fwcur), (uint32_t)c[0] | c[1] << 8 | c[2] << 16 | (uint32_t)c[3] << 24);
    sc->fwcur = (sc->fwcur + 1) % R92C_H2C_NBOX;
    return 0;
}

static void rtw_set_bssid(struct rtw *sc, const uint8_t b[6])
{
    rtwn_write_4(sc, R92C_BSSID(0), (uint32_t)b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24);
    rtwn_write_2(sc, R92C_BSSID(0) + 4, b[4] | b[5] << 8);
}

/* AP-র সাথে যুক্ত (rtwn_run, STA): basic = AP-র basic হারের bitmap (ridx বিট) */
static void rtw_join(struct rtw *sc, const uint8_t bssid[6], int aid, int bintval, uint32_t basic)
{
    uint8_t msr[2] = { 0x01, 0 };                             /* R88E_MSRRPT_B0_ASSOC, macid 0 */
    uint32_t rts;
    int ridx = 0;
    rtwn_setbits_1(sc, R92C_MSR, R92C_MSR_MASK, R92C_MSR_INFRA);
    rtwn_write_2(sc, R92C_BCN_PSR_RPT, 0xc000 | (aid & 0x3fff));
    rtw_set_bssid(sc, bssid);
    rtwn_write_2(sc, R92C_BCN_INTERVAL(0), bintval > 0 ? bintval : 100);
    rtwn_write_2(sc, R92C_RXFLTMAP1, 1 << 8);                /* BAR */
    rtwn_write_2(sc, R92C_RXFLTMAP2, 0xffff);                /* সব data */
    rtwn_write_4(sc, R92C_EDCA_BE_PARAM, 0x005ea42b);           /* init-এর মান (rtw_leave বদলায়) */
    rtwn_write_4(sc, R92C_EDCA_BK_PARAM, 0x0000a44f);
    rtwn_write_4(sc, R92C_EDCA_VI_PARAM, 0x005ea324);
    rtwn_write_4(sc, R92C_EDCA_VO_PARAM, 0x002fa226);
    rtwn_write_1(sc, R92C_TXPAUSE, 0);
    rtwn_write_1(sc, R92C_DUAL_TSF_RST, R92C_DUAL_TSF_RESET(0));
    rtwn_setbits_1(sc, R92C_BCN_CTRL(0), R92C_BCN_CTRL_DIS_TSF_UDT0, 0);
    basic &= 0xfff;
    if (!basic) basic = 0x15f;                                 /* 1, 2, 5.5, 11, 6, 12, 24 */
    rtwn_setbits_4(sc, R92C_RRSR, R92C_RRSR_RATE_BITMAP_M, basic);
    rts = basic & 0x1f7;                                       /* rtwn_set_rts_rate: CCK1/5.5/11, OFDM6–24 */
    while (rts >> (ridx + 1)) ridx++;
    rtwn_write_1(sc, R92C_INIRTS_RATE_SEL, ridx);
    rtw_fw_cmd(sc, 0x01, msr, 2);                            /* R88E_CMD_MSR_RPT */
    if (sc->chip != RTW_88F) rtwn_setbits_4(sc, R88E_MACID_NO_LINK, 1, 0);            /* r88e_macid_enable_link(0) */
}

/* বিচ্ছিন্ন (rtwn_newstate RUN → অন্য) */
static void rtw_leave(struct rtw *sc)
{
    static const uint8_t zero[6] = { 0, 0, 0, 0, 0, 0 };
    uint8_t msr[2] = { 0x00, 0 };
    rtwn_setbits_1(sc, R92C_MSR, R92C_MSR_MASK, R92C_MSR_NOLINK);
    rtwn_setbits_1(sc, R92C_BCN_CTRL(0), 0, R92C_BCN_CTRL_DIS_TSF_UDT0);
    rtwn_write_1(sc, R92C_DUAL_TSF_RST, R92C_DUAL_TSF_RESET(0));
    rtwn_write_2(sc, R92C_RXFLTMAP2, 0);
    rtwn_write_2(sc, R92C_RXFLTMAP1, 0);
    rtwn_write_4(sc, R92C_EDCA_VO_PARAM, 0x002f3217);
    rtwn_write_4(sc, R92C_EDCA_VI_PARAM, 0x005e4317);
    rtwn_write_4(sc, R92C_EDCA_BE_PARAM, 0x00105320);
    rtwn_write_4(sc, R92C_EDCA_BK_PARAM, 0x0000a444);
    rtw_fw_cmd(sc, 0x01, msr, 2);
    if (sc->chip != RTW_88F) rtwn_setbits_4(sc, R88E_MACID_NO_LINK, 0, 1);
    rtw_set_bssid(sc, zero);
}
#include "rtw88f.h"                                          /* ধাপ ৪২ঠ: RTL8188FU */
#endif

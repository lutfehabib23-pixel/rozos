/* rozOS — RTL8188FU / RTL8188FTV (ধাপ ৪২ঠ): USB WiFi-র দ্বিতীয় chip, rtw88e.h-এর সাথে
 *
 * টেবিল ও ধাপগুলো OpenBSD urtwn(4)/rtwn(4)-এর (sys/dev/ic/r92creg.h, rtwn.c, sys/dev/usb/if_urtwn.c) "88F" অংশ থেকে
 * নেওয়া, net80211 ছাড়া। লাইসেন্স ISC, নিচে পুরো লেখা:
 *
 * Copyright (c) 2010 Damien Bergamini <damien.bergamini@free.fr>
 * Copyright (c) 2014 Kevin Lo <kevlo@FreeBSD.org>
 * Copyright (c) 2015 Stefan Sperling <stsp@openbsd.org>
 * Copyright (c) 2016 Nathanial Sloss <nathanialsloss@yahoo.com.au>
 *
 * Permission to use, copy, modify, and distribute this software for any
 * purpose with or without fee is hereby granted, provided that the above
 * copyright notice and this permission notice appear in all copies.
 *
 * THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
 * WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
 * MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
 * ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
 * WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
 * ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
 * OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
 *
 * RTL8188EU-র থেকে যা আলাদা: চালু করার ক্রম, LLT নিজে বানায়, ২৫৬ বাইটের পাতা, TX descriptor ৪০ বাইট, RX ফ্রেম ৮-এ সাজানো,
 * RSSI-র সূত্র, চ্যানেল বদলের বাড়তি রেজিস্টার। বাকি সব (802.11, WPA2/WPA3, firmware পাঠানো) দুই chip-এর এক কোড।
 * আসল ডোঙ্গলে এখনো পরীক্ষা হয়নি। */
#ifndef ROZOS_RTW88F_H
#define ROZOS_RTW88F_H

static const struct { uint16_t reg; uint8_t val; } rtl8188f_mac[] = {
    { 0x024, 0xdf }, { 0x025, 0x07 }, { 0x02b, 0x1c }, { 0x283, 0x20 }, { 0x421, 0x0f },
    { 0x428, 0x0a }, { 0x429, 0x10 }, { 0x430, 0x00 }, { 0x431, 0x00 }, { 0x432, 0x00 },
    { 0x433, 0x01 }, { 0x434, 0x04 }, { 0x435, 0x05 }, { 0x436, 0x07 }, { 0x437, 0x08 },
    { 0x43c, 0x04 }, { 0x43d, 0x05 }, { 0x43e, 0x07 }, { 0x43f, 0x08 }, { 0x440, 0x5d },
    { 0x441, 0x01 }, { 0x442, 0x00 }, { 0x444, 0x10 }, { 0x445, 0x00 }, { 0x446, 0x00 },
    { 0x447, 0x00 }, { 0x448, 0x00 }, { 0x449, 0xf0 }, { 0x44a, 0x0f }, { 0x44b, 0x3e },
    { 0x44c, 0x10 }, { 0x44d, 0x00 }, { 0x44e, 0x00 }, { 0x44f, 0x00 }, { 0x450, 0x00 },
    { 0x451, 0xf0 }, { 0x452, 0x0f }, { 0x453, 0x00 }, { 0x456, 0x5e }, { 0x460, 0x44 },
    { 0x461, 0x44 }, { 0x4bc, 0xc0 }, { 0x4c8, 0xff }, { 0x4c9, 0x08 }, { 0x4cc, 0xff },
    { 0x4cd, 0xff }, { 0x4ce, 0x01 }, { 0x500, 0x26 }, { 0x501, 0xa2 }, { 0x502, 0x2f },
    { 0x503, 0x00 }, { 0x504, 0x28 }, { 0x505, 0xa3 }, { 0x506, 0x5e }, { 0x507, 0x00 },
    { 0x508, 0x2b }, { 0x509, 0xa4 }, { 0x50a, 0x5e }, { 0x50b, 0x00 }, { 0x50c, 0x4f },
    { 0x50d, 0xa4 }, { 0x50e, 0x00 }, { 0x50f, 0x00 }, { 0x512, 0x1c }, { 0x514, 0x0a },
    { 0x516, 0x0a }, { 0x525, 0x4f }, { 0x550, 0x10 }, { 0x551, 0x10 }, { 0x559, 0x02 },
    { 0x55c, 0x28 }, { 0x55d, 0xff }, { 0x605, 0x30 }, { 0x608, 0x0e }, { 0x609, 0x2a },
    { 0x620, 0xff }, { 0x621, 0xff }, { 0x622, 0xff }, { 0x623, 0xff }, { 0x624, 0xff },
    { 0x625, 0xff }, { 0x626, 0xff }, { 0x627, 0xff }, { 0x638, 0x28 }, { 0x63c, 0x0a },
    { 0x63d, 0x0a }, { 0x63e, 0x0e }, { 0x63f, 0x0e }, { 0x640, 0x40 }, { 0x642, 0x40 },
    { 0x643, 0x00 }, { 0x652, 0xc8 }, { 0x66e, 0x05 }, { 0x700, 0x21 }, { 0x701, 0x43 },
    { 0x702, 0x65 }, { 0x703, 0x87 }, { 0x708, 0x21 }, { 0x709, 0x43 }, { 0x70a, 0x65 },
    { 0x70b, 0x87 },
};
static const uint16_t rtl8188f_bb_regs[] = {
    0x800, 0x804, 0x808, 0x80c, 0x810, 0x814, 0x818, 0x81c, 0x820, 0x824, 0x828, 0x82c, 0x830, 0x834,
    0x838, 0x83c, 0x840, 0x844, 0x848, 0x84c, 0x850, 0x854, 0x858, 0x85c, 0x860, 0x864, 0x868, 0x86c,
    0x870, 0x874, 0x878, 0x87c, 0x880, 0x884, 0x888, 0x88c, 0x890, 0x894, 0x898, 0x89c, 0x900, 0x904,
    0x908, 0x90c, 0x910, 0x914, 0x948, 0x94c, 0x950, 0x954, 0x958, 0x95c, 0x96c, 0xa00, 0xa04, 0xa08,
    0xa0c, 0xa10, 0xa14, 0xa18, 0xa1c, 0xa20, 0xa24, 0xa28, 0xa2c, 0xa70, 0xa74, 0xa78, 0xa7c, 0xa80,
    0xa84, 0xa88, 0xa8c, 0xa90, 0xa94, 0xa98, 0xa9c, 0xaa0, 0xb2c, 0xc00, 0xc04, 0xc08, 0xc0c, 0xc10,
    0xc14, 0xc18, 0xc1c, 0xc20, 0xc24, 0xc28, 0xc2c, 0xc30, 0xc34, 0xc38, 0xc3c, 0xc40, 0xc44, 0xc48,
    0xc4c, 0xc50, 0xc54, 0xc58, 0xc5c, 0xc60, 0xc64, 0xc68, 0xc6c, 0xc70, 0xc74, 0xc78, 0xc7c, 0xc80,
    0xc84, 0xc88, 0xc8c, 0xc90, 0xc94, 0xc98, 0xc9c, 0xca0, 0xca4, 0xca8, 0xcac, 0xcb0, 0xcb4, 0xcb8,
    0xcbc, 0xcc0, 0xcc4, 0xcc8, 0xccc, 0xcd0, 0xcd4, 0xcd8, 0xcdc, 0xce0, 0xce4, 0xce8, 0xcec, 0xd00,
    0xd04, 0xd08, 0xd0c, 0xd10, 0xd14, 0xd18, 0xd2c, 0xd30, 0xd34, 0xd38, 0xd3c, 0xd40, 0xd44, 0xd48,
    0xd4c, 0xd50, 0xd54, 0xd58, 0xd5c, 0xd60, 0xd64, 0xd68, 0xd6c, 0xd70, 0xd74, 0xd78, 0xe00, 0xe04,
    0xe08, 0xe10, 0xe14, 0xe18, 0xe1c, 0xe28, 0xe30, 0xe34, 0xe38, 0xe3c, 0xe40, 0xe44, 0xe48, 0xe4c,
    0xe50, 0xe54, 0xe58, 0xe5c, 0xe60, 0xe60, 0xe64, 0xe6c, 0xe70, 0xe74, 0xe78, 0xe7c, 0xe80, 0xe84,
    0xe88, 0xe8c, 0xed0, 0xed4, 0xed8, 0xedc, 0xee0, 0xeec, 0xf14, 0xf4c, 0xf00,
};
static const uint32_t rtl8188f_bb_vals[] = {
    0x80045700, 0x00000001, 0x0000fc00, 0x0000000a, 0x10001331, 0x020c3d10, 0x00200385, 0x00000000,
    0x01000100, 0x00390204, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000,
    0x00010000, 0x00000000, 0x00000000, 0x00000000, 0x00030000, 0x00000000, 0x569a569a, 0x569a569a,
    0x00000130, 0x00000000, 0x00000000, 0x27272700, 0x00000000, 0x25004000, 0x00000808, 0x004f0201,
    0xb0000b1e, 0x00000007, 0x00000000, 0xccc000c0, 0x00000800, 0xfffffffe, 0x40302010, 0x00706050,
    0x00000000, 0x00000023, 0x00000000, 0x81121111, 0x00000002, 0x00000201, 0x99000000, 0x00000010,
    0x20003000, 0x4a880000, 0x4bc5d87a, 0x04eb9b79, 0x00000003, 0x00d047c8, 0x80ff800c, 0x8c898300,
    0x2e7f120f, 0x9500bb78, 0x1114d028, 0x00881117, 0x89140f00, 0xd1d80000, 0x5a7da0bd, 0x0000223b,
    0x00d30000, 0x101fbf00, 0x00000007, 0x00000900, 0x225b0606, 0x218075b1, 0x00120000, 0x040c0000,
    0x12345678, 0xabcdef00, 0x001b1b89, 0x05100000, 0x3f000000, 0x00000000, 0x00000000, 0x48071d40,
    0x03a05611, 0x000000e4, 0x6c6c6c6c, 0x18800000, 0x40000100, 0x08800000, 0x40000100, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x69e9cc4a, 0x31000040, 0x21688080, 0x00001714, 0x1f78403f,
    0x00010036, 0xec020107, 0x007f037f, 0x69553420, 0x43bc0094, 0x00013169, 0x00250492, 0x00000000,
    0x7112848b, 0x47c07bff, 0x00000036, 0x2c7f000d, 0x020600db, 0x0000001f, 0x00b91612, 0x390000e4,
    0x11f60000, 0x40000100, 0x20200000, 0x00091521, 0x00000000, 0x00121820, 0x00007f7f, 0x00000000,
    0x000300a0, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x28000000, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x00000000, 0x64b22427, 0x00766932, 0x00222222,
    0x10000000, 0x37644302, 0x2f97d40c, 0x04030740, 0x40020401, 0x0000907f, 0x20010201, 0xa0633333,
    0x3333bc53, 0x7a8f5b6f, 0xcb979975, 0x00000000, 0x80608000, 0x98000000, 0x40127353, 0x00000000,
    0x00000000, 0x00000000, 0x00000000, 0x6437140a, 0x00000000, 0x00000282, 0x30032064, 0x4653de68,
    0x04518a3c, 0x00002101, 0x2a201c16, 0x1812362e, 0x322c2220, 0x000e3c24, 0x2d2d2d2d, 0x2d2d2d2d,
    0x0390272d, 0x2d2d2d2d, 0x2d2d2d2d, 0x2d2d2d2d, 0x2d2d2d2d, 0x00000000, 0x1000dc1f, 0x10008c1f,
    0x02140102, 0x681604c2, 0x01007c00, 0x01004800, 0xfb000000, 0x000028d1, 0x1000dc1f, 0x10008c1f,
    0x02140102, 0x28160d05, 0x00000008, 0x021400a0, 0x281600a0, 0x01c00010, 0x01c00010, 0x02000010,
    0x02000010, 0x02000010, 0x02000010, 0x01c00010, 0x02000010, 0x01c00010, 0x01c00010, 0x01c00010,
    0x01c00010, 0x00000010, 0x00000010, 0x03c00010, 0x00000003, 0x00000000, 0x00000300,
};
static const uint32_t rtl8188f_agc_vals[] = {
    0xfc000001, 0xfb010001, 0xfa020001, 0xf9030001, 0xf8040001, 0xf7050001, 0xf6060001, 0xf5070001,
    0xf4080001, 0xf3090001, 0xf20a0001, 0xf10b0001, 0xf00c0001, 0xef0d0001, 0xee0e0001, 0xed0f0001,
    0xec100001, 0xeb110001, 0xea120001, 0xe9130001, 0xe8140001, 0xe7150001, 0xe6160001, 0xe5170001,
    0xe4180001, 0xe3190001, 0xe21a0001, 0xe11b0001, 0xe01c0001, 0xc21d0001, 0xc11e0001, 0xc01f0001,
    0xa5200001, 0xa4210001, 0xa3220001, 0xa2230001, 0xa1240001, 0xa0250001, 0x65260001, 0x64270001,
    0x63280001, 0x62290001, 0x612a0001, 0x442b0001, 0x432c0001, 0x422d0001, 0x412e0001, 0x402f0001,
    0x21300001, 0x20310001, 0x05320001, 0x04330001, 0x03340001, 0x02350001, 0x01360001, 0x00370001,
    0x00380001, 0x00390001, 0x003a0001, 0x003b0001, 0x003c0001, 0x003d0001, 0x003e0001, 0x003f0001,
};
static const uint8_t rtl8188f_rf_regs[] = {                  /* 0xfe = ৫০ ms অপেক্ষা */
    0x00, 0x08, 0x18, 0x19, 0x1b, 0x1e, 0x1f, 0x2f, 0x3f, 0x42, 0x57, 0x58, 0x67, 0x83, 0xb0, 0xb1, 0xb2, 0xb4,
    0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xbb, 0xbf, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca, 0xdf,
    0xef, 0x51, 0x52, 0x53, 0x56, 0x35, 0x35, 0x35, 0x36, 0x36, 0x36, 0x36, 0x18, 0x5a, 0x19, 0x34, 0x34, 0x34,
    0x34, 0x34, 0x34, 0x34, 0x34, 0x34, 0x34, 0x34, 0x00, 0x84, 0x86, 0x87, 0x8e, 0x8f, 0xef, 0x3b, 0x3b, 0x3b,
    0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0x3b, 0xef, 0xef, 0x3b, 0x3b, 0xef,
    0xef, 0x30, 0x31, 0x32, 0xef, 0x00, 0x18, 0xfe, 0xfe, 0x1f, 0xfe, 0xfe, 0x1e, 0x1f, 0x00,
};
static const uint32_t rtl8188f_rf_vals[] = {
    0x30000, 0x08400, 0x00407, 0x00012, 0x01c6c, 0x80009, 0x00880, 0x1a060, 0x28000, 0x060c0,
    0xd0000, 0xc0160, 0x01552, 0x00000, 0xff9f0, 0x22218, 0x34c00, 0x4484b, 0x0112a, 0x0053e,
    0x10408, 0x10200, 0x80001, 0x40001, 0x00400, 0xc0000, 0x02400, 0x00009, 0x40c91, 0x99999,
    0x000a3, 0x8f820, 0x76c06, 0x00000, 0x80000, 0x00180, 0x001a0, 0xe8231, 0xfac2c, 0x00141,
    0x517f0, 0x00090, 0x00190, 0x00290, 0x01064, 0x09064, 0x11064, 0x19064, 0x00c07, 0x48000,
    0x739d0, 0x0add2, 0x09dd0, 0x08cf3, 0x07cf0, 0x06ced, 0x05cd2, 0x04ccf, 0x03ccc, 0x02cc9,
    0x01c4c, 0x00c49, 0x30159, 0x48000, 0x0002a, 0x00025, 0x65540, 0x88000, 0x020a0, 0xf0f00,
    0xe0b00, 0xd0900, 0xc0700, 0xb0600, 0xa0400, 0x90200, 0x80000, 0x7bf00, 0x60b00, 0x5c900,
    0x40700, 0x30600, 0x2d500, 0x10200, 0x0e000, 0x000a0, 0x00010, 0x0c0a8, 0x10400, 0x00000,
    0x80000, 0x10000, 0x0000f, 0x07efe, 0x00000, 0x10159, 0x0fc07, 0x00000, 0x00000, 0x80003,
    0x00000, 0x00000, 0x00001, 0x80000, 0x33d95,
};

/* rtw88e_regs.h-এ যেগুলো নেই */
#define R88F_AUTO_LLT          0x224
#define R88F_AUTO_LLT_EN       0x00010000u
#define R88F_DWBCN1_CTRL       0x228
#define R88F_RXDMA_PRO         0x290
#define R88F_RXDMA_PRO_DMA_MODE 0x02
#define R88F_AMPDU_MAX_TIME    0x456
#define R88F_HT_SINGLE_AMPDU   0x4c7
#define R88F_HT_SINGLE_AMPDU_EN 0x80
#define R88F_RX_PKT_LIMIT      0x60c
#define R88F_USTIME_EDCA       0x638
#define R88F_RESP_SIFS_CCK     0x63c
#define R88F_RESP_SIFS_OFDM    0x63e
#define R88F_RX_DFIR           0x954
#define R88F_OFDM0_RXAFE       0xc10
#define R88F_OFDM0_TX_PSDO     0xce4
#define R88F_RSV_CTRL_MIO_EN   0x0100
#define R88F_HQ_NPAGES         12
#define R88F_LQ_NPAGES         2
#define R88F_NQ_NPAGES         2
#define R88F_TX_PAGE_COUNT     247
#define R88F_MAX_RX_DMA_SIZE   0x3f80

/* ---------- চালু করা (urtwn_r88f_power_on) ---------- */
static int rtw88f_power_on(struct rtw *sc)
{
    int n;
    rtwn_setbits_2(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_AFSM_HSUS | R92C_APS_FSMCO_AFSM_PCIE, 0);
    rtwn_setbits_1(sc, 0xc4, 0x10, 0);
    rtwn_setbits_2(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_APFM_RSM, 0);
    for (n = 0; n < 5000; n++) {
        if (rtwn_read_4(sc, R92C_APS_FSMCO) & R92C_APS_FSMCO_SUS_HOST) break;
        rtw_delay(10);
    }
    if (n == 5000) { sc->log("timeout waiting for chip power up"); return -1; }
    rtwn_setbits_2(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_APDM_HPDN, 0);
    rtwn_setbits_2(sc, R92C_APS_FSMCO, R92C_APS_FSMCO_AFSM_HSUS, 0);
    rtwn_setbits_2(sc, R92C_APS_FSMCO, 0, R92C_APS_FSMCO_APFM_ONMAC);
    for (n = 0; n < 5000; n++) {
        if (!(rtwn_read_2(sc, R92C_APS_FSMCO) & R92C_APS_FSMCO_APFM_ONMAC)) break;
        rtw_delay(10);
    }
    if (n == 5000) { sc->log("timeout waiting for MAC power on"); return -1; }
    rtwn_write_1(sc, R92C_AFE_LDO_CTRL, 0x35);               /* RF-এর গোলমাল কমায় */
    rtwn_write_2(sc, R92C_CR, 0);
    rtwn_setbits_2(sc, R92C_CR, 0, R92C_CR_HCI_TXDMA_EN | R92C_CR_TXDMA_EN | R92C_CR_HCI_RXDMA_EN |
                   R92C_CR_RXDMA_EN | R92C_CR_PROTOCOL_EN | R92C_CR_SCHEDULE_EN | R92C_CR_ENSEC | R92C_CR_CALTMR_EN);
    return 0;
}

/* ৮০৫১ আবার শুরু (rtwn_r88e_fw_reset-এর 88F পথ) */
static void rtw88f_fw_reset(struct rtw *sc)
{
    rtwn_setbits_2(sc, R92C_RSV_CTRL, R88F_RSV_CTRL_MIO_EN, 0);
    rtwn_setbits_2(sc, R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_CPUEN, 0);
    rtwn_setbits_2(sc, R92C_RSV_CTRL, 0, R88F_RSV_CTRL_MIO_EN);
    rtwn_setbits_2(sc, R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_CPUEN);
}

/* ---------- DMA (urtwn_auto_llt_init, urtwn_dma_init) ---------- */
static int rtw88f_dma_init(struct rtw *sc)
{
    int n, pub = R88F_TX_PAGE_COUNT;
    uint8_t bnd = R88F_TX_PAGE_COUNT + 1;
    rtwn_setbits_4(sc, R88F_AUTO_LLT, 0, R88F_AUTO_LLT_EN);
    for (n = 0; n < 1000; n++) {
        if (!(rtwn_read_4(sc, R88F_AUTO_LLT) & R88F_AUTO_LLT_EN)) break;
        rtw_delay(20);
    }
    if (n == 1000) return -1;
    sc->nhq = R88F_HQ_NPAGES;
    sc->nnq = sc->ntx >= 2 ? R88F_NQ_NPAGES : 0;
    sc->nlq = sc->ntx >= 3 ? R88F_LQ_NPAGES : 0;
    pub -= sc->nhq + sc->nnq + sc->nlq;
    rtwn_write_1(sc, R92C_RQPN_NPQ, sc->nnq);
    rtwn_write_4(sc, R92C_RQPN, SM(R92C_RQPN_PUBQ, pub) | SM(R92C_RQPN_HPQ, sc->nhq) |
                 SM(R92C_RQPN_LPQ, sc->nlq) | R92C_RQPN_LD);
    rtwn_write_1(sc, R92C_TXPKTBUF_BCNQ_BDNY, bnd);
    rtwn_write_1(sc, R92C_TXPKTBUF_MGQ_BDNY, bnd);
    rtwn_write_1(sc, R92C_TXPKTBUF_WMAC_LBK_BF_HD, bnd);
    rtwn_write_1(sc, R92C_TRXFF_BNDY, bnd);
    rtwn_write_1(sc, R92C_TDECTRL + 1, bnd);
    rtwn_setbits_2(sc, R92C_TRXDMA_CTRL, R92C_TRXDMA_CTRL_QMAP_M, sc->ntx == 1 ? R92C_TRXDMA_CTRL_QMAP_HQ :
                   sc->ntx == 2 ? R92C_TRXDMA_CTRL_QMAP_HQ_NQ : R92C_TRXDMA_CTRL_QMAP_3EP);
    rtwn_write_2(sc, R92C_TRXFF_BNDY + 2, R88F_MAX_RX_DMA_SIZE - 1);
    rtwn_write_1(sc, R92C_PBP, SM(R92C_PBP_PSRX, R92C_PBP_256) | SM(R92C_PBP_PSTX, R92C_PBP_256));
    return 0;
}

/* USB-তে একসাথে কতটা (urtwn_burstlen_init, urtwn_aggr_init)। RX: ৫ KiB জমলে বা সময় হলে ছাড়ে, তাই এক টুকরো
 * কার্নেলের ১৬ KiB buffer-এ ধরে */
static void rtw88f_aggr_init(struct rtw *sc)
{
    rtwn_write_1(sc, R88F_RXDMA_PRO, (rtwn_read_1(sc, R88F_RXDMA_PRO) & ~0x30) | (sc->maxpkt == 512 ? 0x1e : 0x2e));
    rtwn_setbits_1(sc, R88F_HT_SINGLE_AMPDU, 0, R88F_HT_SINGLE_AMPDU_EN);
    rtwn_write_2(sc, R92C_MAX_AGGR_NUM, 0x0c14);
    rtwn_write_1(sc, R88F_AMPDU_MAX_TIME, 0x70);
    rtwn_write_4(sc, R92C_AGGLEN_LMT, 0xffffffff);
    rtwn_write_1(sc, R88F_RX_PKT_LIMIT, 0x18);
    rtwn_write_1(sc, R92C_PIFS, 0);
    rtwn_write_1(sc, R92C_FWHW_TXQ_CTRL, 0x80);
    rtwn_write_4(sc, R92C_FAST_EDCA_CTRL, 0x03086666);
    rtwn_write_1(sc, R92C_USTIME_TSF, 0x28);
    rtwn_write_1(sc, R88F_USTIME_EDCA, 0x28);
    rtwn_setbits_1(sc, R92C_RSV_CTRL, 0, R92C_RSV_CTRL_R_DIS_PRST_0 | R92C_RSV_CTRL_R_DIS_PRST_1);
    rtwn_write_4(sc, R92C_TDECTRL, RW(rtwn_read_4(sc, R92C_TDECTRL), R92C_TDECTRL_BLK_DESC_NUM, 6));
    rtwn_write_1(sc, R88F_DWBCN1_CTRL, 6 << 1);
    rtwn_setbits_1(sc, R92C_TRXDMA_CTRL, 0, R92C_TRXDMA_CTRL_RXDMA_AGG_EN);
    rtwn_write_1(sc, R92C_RXDMA_AGG_PG_TH, 5);
    rtwn_write_1(sc, R92C_RXDMA_AGG_PG_TH + 1, 32);
    rtwn_setbits_1(sc, R88F_RXDMA_PRO, 0, R88F_RXDMA_PRO_DMA_MODE);
    rtwn_setbits_1_shift(sc, R92C_TXDMA_OFFSET_CHK, 0, R92C_TXDMA_OFFSET_DROP_DATA_EN, 1);
}

/* ---------- BB, RF (urtwn_bb_init, rtwn_rf_init) ---------- */
static void rtw88f_init_bb(struct rtw *sc)
{
    unsigned i;
    uint32_t reg;
    uint8_t v;
    rtwn_setbits_2(sc, R92C_SYS_FUNC_EN, 0, R92C_SYS_FUNC_EN_BBRSTB | R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_DIO_RF);
    rtwn_write_1(sc, R92C_RF_CTRL, R92C_RF_CTRL_EN | R92C_RF_CTRL_RSTB | R92C_RF_CTRL_SDMRSTB);
    rtwn_write_1(sc, R92C_SYS_FUNC_EN, R92C_SYS_FUNC_EN_USBA | R92C_SYS_FUNC_EN_USBD |
                 R92C_SYS_FUNC_EN_BB_GLB_RST | R92C_SYS_FUNC_EN_BBRSTB);
    for (i = 0; i < sizeof rtl8188f_bb_regs / sizeof rtl8188f_bb_regs[0]; i++)
        rtwn_bb_write(sc, rtl8188f_bb_regs[i], rtl8188f_bb_vals[i]);
    for (i = 0; i < sizeof rtl8188f_agc_vals / sizeof rtl8188f_agc_vals[0]; i++)
        rtwn_bb_write(sc, R92C_OFDM0_AGCRSSITABLE, rtl8188f_agc_vals[i]);
    rtwn_bb_write(sc, R92C_OFDM0_AGCCORE1(0), 0x69553422);
    rtwn_bb_write(sc, R92C_OFDM0_AGCCORE1(0), 0x69553420);
    v = sc->crystalcap & 0x3f;
    reg = rtwn_bb_read(sc, R92C_AFE_XTAL_CTRL);
    rtwn_bb_write(sc, R92C_AFE_XTAL_CTRL, RW(reg, R92C_AFE_XTAL_CTRL_ADDR, v | v << 6));
}

static void rtw88f_init_rf(struct rtw *sc)
{
    uint32_t type = rtwn_bb_read(sc, R92C_FPGA0_RFIFACESW(0)) & 0x10;
    unsigned j;
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(0), 0, 0x100000);
    rtw_delay(50);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACEOE(0), 0, 0x10);
    rtw_delay(50);
    rtwn_bb_setbits(sc, R92C_HSSI_PARAM2(0), R92C_HSSI_PARAM2_ADDR_LENGTH, 0);
    rtw_delay(50);
    rtwn_bb_setbits(sc, R92C_HSSI_PARAM2(0), R92C_HSSI_PARAM2_DATA_LENGTH, 0);
    rtw_delay(50);
    for (j = 0; j < sizeof rtl8188f_rf_regs; j++) {
        if (rtl8188f_rf_regs[j] == 0xfe) rtw_delay(50000);
        else rtw_rf_write(sc, 0, rtl8188f_rf_regs[j], rtl8188f_rf_vals[j]);
    }
    rtwn_bb_setbits(sc, R92C_FPGA0_RFIFACESW(0), 0x10, type);
    sc->rf_chnlbw = rtw_rf_read(sc, 0, R92C_RF_CHNLBW);
}

/* চ্যানেলের পরে 88F-এর বাড়তি অংশ, ২০ MHz (rtwn_set_chan) */
static void rtw88f_set_bw20(struct rtw *sc, int chan)
{
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, R92C_RFMOD_40MHZ, 0);
    rtwn_bb_setbits(sc, R92C_FPGA1_RFMOD, R92C_RFMOD_40MHZ, 0);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, 0x7700, 0x5700);   /* RX ADC আর TX DAC-এর ঘড়ি */
    rtwn_bb_setbits(sc, R88F_OFDM0_TX_PSDO, 0xf0000000u, 0x10000000u);   /* OpenBSD দুই বিটই বসায়; Linux-এর চলতি ড্রাইভারে 01 */
    rtwn_bb_setbits(sc, R88F_OFDM0_RXAFE, 0x30000000u, 0x10000000u);
    rtwn_bb_setbits(sc, R88F_RX_DFIR, 0x00f80000u, 0x3u << 20);        /* OpenBSD-তে << 15, কিন্তু ঘরটা 20–23 */
    rtw_rf_write(sc, 0, R92C_RF_CHNLBW, (sc->rf_chnlbw & ~0xfffu) | (uint32_t)chan | R88E_RF_CHNLBW_BW20);
    rtw_rf_write(sc, 0, 0x87, 0x65);
    rtw_rf_write(sc, 0, 0x1c, 0);
    rtw_rf_write(sc, 0, 0xdf, 0x0140);
    rtw_rf_write(sc, 0, 0x1b, 0x1c6c);
}

/* ---------- IQ calibration (rtwn_iq_calib*, এক antenna) ---------- */
static int rtw88f_iq_chain(struct rtw *sc, uint16_t tx[2], uint16_t rx[2])
{
    uint32_t st;
    rtwn_bb_write(sc, R92C_TX_IQK_TONE(0), 0x10008c1f);
    rtwn_bb_write(sc, R92C_RX_IQK_TONE(0), 0x10008c1f);
    rtwn_bb_write(sc, R92C_TX_IQK_PI(0), 0x82140102);
    rtwn_bb_write(sc, R92C_RX_IQK_PI(0), 0x28160502);
    rtwn_bb_write(sc, R92C_IQK_AGC_RSP, 0x001028d1);
    rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf9000000);
    rtwn_bb_write(sc, R92C_IQK_AGC_PTS, 0xf8000000);
    rtw_delay(10000);
    st = rtwn_bb_read(sc, R92C_RX_POWER_IQK_AFTER(0));
    if (st & (1u << 28)) return 0;
    tx[0] = MS(rtwn_bb_read(sc, R92C_TX_POWER_IQK_BEFORE(0)), R92C_POWER_IQK_RESULT);
    tx[1] = MS(rtwn_bb_read(sc, R92C_TX_POWER_IQK_AFTER(0)), R92C_POWER_IQK_RESULT);
    if (tx[0] == 0x142 || tx[1] == 0x042) return 0;
    if (st & (1u << 27)) return 1;
    rx[0] = MS(rtwn_bb_read(sc, R92C_RX_POWER_IQK_BEFORE(0)), R92C_POWER_IQK_RESULT);
    rx[1] = MS(st, R92C_POWER_IQK_RESULT);
    if (rx[0] == 0x132 || rx[1] == 0x036) return 1;
    return 3;
}

static void rtw88f_iq_calib(struct rtw *sc)
{
    static const uint16_t adda[16] = { 0x85c, 0xe6c, 0xe70, 0xe74, 0xe78, 0xe7c, 0xe80, 0xe84,
                                       0xe88, 0xe8c, 0xed0, 0xed4, 0xed8, 0xedc, 0xee0, 0xeec };
    static const uint16_t bb[9] = { R92C_OFDM0_TRXPATHENA, R92C_FPGA0_RFIFACESW(0), R92C_FPGA0_RFIFACESW(1),
                                    R92C_FPGA0_RFIFACEOE(0), R92C_FPGA0_RFIFACEOE(1), R92C_OFDM0_TRMUXPAR,
                                    R92C_CONFIG_ANT(0), R92C_CONFIG_ANT(1), R92C_CCK0_AFESETTING };
    uint32_t sadda[16], sbb[9], gpio, pi;
    uint16_t tx[3][2], rx[3][2];
    uint8_t txp, bcn0, bcn1, agc0, agc1;
    int n, i, valid = 0;
    /* অবস্থা রাখা (আগে একবার, শেষে একবার ফেরানো; OpenBSD প্রতি বার ফেরায়, ফল একই) */
    for (i = 0; i < 16; i++) sadda[i] = rtwn_bb_read(sc, adda[i]);
    for (i = 0; i < 9; i++) sbb[i] = rtwn_bb_read(sc, bb[i]);
    txp = rtwn_read_1(sc, R92C_TXPAUSE);
    bcn0 = rtwn_read_1(sc, R92C_BCN_CTRL(0));
    bcn1 = rtwn_read_1(sc, R92C_BCN_CTRL(1));
    gpio = rtwn_read_4(sc, R92C_GPIO_MUXCFG);
    agc0 = (uint8_t)rtwn_bb_read(sc, R92C_OFDM0_AGCCORE1(0));
    agc1 = (uint8_t)rtwn_bb_read(sc, R92C_OFDM0_AGCCORE1(1));
    pi = rtwn_bb_read(sc, R92C_HSSI_PARAM1(0));
    for (n = 0; n < 3 && !valid && !sc->err; n++) {
        rtwn_bb_write(sc, adda[0], 0x0b1b25a0);
        for (i = 1; i < 16; i++) rtwn_bb_write(sc, adda[i], 0x0bdb25a0);
        if (!(pi & R92C_HSSI_PARAM1_PI)) {
            rtwn_bb_write(sc, R92C_HSSI_PARAM1(0), pi | R92C_HSSI_PARAM1_PI);
            rtwn_bb_write(sc, R92C_HSSI_PARAM1(1), pi | R92C_HSSI_PARAM1_PI);
        }
        rtwn_bb_write(sc, R92C_OFDM0_TRXPATHENA, 0x03a05600);
        rtwn_bb_write(sc, R92C_OFDM0_TRMUXPAR, 0x000800e4);
        rtwn_bb_write(sc, R92C_FPGA0_RFIFACESW(1), 0x22204000);
        rtwn_write_1(sc, R92C_TXPAUSE, R92C_TX_QUEUE_AC | R92C_TX_QUEUE_MGT | R92C_TX_QUEUE_HIGH);
        rtwn_write_1(sc, R92C_BCN_CTRL(0), bcn0 & ~R92C_BCN_CTRL_EN_BCN);
        rtwn_write_1(sc, R92C_BCN_CTRL(1), bcn1 & ~R92C_BCN_CTRL_EN_BCN);
        rtwn_write_1(sc, R92C_GPIO_MUXCFG, gpio & ~R92C_GPIO_MUXCFG_ENBT);
        rtwn_bb_write(sc, R92C_CONFIG_ANT(0), 0x00080000);
        rtwn_bb_write(sc, R92C_FPGA0_IQK, 0x80800000);
        rtwn_bb_write(sc, R92C_TX_IQK, 0x01007c00);
        rtwn_bb_write(sc, R92C_RX_IQK, 0x01004800);
        for (i = 0; i < 2; i++) {
            int r = rtw88f_iq_chain(sc, tx[n], rx[n]);
            if (r == 0) tx[n][0] = tx[n][1] = 0xff;
            if (r != 3) rx[n][0] = rx[n][1] = 0xff;
        }
        rtwn_bb_write(sc, R92C_FPGA0_IQK, 0);
        rtwn_bb_write(sc, R92C_LSSI_PARAM(0), 0x00032ed3);
        if (n) valid = r88e_iq_calib_compare_results(sc, tx[n - 1], rx[n - 1], tx[n], rx[n]);
    }
    if (!(pi & R92C_HSSI_PARAM1_PI)) {
        rtwn_bb_write(sc, R92C_HSSI_PARAM1(0), pi);
        rtwn_bb_write(sc, R92C_HSSI_PARAM1(1), pi);
    }
    for (i = 0; i < 16; i++) rtwn_bb_write(sc, adda[i], sadda[i]);
    rtwn_write_1(sc, R92C_TXPAUSE, txp);
    rtwn_write_1(sc, R92C_BCN_CTRL(0), bcn0);
    rtwn_write_1(sc, R92C_BCN_CTRL(1), bcn1);
    rtwn_write_4(sc, R92C_GPIO_MUXCFG, gpio);
    for (i = 0; i < 9; i++) rtwn_bb_write(sc, bb[i], sbb[i]);
    rtwn_bb_setbits(sc, R92C_OFDM0_AGCCORE1(0), 0xff, 0x50);
    rtwn_bb_setbits(sc, R92C_OFDM0_AGCCORE1(0), 0xff, agc0);
    rtwn_bb_setbits(sc, R92C_OFDM0_AGCCORE1(1), 0xff, 0x50);
    rtwn_bb_setbits(sc, R92C_OFDM0_AGCCORE1(1), 0xff, agc1);
    rtwn_bb_write(sc, R92C_TX_IQK_TONE(0), 0x01008c00);
    rtwn_bb_write(sc, R92C_RX_IQK_TONE(0), 0x01008c00);
    if (valid) r88e_iq_calib_write_results(sc, tx[n - 1], rx[n - 1]);
    sc->log("IQ calibration %s", valid ? "ok" : "gave no stable result (using defaults)");
}

/* ---------- পুরো init (rtwn_init-এর ক্রম; RX filter আর যুক্ত হওয়া 88E-র মতোই) ---------- */
static int rtw88f_init(struct rtw *sc)
{
    unsigned i;
    sc->err = 0;
    sc->ready = 0;
    sc->fwcur = 0;
    if (rtw88f_power_on(sc) < 0) return -1;
    RTW_STEP("dma");
    if (rtw88f_dma_init(sc) < 0) { sc->log("LLT/DMA set-up failed"); return -1; }
    rtwn_write_1(sc, R92C_RX_DRVINFO_SZ, R92C_RX_DRVINFO_SZ_DEF);
    for (i = 0; i < 2; i++) rtwn_setbits_1(sc, R92C_MSR, (uint8_t)(R92C_MSR_MASK << i * 2), (uint8_t)(R92C_MSR_NOLINK << i * 2));
    rtwn_write_4(sc, R92C_MACID(0), (uint32_t)sc->mac[0] | sc->mac[1] << 8 | sc->mac[2] << 16 | (uint32_t)sc->mac[3] << 24);
    rtwn_write_2(sc, R92C_MACID(0) + 4, sc->mac[4] | sc->mac[5] << 8);
    rtw_init_rxfilter(sc);
    rtwn_write_4(sc, R92C_RRSR, RW(rtwn_read_4(sc, R92C_RRSR), R92C_RRSR_RATE_BITMAP, 0xffff1));
    rtwn_write_2(sc, R92C_RL, SM(R92C_RL_SRL, 0x30) | SM(R92C_RL_LRL, 0x30));
    rtwn_write_2(sc, R92C_SPEC_SIFS, 0x100a);
    rtwn_write_2(sc, R92C_MAC_SPEC_SIFS, 0x100a);
    rtwn_write_2(sc, R92C_SIFS_CCK, 0x100a);
    rtwn_write_2(sc, R92C_SIFS_OFDM, 0x100a);
    rtwn_write_2(sc, R88F_RESP_SIFS_CCK, 0x0808);
    rtwn_write_2(sc, R88F_RESP_SIFS_OFDM, 0x0a0a);
    rtwn_write_4(sc, R92C_DARFRC + 0, 0x00000000);
    rtwn_write_4(sc, R92C_DARFRC + 4, 0x10080404);
    rtwn_write_4(sc, R92C_RARFRC + 0, 0x04030201);
    rtwn_write_4(sc, R92C_RARFRC + 4, 0x08070605);
    rtwn_setbits_1(sc, R92C_FWHW_TXQ_CTRL, 0, R92C_FWHW_TXQ_CTRL_AMPDU_RTY_NEW);
    rtwn_write_1(sc, R92C_ACKTO, 0x40);
    rtw88f_aggr_init(sc);
    rtwn_write_1(sc, R92C_BCN_CTRL(0), R92C_BCN_CTRL_DIS_TSF_UDT0);
    rtwn_write_1(sc, R92C_BCN_CTRL(1), R92C_BCN_CTRL_DIS_TSF_UDT0);
    rtwn_write_2(sc, R92C_TBTT_PROHIBIT, 0x6404);
    rtwn_write_1(sc, R92C_BCNDMATIM, 0x02);
    rtwn_write_2(sc, R92C_BCNTCFG, 0x660f);
    RTW_STEP("firmware");
    if (rtw_load_fw(sc) < 0) return -1;
    rtwn_write_1(sc, R92C_HMETFR, 0x0f);                     /* firmware-এর বার্তার বাক্স খালি ধরা */
    sc->log("firmware %d.%d running", sc->fwver, sc->fwsub);
    for (i = 0; i < sizeof rtl8188f_mac / sizeof rtl8188f_mac[0]; i++) rtwn_write_1(sc, rtl8188f_mac[i].reg, rtl8188f_mac[i].val);
    RTW_STEP("baseband");
    rtw88f_init_bb(sc);
    RTW_STEP("radio");
    rtw88f_init_rf(sc);
    rtwn_setbits_2(sc, R92C_CR, 0, R92C_CR_MACTXEN | R92C_CR_MACRXEN);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, 0, R92C_RFMOD_CCK_EN);
    rtwn_bb_setbits(sc, R92C_FPGA0_RFMOD, 0, R92C_RFMOD_OFDM_EN);
    rtwn_write_1(sc, R92C_HWSEQ_CTRL, 0xff);
    rtw88f_iq_calib(sc);
    rtw_lc_calib(sc);
    rtwn_setbits_1(sc, R92C_GPIO_MUXCFG, R92C_GPIO_MUXCFG_ENBT, 0);
    rtw_set_chan(sc, 1);
    RTW_STEP("finish");
    sc->ready = 1;
    return 0;
}

/* CCK-র সংকেত (rtwn_r88f_get_rssi); OFDM/HT-র সূত্র 88E-র মতোই */
static int rtw88f_rssi_cck(uint8_t agc)
{
    static const int8_t base[8] = { 0, -6, 0, -20, 0, -32, 0, -46 };
    int lna = agc >> 5, vga = agc & 0x1f;
    if (lna == 7 && vga > 27) return -100;
    if (!base[lna]) return -100;                             /* অজানা মান: OpenBSD 0 দেয়; তাতে তালিকায় ভুলভাবে উপরে উঠত */
    return base[lna] - 2 * vga;
}

/* TX descriptor, দ্বিতীয় প্রজন্ম, ৪০ বাইট (urtwn_tx_fill_desc_gen2; ঘরগুলোর নাম FreeBSD r12a_tx_desc.h-এ)।
 * ফেরত = off (৪০, বা ৪৮ যখন ৮ বাইট ফাঁক লাগে) */
static int rtw88f_txdesc(uint8_t *b, int len, int mcast, int mgmt, int ridx, int macid, int seq, int pad)
{
    int off = pad ? 48 : 40;
    uint32_t w[10];
    int i;
    memset(w, 0, sizeof w);
    memset(b, 0, (size_t)off);
    w[0] = (uint32_t)len | (uint32_t)off << 16 | (uint32_t)(R92C_FLAGS0_FSG | R92C_FLAGS0_LSG | R92C_FLAGS0_OWN |
           (mcast ? R92C_FLAGS0_BMCAST : 0)) << 24;
    w[1] = (uint32_t)(macid == 63 ? 0 : macid) | SM(R92C_TXDW1_QSEL, mgmt ? R92C_TXDW1_QSEL_MGNT : R92C_TXDW1_QSEL_BE) |
           (ridx <= RTWN_RIDX_CCK11 ? 8u : ridx >= RTWN_RIDX_HT_MCS(0) ? 3u : 6u) << 16 |   /* RAID: 11B, 11BGN এক ধারা, 11BG */
           (pad ? 1u << 24 : 0);
    if (!mgmt) w[2] = 1u << 16;                               /* AGGBK */
    w[3] = 1u << 8;                                           /* হার আমরা ঠিক করি */
    w[4] = (uint32_t)ridx | 0x1fu << 8 | 1u << 17 | (mgmt ? 8u : 12u) << 18 | 8u << 24;   /* হার, নামার সীমা, কত বার, RTS-এর হার */
    if (seq < 0) w[8] = 1u << 15;                             /* sequence নম্বর হার্ডওয়্যার দেয় */
    else w[9] = (uint32_t)(seq & 0xfff) << 12;
    for (i = 0; i < 40; i++) b[i] = (uint8_t)(w[i / 4] >> i % 4 * 8);
    return off;
}
#endif

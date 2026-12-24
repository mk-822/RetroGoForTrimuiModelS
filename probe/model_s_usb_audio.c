#include "model_s_usb_audio.h"
#include "model_s_gpio.h"
#include "tusb.h"
#include "f1c100s-irq.h"
#include "portable/sunxi/musb_def.h"

extern bool dcd_init(uint8_t rhport, const tusb_rhport_init_t *rh_init);
extern void dcd_int_enable(uint8_t rhport);

#include <stdio.h>
#include <string.h>

// TRIMUI MODEL S USB OTG GPIOs from build/trimui.dts (usbc0@0).
enum {
    USB_DRV_VBUS = PIN(GPIO_E, 5),
    USB_DET_VBUS = PIN(GPIO_E, 7),
    USB_ID_PIN   = PIN(GPIO_E, 9),
    CFG_BUF_MAX  = 1024,
    HOST_TX_EP   = 1
};

enum UsbHostState {
    UH_OFF = 0,
    UH_WAIT_CONNECT,
    UH_DEBOUNCE,
    UH_ACTIVE,
    UH_COOLDOWN
};

struct UsbFeatureUnit {
    uint8_t id;
    uint8_t mute_mask; // bit 0=ch0, bit 1=ch1, bit 2=ch2
    uint8_t vol_mask;  // bit 0=ch0, bit 1=ch1, bit 2=ch2
};

struct UsbAudioConfig {
    uint16_t vid, pid;
    uint8_t  cfg_value;
    uint8_t  ac_if;
    uint8_t  as_if;
    uint8_t  alt_setting;
    uint8_t  ep_addr;
    uint8_t  ep_interval;
    uint16_t ep_max_pkt;
    uint8_t  channels;
    uint8_t  subframe_bytes; // 2 (16-bit), 3 (24-bit packed), 4 (24/32-bit)
    uint8_t  uac_version;    // 1 or 2
    uint8_t  fu_count;
    struct UsbFeatureUnit fus[8];
    uint8_t  clk_count;
    uint8_t  clk_ids[4];
    uint32_t sample_rate;
};

static enum UsbHostState host_state = UH_OFF;
static uint32_t state_timer;
static struct UsbAudioConfig audio_cfg;
static usb_audio_fill_cb fill_callback;
static volatile bool streaming_enabled;
static volatile bool irq_disconnected;
static volatile uint8_t irq_disc_intusb;
static volatile uint32_t sof_count;
static volatile uint32_t tx_sent_count;
static volatile uint32_t nz_pkt_count;
static volatile uint16_t last_txcsr;
static uint8_t clk_ok_count;
static uint8_t fu_ok_count;
static uint16_t last_cfg_len;
static uint8_t last_cfg_raw[CFG_BUF_MAX];
static uint32_t lost_since_ms;
static uint32_t rate_accum;
static uint8_t ep0_mps = 64;
static uint16_t last_ep0_csr;
static uint8_t last_ep0_intusb;
static const char *last_ep0_stage = "ok";
static char ok_diag[112] = "none";
static char last_diag[176] = "usb=idle";

static uint32_t millis_now(void)
{
    return tusb_time_millis_api();
}

static void delay_ms(uint32_t ms)
{
    tusb_time_delay_ms_api(ms);
}

static void phy_write(int addr, int data, int len)
{
    // F1C100S / F1C200S USB PHY control register is at offset 0x404 (PHYCTL).
    volatile uint32_t *phyctl = (volatile uint32_t *)USBC_REG_PHYCTL(USBC0_BASE);
    for (int j = 0; j < len; ++j) {
        uint32_t v = *phyctl;
        v &= ~(0xffu << 8);
        v |= (uint32_t)(addr + j) << 8;
        v &= ~1u;
        if (data & 1) {
            v |= 1u << 7;
        } else {
            v &= ~(1u << 7);
        }
        *phyctl = v;
        *phyctl = v | 1u;
        *phyctl = v & ~1u;
        data >>= 1;
    }
}

static void musb_select_ep(uint8_t ep)
{
    USBC_Writeb(ep, USBC_REG_EPIND(USBC0_BASE));
}

static void musb_vbus_power(bool on)
{
    gpio_write(USB_DRV_VBUS, on);
    gpio_function(USB_DRV_VBUS, PIN_OUTPUT);
}

static void musb_host_hw_init(void)
{
    f1c100s_intc_disable_irq(F1C100S_IRQ_USBOTG);

    // Enable 5V VBUS boost on PE5 for external USB-C DAC / BT transmitter.
    gpio_function(USB_DET_VBUS, PIN_INPUT);
    gpio_function(USB_ID_PIN, PIN_INPUT);
    gpio_pull(USB_ID_PIN, PULL_UP);
    musb_vbus_power(true);

    // Map SRAM D to USB OTG FIFO (8 KiB mode).
    uint32_t sram = USBC_Readl(SUNXI_SRAMC_BASE + 0x04);
    sram = (sram & ~3u) | 1u;
    USBC_Writel(sram, SUNXI_SRAMC_BASE + 0x04);

    // Reset USB PHY and bus clock.
    USBC_REG_clear_bit_l(USBPHY_CLK_RST_BIT, USBPHY_CLK_REG);
    USBC_REG_clear_bit_l(BUS_RST_USB_BIT, BUS_CLK_RST_REG);
    delay_ms(2);
    USBC_REG_set_bit_l(USBPHY_CLK_GAT_BIT, USBPHY_CLK_REG);
    USBC_REG_set_bit_l(USBPHY_CLK_RST_BIT, USBPHY_CLK_REG);
    USBC_REG_set_bit_l(BUS_CLK_USB_BIT, BUS_CLK_GATE0_REG);
    USBC_REG_set_bit_l(BUS_RST_USB_BIT, BUS_CLK_RST_REG);
    delay_ms(2);

    // PHY tuning (matching sunxi/f1c100s reference).
    phy_write(0x0c, 0x01, 1);
    phy_write(0x20, 0x14, 5);
    phy_write(0x2a, 0x03, 2);

    // Force host role (ID=0, VBUS=valid) and enable internal pull-ups/sensing.
    uint32_t iscr = USBC_Readl(USBC_REG_ISCR(USBC0_BASE));
    iscr &= ~((3u << USBC_BP_ISCR_FORCE_ID) |
              (3u << USBC_BP_ISCR_FORCE_VBUS_VALID) |
              (7u << 4));
    iscr |= (1u << USBC_BP_ISCR_DPDM_PULLUP_EN) |
            (1u << USBC_BP_ISCR_ID_PULLUP_EN) |
            (2u << USBC_BP_ISCR_FORCE_ID) |
            (3u << USBC_BP_ISCR_FORCE_VBUS_VALID);
    USBC_Writel(iscr, USBC_REG_ISCR(USBC0_BASE));

    USBC_Writeb(0, USBC_REG_INTUSBE(USBC0_BASE));
    USBC_Writew(0, USBC_REG_INTTxE(USBC0_BASE));
    USBC_Writew(0, USBC_REG_INTRxE(USBC0_BASE));
    USBC_Writeb(0xff, USBC_REG_INTUSB(USBC0_BASE));
    USBC_Writew(0xffff, USBC_REG_INTTx(USBC0_BASE));
    USBC_Writew(0xffff, USBC_REG_INTRx(USBC0_BASE));

    // PIO mode, Full-Speed host (ISO_UPDATE | SOFT_CONN, HS_EN=0).
    USBC_Writeb(0, USBC_REG_VEND0(USBC0_BASE));
    musb_select_ep(0);
    USBC_Writeb(0xC0, USBC_REG_PCTL(USBC0_BASE));
    USBC_Writeb(0x01, USBC_REG_DEVCTL(USBC0_BASE)); // Start host session
}

static void musb_bus_reset(void)
{
    USBC_Writeb(0xC8, USBC_REG_PCTL(USBC0_BASE)); // Reset (Full-Speed: HS_EN=0)
    delay_ms(30);
    phy_write(0x3c, 2, 2);
    USBC_Writeb(0xC0, USBC_REG_PCTL(USBC0_BASE));
    phy_write(0x3c, 0, 2);
    delay_ms(30);

    musb_select_ep(0);
    USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
    USBC_Writeb(0, USBC_REG_FADDR(USBC0_BASE));
    USBC_Writeb(0, USBC_REG_TXHADDRx(USBC0_BASE, 0));
    USBC_Writeb(0, USBC_REG_TXHPORTx(USBC0_BASE, 0));
    USBC_Writeb(0x80, USBC_REG_EP0TYPE(USBC0_BASE)); // Full-Speed
    USBC_Writeb(16, USBC_REG_NAKLIMIT0(USBC0_BASE));
    USBC_Writeb(0xff, USBC_REG_INTUSB(USBC0_BASE));
    USBC_Writew(0xffff, USBC_REG_INTTx(USBC0_BASE));
}

static bool ep0_wait_csr(uint16_t mask, uint16_t expect, uint32_t timeout_ms, const char *stage)
{
    uint32_t start = millis_now();
    musb_select_ep(0);
    while (millis_now() - start < timeout_ms) {
        uint16_t csr = USBC_Readw(USBC_REG_CSR0(USBC0_BASE));
        if (csr & (USB_CSRL0_STALLED | USB_CSRL0_ERROR | USB_CSRL0_NAKTO)) {
            last_ep0_csr = csr;
            last_ep0_intusb = USBC_Readb(USBC_REG_INTUSB(USBC0_BASE));
            last_ep0_stage = stage;
            if (csr & (USB_CSRL0_TXRDY | USB_CSRL0_RXRDY)) {
                USBC_Writew(0x0100u, USBC_REG_CSR0(USBC0_BASE)); // FlushFIFO only if non-empty
            }
            USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
            delay_ms(3);
            return false;
        }
        if ((csr & mask) == expect) {
            return true;
        }
        uint8_t intusb = USBC_Readb(USBC_REG_INTUSB(USBC0_BASE));
        if (intusb & USBC_INTUSB_DISCONNECT) {
            last_ep0_csr = csr;
            last_ep0_intusb = intusb;
            last_ep0_stage = "disc";
            USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
            return false;
        }
    }
    last_ep0_csr = USBC_Readw(USBC_REG_CSR0(USBC0_BASE));
    last_ep0_intusb = USBC_Readb(USBC_REG_INTUSB(USBC0_BASE));
    last_ep0_stage = "tmo";
    USBC_Writew(0x0100u, USBC_REG_CSR0(USBC0_BASE));
    USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
    return false;
}

static int ep0_control_xfer(uint8_t dev_addr, uint8_t bmRequestType, uint8_t bRequest,
                            uint16_t wValue, uint16_t wIndex, void *data, uint16_t wLength)
{
    uint8_t setup[8];
    setup[0] = bmRequestType;
    setup[1] = bRequest;
    setup[2] = (uint8_t)(wValue & 0xffu);
    setup[3] = (uint8_t)(wValue >> 8);
    setup[4] = (uint8_t)(wIndex & 0xffu);
    setup[5] = (uint8_t)(wIndex >> 8);
    setup[6] = (uint8_t)(wLength & 0xffu);
    setup[7] = (uint8_t)(wLength >> 8);

    musb_select_ep(0);
    USBC_Writeb(dev_addr, USBC_REG_FADDR(USBC0_BASE));
    USBC_Writeb(0x80, USBC_REG_EP0TYPE(USBC0_BASE));
    USBC_Writeb(16, USBC_REG_NAKLIMIT0(USBC0_BASE));
    USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));

    for (unsigned i = 0; i < 8; ++i) {
        USBC_Writeb(setup[i], USBC_REG_EPFIFO0(USBC0_BASE));
    }
    USBC_Writew(USB_CSRL0_SETUP | USB_CSRL0_TXRDY, USBC_REG_CSR0(USBC0_BASE));
    if (!ep0_wait_csr(USB_CSRL0_TXRDY, 0, 250, "setup")) {
        return -1;
    }

    uint8_t *buf = (uint8_t *)data;
    uint16_t done = 0;
    if (bmRequestType & 0x80u) {
        // Device-to-Host DATA IN
        while (done < wLength) {
            USBC_Writew(USB_CSRL0_REQPKT, USBC_REG_CSR0(USBC0_BASE));
            if (!ep0_wait_csr(USB_CSRL0_RXRDY, USB_CSRL0_RXRDY, 250, "din")) {
                return -1;
            }
            uint16_t cnt = USBC_Readw(USBC_REG_COUNT0(USBC0_BASE)) & 0x7fu;
            for (uint16_t i = 0; i < cnt; ++i) {
                uint8_t b = USBC_Readb(USBC_REG_EPFIFO0(USBC0_BASE));
                if (done < wLength) {
                    buf[done++] = b;
                }
            }
            USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
            if (cnt < ep0_mps) {
                break;
            }
        }
        // STATUS OUT
        USBC_Writew(USB_CSRL0_STATUS | USB_CSRL0_TXRDY, USBC_REG_CSR0(USBC0_BASE));
        if (!ep0_wait_csr(USB_CSRL0_TXRDY, 0, 250, "sout")) {
            return -1;
        }
        return (int)done;
    } else {
        // Host-to-Device DATA OUT
        while (done < wLength) {
            uint16_t chunk = wLength - done;
            if (chunk > ep0_mps) {
                chunk = ep0_mps;
            }
            for (uint16_t i = 0; i < chunk; ++i) {
                USBC_Writeb(buf[done++], USBC_REG_EPFIFO0(USBC0_BASE));
            }
            USBC_Writew(USB_CSRL0_TXRDY, USBC_REG_CSR0(USBC0_BASE));
            if (!ep0_wait_csr(USB_CSRL0_TXRDY, 0, 250, "dout")) {
                return -1;
            }
        }
        // STATUS IN
        USBC_Writew(USB_CSRL0_STATUS | USB_CSRL0_REQPKT, USBC_REG_CSR0(USBC0_BASE));
        if (!ep0_wait_csr(USB_CSRL0_RXRDY, USB_CSRL0_RXRDY, 250, "sin")) {
            return -1;
        }
        USBC_Writew(0, USBC_REG_CSR0(USBC0_BASE));
        return (int)done;
    }
}

static uint32_t read_u24_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16);
}

static uint32_t pick_uac1_rate(const uint8_t *fmt_desc, uint8_t len)
{
    if (len < 11) {
        return 0;
    }
    uint8_t nfreq = fmt_desc[7];
    if (nfreq == 0) {
        if (len < 14) {
            return 0;
        }
        uint32_t lo = read_u24_le(fmt_desc + 8);
        uint32_t hi = read_u24_le(fmt_desc + 11);
        if (lo <= 48000u && hi >= 48000u) return 48000u;
        if (lo <= 44100u && hi >= 44100u) return 44100u;
        return 0;
    }
    uint32_t best = 0;
    for (uint8_t i = 0; i < nfreq && (unsigned)(8 + i * 3 + 3) <= len; ++i) {
        uint32_t r = read_u24_le(fmt_desc + 8 + i * 3);
        if (r == 48000u) return 48000u;
        if (r == 44100u) best = 44100u;
    }
    return best;
}

static int score_candidate(uint8_t uac_ver, uint8_t ch, uint8_t sub_bytes, uint32_t rate, uint16_t max_pkt)
{
    if (ch != 1 && ch != 2) return -1;
    if (sub_bytes < 2 || sub_bytes > 4) return -1;
    if (rate != 48000u && rate != 44100u) return -1;
    uint16_t need = (uint16_t)(((rate == 48000u ? 48u : 45u) * ch * sub_bytes));
    if (max_pkt < need || max_pkt > 512u) return -1;

    int score = 0;
    if (uac_ver == 1) score += 200; // Prefer UAC 1.0 over UAC 2.0 on Full-Speed
    if (ch == 2) score += 100;
    if (rate == 48000u) score += 50;
    if (sub_bytes == 2) score += 40;
    else if (sub_bytes == 3) score += 20;
    else score += 10;
    return score;
}

static bool parse_uac_config(const uint8_t *cfg, uint16_t total_len, struct UsbAudioConfig *out)
{
    if (total_len < 9 || cfg[1] != 2) {
        return false;
    }
    uint8_t cfg_val = cfg[5];
    uint8_t cur_class = 0, cur_sub = 0, cur_proto = 0, cur_if = 0, cur_alt = 0;
    uint8_t ac_if = 0, ac_proto = 0;
    struct UsbFeatureUnit fu_uac1[8], fu_uac2[8];
    uint8_t fu_uac1_n = 0, fu_uac2_n = 0;
    uint8_t clk_uac2[4], clk_uac2_n = 0;

    // Pending AS interface state
    bool as_valid = false;
    uint8_t as_uac = 1;
    uint8_t as_ch = 0;
    uint8_t as_sub = 0;
    uint32_t as_rate = 0;
    int best_score = -1;

    // First pass: capture ALL Audio Control entities (Feature Units with exact channel masks & Clock Sources).
    for (uint16_t off = 0; off + 2 <= total_len; ) {
        uint8_t len = cfg[off];
        uint8_t type = cfg[off + 1];
        if (len < 2 || off + len > total_len) break;

        if (type == 4 && len >= 9) { // Interface
            cur_if = cfg[off + 2];
            cur_alt = cfg[off + 3];
            cur_class = cfg[off + 5];
            cur_sub = cfg[off + 6];
            cur_proto = cfg[off + 7];
            if (cur_class == 1 && cur_sub == 1) {
                ac_if = cur_if;
                ac_proto = cur_proto;
            }
        } else if (type == 0x24 && cur_class == 1 && cur_sub == 1 && len >= 4) {
            uint8_t subtype = cfg[off + 2];
            uint8_t id = cfg[off + 3];
            if (ac_proto == 0x20) {
                if (subtype == 0x0A && clk_uac2_n < 4) {
                    clk_uac2[clk_uac2_n++] = id;
                } else if (subtype == 0x06 && fu_uac2_n < 8 && len >= 10) {
                    struct UsbFeatureUnit fu = { .id = id, .mute_mask = 0, .vol_mask = 0 };
                    unsigned nch = (unsigned)(len - 6) / 4u;
                    if (nch > 3u) nch = 3u;
                    for (unsigned ch = 0; ch < nch; ++ch) {
                        uint8_t ctl = cfg[off + 5 + ch * 4u];
                        if ((ctl & 0x03u) == 0x03u) fu.mute_mask |= (uint8_t)(1u << ch);
                        if ((ctl & 0x0cu) == 0x0cu) fu.vol_mask |= (uint8_t)(1u << ch);
                    }
                    fu_uac2[fu_uac2_n++] = fu;
                }
            } else {
                if (subtype == 0x06 && fu_uac1_n < 8 && len >= 7) {
                    struct UsbFeatureUnit fu = { .id = id, .mute_mask = 0, .vol_mask = 0 };
                    uint8_t csize = cfg[off + 5];
                    if (csize >= 1 && csize <= 4) {
                        unsigned nch = (unsigned)(len - 7) / csize;
                        if (nch > 3u) nch = 3u;
                        for (unsigned ch = 0; ch < nch; ++ch) {
                            uint8_t ctl = cfg[off + 6 + ch * csize];
                            if (ctl & 0x01u) fu.mute_mask |= (uint8_t)(1u << ch);
                            if (ctl & 0x02u) fu.vol_mask |= (uint8_t)(1u << ch);
                        }
                    }
                    fu_uac1[fu_uac1_n++] = fu;
                }
            }
        }
        off += len;
    }

    // Second pass: find best Audio Streaming OUT Isochronous Alt Setting.
    cur_class = cur_sub = cur_proto = cur_if = cur_alt = 0;
    for (uint16_t off = 0; off + 2 <= total_len; ) {
        uint8_t len = cfg[off];
        uint8_t type = cfg[off + 1];
        if (len < 2 || off + len > total_len) break;

        if (type == 4 && len >= 9) {
            cur_if = cfg[off + 2];
            cur_alt = cfg[off + 3];
            cur_class = cfg[off + 5];
            cur_sub = cfg[off + 6];
            cur_proto = cfg[off + 7];
            as_valid = (cur_class == 1 && cur_sub == 2 && cur_alt > 0);
            as_uac = (cur_proto == 0x20) ? 2 : 1;
            as_ch = 0;
            as_sub = 0;
            as_rate = 0;
        } else if (as_valid && type == 0x24 && len >= 4) {
            uint8_t subtype = cfg[off + 2];
            if (as_uac == 1) {
                if (subtype == 0x02 && len >= 8 && cfg[off + 3] == 0x01) { // FORMAT_TYPE_I
                    as_ch = cfg[off + 4];
                    as_sub = cfg[off + 5];
                    as_rate = pick_uac1_rate(cfg + off, len);
                }
            } else {
                // UAC 2.0 AS_GENERAL (0x01): bNrChannels at offset 10
                if (subtype == 0x01 && len >= 16) {
                    as_ch = cfg[off + 10];
                } else if (subtype == 0x02 && len >= 6 && cfg[off + 3] == 0x01) { // FORMAT_TYPE_I
                    as_sub = cfg[off + 4];
                    as_rate = 48000u; // Configured via Clock Source
                }
            }
        } else if (as_valid && type == 5 && len >= 7) { // Endpoint
            uint8_t ep_addr = cfg[off + 2];
            uint8_t attr = cfg[off + 3];
            uint16_t max_pkt = (uint16_t)(cfg[off + 4] | (cfg[off + 5] << 8));
            uint8_t interval = cfg[off + 6];
            // Isochronous OUT endpoint
            if ((ep_addr & 0x80u) == 0 && (attr & 0x03u) == 1u) {
                int sc = score_candidate(as_uac, as_ch, as_sub, as_rate, max_pkt & 0x7ffu);
                if (sc > best_score) {
                    best_score = sc;
                    out->cfg_value = cfg_val;
                    out->ac_if = ac_if;
                    out->as_if = cur_if;
                    out->alt_setting = cur_alt;
                    out->ep_addr = ep_addr;
                    out->ep_interval = interval ? interval : 1;
                    out->ep_max_pkt = (uint16_t)(max_pkt & 0x7ffu);
                    out->channels = as_ch;
                    out->subframe_bytes = as_sub;
                    out->uac_version = as_uac;
                    if (as_uac == 2) {
                        out->fu_count = fu_uac2_n;
                        memcpy(out->fus, fu_uac2, fu_uac2_n * sizeof(fu_uac2[0]));
                        out->clk_count = clk_uac2_n;
                        memcpy(out->clk_ids, clk_uac2, clk_uac2_n);
                    } else {
                        out->fu_count = fu_uac1_n;
                        memcpy(out->fus, fu_uac1, fu_uac1_n * sizeof(fu_uac1[0]));
                        out->clk_count = 0;
                    }
                    out->sample_rate = as_rate;
                }
            }
        }
        off += len;
    }

    return best_score >= 0;
}

static void configure_uac2_clocks(const struct UsbAudioConfig *c)
{
    if (c->uac_version != 2) return;
    uint8_t freq[4] = {
        (uint8_t)(c->sample_rate & 0xffu),
        (uint8_t)((c->sample_rate >> 8) & 0xffu),
        (uint8_t)((c->sample_rate >> 16) & 0xffu),
        (uint8_t)((c->sample_rate >> 24) & 0xffu)
    };
    for (uint8_t i = 0; i < c->clk_count; ++i) {
        uint16_t wIndex = (uint16_t)(((uint16_t)c->clk_ids[i] << 8) | c->ac_if);
        if (ep0_control_xfer(1, 0x21, 0x01, 0x0100u, wIndex, freq, 4) >= 0) {
            ++clk_ok_count;
        }
    }
}

static void configure_uac_controls(const struct UsbAudioConfig *c)
{
    // Unmute and set volume to hardware max (0 dB) ONLY on channels declared writable
    // in each Feature Unit's bmaControls, avoiding unnecessary STALLs on EP0.
    for (uint8_t i = 0; i < c->fu_count; ++i) {
        const struct UsbFeatureUnit *fu = &c->fus[i];
        uint16_t wIndex = (uint16_t)(((uint16_t)fu->id << 8) | c->ac_if);
        uint8_t mute = 0;
        for (uint16_t ch = 0; ch <= 2; ++ch) {
            if (!(fu->mute_mask & (1u << ch))) continue;
            if (ep0_control_xfer(1, 0x21, 0x01, (uint16_t)(0x0100u | ch), wIndex, &mute, 1) >= 0) {
                ++fu_ok_count;
            }
        }
        if (c->uac_version == 1) {
            uint8_t vmax[2] = {0, 0};
            for (uint16_t ch = 0; ch <= 2; ++ch) {
                if (!(fu->vol_mask & (1u << ch))) continue;
                if (ep0_control_xfer(1, 0xA1, 0x83, (uint16_t)(0x0200u | ch), wIndex, vmax, 2) == 2) {
                    if (ep0_control_xfer(1, 0x21, 0x01, (uint16_t)(0x0200u | ch), wIndex, vmax, 2) >= 0) {
                        ++fu_ok_count;
                    }
                }
            }
        } else {
            uint8_t range[8];
            for (uint16_t ch = 0; ch <= 2; ++ch) {
                if (!(fu->vol_mask & (1u << ch))) continue;
                int rlen = ep0_control_xfer(1, 0xA1, 0x02, (uint16_t)(0x0200u | ch), wIndex, range, 8);
                uint8_t vol_val[2] = {0, 0};
                if (rlen >= 6) {
                    vol_val[0] = range[4];
                    vol_val[1] = range[5];
                }
                if (ep0_control_xfer(1, 0x21, 0x01, (uint16_t)(0x0200u | ch), wIndex, vol_val, 2) >= 0) {
                    ++fu_ok_count;
                }
            }
        }
    }
}

static void usb_audio_queue_packet(void)
{
    musb_select_ep(HOST_TX_EP);
    uint16_t txcsr = USBC_Readw(USBC_REG_TXCSR(USBC0_BASE));
    last_txcsr = txcsr;
    if (txcsr & 1u) {
        return;
    }

    // Calculate exact frames for this 1 ms USB frame (48 for 48 kHz; 44/45 for 44.1 kHz).
    rate_accum += audio_cfg.sample_rate;
    unsigned frames = rate_accum / 1000u;
    rate_accum %= 1000u;
    if (frames > 64u) {
        frames = 64u;
    }

    static int16_t pkt_pcm[64 * 2];
    unsigned got = 0;
    if (streaming_enabled && fill_callback) {
        got = fill_callback(pkt_pcm, frames);
    }
    if (got < frames) {
        memset(pkt_pcm + got * 2u, 0, (frames - got) * 2u * sizeof(int16_t));
    }
    if (got > 0 && (pkt_pcm[0] | pkt_pcm[1] | pkt_pcm[got] | pkt_pcm[got + 1u])) {
        ++nz_pkt_count;
    }

    uintptr_t fifo = USBC_REG_EPFIFOx(USBC0_BASE, HOST_TX_EP);
    if (audio_cfg.channels == 2 && audio_cfg.subframe_bytes == 2) {
        for (unsigned i = 0; i < frames; ++i) {
            uint32_t word = (uint32_t)(uint16_t)pkt_pcm[i * 2u] |
                            ((uint32_t)(uint16_t)pkt_pcm[i * 2u + 1u] << 16);
            USBC_Writel(word, fifo);
        }
    } else if (audio_cfg.channels == 2 && audio_cfg.subframe_bytes == 3) {
        for (unsigned i = 0; i < frames; ++i) {
            uint16_t l = (uint16_t)pkt_pcm[i * 2u];
            uint16_t r = (uint16_t)pkt_pcm[i * 2u + 1u];
            USBC_Writeb(0, fifo);
            USBC_Writeb((uint8_t)(l & 0xffu), fifo);
            USBC_Writeb((uint8_t)(l >> 8), fifo);
            USBC_Writeb(0, fifo);
            USBC_Writeb((uint8_t)(r & 0xffu), fifo);
            USBC_Writeb((uint8_t)(r >> 8), fifo);
        }
    } else if (audio_cfg.channels == 2 && audio_cfg.subframe_bytes == 4) {
        for (unsigned i = 0; i < frames; ++i) {
            uint32_t l = ((uint32_t)(uint16_t)pkt_pcm[i * 2u]) << 16;
            uint32_t r = ((uint32_t)(uint16_t)pkt_pcm[i * 2u + 1u]) << 16;
            USBC_Writel(l, fifo);
            USBC_Writel(r, fifo);
        }
    } else {
        for (unsigned i = 0; i < frames; ++i) {
            int16_t m = (int16_t)(((int32_t)pkt_pcm[i * 2u] + (int32_t)pkt_pcm[i * 2u + 1u]) >> 1);
            if (audio_cfg.subframe_bytes == 2) {
                USBC_Writew((uint16_t)m, fifo);
            } else if (audio_cfg.subframe_bytes == 3) {
                USBC_Writeb(0, fifo);
                USBC_Writeb((uint8_t)((uint16_t)m & 0xffu), fifo);
                USBC_Writeb((uint8_t)((uint16_t)m >> 8), fifo);
            } else {
                USBC_Writel(((uint32_t)(uint16_t)m) << 16, fifo);
            }
        }
    }

    // Trigger ISO packet transmission (keep Host TX MODE bit set).
    USBC_Writew((1u << USBC_BP_TXCSR_H_MODE) | 1u, USBC_REG_TXCSR(USBC0_BASE));
    ++tx_sent_count;
}

static void usb_audio_isr(void)
{
    uint8_t intusb = USBC_Readb(USBC_REG_INTUSB(USBC0_BASE));
    if (intusb) {
        USBC_Writeb(intusb, USBC_REG_INTUSB(USBC0_BASE));
    }
    uint16_t inttx = USBC_Readw(USBC_REG_INTTx(USBC0_BASE));
    if (inttx) {
        USBC_Writew(inttx, USBC_REG_INTTx(USBC0_BASE));
    }

    if (intusb & USBC_INTUSB_DISCONNECT) {
        irq_disc_intusb = intusb;
        irq_disconnected = true;
        USBC_Writeb(0, USBC_REG_INTUSBE(USBC0_BASE));
        USBC_Writew(0, USBC_REG_INTTxE(USBC0_BASE));
        return;
    }

    if (intusb & USBC_INTUSB_SOF) {
        ++sof_count;
    }

    // Immediately refill FIFO on EP1 TX completion (keeps 100% 1-packet-per-1ms cadence),
    // and also kick off / recover on SOF if FIFO is idle.
    if ((inttx & (1u << HOST_TX_EP)) || (intusb & USBC_INTUSB_SOF)) {
        usb_audio_queue_packet();
    }
}

static bool enumerate_audio_device(void)
{
    static uint8_t cfg_buf[CFG_BUF_MAX];
    uint8_t dev_desc[18];
    memset(&audio_cfg, 0, sizeof(audio_cfg));
    ep0_mps = 64;

    musb_bus_reset();

    // Read first 8 bytes to determine actual EP0 max packet size.
    if (ep0_control_xfer(0, 0x80, 0x06, 0x0100u, 0, dev_desc, 8) < 8) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-dev8");
        return false;
    }
    if (dev_desc[7] >= 8 && dev_desc[7] <= 64) {
        ep0_mps = dev_desc[7];
    }

    // Assign address 1.
    if (ep0_control_xfer(0, 0x00, 0x05, 1, 0, NULL, 0) < 0) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-setaddr");
        return false;
    }
    delay_ms(5);

    // Full Device Descriptor.
    if (ep0_control_xfer(1, 0x80, 0x06, 0x0100u, 0, dev_desc, 18) < 18) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-dev18");
        return false;
    }
    audio_cfg.vid = (uint16_t)(dev_desc[8] | (dev_desc[9] << 8));
    audio_cfg.pid = (uint16_t)(dev_desc[10] | (dev_desc[11] << 8));

    // Read Configuration Descriptor header then full length.
    if (ep0_control_xfer(1, 0x80, 0x06, 0x0200u, 0, cfg_buf, 9) < 9) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-cfg9 vid=%04x pid=%04x", audio_cfg.vid, audio_cfg.pid);
        return false;
    }
    uint16_t total_len = (uint16_t)(cfg_buf[2] | (cfg_buf[3] << 8));
    if (total_len > CFG_BUF_MAX) {
        total_len = CFG_BUF_MAX;
    }
    if (ep0_control_xfer(1, 0x80, 0x06, 0x0200u, 0, cfg_buf, total_len) < 9) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-cfgfull vid=%04x pid=%04x", audio_cfg.vid, audio_cfg.pid);
        return false;
    }
    last_cfg_len = total_len;
    memcpy(last_cfg_raw, cfg_buf, total_len);
    clk_ok_count = 0;
    fu_ok_count = 0;

    if (!parse_uac_config(cfg_buf, total_len, &audio_cfg)) {
        snprintf(last_diag, sizeof(last_diag), "usb=no-uac vid=%04x pid=%04x len=%u",
                 audio_cfg.vid, audio_cfg.pid, (unsigned)total_len);
        return false;
    }

    // Select configuration.
    if (ep0_control_xfer(1, 0x00, 0x09, audio_cfg.cfg_value, 0, NULL, 0) < 0) {
        snprintf(last_diag, sizeof(last_diag), "usb=err-setcfg(%s:%02x:%02x) vid=%04x pid=%04x",
                 last_ep0_stage, last_ep0_csr & 0xffu, last_ep0_intusb, audio_cfg.vid, audio_cfg.pid);
        return false;
    }
    delay_ms(10);

    // For UAC 2.0, configure Clock Sources before enabling the streaming alt setting.
    configure_uac2_clocks(&audio_cfg);

    // Select active Audio Streaming alt setting.
    if (ep0_control_xfer(1, 0x01, 0x0B, audio_cfg.alt_setting, audio_cfg.as_if, NULL, 0) < 0) {
        snprintf(last_diag, sizeof(last_diag),
                 "usb=err-setif(%s:%02x:%02x) vid=%04x pid=%04x uac=%u if=%u alt=%u ep=%02x b=%u",
                 last_ep0_stage, last_ep0_csr & 0xffu, last_ep0_intusb,
                 audio_cfg.vid, audio_cfg.pid, audio_cfg.uac_version,
                 audio_cfg.as_if, audio_cfg.alt_setting, audio_cfg.ep_addr, audio_cfg.subframe_bytes);
        return false;
    }
    delay_ms(5);

    // UAC 1.0 endpoint sampling rate SET_CUR (ignore STALL if fixed-rate).
    if (audio_cfg.uac_version == 1) {
        uint8_t rate3[3] = {
            (uint8_t)(audio_cfg.sample_rate & 0xffu),
            (uint8_t)((audio_cfg.sample_rate >> 8) & 0xffu),
            (uint8_t)((audio_cfg.sample_rate >> 16) & 0xffu)
        };
        ep0_control_xfer(1, 0x22, 0x01, 0x0100u, audio_cfg.ep_addr, rate3, 3);
    } else {
        // Re-apply UAC 2.0 clock after alt setting in case device resets clock on SET_INTERFACE.
        configure_uac2_clocks(&audio_cfg);
    }

    // Best-effort unmute / 0 dB volume on all Feature Units.
    configure_uac_controls(&audio_cfg);

    // Configure host TX endpoint 1 for Full-Speed Isochronous OUT (1 ms interval).
    musb_select_ep(HOST_TX_EP);
    USBC_Writeb(1, USBC_REG_FADDR(USBC0_BASE));
    USBC_Writeb(0, USBC_REG_TXHADDRx(USBC0_BASE, 0));
    USBC_Writeb(0, USBC_REG_TXHPORTx(USBC0_BASE, 0));
    USBC_Writew(audio_cfg.ep_max_pkt, USBC_REG_TXMAXP(USBC0_BASE));
    USBC_Writeb(6, USBC_REG_TXFIFOSZ(USBC0_BASE)); // 512 bytes FIFO
    USBC_Writew(8, USBC_REG_TXFIFOAD(USBC0_BASE)); // Offset 64 bytes
    // Speed=FS(2)<<6 | Protocol=ISO(1)<<4 | target ep num
    USBC_Writeb((uint8_t)((2u << 6) | (1u << 4) | (audio_cfg.ep_addr & 0x0fu)),
                USBC_REG_TXTYPE(USBC0_BASE));
    USBC_Writeb(1, USBC_REG_TXINTERVAL(USBC0_BASE)); // Always 1 ms on Full-Speed ISO
    USBC_Writew((1u << USBC_BP_TXCSR_H_MODE) | (1u << 3), USBC_REG_TXCSR(USBC0_BASE)); // Flush FIFO
    USBC_Writew((1u << USBC_BP_TXCSR_H_MODE), USBC_REG_TXCSR(USBC0_BASE));

    rate_accum = 0;
    sof_count = 0;
    tx_sent_count = 0;
    nz_pkt_count = 0;
    last_txcsr = 0;
    lost_since_ms = 0;
    irq_disconnected = false;
    irq_disc_intusb = 0;
    USBC_Writeb(0xff, USBC_REG_INTUSB(USBC0_BASE));
    USBC_Writew(0xffff, USBC_REG_INTTx(USBC0_BASE));
    // Enable EP1 TX completion IRQ so next 1 ms ISO packet is queued immediately after each send.
    USBC_Writew(1u << HOST_TX_EP, USBC_REG_INTTxE(USBC0_BASE));
    USBC_Writew(0, USBC_REG_INTRxE(USBC0_BASE));
    f1c100s_intc_set_isr(F1C100S_IRQ_USBOTG, usb_audio_isr);
    USBC_Writeb(USBC_INTUSB_SOF | USBC_INTUSB_DISCONNECT,
                USBC_REG_INTUSBE(USBC0_BASE));
    f1c100s_intc_enable_irq(F1C100S_IRQ_USBOTG);

    snprintf(ok_diag, sizeof(ok_diag),
             "vid=%04x pid=%04x uac=%u r=%lu ch=%u b=%u ep=%02x fu=%u/%u clk=%u/%u",
             audio_cfg.vid, audio_cfg.pid, audio_cfg.uac_version,
             (unsigned long)audio_cfg.sample_rate, audio_cfg.channels,
             audio_cfg.subframe_bytes, audio_cfg.ep_addr,
             fu_ok_count, audio_cfg.fu_count, clk_ok_count, audio_cfg.clk_count);
    snprintf(last_diag, sizeof(last_diag), "usb=ok %s", ok_diag);
    return true;
}

static void stop_active_stream(void)
{
    f1c100s_intc_disable_irq(F1C100S_IRQ_USBOTG);
    USBC_Writeb(0, USBC_REG_INTUSBE(USBC0_BASE));
    USBC_Writew(0, USBC_REG_INTTxE(USBC0_BASE));
    USBC_Writeb(0xff, USBC_REG_INTUSB(USBC0_BASE));
    USBC_Writew(0xffff, USBC_REG_INTTx(USBC0_BASE));
    streaming_enabled = false;
    irq_disconnected = false;
}

void usb_audio_enter(usb_audio_fill_cb fill_cb)
{
    if (host_state != UH_OFF) {
        return;
    }
    fill_callback = fill_cb;
    streaming_enabled = false;
    irq_disconnected = false;

    // Disconnect TinyUSB device before taking over the shared MUSB controller.
    tud_disconnect();
    delay_ms(20);
    musb_host_hw_init();
    host_state = UH_WAIT_CONNECT;
    state_timer = millis_now();
    snprintf(last_diag, sizeof(last_diag), "usb=waiting");
}

void usb_audio_exit(void)
{
    if (host_state == UH_OFF) {
        return;
    }
    stop_active_stream();
    USBC_Writeb(0, USBC_REG_DEVCTL(USBC0_BASE));
    musb_vbus_power(false);
    host_state = UH_OFF;
    fill_callback = NULL;

    // Hard-reset USB PHY and MUSB controller so Host state is completely cleared
    // before handing the peripheral back to TinyUSB Device (dcd_init does not assert reset).
    USBC_REG_clear_bit_l(USBPHY_CLK_RST_BIT, USBPHY_CLK_REG);
    USBC_REG_clear_bit_l(BUS_RST_USB_BIT, BUS_CLK_RST_REG);
    delay_ms(50);

    const tusb_rhport_init_t usb = {
        .role = TUSB_ROLE_DEVICE,
        .speed = TUSB_SPEED_FULL
    };
    dcd_init(0, &usb);
    dcd_int_enable(0);
}

enum UsbAudioEvent usb_audio_poll(void)
{
    if (host_state == UH_OFF) {
        return USB_AUDIO_EVENT_NONE;
    }

    uint32_t now = millis_now();
    if (host_state == UH_ACTIVE) {
        uint8_t devctl = USBC_Readb(USBC_REG_DEVCTL(USBC0_BASE));
        bool present = (devctl & ((1u << USBC_BP_DEVCTL_FS_DEV) | (1u << USBC_BP_DEVCTL_LS_DEV))) != 0;
        if (!present) {
            if (lost_since_ms == 0) lost_since_ms = now;
        } else {
            lost_since_ms = 0;
        }
        bool devctl_lost = (lost_since_ms != 0 && (now - lost_since_ms) >= 80u);
        if (irq_disconnected || devctl_lost) {
            uint8_t disc_int = irq_disc_intusb;
            bool was_irq = irq_disconnected;
            stop_active_stream();
            // Full internal VBUS cycle + MUSB host re-init so re-plugging is reliably detected.
            musb_host_hw_init();
            host_state = UH_COOLDOWN;
            state_timer = now;
            snprintf(last_diag, sizeof(last_diag), "usb=disc(%s:%02x:%02x) %s",
                     was_irq ? "irq" : "dev", disc_int, devctl, ok_diag);
            return USB_AUDIO_EVENT_DISCONNECTED;
        }
        return USB_AUDIO_EVENT_NONE;
    }

    if (host_state == UH_COOLDOWN) {
        if (now - state_timer >= 350) {
            USBC_Writeb(0xff, USBC_REG_INTUSB(USBC0_BASE));
            host_state = UH_WAIT_CONNECT;
            state_timer = now;
        }
        return USB_AUDIO_EVENT_NONE;
    }

    if (host_state == UH_WAIT_CONNECT) {
        uint8_t intusb = USBC_Readb(USBC_REG_INTUSB(USBC0_BASE));
        if (intusb) {
            USBC_Writeb(intusb, USBC_REG_INTUSB(USBC0_BASE));
        }
        uint8_t devctl = USBC_Readb(USBC_REG_DEVCTL(USBC0_BASE));
        bool detected = (intusb & USBC_INTUSB_CONNECT) != 0 ||
                        ((devctl & ((1u << USBC_BP_DEVCTL_FS_DEV) | (1u << USBC_BP_DEVCTL_LS_DEV))) != 0);
        if (detected) {
            host_state = UH_DEBOUNCE;
            state_timer = now;
        } else if (now - state_timer >= 1000) {
            // Re-assert session periodically in case VBUS dipped on plug-in.
            USBC_Writeb(0x01, USBC_REG_DEVCTL(USBC0_BASE));
            state_timer = now;
        }
        return USB_AUDIO_EVENT_NONE;
    }

    if (host_state == UH_DEBOUNCE) {
        if (now - state_timer < 120) {
            return USB_AUDIO_EVENT_NONE;
        }
        if (enumerate_audio_device()) {
            host_state = UH_ACTIVE;
            return USB_AUDIO_EVENT_CONNECTED;
        }
        // Failed to enumerate; wait briefly before retrying.
        USBC_Writeb(0, USBC_REG_DEVCTL(USBC0_BASE));
        delay_ms(10);
        USBC_Writeb(0x01, USBC_REG_DEVCTL(USBC0_BASE));
        host_state = UH_COOLDOWN;
        state_timer = now;
    }

    return USB_AUDIO_EVENT_NONE;
}

bool usb_audio_connected(void)
{
    return host_state == UH_ACTIVE && !irq_disconnected;
}

unsigned usb_audio_sample_rate(void)
{
    return (host_state == UH_ACTIVE && audio_cfg.sample_rate) ? (unsigned)audio_cfg.sample_rate : 48000u;
}

void usb_audio_set_streaming(bool active)
{
    streaming_enabled = active;
}

void usb_audio_diag(char *out, size_t size)
{
    snprintf(out, size, "%s sof=%lu tx=%lu nz=%lu csr=%04x",
             last_diag, (unsigned long)sof_count, (unsigned long)tx_sent_count,
             (unsigned long)nz_pkt_count, (unsigned)last_txcsr);
}

const uint8_t *usb_audio_last_cfg(uint16_t *len_out)
{
    if (len_out) *len_out = last_cfg_len;
    return last_cfg_raw;
}

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Registers not handled below hold what was written to them, which is all
 * the drivers ask of most. Addresses and meanings: Rockbox's sl6801.h and
 * the drivers beside it. The SL6806 is the same chip with more RAM, a few
 * blocks elsewhere (struct chip), its own way to the DAC, and drivers that
 * call the boot ROM. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "mic.h"
#include "musb.h"
#include "panel.h"
#include "sdcard.h"
#include "sl6801.h"

#define RAM_BASE    0x00800000u
#define FLASH_BASE  0x00c00000u
#define IO_BASE     0x40000000u
#define IO_SIZE     0x00100000u
#define USB_BASE    0x40040000u
#define NOR_BASE    0x30000000u
#define NOR_SIZE    0x800u

#define US 1000ull
#define MS 1000000ull

enum { EV_LCD, EV_DAC, EV_ADC, EV_PMU, EV_SLOW_CLOCK, EV_WATCHDOG, EV_SD,
       EV_I2C, EV_I2C1, EV_KEY_LONG, EV_XFER, EV_USB, EV_TE, EVENTS };

/* A PWM channel's period and duty */
#define PWM_LEVEL(channel) (0x40084024u + 0x20 * (channel))

struct chip {
    uint32_t ram_size, rom_size;
    uint32_t sd, pmu, lcd;          /* register blocks */
    unsigned panel_reset;           /* pin: bank * 32 + bit */
    uint32_t nor_source_hz;         /* the NOR clock's, unless the PLL */
    uint32_t nor_clock;             /* as the boot loader leaves it */
    uint32_t sp, lr;                /* and as it calls the firmware */
};
static const struct chip sl6801 = {
    .ram_size = 0x80000, .rom_size = 0x5c000,
    .sd = 0x40003000u, .pmu = 0x40085000u, .lcd = 0x40095000u,
    .panel_reset = 42,
    .nor_source_hz = 288000000u, .nor_clock = 0x801,
    .sp = 0x0083be58u, .lr = 0x008204d3u,
}, sl6806 = {
    .ram_size = 0x100000, .rom_size = 0x7d000,
    .sd = 0x40004000u, .pmu = 0x400f7000u, .lcd = 0x400d9000u,
    .panel_reset = 143,
    .nor_source_hz = 24000000u, .nor_clock = 0x301,
    .sp = 0x0083e870u, .lr = 0x0082045du,
};

struct sl6801 {
    struct machine m;               /* first: the core's view */
    const struct sl6801_board *board;
    const struct chip *chip;
    uint32_t io[IO_SIZE / 4], nor[NOR_SIZE / 4];
    uint64_t at[EVENTS];
    uint8_t pmu[256];
    uint32_t keys;
    uint32_t high[6];               /* output pins by bank */
    bool panel_ready;               /* its reset pin has pulsed */
    struct musb *usb;
    struct i2c_device *i2c, *talking[2];    /* on its bus; answered the START */
    uint32_t sd_lba, sd_flags;      /* the data command under way */
    bool pmu_key_down, cable;
    uint64_t dac_end;               /* when the DAC's FIFO last ran dry */
    uint64_t adc_end;               /* when the ADC's last transfer was full */
    struct capture heard;           /* the microphone's, until then */
    int64_t rtc_offset;             /* s, from the wall clock */
    uint32_t rtc_time;              /* written, waiting for the date */
};

#define R(s, a) ((s)->io[((a) - IO_BASE) >> 2])

struct machine *sl6801_machine(struct sl6801 *s) { return &s->m; }
uint32_t *sl6801_keys(struct sl6801 *s) { return &s->keys; }
void sl6801_attach_i2c(struct sl6801 *s, struct i2c_device *d) { i2c_attach(&s->i2c, d); }
struct i2c_device *sl6801_i2c(struct sl6801 *s, uint8_t address)
{
    return i2c_find(s->i2c, address);
}

static void schedule(struct sl6801 *s, int ev, uint64_t at)
{
    s->at[ev] = at;
    s->m.next_event = NEVER;
    for (int i = 0; i < EVENTS; i++)
        if (s->at[i] < s->m.next_event)
            s->m.next_event = s->at[i];
}

/* The USB host's next turn: at once, but not while the bus is busy. */
static void usb_wake(struct usb_port *p)
{
    struct sl6801 *s = p->owner;
    uint64_t at = s->m.now < p->busy ? p->busy : s->m.now + 1;
    if (p->turn && at < s->at[EV_USB])
        schedule(s, EV_USB, at);
}

/* ---- clocks ---- */
#define PLL2        0x40080000u
#define AUDIO_PLL0  0x40080010u
#define CLK_CPU     0x40080040u
#define CLK_NOR     0x400800a0u
#define CLK_GATES0  0x40080060u     /* those that are on: 0 to 0x1f */
#define CLK_GATE_CPU1 (1u << 0)
#define CLK_GATES1  0x40080064u     /* those that are on: 0x20 to 0x3f */
#define CLK_GATE_USB (1u << 3)

static void clocks(struct sl6801 *s)
{
    uint32_t pll = R(s, PLL2), cpu = R(s, CLK_CPU), nor = R(s, CLK_NOR);
    uint32_t div = pll & 0xf ? pll & 0xf : 1;
    uint32_t pll_hz = 48000000u * ((pll >> 8) & 0xff) / div;
    s->m.cpu_hz = (cpu & 3) == 1 ? pll_hz / (((cpu >> 2) & 0xf) + 1) : 24000000u;
    uint32_t nor_hz = ((nor >> 4) & 3) == 3 ? pll_hz : s->chip->nor_source_hz;
    nor_hz /= ((nor >> 8) & 0xf) + 1;
    /* clocks per 32-bit fetch: 35 with quad reads, measured on a player
     * (test/flashtime.c), and 74 with single ones (a CRC over flash timed both
     * ways) */
    uint32_t clocks = (s->nor[0x20 / 4] & 0xff) == 0xeb ? 35 : 74;
    s->m.flash_fetch_ns = (uint32_t)(clocks * 1000000000ull / nor_hz);
    s->m.clock_changed = true;
}

/* ---- general DMA (0x40001000) ---- */
#define DMA(ch, r)  (0x40001000u + 0x40u * (ch) + (r))
#define DMA_ENABLE  (1u << 30)
#define DMA_BIT29   (1u << 29)
#define DMA_MEM2MEM (1u << 24)
#define DMA_SRC_MEM (1u << 5)
#define DMA_DST_MEM (1u << 17)
#define DMA_CHANNELS 8u
#define LCD(r)      (s->chip->lcd + (r))
#define LCD_FIFO    LCD(0x30)
#define DAC_FIFO    0x4000910cu
#define AUX_INPUT   0x40009010u         /* the tuner's, left and right */
#define AUX_ON      0x00030003u

static void dma_line(struct sl6801 *s, unsigned ch)
{
    irq_line(&s->m, 60 + ch, R(s, DMA(ch, 0x24)) & R(s, DMA(ch, 0x20)) & 3);
}

static void dma_done(struct sl6801 *s, unsigned ch)
{
    R(s, DMA(ch, 0)) &= ~DMA_ENABLE;
    R(s, DMA(ch, 0x24)) |= 3;
    dma_line(s, ch);
}

/* A channel on this port that is running, or -1. */
static int dma_channel(struct sl6801 *s, unsigned reg, uint32_t port)
{
    for (unsigned ch = 0; ch < DMA_CHANNELS; ch++)
        if (R(s, DMA(ch, 0)) & DMA_ENABLE && R(s, DMA(ch, reg)) == port)
            return ch;
    return -1;
}

/* of the DAC (CONTROL 0x40009100) or the ADC (0x40009200) */
static unsigned sample_rate(struct sl6801 *s, uint32_t control)
{
    static const unsigned rates[16] = { 8000, 12000, 11025, 16000, 24000, 22050,
        32000, 48000, 44100, 96000, 88200, 192000, 176400 };
    unsigned r = rates[(R(s, control) >> 8) & 0xf];
    return r ? r : 44100;
}

/* ---- the ADC ---- */
#define ADC_CONTROL 0x40009200u
#define ADC_CHANNEL(i) (0x40009220u + 0x30u * (i))
#define ADC_CH_ON   9u
#define ADC_MIC     2u                  /* the microphone's channel */
#define MIC_GAIN    0x4000900cu         /* bits 14:8 */

/* The microphone's gain. A step is .5 dB, as the SL6806's maker counts it (not
 * measured). Rockbox's default is unity here: as loud as the source is. */
static float mic_gain(struct sl6801 *s)
{
    int unity = s->board->sl6806 ? 72 : 84;
    return powf(10, (float)((int)(R(s, MIC_GAIN) >> 8 & 0x7f) - unity) / 40);
}

/* A transfer from the ADC: 16 bits from each channel, without a pause when armed
 * again in time */
static void adc_start(struct sl6801 *s, uint32_t dst, uint32_t n)
{
    struct machine *m = &s->m;
    unsigned channels = 0;
    for (unsigned i = 0; i < 4; i++)
        channels += (R(s, ADC_CHANNEL(i)) & ADC_CH_ON) == ADC_CH_ON;
    if (!channels)
        channels = 2;
    uint64_t from = m->now - s->adc_end < 1000 * US ? s->adc_end : m->now;
    unsigned rate = sample_rate(s, ADC_CONTROL);
    uint8_t *to = guest_ptr(m, dst, n);
    if (m->mic_on) {
        s->heard = (struct capture){ dst, n, from, channels, rate, mic_gain(s) };
    } else if (to) {
        if ((R(s, AUX_INPUT) & AUX_ON) == AUX_ON)
            i2c_sound(s->i2c, from, to, n / 4, rate);
        else
            memset(to, 0, n);
        guest_wrote(m, dst, n);
    }
    s->adc_end = from + n / 2 / channels * 1000000000ull / rate;
    schedule(s, EV_ADC, s->adc_end);
}

static void dma_start(struct sl6801 *s, unsigned ch)
{
    struct machine *m = &s->m;
    uint32_t control = R(s, DMA(ch, 0)), src = R(s, DMA(ch, 4));
    uint32_t dst = R(s, DMA(ch, 8)), n = R(s, DMA(ch, 0xc)) & 0x3ffffu;

    if (control & DMA_MEM2MEM) {
        uint8_t *from = guest_ptr(m, src, n), *to = guest_ptr(m, dst, n);
        if (from && to) {
            memmove(to, from, n);
            guest_wrote(m, dst, n);
        }
        dma_done(s, ch);
    } else if (dst == DAC_FIFO) {
        const uint8_t *p = guest_ptr(m, src, n);
        unsigned rate = sample_rate(s, 0x40009100u);
        /* the DAC's FIFO lasts ~145 us past the end of a transfer */
        uint64_t from = m->now - s->dac_end < 145 * US ? s->dac_end : m->now;
        if (p && m->audio)
            m->audio(m->ctx, (const int16_t *)(const void *)p, n / 4, rate);
        s->dac_end = from + n / 4 * 1000000000ull / rate;
        schedule(s, EV_DAC, s->dac_end);
    } else if (dst != LCD_FIFO && control & DMA_DST_MEM) {
        adc_start(s, dst, n);
    }
    /* the LCD's channel waits for its controller */
}

static bool dma_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    unsigned ch = (a - 0x40001000u) / 0x40, r = a & 0x3f;
    if (ch >= DMA_CHANNELS)
        return false;
    if (r == 0) {
        bool was = R(s, a) & DMA_ENABLE;
        R(s, a) = v;
        if ((v & DMA_ENABLE) && !(v & DMA_BIT29) && !was)
            dma_start(s, ch);
        return true;
    }
    if (r == 0x20 || r == 0x24) {
        R(s, a) = r == 0x24 ? R(s, a) & ~v : v;
        dma_line(s, ch);
        return true;
    }
    return false;
}

/* ---- the SL6806's sound: a transfer engine of its own, and its volume ---- */
#define XFER_START  0x40009104u
#define XFER_CTRL   0x40009108u         /* bits 31:16: bytes */
#define XFER_ADDR   0x4000910cu
#define XFER_DONE   (1u << 8)
#define XFER_IRQ_ON (1u << 4)
/* The input side's has the same words, and shares its interrupt */
#define XFER_IN     0x100u
#define XFER_STOPPED (1u << 11)         /* the input side's answer to a stop */
#define LEVEL_LEFT  0x40009138u
#define LEVEL_RIGHT 0x40009158u

static void xfer_line(struct sl6801 *s)
{
    uint32_t out = R(s, XFER_CTRL), in = R(s, XFER_CTRL + XFER_IN);
    irq_line(&s->m, 30, (out & XFER_DONE && out & XFER_IRQ_ON) ||
                        (in & XFER_DONE && in & XFER_IRQ_ON));
}

/* .75 dB a step (measured). 0x1fe is Rockbox's 0 dB: unity here. */
static float level_gain(uint32_t level)
{
    return powf(10, ((float)(level & 0x1ff) - 0x1fe) * .75f / 20);
}

static void xfer_start(struct sl6801 *s)
{
    struct machine *m = &s->m;
    uint32_t n = R(s, XFER_CTRL) >> 16 & ~3u;
    const uint8_t *p = guest_ptr(m, R(s, XFER_ADDR), n);
    unsigned rate = sample_rate(s, 0x40009100u);
    float gain[2] = { level_gain(R(s, LEVEL_LEFT)), level_gain(R(s, LEVEL_RIGHT)) };
    /* a guess: a FIFO as the SL6801's */
    uint64_t from = m->now - s->dac_end < 145 * US ? s->dac_end : m->now;

    s->dac_end = from + n / 4 * 1000000000ull / rate;
    schedule(s, EV_XFER, s->dac_end);
    for (uint32_t frames = n / 4; p && m->audio && frames; ) {
        int16_t out[512];
        unsigned some = frames < 256 ? frames : 256;
        memcpy(out, p, some * 4);
        for (unsigned i = 0; i < some * 2; i++) {
            float v = (float)out[i] * gain[i & 1];
            out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)lrintf(v);
        }
        m->audio(m->ctx, out, some, rate);
        p += some * 4;
        frames -= some;
    }
}

static bool xfer_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    switch (a) {
    case XFER_START:
        R(s, a) = v & ~5u;
        if (v & 4)
            schedule(s, EV_XFER, NEVER);
        else if (v & 1)
            xfer_start(s);
        return true;
    case XFER_START + XFER_IN:
        R(s, a) = v & ~5u;
        if (v & 4) {
            schedule(s, EV_ADC, NEVER);
            s->heard.bytes = 0;
            R(s, XFER_CTRL + XFER_IN) |= XFER_STOPPED;
        } else if (v & 1) {
            adc_start(s, R(s, XFER_ADDR + XFER_IN), R(s, XFER_CTRL + XFER_IN) >> 16 & ~3u);
        }
        return true;
    case XFER_CTRL: case XFER_CTRL + XFER_IN: {
        const uint32_t flags = a == XFER_CTRL ? XFER_DONE : XFER_DONE | XFER_STOPPED;
        R(s, a) = (v & ~flags) | (R(s, a) & ~v & flags);
        xfer_line(s);
        return true;
    }
    }
    return false;
}

/* ---- LCD controller ---- */
#define CLK_LCD     0x4008010cu
#define LCD_STATUS  LCD(0x14)
#define LCD_DONE    0x80000000u
#define LCD_BUSY    0x60000000u
#define LCD_CONTROL LCD(0x20)
#define LCD_ENABLES LCD(0x10)           /* the interrupts, at their status bits */
#define LCD_TE      (1u << 27)          /* the panel's TE output rose */
#define IRQ_LCD     74

static void lcd_line(struct sl6801 *s)
{
    if (s->board->te_period_us)
        irq_line(&s->m, IRQ_LCD, (R(s, LCD_ENABLES) & R(s, LCD_STATUS) & (LCD_TE | LCD_DONE)) != 0);
}

static void next_te(struct sl6801 *s)
{
    uint64_t period = s->board->te_period_us * US;
    schedule(s, EV_TE, period ? (s->m.now / period + 1) * period : NEVER);
}

/* The SL6806 sends each halfword's high byte first. */
static void lcd_swapped(struct panel *p, const uint8_t *from, uint32_t n)
{
    uint8_t b[512];
    for (uint32_t i = 0; i < n; i++) {
        b[i % sizeof b] = from[i ^ 1];
        if (i % sizeof b == sizeof b - 1 || i == n - 1)
            panel_data(p, b, i % sizeof b + 1);
    }
}

static bool pin_high(struct sl6801 *s, unsigned pin)
{
    return s->high[pin / 32] >> pin % 32 & 1;
}

/* An output of the firmware's, not a pad of the LCD bus */
static bool pin_out(struct sl6801 *s, unsigned pin)
{
    return (R(s, 0x40081000u + 0x40 * (pin / 32) + (pin % 32 >> 3) * 4) >>
            (pin & 7) * 4 & 15) == 1;
}

static bool panel_listens(struct sl6801 *s)
{
    unsigned select = s->board->panel_select;
    return !select || (s->panel_ready && pin_out(s, select) && !pin_high(s, select));
}

static void lcd_start(struct sl6801 *s, uint32_t control)
{
    struct panel *p = s->m.panel;
    uint32_t n = R(s, LCD(0x28)) + 1;
    int ch;

    if (s->board->lcd_quad && (control >> 2 & 3) == 3) {
        /* a command and its four parameters at once */
        uint32_t v = R(s, LCD_FIFO);
        uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 };
        panel_command(p, R(s, LCD(0x2c)) >> 8);
        panel_data(p, b, 4);
    } else if (!(control & 8)) {        /* the quad bus's header: 02 00 command 00 */
        if (panel_listens(s))
            panel_command(p, R(s, LCD(0x24)) >> (s->board->lcd_quad ? 16 : 0));
    }
    if (control & 4 || !(control & 2)) {
        R(s, LCD_STATUS) |= LCD_DONE;
        return;
    }
    ch = dma_channel(s, 8, LCD_FIFO);
    if (ch < 0) {
        uint32_t v = R(s, LCD_FIFO);
        uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 };
        if (panel_listens(s))
            panel_data(p, b, n < 4 ? n : 4);
        R(s, LCD_STATUS) |= LCD_DONE;
        return;
    }
    if (s->board->sl6806)               /* its count is in pixels */
        n = R(s, DMA(ch, 0xc)) & 0x3ffffu;
    const uint8_t *from = guest_ptr(&s->m, R(s, DMA(ch, 4)), n);
    if (from && s->board->sl6806)
        lcd_swapped(p, from, n);
    else if (from && panel_listens(s))
        panel_data(p, from, n);
    R(s, LCD_STATUS) |= LCD_BUSY;
    schedule(s, EV_LCD, s->m.now + (uint64_t)n * s->board->lcd_byte_ns *
             (((R(s, CLK_LCD) >> 8) & 0xf) + 1) / s->board->lcd_div);
}

static void lcd_done(struct sl6801 *s)
{
    int ch = dma_channel(s, 8, LCD_FIFO);
    R(s, LCD_STATUS) = (R(s, LCD_STATUS) & ~LCD_BUSY) | LCD_DONE;
    lcd_line(s);
    if (ch >= 0)
        dma_done(s, ch);
}

static bool lcd_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    if (a == LCD_STATUS) {
        R(s, a) &= ~(v & (LCD_DONE | LCD_TE));
        lcd_line(s);
        return true;
    }
    if (a == LCD_CONTROL) {
        R(s, a) = v & ~1u;
        if (v & 1)
            lcd_start(s, v);
        lcd_line(s);
        return true;
    }
    if (a == LCD_ENABLES) {
        R(s, a) = v;
        lcd_line(s);
        return true;
    }
    return false;
}

/* ---- SD controller ---- */
#define SD(r)       (s->chip->sd + (r))
#define SD_CMD_DONE (1u << 2)
#define SD_DATA_DONE (1u << 3)
#define SD_TIMEOUT  (1u << 8)
#define SD_DATA_TIMEOUT (1u << 9)
#define SD_AUTOSTOP (1u << 14)

static void sd_command(struct sl6801 *s, uint32_t v)
{
    uint32_t r[4] = { 0 };
    unsigned index = v & 63;
    enum sd_response kind;

    R(s, SD(4)) = v & ~0x80000000u;
    if (v & (1u << 21))                 /* the controller's own clock only */
        return;
    kind = s->m.card && (!s->board->card_supply || pin_high(s, s->board->card_supply))
                     ? sdcard_command(s->m.card, index, R(s, SD(8)), r)
                     : index ? SD_NO_REPLY : SD_NONE;
    if (kind == SD_NO_REPLY) {
        R(s, SD(0x34)) |= SD_TIMEOUT | SD_CMD_DONE;
        s->sd_flags = 0;                /* and no data */
        return;
    }
    if (kind == SD_LONG)
        for (int i = 0; i < 4; i++)
            R(s, SD(0x44 - 4 * i)) = r[i];
    else
        R(s, SD(0x38)) = r[0];
    R(s, SD(0x48)) = (R(s, SD(0x48)) & ~(63u << 11)) | index << 11;
    R(s, SD(0x34)) |= SD_CMD_DONE;
    if (v & (1u << 9)) {
        s->sd_lba = R(s, SD(8));
        s->sd_flags = v;
    }
}

/* The controller's descriptor DMA: { flags, bytes, buffer, next }. */
static void sd_dma(struct sl6801 *s)
{
    uint32_t desc = R(s, SD(0x88)), left = R(s, SD(0x10)), total = left;
    bool write = s->sd_flags & (1u << 10);

    if (!(s->sd_flags & (1u << 9)))
        return;
    if (s->board->card_one_line && R(s, SD(0x18)) & 1) {    /* three lines stay silent */
        R(s, SD(0x34)) |= SD_DATA_TIMEOUT;
        return;
    }
    while (left) {
        uint8_t *dp = guest_ptr(&s->m, desc, 16), *buf;
        uint32_t d[4];
        if (!dp)
            break;
        memcpy(d, dp, 16);
        buf = guest_ptr(&s->m, d[2], d[1]);
        if (!(d[0] >> 31) || !buf || !d[1])
            break;
        for (uint32_t o = 0; o < d[1] && left; o += SD_BLOCK, left -= SD_BLOCK) {
            struct sdcard *c = s->m.card;
            if (!c || !(write ? sdcard_write(c, s->sd_lba, buf + o)
                              : sdcard_read(c, s->sd_lba, buf + o)))
                break;
            s->sd_lba++;
        }
        if (!write)
            guest_wrote(&s->m, d[2], d[1]);
        d[0] &= 0x7fffffffu;
        memcpy(dp, d, 4);
        guest_wrote(&s->m, desc, 4);
        if (d[3] == desc)
            break;
        desc = d[3];
    }
    if (left)
        machine_log(&s->m, "sd: transfer at block %u stopped short", s->sd_lba);
    /* measured: 5.7 MB/s in, 2.3 MB/s out */
    schedule(s, EV_SD, s->m.now + 100 * US + total * (write ? 435ull : 175ull));
}

static void sd_done(struct sl6801 *s)
{
    R(s, SD(0x34)) |= SD_DATA_DONE | (s->sd_flags & (1u << 12) ? SD_AUTOSTOP : 0);
    R(s, SD(0x8c)) |= s->sd_flags & (1u << 10) ? 1 : 2;
}

static bool sd_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    switch (a - SD(0)) {
    case 0x00:
        R(s, a) = v & ~7u;              /* the reset bits clear themselves */
        if (v & 7) {
            R(s, SD(0x34)) = 0;
            schedule(s, EV_SD, NEVER);
        }
        return true;
    case 0x04:
        if (v >> 31)
            sd_command(s, v);
        return true;
    case 0x34: case 0x8c:
        R(s, a) &= ~v;
        return true;
    case 0x84:
        sd_dma(s);
        return true;
    }
    return false;
}

/* ---- PMU: an 8-bit register file behind a bridge ---- */
#define P(r)        (s->chip->pmu + (r))
#define PMU_START   0x80000000u

static void pmu_event(struct sl6801 *s, uint8_t reg, uint8_t bits)
{
    s->pmu[reg] |= bits;
    R(s, 0x40081294u) |= 4;             /* the line is GPIO2.2 */
    irq_line(&s->m, 3, R(s, 0x40081294u) & R(s, 0x40081290u) & 4);
}

void sl6801_pmu_key(struct sl6801 *s, bool down)
{
    if (down == s->pmu_key_down)
        return;
    s->pmu_key_down = down;
    if (down) {
        s->pmu[0x2a] |= 2;
        pmu_event(s, 0x31, 0x40);
        schedule(s, EV_KEY_LONG, s->m.now + 1000 * MS);
    } else {
        s->pmu[0x2a] &= ~2;
        if (s->at[EV_KEY_LONG] != NEVER)    /* no release after a long press */
            pmu_event(s, 0x31, 0x10);
        schedule(s, EV_KEY_LONG, NEVER);
    }
}

/* The boot reason that a reset finds: download mode, or END */
static enum stop_reason reset_to(const struct sl6801 *s, enum stop_reason end)
{
    bool download = s->board->sl6806
                    ? (s->pmu[0x13] & 3) == 3 && s->pmu[0x14] & 1
                    : s->pmu[0x00] & 1 && s->pmu[0x23] >> 6 == 3;
    return download ? STOP_DOWNLOAD_MODE : end;
}

/* USB power, and whatever is at the cable's other end */
static void cable(struct sl6801 *s, bool in)
{
    if (in == s->cable)
        return;
    s->cable = in;
    s->pmu[0x2a] = (s->pmu[0x2a] & ~4) | (in ? 4 : 0);
    pmu_event(s, 0x30, in ? 0x08 : 0x10);
    musb_cable(s->usb, in);
}

static void pmu_write(struct sl6801 *s, uint8_t reg, uint8_t v)
{
    switch (reg) {
    case 0x30: case 0x31: case 0x4a:
        s->pmu[reg] &= ~v;
        return;
    case 0x2a: case 0x2e:
        return;
    }
    s->pmu[reg] = v;
    if (s->board->sl6806 && reg == 0x47 && v & 1)
        s->pmu[0x30] |= 1;              /* the battery's voltage is in 0x2e */
    if (reg == 0x20 && v & 0x80)
        s->m.stop = reset_to(s, STOP_REBOOT);
}

static void pmu_done(struct sl6801 *s)
{
    uint32_t c = R(s, P(0x104));
    uint8_t reg = c >> 8;
    if (c & 1)
        R(s, P(0x10c)) = s->pmu[reg];
    else
        pmu_write(s, reg, R(s, P(0x108)));
    R(s, P(0x104)) = c & ~PMU_START;
}

static uint32_t rtc_read(struct sl6801 *s, bool date)
{
    time_t t = s->m.wall_epoch + s->rtc_offset + (int64_t)(s->m.now / 1000000000u);
    struct tm tm;
    gmtime_r(&t, &tm);
    if (s->board->sl6806)               /* its weeks start on Monday */
        tm.tm_wday = (tm.tm_wday + 6) % 7;
    if (!date)
        return (uint32_t)tm.tm_wday << 24 | tm.tm_hour << 16 | tm.tm_min << 8 |
               tm.tm_sec;
    int year = tm.tm_year + 1900;
    bool leap = (year % 4 == 0 && year % 100) || year % 400 == 0;
    return (uint32_t)leap << 24 | (year - 2000) << 16 | (tm.tm_mon + 1) << 8 |
           tm.tm_mday;
}

/* The firmware writes the time, then the date. */
static void rtc_write(struct sl6801 *s, uint32_t date)
{
    uint32_t t = s->rtc_time;
    struct tm tm = {
        .tm_sec = t & 63, .tm_min = (t >> 8) & 63, .tm_hour = (t >> 16) & 31,
        .tm_mday = date & 31, .tm_mon = ((date >> 8) & 15) - 1,
        .tm_year = ((date >> 16) & 127) + 100,
    };
    s->rtc_offset = (int64_t)timegm(&tm) - s->m.wall_epoch -
                    (int64_t)(s->m.now / 1000000000u);
}

static bool pmu_block_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    switch (a - P(0)) {
    case 0x04: rtc_write(s, v); return true;
    case 0x08: s->rtc_time = v; return true;
    case 0x100:                         /* the SL6806's bridge: its reset */
        R(s, a) = s->board->sl6806 ? v & ~0x80000000u : v;
        return true;
    case 0x104:
        R(s, a) = v;
        if (v & PMU_START)
            schedule(s, EV_PMU, s->m.now + 400 * US);
        return true;
    case 0x80:                          /* count the slow oscillator */
        R(s, a) = v;
        if (v >> 31)
            schedule(s, EV_SLOW_CLOCK, s->m.now + 19 * MS);
        return true;
    case 0x98:                          /* core LDO: ready when on */
        v &= ~0x82000000u;
        if (v & 0x10000)
            v |= 0x02000000u;
        if (!(v & 0x80000))
            v &= ~0x20000000u;
        else if (s->board->sl6806)
            v |= 0x20000000u;
        R(s, a) = v;
        return true;
    case 0xd0:
        R(s, a) = v;
        if ((v & 9) == 9)
            s->m.stop = STOP_POWER_OFF;
        return true;
    }
    return false;
}

/* ---- GPIO (0x40081000) ---- */
static uint32_t gpio_input(struct sl6801 *s, unsigned bank)
{
    uint32_t base = 0x40081000u + 0x40 * bank, v = 0;
    for (unsigned pin = 0; pin < 32; pin++) {
        unsigned word = pin >> 4 << 2, shift = (pin & 15) * 2;
        unsigned a = R(s, base + 0x24 + word) >> shift & 3;
        unsigned b = R(s, base + 0x2c + word) >> shift & 3;
        int pull = a == 1 ? -1 : a == 2 && b == 2 ? 1 : 0;
        if (s->board->pad(s, bank, pin, pull))
            v |= 1u << pin;
    }
    return v;
}

static void pins_set(struct sl6801 *s, unsigned bank, uint32_t pins, bool high)
{
    s->high[bank] = high ? s->high[bank] | pins : s->high[bank] & ~pins;
    unsigned reset = s->board->panel_reset ? s->board->panel_reset : s->chip->panel_reset;
    if (reset / 32 == bank && !high && pins >> reset % 32 & 1 &&
        (!s->board->panel_select || pin_out(s, reset))) {
        panel_reset(s->m.panel);
        s->panel_ready = true;
    }
    if (s->board->out)
        s->board->out(s, bank, pins, high);
}

static bool gpio_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    if (a == 0x40081290u || a == 0x40081294u) {
        R(s, a) = a == 0x40081294u ? R(s, a) & ~v : v;
        irq_line(&s->m, 3, R(s, 0x40081294u) & R(s, 0x40081290u) & 4);
        return true;
    }
    return false;
}

/* ---- I2C: two buses, the second the SL6806's ---- */
#define I2C(bus, r) (0x40089000u + 0x1000u * (bus) + (r))
#define I2C_GO      0x80000000u
#define I2C_NACK    (1u << 15)
enum { I2C_START = 1, I2C_READ = 2, I2C_STOP = 8 };

static void i2c_command(struct sl6801 *s, unsigned bus, uint32_t v)
{
    struct i2c_device **talking = &s->talking[bus];
    uint8_t byte = R(s, I2C(bus, 8));
    unsigned bits = v & (I2C_START | I2C_READ) || *talking ? 9 : 1;

    R(s, I2C(bus, 4)) = v;
    if (v & I2C_START) {
        *talking = i2c_start(bus == s->board->i2c_bus ? s->i2c : NULL, byte);
        if (!*talking)
            R(s, I2C(bus, 0x10)) |= I2C_NACK;
    } else if (v & I2C_READ) {
        R(s, I2C(bus, 0xc)) = *talking ? (*talking)->read(*talking) : 0xff;
    } else if (*talking) {              /* else a STOP alone, after a NACK */
        (*talking)->write(*talking, byte);
    }
    if (v & I2C_STOP)
        *talking = NULL;
    schedule(s, EV_I2C + bus, s->m.now +
             bits * 1000000000ull / (24000000u >> ((R(s, I2C(bus, 0)) & 0xf) + 1)));
}

/* ---- the watchdog ---- */
static void watchdog(struct sl6801 *s)
{
    uint32_t v = R(s, 0x40083018u);     /* bit 0: on; bits 7:4: 2^n / 8 s */
    schedule(s, EV_WATCHDOG, v & 1 ? s->m.now + (125 * MS << (v >> 4 & 15)) : NEVER);
}

/* ---- the SL6806's boot ROM ---- */
static uint32_t rom_call(struct machine *m, uint32_t addr, const uint32_t *r)
{
    struct sl6801 *s = (struct sl6801 *)m;
    switch (addr) {
    case 0x93c: {                       /* pin set-up: pin << 11 | its setting */
        unsigned pin = r[0] >> 11;
        if (pin < 6 * 32 && (r[0] >> 7 & 0xf) == 1)     /* an output */
            pins_set(s, pin / 32, 1u << pin % 32, r[0] >> 6 & 1);
        return 0;
    }
    case 0xbc90: case 0xbcc4:           /* watchdog start, stop */
        R(s, 0x40083018u) = addr == 0xbc90 ? r[2] | 1 : 0;
        watchdog(s);
        return 0;
    case 0xbc1e:                        /* a delay in us */
        return r[0] * US;
    case 0x20ec: case 0x24c4:           /* a clock on, off, its source, */
    case 0x2e5c: case 0x289c:           /* divider: nothing here needs them */
    case 0xbc10:                        /* a few loops */
        return 0;
    }
    return ROM_UNKNOWN;
}

/* ---- the bus ---- */
static uint32_t read_word(struct sl6801 *s, uint32_t a)
{
    if (a - NOR_BASE < NOR_SIZE)
        return s->nor[(a - NOR_BASE) >> 2];
    if (a - IO_BASE >= IO_SIZE)
        return 0;
    switch (a) {
    case 0x4000000cu: return 0;                             /* CPU0 */
    case 0x40082104u: return (uint32_t)(s->m.now / US);     /* 1 MHz */
    case 0x40082108u: return (uint32_t)((s->m.now / US) >> 32);
    case 0x40081010u: case 0x40081050u: case 0x40081090u: case 0x400810d0u:
        return gpio_input(s, (a - 0x40081000u) / 0x40);
    }
    if (a == P(0x04) || a == P(0x08))
        return rtc_read(s, a == P(0x04));
    if (a - 0x40096024u < 0xa0 && (a & 0xf) == 4)
        return s->board->adc(s, (a - 0x40096024u) / 0x10);
    return R(s, a);
}

static uint32_t io_read(struct machine *m, uint32_t a, unsigned size)
{
    if (a - USB_BASE < MUSB_SIZE)
        return musb_read(((struct sl6801 *)m)->usb, a - USB_BASE, size);
    uint32_t v = read_word((struct sl6801 *)m, a & ~3u) >> (a & 3) * 8;
    return size == 4 ? v : v & ((1u << size * 8) - 1);
}

static void write_word(struct sl6801 *s, uint32_t a, uint32_t v)
{
    if (a - NOR_BASE < NOR_SIZE) {
        s->nor[(a - NOR_BASE) >> 2] = v;
        clocks(s);
        return;
    }
    if (a - IO_BASE >= IO_SIZE)
        return;
    uint32_t block = a & ~0xfffu;
    if ((block == 0x40001000u && dma_write(s, a, v)) ||
        (block == s->chip->sd && sd_write(s, a, v)) ||
        (block == 0x40081000u && gpio_write(s, a, v)) ||
        (block == s->chip->pmu && pmu_block_write(s, a, v)) ||
        (block == s->chip->lcd && lcd_write(s, a, v)) ||
        (block == 0x40009000u && s->board->sl6806 && xfer_write(s, a, v)))
        return;
    if (a == PWM_LEVEL(s->board->backlight_pwm)) {
        uint32_t period = v >> 16;
        R(s, a) = v;
        s->m.brightness = period ? (v & 0xffff) * 100 / period : 0;
        return;
    }
    switch (a) {
    case PLL2: case CLK_CPU: case CLK_NOR:
        R(s, a) = v;
        clocks(s);
        return;
    case CLK_GATES0:                    /* there is no second core here */
        R(s, a) = v & ~CLK_GATE_CPU1;
        return;
    case CLK_GATES1:
        R(s, a) = v;
        musb_clock(s->usb, v & CLK_GATE_USB);
        return;
    case AUDIO_PLL0:
        R(s, a) = v >> 30 ? v | 1u << 28 : v & ~(1u << 28);
        return;
    case ADC_CHANNEL(ADC_MIC):
        R(s, a) = v;
        s->m.mic_on = (v & ADC_CH_ON) == ADC_CH_ON;
        return;
    case 0x40009114u:                   /* the DAC's handshake */
        R(s, a) = v & ~2u;
        return;
    case 0x40081034u: case 0x40081038u: case 0x40081074u: case 0x40081078u:
    case 0x400810b4u: case 0x400810b8u: case 0x400810f4u: case 0x400810f8u:
        pins_set(s, (a - 0x40081000u) / 0x40, v, (a & 0x3f) == 0x34);
        return;
    case 0x40083010u: case 0x40083018u: /* watchdog feed and enable */
        R(s, a) = v;
        watchdog(s);
        return;
    case I2C(0, 0): case I2C(1, 0):
        R(s, a) = v & ~I2C_GO;          /* its reset is over at once */
        return;
    case I2C(0, 4): case I2C(1, 4):
        if (v & I2C_GO)
            i2c_command(s, a >= I2C(1, 0), v);
        return;
    case I2C(0, 0x10): case I2C(1, 0x10):
        R(s, a) &= ~v;
        return;
    }
    R(s, a) = v;
}

static void io_write(struct machine *m, uint32_t a, uint32_t v, unsigned size)
{
    struct sl6801 *s = (struct sl6801 *)m;
    if (a - USB_BASE < MUSB_SIZE) {
        musb_write(s->usb, a - USB_BASE, v, size);
        return;
    }
    if (size != 4) {
        uint32_t shift = (a & 3) * 8, mask = ((1u << size * 8) - 1) << shift;
        v = (read_word(s, a & ~3u) & ~mask) | (v << shift & mask);
    }
    write_word(s, a & ~3u, v);
}

static void run_events(struct machine *m)
{
    struct sl6801 *s = (struct sl6801 *)m;
    for (int ev = 0; ev < EVENTS; ev++) {
        int ch;
        if (s->at[ev] > m->now)
            continue;
        schedule(s, ev, NEVER);
        switch (ev) {
        case EV_LCD: lcd_done(s); break;
        case EV_DAC:
            if ((ch = dma_channel(s, 8, DAC_FIFO)) >= 0)
                dma_done(s, ch);
            break;
        case EV_ADC:
            ch = s->board->sl6806 ? 0 : dma_channel(s, 4, 0x4000920cu);
            if (ch < 0)                 /* stopped meanwhile */
                break;
            if (s->heard.bytes)
                capture_done(m, &s->heard);
            if (s->board->sl6806) {
                R(s, XFER_CTRL + XFER_IN) |= XFER_DONE;
                xfer_line(s);
            } else {
                dma_done(s, ch);
            }
            break;
        case EV_PMU: pmu_done(s); break;
        case EV_SLOW_CLOCK:
            R(s, P(0x80)) &= ~0x80000000u;
            R(s, P(0x84)) = 0xd1dd;
            break;
        case EV_WATCHDOG: m->stop = reset_to(s, STOP_WATCHDOG); break;
        case EV_SD: sd_done(s); break;
        case EV_I2C: case EV_I2C1:
            R(s, I2C(ev - EV_I2C, 4)) &= ~(I2C_GO | I2C_START | I2C_STOP);
            break;
        case EV_XFER:
            R(s, XFER_CTRL) |= XFER_DONE;
            xfer_line(s);
            break;
        case EV_USB: {
            struct usb_port *p = musb_port(s->usb);
            if (p->turn) {
                uint64_t next = p->turn(p->host, m->now);
                schedule(s, EV_USB, next);
            }
            break;
        }
        case EV_TE:
            if (m->panel->tearing_out && !m->panel->asleep) {
                R(s, LCD_STATUS) |= LCD_TE;
                lcd_line(s);
            }
            next_te(s);
            break;
        case EV_KEY_LONG: pmu_event(s, 0x31, 0x20); break;
        }
    }
}

static void key(struct machine *m, const char *name, bool down)
{
    struct sl6801 *s = (struct sl6801 *)m;
    if (!strcmp(name, "usb"))
        cable(s, down);
    else
        s->board->key(s, name, down);
}

static void reset(struct machine *m)
{
    struct sl6801 *s = (struct sl6801 *)m;
    memset(m->ram, 0, m->ram_size);
    memset(s->io, 0, sizeof s->io);
    memset(s->nor, 0, sizeof s->nor);
    memset(s->high, 0, sizeof s->high);
    for (int i = 0; i < EVENTS; i++)
        s->at[i] = NEVER;
    m->next_event = NEVER;
    memset(m->irq_level, 0, sizeof m->irq_level);
    m->stop = RUNNING;
    m->brightness = 0;
    m->mic_on = false;
    s->heard.bytes = 0;
    panel_reset(m->panel);
    s->panel_ready = false;

    /* As the boot loader leaves it */
    R(s, PLL2) = 0xd0010801u;
    R(s, 0x40080030u) = 0x51;
    R(s, CLK_CPU) = 5;
    R(s, 0x40080048u) = 0xb1;
    R(s, CLK_NOR) = s->chip->nor_clock;
    R(s, 0x40080100u) = 0x1701;
    s->nor[0] = 1;
    s->nor[0x20 / 4] = 0x02a09503u;
    R(s, 0x40000004u) = 0x04830483u;
    R(s, 0x40000008u) = 0x13;
    R(s, P(0x98)) = 0x60887c08u;
    R(s, P(0x84)) = 0x8000;
    memset(s->pmu, 0, sizeof s->pmu);
    s->pmu[0x00] = 0x08;
    s->pmu[0x20] = 0x2f;
    s->pmu[0x24] = 0x44;
    s->pmu[0x27] = 0x02;
    s->pmu[0x2a] = 0x48 | (s->cable ? 4 : 0);
    s->pmu[0x2e] = 0x54;                /* 3.99 V */
    s->pmu[0x47] = 1;
    if (s->board->sl6806) {
        s->nor[0x24 / 4] = 0x30;
        s->pmu[0x13] = 0x28;            /* and no boot reason */
        s->pmu[0x14] = 0x34;
    }
    musb_clock(s->usb, false);
    musb_reset(s->usb);
    if (musb_port(s->usb)->turn)
        schedule(s, EV_USB, m->now + 1);
    next_te(s);
    clocks(s);

    /* and it copies the image's first 4 KiB to RAM and calls it */
    memcpy(m->ram + 0x4c00, m->flash + s->board->firm + 0x430, 0x1000);
}

static void free_machine(struct machine *m)
{
    panel_free(m->panel);
    sdcard_free(m->card);
    free(m->ram);
    free(m->flash);
    i2c_free(((struct sl6801 *)m)->i2c);
    free(((struct sl6801 *)m)->usb);
    free(m);
}

struct sl6801 *sl6801_new(const struct sl6801_board *board, uint8_t *flash,
                          uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = calloc(1, sizeof *s);
    struct machine *m = &s->m;
    s->board = board;
    s->chip = board->sl6806 ? &sl6806 : &sl6801;
    m->pmu = s->pmu;
    m->ram = calloc(1, s->chip->ram_size);
    m->ram_base = RAM_BASE;
    m->ram_size = s->chip->ram_size;
    m->flash = flash;
    m->flash_base = FLASH_BASE;
    m->flash_size = flash_size;
    /* Rockbox checks it was called as the boot loader calls it. */
    m->entry = 0x00804c00u;
    m->sp = board->sp ? board->sp : s->chip->sp;
    m->lr = s->chip->lr;
    m->vtor = RAM_BASE;
    m->cpuid = 0x410fc241u;
    m->irqs = 128;
    m->irq_priority = 0xf0;             /* so none interrupts another until its driver says so */
    m->systick_ref_hz = 1000000;
    m->rom_size = s->chip->rom_size;
    m->rom_call = board->sl6806 ? rom_call : NULL;
    m->io_base = IO_BASE;
    m->io_size = IO_SIZE;
    m->io2_base = NOR_BASE;
    m->io2_size = NOR_SIZE;
    m->io_read = io_read;
    m->io_write = io_write;
    m->run_events = run_events;
    m->reset = reset;
    m->free = free_machine;
    m->key = key;
    m->panel = panel_new(&m->now, board->width, board->height, board->col_offset,
                         board->row_offset, board->normal_inverted);
    m->panel->corner_radius = board->corner_radius;
    if (board->te_period_us)
        m->panel->te_period_ns = board->te_period_us * US;
    m->card = card;
    s->usb = musb_new(m, 41, 42, board->sl6806, usb_wake);
    m->usb = musb_port(s->usb);
    m->usb->owner = s;

    /* The partition table's firmware entry names the board; an image of
     * our own flash range has none. */
    uint32_t entry[3] = { 0x4d524946u, board->firm, board->stock_firm_len };
    if (!board->sl6806 && !memcmp(flash + 0xd010, "\xff\xff\xff\xff", 4))
        memcpy(flash + 0xd010, entry, sizeof entry);
    reset(m);
    return s;
}

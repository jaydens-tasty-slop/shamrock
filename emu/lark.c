/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Registers not handled below hold what was written to them, which is all
 * the drivers ask of most. Addresses and meanings: Rockbox's lark.h and the
 * drivers in target/arm/lark.
 *
 * Memory: PSRAM is the core's `ram`, with its uncached view as the alias;
 * the six SRAM blocks are one `ram2`, whose gaps are memory here. The flash
 * holds plain bytes: the player's controller unscrambles what it reads, and
 * nothing here would look at the scrambled ones. The caches aren't modelled,
 * so code in flash and PSRAM runs as fast as from SRAM. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "lark.h"
#include "larkbt.h"
#include "larkusb.h"
#include "mic.h"
#include "panel.h"
#include "sdcard.h"

#define SRAM_BASE   0x01000000u
#define SRAM_SIZE   0x00210000u
#define PSRAM_BASE  0x18000000u
#define PSRAM_SIZE  0x00400000u
#define PSRAM_VIEW  0x1c000000u
#define XIP_BASE    0x10000000u
#define XIP_NOR     0x00014000u     /* where remap entry 0 points */
#define XIP_SIZE    0x001a7000u
#define STUB_SIZE   0x1000u         /* the rescue stub, before Rockbox */
#define WINDOW_BASE 0x13000000u     /* remap entry 2 */
#define WINDOW_SIZE 0x00200000u
#define IO_BASE     0x40000000u
#define IO_SIZE     0x00070000u

#define USB_BASE    0x40050000u
#define IRQ_USB     0xb
#define IRQ_BT      0x38

#define US 1000ull
#define MS 1000000ull
#define PINS 96u
#define CLK32M 32000000u

enum { EV_LCD, EV_PCM, EV_CAPTURE, EV_SD, EV_TE, EV_TIMER, EV_WATCHDOG, EV_BOARD, EV_USB, EV_BT,
       EVENTS };

struct lark {
    struct machine m;               /* first: the core's view */
    const struct lark_board *board;
    uint8_t *nor;                   /* all of the flash */
    uint32_t nor_size;
    uint32_t io[IO_SIZE / 4];
    uint64_t at[EVENTS];
    uint32_t keys;
    bool onoff, usb;
    void (*tick)(struct lark *l);
    struct larkusb *port;
    struct larkbt *bt;
    struct i2c_device *i2c, *talking;
    uint64_t i2c_from;              /* when the transfer began, or NEVER */
    uint8_t i2c_fifo[16];
    unsigned i2c_queued, i2c_moved; /* bytes waiting for GO; moved since */
    bool i2c_nack;
    uint64_t dac_end;               /* when the DAC has played all it was given */
    uint64_t adc_end;               /* when the ADC's last transfer was full */
    struct capture heard;           /* the microphone's, until then */
    int64_t rtc_offset;             /* s, from the wall clock */
    bool rtc_set;                   /* written, waiting for RUN */
};

#define R(l, a) ((l)->io[((a) - IO_BASE) >> 2])

struct machine *lark_machine(struct lark *l) { return &l->m; }
uint32_t *lark_keys(struct lark *l) { return &l->keys; }
void lark_attach_i2c(struct lark *l, struct i2c_device *d) { i2c_attach(&l->i2c, d); }
struct i2c_device *lark_i2c(struct lark *l, uint8_t address)
{
    return i2c_find(l->i2c, address);
}
void lark_pmu_key(struct lark *l, bool down) { l->onoff = down; }
void lark_usb_power(struct lark *l, bool on)
{
    l->usb = on;
    larkusb_cable(l->port, on);
}

static void schedule(struct lark *l, int ev, uint64_t at)
{
    l->at[ev] = at;
    l->m.next_event = NEVER;
    for (int i = 0; i < EVENTS; i++)
        if (l->at[i] < l->m.next_event)
            l->m.next_event = l->at[i];
}

void lark_board_timer(struct lark *l, uint64_t at, void (*tick)(struct lark *l))
{
    l->tick = tick;
    schedule(l, EV_BOARD, at);
}

/* The USB host's next turn: at once, but not while the bus is busy. */
static void usb_wake(struct usb_port *p)
{
    struct lark *l = p->owner;
    uint64_t at = l->m.now < p->busy ? p->busy : l->m.now + 1;
    if (p->turn && at < l->at[EV_USB])
        schedule(l, EV_USB, at);
}

/* The Bluetooth controller's next turn. */
static void bt_wake(struct machine *m)
{
    struct lark *l = (struct lark *)m;
    uint64_t at = larkbt_next(l->bt);
    schedule(l, EV_BT, at > m->now ? at : m->now + 1);
}

/* ---- clocks ---- */
#define RESET0      0x40000000u     /* 0: held in reset */
#define CLKEN0      0x40001004u
#define RESET1      0x40000004u
#define CLKEN1      0x40001008u
#define BT_RESET    (1u << 24)
#define BT_CLOCK    (0x1fu << 24)
#define PWRGATE     0x40004030u
#define BT_POWER    (3u << 27)
#define BT_POWER_ON (2u << 27)
#define BT_DOORBELL 0x40003010u
#define BT_IRQ_CLEAR 0x4000301cu
#define USB_CLOCK   (1u << 10)
#define USB_RESETS  (3u << 10)
#define PLL_HZ      192000000u
#define SYSCLK      0x40001000u
#define SYSCLK_BOOT 0x12u           /* the PLL / 2 */

static void clocks(struct lark *l)
{
    uint32_t v = R(l, SYSCLK), code = v >> 4 & 0xf;
    l->m.cpu_hz = (v & 7) != 2 ? CLK32M :
                  code == 0xe ? PLL_HZ / 3 * 2 : PLL_HZ / (code + 1);
    l->m.clock_changed = true;
}

/* ---- GPIO (0x40068000) ---- */
#define PIN_CTL(n)  (0x40068004u + 4 * (n))
#define PIN_FUNC    0x3fu
#define PIN_OUT_EN  (1u << 6)
#define PIN_EDGE_ON 0x2100000u
#define GPIO_OUT    0x40068200u
#define GPIO_SET    0x40068210u
#define GPIO_CLR    0x40068220u
#define GPIO_IN     0x40068230u
#define GPIO_PEND   0x40068240u
#define IRQ_GPIO    0x25

static void gpio_line(struct lark *l)
{
    irq_line(&l->m, IRQ_GPIO, R(l, GPIO_PEND) | R(l, GPIO_PEND + 4) | R(l, GPIO_PEND + 8));
}

void lark_pin_edge(struct lark *l, unsigned pin, bool rising)
{
    uint32_t ctl = R(l, PIN_CTL(pin)), trigger = ctl >> 21 & 7;
    if ((ctl & PIN_EDGE_ON) != PIN_EDGE_ON || !(trigger == 2 || trigger == (rising ? 0 : 1)))
        return;
    R(l, GPIO_PEND + pin / 32 * 4) |= 1u << pin % 32;
    gpio_line(l);
}

static uint32_t gpio_input(struct lark *l, unsigned port)
{
    uint32_t v = 0;
    for (unsigned pin = port * 32; pin < port * 32 + 32; pin++) {
        uint32_t ctl = R(l, PIN_CTL(pin));
        bool high = ctl & PIN_OUT_EN ? R(l, GPIO_OUT + port * 4) >> pin % 32 & 1 :
                    (int)pin == l->board->pin_te ? panel_in_blank(l->m.panel, l->m.now) :
                    l->board->pin(l, pin);
        v |= (uint32_t)high << pin % 32;
    }
    return v;
}

#define PWM(n, r)   (0x40060000u + ((n) << 8) + (r))
#define PWM_START   (3u << 3)
static void backlight(struct lark *l)
{
    unsigned n = l->board->pwm_backlight, pin = l->board->pin_backlight;
    uint32_t period = R(l, PWM(n, 0x14)), ctl = R(l, PIN_CTL(pin));
    bool pwm = (ctl & PIN_FUNC) == 0x32 && R(l, PWM(n, 0)) & PWM_START && period;
    l->m.brightness = pwm ? R(l, PWM(n, 0x18)) * 100 / period :
                      !(ctl & PIN_FUNC) && ctl & PIN_OUT_EN &&
                      R(l, GPIO_OUT + pin / 32 * 4) >> pin % 32 & 1 ? 100 : 0;
    if (l->m.brightness > 100)
        l->m.brightness = 100;
}

static void drive(struct lark *l, unsigned port, uint32_t pins, bool high)
{
    uint32_t *out = &R(l, GPIO_OUT + port * 4), was = *out;
    *out = high ? was | pins : was & ~pins;
    for (uint32_t changed = *out ^ was; changed; changed &= changed - 1) {
        unsigned pin = port * 32 + __builtin_ctz(changed);
        if ((int)pin == l->board->pin_panel_reset && !high)
            panel_reset(l->m.panel);
        else if ((int)pin == l->board->pin_backlight)
            backlight(l);
        else
            l->board->out(l, pin, high);
    }
}

static bool gpio_write(struct lark *l, uint32_t a, uint32_t v)
{
    unsigned port = (a & 0xf) >> 2;
    if (a >= GPIO_OUT && port > 2)
        return true;
    switch (a & ~0xfu) {
    case GPIO_SET: drive(l, port, v, true); return true;
    case GPIO_CLR: drive(l, port, v, false); return true;
    case GPIO_IN: return true;
    case GPIO_PEND:
        R(l, a) &= ~v;
        gpio_line(l);
        return true;
    }
    if (a == PIN_CTL((unsigned)l->board->pin_backlight)) {
        R(l, a) = v;
        backlight(l);
        return true;
    }
    return false;
}

/* The TE's edges, for as long as the panel refreshes */
static uint64_t next_te(struct lark *l)
{
    uint64_t period = l->board->te_period_us * US;
    uint64_t at = panel_te_at(l->m.panel);
    return (l->m.now + period - at) / period * period + at;
}

/* ---- DMA (0x4001c000) ---- */
#define DMA_PEND    0x4001c000u
#define DMA_IE      0x4001c004u
#define DMA(ch, r)  (0x4001c100u + 0x100u * (ch) + (r))
enum { CTL = 0, START = 4, SRC = 8, DST = 0x10, LEN = 0x18, REMAIN = 0x1c };
#define DMA_LINE_BYTES  0x4001cc00u
#define DMA_LINE_COUNT  0x4001cc04u
#define DMA_LINE_STRIDE 0x4001cc08u
enum { CH_LCD = 1, CH_PCM = 2, CH_SD = 3, CH_CAPTURE = 4, CHANNELS = 10 };
#define DMA_BOTH(ch) (0x10001u << (ch))     /* done and half */
#define IRQ_DMA0    0x1b

static void dma_line(struct lark *l)
{
    uint32_t on = R(l, DMA_PEND) & R(l, DMA_IE);
    for (unsigned ch = 0; ch < CHANNELS; ch++)
        irq_line(&l->m, IRQ_DMA0 + ch, on & DMA_BOTH(ch));
}

static void dma_done(struct lark *l, unsigned ch)
{
    R(l, DMA(ch, START)) = 0;
    R(l, DMA(ch, REMAIN)) = 0;
    R(l, DMA_PEND) |= DMA_BOTH(ch);
    dma_line(l);
}

/* ---- the DAC (0x4005c000) ---- */
#define AUDIO_PLL0  0x40000128u
#define AUDIO_PLL1  0x4000012cu
#define CLK_DAC     0x40001098u
#define CLK_DAC_PLL1 (1u << 8)      /* the DAC's clock divides PLL1 */
#define DAC_VOL_L   0x4005c02cu
#define DAC_VOL_R   0x4005c030u
#define DAC_ANALOG0 0x4005c03cu
#define DAC_MUTE    (1u << 5)
#define DAC_0DB     0xbf
#define DAC_FRAMES  1024u           /* what its own buffer holds */
#define ADC_DIGCTL  0x4005c100u     /* bits 12 to 15: its channels that run */
#define ADC_ON      0xf000u
#define ADC_TUNER   0xa             /* 1 and 3: left and right of the boards' tuner */
#define ADC_CH_DIGCTL(n) (0x4005c104u + 4 * (n))
#define ADC_CTL(n)  (0x4005c130u + 4 * (n))

/* The family (bit 3) of the audio PLL the DAC's clock divides */
static unsigned sample_rate(struct lark *l)
{
    uint32_t pll = R(l, CLK_DAC) & CLK_DAC_PLL1 ? R(l, AUDIO_PLL1) : R(l, AUDIO_PLL0);
    return pll & 8 ? 48000 : 44100;
}

/* An ADC channel's gain, as Rockbox's capture-lark.c sets it, in half dB. Its
 * default for the microphone is unity here: as loud as the source is. */
static float adc_gain(struct lark *l, unsigned channel)
{
    static const int8_t analog[16] = { -24, -18, -12, -6, 0, 6, 12, 15, 18, 21, 24, 27, 30, 33,
                                       36, 39 };
    enum { DEFAULT = 73, COARSE = 12, DIGITAL = 7 };
    uint32_t ctl = R(l, ADC_CTL(channel)), digital = R(l, ADC_CH_DIGCTL(channel)) & 15;
    int halves = analog[ctl >> 12 & 15] + COARSE * (ctl & 3) + DIGITAL * digital;
    return powf(10, (float)(halves - DEFAULT) / 40);
}

static void play(struct lark *l, const uint8_t *p, unsigned frames)
{
    struct machine *m = &l->m;
    int16_t out[512];
    float gain[2];
    for (unsigned c = 0; c < 2; c++) {
        int level = R(l, DAC_VOL_L + c * 4) & 0xff;
        gain[c] = R(l, DAC_ANALOG0) & DAC_MUTE ? 0 :
                  powf(10, (float)(level - DAC_0DB) * .375f / 20);
    }
    while (frames && m->audio) {
        unsigned n = frames < 256 ? frames : 256;
        memcpy(out, p, n * 4);
        for (unsigned i = 0; i < n * 2; i++) {
            float v = (float)out[i] * gain[i & 1];
            out[i] = v > 32767 ? 32767 : v < -32768 ? -32768 : (int16_t)lrintf(v);
        }
        m->audio(m->ctx, out, n, sample_rate(l));
        p += n * 4;
        frames -= n;
    }
}

static void dma_start(struct lark *l, unsigned ch)
{
    struct machine *m = &l->m;
    uint32_t src = R(l, DMA(ch, SRC)), dst = R(l, DMA(ch, DST)), n = R(l, DMA(ch, LEN));
    unsigned rate = sample_rate(l);
    uint8_t *p;

    switch (ch) {
    case CH_LCD: case CH_SD:        /* waits for its controller */
        return;
    case CH_PCM:
        if ((p = guest_ptr(m, src, n)))
            play(l, p, n / 4);
        if (l->dac_end < m->now)
            l->dac_end = m->now;
        l->dac_end += n / 4 * 1000000000ull / rate;
        /* the DMA is through once the last of it is in the DAC's buffer */
        uint64_t buffer = DAC_FRAMES * 1000000000ull / rate;
        schedule(l, EV_PCM, l->dac_end > m->now + buffer + 20 * US
                            ? l->dac_end - buffer : m->now + 20 * US);
        return;
    case CH_CAPTURE:
        p = guest_ptr(m, dst, n);
        /* 16 bits from each channel, without a pause when armed again in time */
        unsigned on = R(l, ADC_DIGCTL) >> 12 & 0xf, channels = __builtin_popcount(on);
        uint64_t from = m->now - l->adc_end < 1000 * US ? l->adc_end : m->now;
        rate = 44100;
        if (m->mic_on) {            /* the audio PLL's family, as the driver leaves it */
            rate = R(l, AUDIO_PLL0) & 8 ? 48000 : 44100;
            l->heard = (struct capture){ dst, n, from, channels, rate,
                                         adc_gain(l, __builtin_ctz(on)) };
        } else if (p) {
            if (on == ADC_TUNER)
                i2c_sound(l->i2c, from, p, n / 4, rate);
            else
                memset(p, 0, n);
            guest_wrote(m, dst, n);
        }
        l->adc_end = from + n / 2 / (channels ? channels : 2) * 1000000000ull / rate;
        schedule(l, EV_CAPTURE, l->adc_end);
        return;
    }
    machine_log(m, "dma: channel %u started, which nothing here uses", ch);
    dma_done(l, ch);
}

static bool dma_write(struct lark *l, uint32_t a, uint32_t v)
{
    unsigned ch = (a - DMA(0, 0)) >> 8;
    if (a == DMA_PEND || a == DMA_IE) {
        R(l, a) = a == DMA_PEND ? R(l, a) & ~v : v;
        dma_line(l);
        return true;
    }
    if (a < DMA(0, 0) || ch >= CHANNELS || (a & 0xff) != START)
        return false;
    bool was = R(l, a) & 1;
    R(l, a) = v & 1;
    if (v & 1 && !was) {
        dma_start(l, ch);
    } else if (!(v & 1)) {
        if (ch == CH_PCM) {
            schedule(l, EV_PCM, NEVER);
            l->dac_end = l->m.now;
        } else if (ch == CH_CAPTURE) {
            schedule(l, EV_CAPTURE, NEVER);
            l->heard.bytes = 0;
        }
    }
    return true;
}

/* ---- LCD controller (0x40064000) ---- */
#define LCD_CPU_CTL 0x4006401cu
#define LCD_DATA    0x40064020u
#define LCD_PENDING 0x40064048u
#define LCD_GO      (1u << 31)
#define LCD_DONE    (1u << 2)
#define LCD_FROM_DMA (1u << 30)         /* the bus takes pixels, whatever its mode says */
enum { LCD_COMMAND = 0x02, LCD_PARAM = 0x12, LCD_PIXEL = 0x30 };

static void lcd_data(struct lark *l, uint32_t v)
{
    uint8_t b[2] = { v >> 8, v };
    if (R(l, LCD_CPU_CTL) & LCD_FROM_DMA) {     /* measured: a command goes out as a pixel */
        panel_data(l->m.panel, b, 2);
        return;
    }
    switch (R(l, LCD_CPU_CTL) & 0x3e) {
    case LCD_COMMAND: panel_command(l->m.panel, v); break;
    case LCD_PARAM:
        panel_data(l->m.panel, b + 1, 1);
        schedule(l, EV_TE, next_te(l));     /* a new scroll moves it at once */
        break;
    case LCD_PIXEL: panel_data(l->m.panel, b, 2); break;
    }
}

static void lcd_frame(struct lark *l)
{
    uint32_t src = R(l, DMA(CH_LCD, SRC)), bytes = R(l, DMA_LINE_BYTES);
    uint32_t lines = R(l, DMA_LINE_COUNT), stride = R(l, DMA_LINE_STRIDE);
    uint8_t line[1024];

    if (bytes > sizeof line)
        bytes = sizeof line;
    for (uint32_t y = 0; y < lines; y++) {
        const uint8_t *p = guest_ptr(&l->m, src + y * stride, bytes);
        if (!p)
            break;
        for (uint32_t i = 0; i + 1 < bytes; i += 2) {
            line[i] = p[i + 1];
            line[i + 1] = p[i];
        }
        panel_data(l->m.panel, line, bytes);
    }
    /* measured: the TS28's frame in 14.4 ms */
    schedule(l, EV_LCD, l->m.now + 10 * US + lines * bytes * 375ull / 4);
}

/* ---- SD host 0 (0x40054000) ---- */
#define SD(r)       (0x40054000u + (r))
#define SD_STARTED  (1u << 7)
#define SD_NO_RSP   (1u << 4)
#define SD_DAT0     (1u << 7)
#define SD_ERRORS   0x17u
#define CLK_SD0     0x40001010u

/* A data command's blocks; the time they take */
static uint64_t sd_blocks(struct lark *l, unsigned index, uint32_t lba, bool write)
{
    uint32_t bytes = R(l, SD(0x2c)), blocks = R(l, SD(0x30));
    uint32_t at = R(l, DMA(CH_SD, write ? SRC : DST));
    uint8_t *p = guest_ptr(&l->m, at, bytes * blocks);
    struct sdcard *c = l->m.card;
    uint32_t i = 0;

    if (!p || !(R(l, DMA(CH_SD, START)) & 1)) {
        machine_log(&l->m, "sd: command %u without a buffer (%08x)", index, at);
        return NEVER;
    }
    if (bytes != SD_BLOCK) {        /* CMD6's status: high speed is on */
        memset(p, 0, bytes * blocks);
        if (index == 6 && bytes > 16)
            p[16] = 1;
        i = blocks;
    }
    for (; i < blocks; i++)
        if (!(write ? sdcard_write(c, lba + i, p + i * SD_BLOCK)
                    : sdcard_read(c, lba + i, p + i * SD_BLOCK)))
            return NEVER;
    if (!write)
        guest_wrote(&l->m, at, bytes * blocks);
    /* measured: 2.3 MB/s in, 0.65 MB/s out */
    return bytes * blocks * (write ? 1540ull : 435ull);
}

static void sd_command(struct lark *l, uint32_t ctl)
{
    unsigned index = R(l, SD(0x0c)) & 63, clk = R(l, CLK_SD0);
    uint32_t arg = R(l, SD(0x10)), r[4] = { 0 };
    uint64_t hz = (clk & 1u << 8 ? PLL_HZ : clk & 1u << 6 ? CLK32M / 128 : CLK32M) /
                  ((clk & 0x3f) + 1);
    uint64_t takes = 100ull * 1000000000u / hz;
    enum sd_response kind = l->m.card ? sdcard_command(l->m.card, index, arg, r)
                                      : index ? SD_NO_REPLY : SD_NONE;

    R(l, SD(8)) &= ~SD_ERRORS;
    if (kind == SD_NO_REPLY) {
        R(l, SD(8)) |= SD_NO_RSP;
    } else if (kind == SD_LONG) {
        for (int i = 0; i < 4; i++)
            R(l, SD(0x14 + 4 * i)) = r[3 - i];
    } else if (kind == SD_SHORT) {
        R(l, SD(0x14)) = r[0] << 8 | 1;
        R(l, SD(0x18)) = r[0] >> 24 | index << 8;
    }
    if (ctl & 1u << 6 && kind == SD_SHORT) {
        uint64_t data = sd_blocks(l, index, arg, (ctl & 7) == 5);
        if (data == NEVER)          /* the driver gives up on it */
            return;
        takes += data;
    }
    schedule(l, EV_SD, l->m.now + takes);
}

static void sd_done(struct lark *l)
{
    if (R(l, SD(4)) & 1u << 6 && R(l, DMA(CH_SD, START)) & 1)
        dma_done(l, CH_SD);
    R(l, SD(4)) &= ~SD_STARTED;
}

/* ---- I2C 0 (0x40048000) ---- */
/* A transfer has no events: how far it is follows from the time. Bytes for
 * the chip are handed over as they are written. */
#define I2C(r)      (0x40048000u + (r))
enum { FS_DONE = 1, FS_NACK = 2, FS_RX_EMPTY = 4, FS_TX_DONE = 16, FS_TX_FULL = 32 };

static unsigned i2c_past(struct lark *l)    /* bytes over the wire so far */
{
    uint64_t byte = 9ull * 16 * R(l, I2C(4)) * 1000 / (CLK32M / 1000000);
    if (l->i2c_from == NEVER)
        return 0;
    return byte ? (l->m.now - l->i2c_from) / byte : ~0u;
}

static void i2c_byte(struct lark *l, uint8_t v)
{
    if (l->i2c_from == NEVER) {
        if (l->i2c_queued < sizeof l->i2c_fifo)
            l->i2c_fifo[l->i2c_queued++] = v;
        return;
    }
    if (l->talking)
        l->talking->write(l->talking, v);
    l->i2c_moved++;
}

static void i2c_go(struct lark *l)
{
    if (!l->i2c_queued)
        return;
    l->i2c_from = l->m.now;
    l->i2c_moved = 0;
    l->talking = i2c_start(l->i2c, l->i2c_fifo[0]);
    l->i2c_nack = !l->talking;
    for (unsigned i = 1; i < l->i2c_queued; i++)
        i2c_byte(l, l->i2c_fifo[i]);
}

static uint32_t i2c_status(struct lark *l)
{
    unsigned past = i2c_past(l), length = R(l, I2C(0x24)) & 0xff;
    bool read = l->i2c_fifo[0] & 1;
    uint32_t v = 0;
    if (l->i2c_from == NEVER)
        return FS_RX_EMPTY | (l->i2c_queued >= 8 ? FS_TX_FULL : 0);
    if (l->i2c_nack)
        return FS_RX_EMPTY | (past ? FS_NACK | FS_DONE : 0);
    if (!read || l->i2c_moved >= length || past < l->i2c_moved + 2)
        v |= FS_RX_EMPTY;
    if (!read && l->i2c_moved >= past + 8)
        v |= FS_TX_FULL;
    if (past > length && (read || l->i2c_moved >= length))
        v |= FS_DONE | (read ? 0 : FS_TX_DONE);
    return v;
}

static bool i2c_write(struct lark *l, uint32_t a, uint32_t v)
{
    switch (a) {
    case I2C(8): R(l, a) &= ~v; return true;
    case I2C(0x10): i2c_byte(l, v); return true;
    case I2C(0x18): i2c_go(l); return true;
    case I2C(0x1c):                         /* the FIFOs' reset is over at once */
        if (v & 6) {
            l->i2c_queued = 0;
            l->i2c_from = NEVER;
        }
        return true;
    }
    return false;
}

/* ---- timer 1, watchdog and RTC (0x4000c000) ---- */
#define TIMER_CTL   0x4000c120u
#define TIMER_LOAD  0x4000c124u
#define TIMER_COUNT 0x4000c128u
enum { T_EXPIRED = 1, T_IRQ = 2, T_RELOAD = 4, T_EN = 32 };
#define IRQ_TIMER1  3
#define WDT_CTL     0x4000c020u
#define WDT_ON      (1u << 4)
#define BOOT_MODE   0x4000c03cu
#define BOOT_ADFU   0x42520100u
#define RTC_CTL     0x4000c000u
#define RTC_RUN     (1u << 4)
#define RTC_MS      0x4000c014u
#define RTC_DHMS    0x4000c018u
#define RTC_YMD     0x4000c01cu
#define RTC_CLK     0x4000c1d0u

static uint64_t timer_period(struct lark *l)
{
    return R(l, TIMER_LOAD) * 125ull / 4 + 1;       /* 32 MHz */
}

static void timer_line(struct lark *l)
{
    uint32_t c = R(l, TIMER_CTL);
    irq_line(&l->m, IRQ_TIMER1, c & T_EXPIRED && c & T_IRQ);
}

static void timer_write(struct lark *l, uint32_t v)
{
    uint32_t was = R(l, TIMER_CTL);
    R(l, TIMER_CTL) = (v & ~T_EXPIRED) | (was & ~v & T_EXPIRED);
    if (!(v & T_EN))
        schedule(l, EV_TIMER, NEVER);
    else if (!(was & T_EN))
        schedule(l, EV_TIMER, l->m.now + timer_period(l));
    timer_line(l);
}

static void timer_expired(struct lark *l)
{
    R(l, TIMER_CTL) |= T_EXPIRED;
    if (R(l, TIMER_CTL) & T_RELOAD)
        schedule(l, EV_TIMER, l->m.now + timer_period(l));
    timer_line(l);
}

/* A reset lands in USB download mode when the boot mode word asks for it. */
static enum stop_reason reset_to(struct lark *l, enum stop_reason otherwise)
{
    return R(l, BOOT_MODE) == BOOT_ADFU ? STOP_DOWNLOAD_MODE : otherwise;
}

static void watchdog_write(struct lark *l, uint32_t v)
{
    unsigned period = v >> 1 & 7;
    uint32_t was = R(l, WDT_CTL);
    R(l, WDT_CTL) = v & ~1u;
    if (!(v & WDT_ON))
        schedule(l, EV_WATCHDOG, NEVER);
    else if (period == 7)
        l->m.stop = reset_to(l, STOP_REBOOT);
    else if (v & 1 || (v ^ was) & 0x1e)
        schedule(l, EV_WATCHDOG, l->m.now + (176 * MS << period));
}

static uint32_t rtc_read(struct lark *l, uint32_t a)
{
    if (!(R(l, RTC_CTL) & RTC_RUN))
        return R(l, a);
    if (a == RTC_MS)
        return l->m.now / (10 * MS) % 100;
    time_t t = l->m.wall_epoch + l->rtc_offset + (int64_t)(l->m.now / 1000000000u);
    struct tm tm;
    gmtime_r(&t, &tm);
    return a == RTC_DHMS ? tm.tm_hour << 16 | tm.tm_min << 8 | tm.tm_sec
                         : (tm.tm_year - 100) << 16 | (tm.tm_mon + 1) << 8 | tm.tm_mday;
}

static void rtc_control(struct lark *l, uint32_t v)
{
    if (v & RTC_RUN && l->rtc_set) {
        uint32_t t = R(l, RTC_DHMS), d = R(l, RTC_YMD);
        struct tm tm = {
            .tm_sec = t & 63, .tm_min = t >> 8 & 63, .tm_hour = t >> 16 & 31,
            .tm_mday = d & 31, .tm_mon = (int)(d >> 8 & 15) - 1,
            .tm_year = (d >> 16 & 127) + 100,
        };
        l->rtc_offset = (int64_t)timegm(&tm) - l->m.wall_epoch -
                        (int64_t)(l->m.now / 1000000000u);
        l->rtc_set = false;
    }
    R(l, RTC_CTL) = v & ~1u;
}

static bool timers_write(struct lark *l, uint32_t a, uint32_t v)
{
    switch (a) {
    case TIMER_CTL: timer_write(l, v); return true;
    case WDT_CTL: watchdog_write(l, v); return true;
    case RTC_CTL: rtc_control(l, v); return true;
    case RTC_DHMS: case RTC_YMD: l->rtc_set = true; return false;
    }
    return false;
}

/* ---- PMU (0x40004000) ---- */
#define PMU_DET     0x40004010u
#define PMU_TICK8   (1u << 12)
#define PMU_KEY     0x40004108u
#define PMU_OFF     0x4000410cu
#define PMU_WAKE_PD 0x40004114u
#define PMU_COUNT8  0x40004118u
#define PMU_ADC     0x40004210u
#define PMU_ADC_PEND 0x40004208u
#define EFUSE_CTL   0x40008000u
#define EFUSE_KEY   0x4000800cu
#define CACHE_XIP   0x40014004u
#define CACHE_PSRAM 0x40018004u

/* ---- the bus ---- */
static uint32_t read_word(struct lark *l, uint32_t a)
{
    if (a - WINDOW_BASE < WINDOW_SIZE) {
        uint32_t at = a - WINDOW_BASE + R(l, 0x40010314u), v = ~0u;
        if (at <= l->nor_size - 4)
            memcpy(&v, l->nor + at, 4);
        return v;
    }
    switch (a) {
    case PMU_DET: return R(l, a) | PMU_TICK8 | l->usb;
    case PMU_KEY: return l->onoff << 17;
    case PMU_COUNT8:                        /* 8.283 Hz, from its RC oscillator */
        return 1u << 26 | (uint32_t)(1 + l->m.now / 1000 * 8283 / 1000000000u);
    case PMU_ADC_PEND: return ~0u;
    case GPIO_IN: case GPIO_IN + 4: case GPIO_IN + 8:
        return gpio_input(l, (a - GPIO_IN) / 4);
    case I2C(0x14): {
        uint8_t v = l->talking ? l->talking->read(l->talking) : 0xff;
        l->i2c_moved++;
        return v;
    }
    case I2C(0x20): return i2c_status(l);
    case SD(8): return R(l, a) | SD_DAT0;
    case RTC_MS: case RTC_DHMS: case RTC_YMD: return rtc_read(l, a);
    case TIMER_COUNT:
        return l->at[EV_TIMER] == NEVER ? 0 : (l->at[EV_TIMER] - l->m.now) * 4 / 125;
    }
    if (a - PMU_ADC < 16 * 4)
        return l->board->adc(l, (a - PMU_ADC) / 4);
    return R(l, a);
}

static uint32_t io_read(struct machine *m, uint32_t a, unsigned size)
{
    if (a - USB_BASE < LARKUSB_SIZE)
        return larkusb_read(((struct lark *)m)->port, a - USB_BASE, size);
    uint32_t v = read_word((struct lark *)m, a & ~3u) >> (a & 3) * 8;
    return size == 4 ? v : v & ((1u << size * 8) - 1);
}

static void write_word(struct lark *l, uint32_t a, uint32_t v)
{
    if (a - IO_BASE >= IO_SIZE)             /* the flash's window */
        return;
    switch (a >> 12) {
    case 0x4000c: if (timers_write(l, a, v)) return; break;
    case 0x4001c: if (dma_write(l, a, v)) return; break;
    case 0x40048: if (i2c_write(l, a, v)) return; break;
    case 0x40068: if (gpio_write(l, a, v)) return; break;
    }
    switch (a) {
    case SYSCLK:
        R(l, a) = v;
        clocks(l);
        return;
    case RESET0: case CLKEN0:
        R(l, a) = v;
        larkusb_power(l->port, R(l, CLKEN0) & USB_CLOCK, (R(l, RESET0) & USB_RESETS) == USB_RESETS);
        return;
    case RESET1: case CLKEN1: case PWRGATE:
        R(l, a) = v;
        larkbt_run(l->bt, R(l, RESET1) & BT_RESET && (R(l, CLKEN1) & BT_CLOCK) == BT_CLOCK &&
                          (R(l, PWRGATE) & BT_POWER) == BT_POWER_ON);
        return;
    case BT_DOORBELL:
        R(l, a) = v;
        if (v & 1)
            larkbt_doorbell(l->bt);
        return;
    case BT_IRQ_CLEAR:
        larkbt_clear_irq(l->bt);
        return;
    case CACHE_XIP: case CACHE_PSRAM:       /* done at once */
    case EFUSE_CTL: case EFUSE_KEY:
        return;
    case PMU_DET: case PMU_WAKE_PD:
        R(l, a) &= ~v;
        return;
    case PMU_OFF:
        l->m.stop = STOP_POWER_OFF;
        return;
    case ADC_DIGCTL:
        R(l, a) = v;
        l->m.mic_on = v & ADC_ON && (v & ADC_ON) != ADC_TUNER << 12;
        return;
    case LCD_DATA:
        lcd_data(l, v);
        return;
    case LCD_PENDING:
        R(l, a) &= ~v;
        return;
    case LCD_CPU_CTL:
        R(l, a) = v & ~LCD_GO;
        if (v & LCD_GO)
            lcd_frame(l);
        return;
    case SD(4): {
        bool was = R(l, a) & SD_STARTED;
        R(l, a) = v;
        if (v & SD_STARTED && !was)
            sd_command(l, v);
        else if (!(v & SD_STARTED))
            schedule(l, EV_SD, NEVER);
        return;
    }
    }
    R(l, a) = v;
    if (a - PWM(0, 0) < 0x1000)
        backlight(l);
}

static void io_write(struct machine *m, uint32_t a, uint32_t v, unsigned size)
{
    struct lark *l = (struct lark *)m;
    if (a - USB_BASE < LARKUSB_SIZE) {
        larkusb_write(l->port, a - USB_BASE, v, size);
        return;
    }
    if (size != 4) {
        uint32_t shift = (a & 3) * 8, mask = ((1u << size * 8) - 1) << shift;
        v = (read_word(l, a & ~3u) & ~mask) | (v << shift & mask);
    }
    write_word(l, a & ~3u, v);
}

static void run_events(struct machine *m)
{
    struct lark *l = (struct lark *)m;
    for (int ev = 0; ev < EVENTS; ev++) {
        if (l->at[ev] > m->now)
            continue;
        schedule(l, ev, NEVER);
        switch (ev) {
        case EV_LCD:
            R(l, LCD_PENDING) |= LCD_DONE;
            dma_done(l, CH_LCD);
            break;
        case EV_PCM: dma_done(l, CH_PCM); break;
        case EV_CAPTURE:
            if (l->heard.bytes)
                capture_done(m, &l->heard);
            dma_done(l, CH_CAPTURE);
            break;
        case EV_SD: sd_done(l); break;
        case EV_TE:
            if (panel_in_blank(m->panel, m->now))
                lark_pin_edge(l, l->board->pin_te, true);
            schedule(l, EV_TE, next_te(l));
            break;
        case EV_TIMER: timer_expired(l); break;
        case EV_WATCHDOG: m->stop = reset_to(l, STOP_WATCHDOG); break;
        case EV_BOARD: l->tick(l); break;
        case EV_USB: {
            struct usb_port *p = larkusb_port(l->port);
            if (p->turn)
                schedule(l, EV_USB, p->turn(p->host, m->now));
            break;
        }
        case EV_BT:
            larkbt_turn(l->bt);
            bt_wake(m);
            break;
        }
    }
}

static void key(struct machine *m, const char *name, bool down)
{
    struct lark *l = (struct lark *)m;
    if (!strcmp(name, "usb"))
        lark_usb_power(l, down);
    else
        l->board->key(l, name, down);
}

/* RAM keeps what it held: the dev builds' log is in it. */
static void reset(struct machine *m)
{
    struct lark *l = (struct lark *)m;
    memset(l->io, 0, sizeof l->io);
    for (int i = 0; i < EVENTS; i++)
        l->at[i] = NEVER;
    memset(m->irq_level, 0, sizeof m->irq_level);
    m->stop = RUNNING;
    m->brightness = 0;
    l->i2c_from = NEVER;
    l->i2c_queued = 0;
    l->dac_end = 0;
    l->adc_end = 0;
    l->heard.bytes = 0;
    m->mic_on = false;
    panel_reset(m->panel);
    larkusb_power(l->port, false, false);
    larkusb_reset(l->port);
    larkbt_run(l->bt, false);
    if (larkusb_port(l->port)->turn)
        schedule(l, EV_USB, m->now + 1);

    /* As the boot chain leaves it */
    R(l, SYSCLK) = SYSCLK_BOOT;
    R(l, EFUSE_CTL) = 3;            /* loaded and readable, all 0 */
    R(l, RTC_CTL) = RTC_RUN;
    R(l, RTC_CLK) = 0xcc1;
    clocks(l);
    watchdog_write(l, WDT_ON | 6 << 1 | 1);
    schedule(l, EV_TE, next_te(l));

    /* The rescue stub first, if the flash has it (a release package leaves it
     * out): word 0 is the stack, word 1 the start. */
    const uint8_t *start = l->nor + XIP_NOR;
    if (memcmp(start + 8, "RBRS", 4)) {
        start += STUB_SIZE;
        m->vtor = XIP_BASE + STUB_SIZE;
    } else {
        m->vtor = XIP_BASE;
    }
    memcpy(&m->sp, start, 4);
    memcpy(&m->entry, start + 4, 4);
}

static void free_machine(struct machine *m)
{
    struct lark *l = (struct lark *)m;
    panel_free(m->panel);
    sdcard_free(m->card);
    free(m->ram);
    free(m->ram2);
    free(l->nor);
    i2c_free(l->i2c);
    free(l->port);
    larkbt_free(l->bt);
    free(l);
}

struct lark *lark_new(const struct lark_board *board, uint8_t *flash,
                      uint32_t flash_size, struct sdcard *card)
{
    struct lark *l = calloc(1, sizeof *l);
    struct machine *m = &l->m;
    l->board = board;
    l->nor = flash;
    l->nor_size = flash_size;
    m->ram = calloc(1, PSRAM_SIZE);
    m->ram_base = PSRAM_BASE;
    m->ram_size = PSRAM_SIZE;
    m->ram_alias = PSRAM_VIEW;
    m->ram2 = calloc(1, SRAM_SIZE);
    m->ram2_base = SRAM_BASE;
    m->ram2_size = SRAM_SIZE;
    m->flash = flash + XIP_NOR;
    m->flash_base = XIP_BASE;
    m->flash_size = XIP_SIZE;
    m->lr = 0xffffffffu;
    m->cpuid = 0x410fc241u;
    /* The boot ROM's size isn't known. It is at least this: its routine that
     * reads the eFuses starts at 0xb0c. */
    m->rom_size = 0x1000;
    m->irqs = 64;
    m->systick_ref_hz = CLK32M;
    m->io_base = IO_BASE;
    m->io_size = IO_SIZE;
    m->io2_base = WINDOW_BASE;
    m->io2_size = WINDOW_SIZE;
    m->io_read = io_read;
    m->io_write = io_write;
    m->run_events = run_events;
    m->reset = reset;
    m->free = free_machine;
    m->key = key;
    m->panel = panel_new(&m->now, board->width, board->height, 0, 0, false);
    m->panel->te_scrolls = true;
    m->panel->te_period_ns = board->te_period_us * US;
    m->panel->te_high_ns = board->te_high_us * US;
    m->card = card;
    l->port = larkusb_new(m, IRQ_USB, usb_wake);
    m->usb = larkusb_port(l->port);
    m->usb->owner = l;
    larkbt_files(flash, flash_size);
    l->bt = larkbt_new(m, IRQ_BT, bt_wake);
    m->bt = larkbt_controller(l->bt);
    reset(m);
    return l;
}

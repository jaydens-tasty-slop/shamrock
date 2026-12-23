/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Registers not handled below hold what was written to them, which is all
 * the drivers ask of most. Addresses and meanings: Rockbox's sl6801.h and
 * the drivers beside it. */
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "panel.h"
#include "sdcard.h"
#include "sl6801.h"

#define RAM_BASE    0x00800000u
#define RAM_SIZE    0x00080000u
#define FLASH_BASE  0x00c00000u
#define IO_BASE     0x40000000u
#define IO_SIZE     0x000e0000u
#define NOR_BASE    0x30000000u
#define NOR_SIZE    0x800u

#define US 1000ull
#define MS 1000000ull

enum { EV_LCD, EV_DAC, EV_ADC, EV_PMU, EV_SLOW_CLOCK, EV_WATCHDOG, EV_SD,
       EV_I2C,       EV_KEY_LONG, EVENTS };

struct sl6801 {
    struct machine m;               /* first: the core's view */
    const struct sl6801_board *board;
    uint32_t io[IO_SIZE / 4], nor[NOR_SIZE / 4];
    uint64_t at[EVENTS];
    uint8_t pmu[256];
    uint32_t keys;
    struct i2c_device *i2c, *talking;   /* on the bus; answered the START */
    uint32_t sd_lba, sd_flags;      /* the data command under way */
    bool pmu_key_down;
    uint64_t dac_end;               /* when the DAC's FIFO last ran dry */
    int64_t rtc_offset;             /* s, from the wall clock */
    uint32_t rtc_time;              /* written, waiting for the date */
};

#define R(s, a) ((s)->io[((a) - IO_BASE) >> 2])

struct machine *sl6801_machine(struct sl6801 *s) { return &s->m; }
uint32_t *sl6801_keys(struct sl6801 *s) { return &s->keys; }
void sl6801_attach_i2c(struct sl6801 *s, struct i2c_device *d) { s->i2c = d; }
struct i2c_device *sl6801_i2c(struct sl6801 *s) { return s->i2c; }

static void schedule(struct sl6801 *s, int ev, uint64_t at)
{
    s->at[ev] = at;
    s->m.next_event = NEVER;
    for (int i = 0; i < EVENTS; i++)
        if (s->at[i] < s->m.next_event)
            s->m.next_event = s->at[i];
}

/* ---- clocks ---- */
#define PLL2        0x40080000u
#define AUDIO_PLL0  0x40080010u
#define CLK_CPU     0x40080040u
#define CLK_NOR     0x400800a0u

static void clocks(struct sl6801 *s)
{
    uint32_t pll = R(s, PLL2), cpu = R(s, CLK_CPU), nor = R(s, CLK_NOR);
    uint32_t div = pll & 0xf ? pll & 0xf : 1;
    uint32_t pll_hz = 48000000u * ((pll >> 8) & 0xff) / div;
    s->m.cpu_hz = (cpu & 3) == 1 ? pll_hz / (((cpu >> 2) & 0xf) + 1) : 24000000u;
    uint32_t nor_hz = ((nor >> 4) & 3) == 3 ? pll_hz : 288000000u;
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
#define LCD_FIFO    0x40095030u
#define DAC_FIFO    0x4000910cu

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

static unsigned sample_rate(struct sl6801 *s)
{
    static const unsigned rates[16] = { 8000, 12000, 11025, 16000, 24000, 22050,
        32000, 48000, 44100, 96000, 88200, 192000, 176400 };
    unsigned r = rates[(R(s, 0x40009100u) >> 8) & 0xf];
    return r ? r : 44100;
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
        unsigned rate = sample_rate(s);
        /* the DAC's FIFO lasts ~145 us past the end of a transfer */
        uint64_t from = m->now - s->dac_end < 145 * US ? s->dac_end : m->now;
        if (p && m->audio)
            m->audio(m->ctx, (const int16_t *)(const void *)p, n / 4, rate);
        s->dac_end = from + n / 4 * 1000000000ull / rate;
        schedule(s, EV_DAC, s->dac_end);
    } else if (dst != LCD_FIFO && control & DMA_DST_MEM) {
        uint8_t *to = guest_ptr(m, dst, n);         /* recording: silence */
        if (to) {
            memset(to, 0, n);
            guest_wrote(m, dst, n);
        }
        schedule(s, EV_ADC, m->now + n / 4 * 1000000000ull / sample_rate(s));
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

/* ---- LCD controller (0x40095000) ---- */
#define CLK_LCD     0x4008010cu
#define LCD_STATUS  0x40095014u
#define LCD_DONE    0x80000000u
#define LCD_BUSY    0x60000000u
#define LCD_CONTROL 0x40095020u

static void lcd_start(struct sl6801 *s, uint32_t control)
{
    struct panel *p = s->m.panel;
    uint32_t n = R(s, 0x40095028u) + 1;
    int ch;

    if (!(control & 8))
        panel_command(p, R(s, 0x40095024u));
    if (control & 4 || !(control & 2)) {
        R(s, LCD_STATUS) |= LCD_DONE;
        return;
    }
    ch = dma_channel(s, 8, LCD_FIFO);
    if (ch < 0) {
        uint32_t v = R(s, LCD_FIFO);
        uint8_t b[4] = { v, v >> 8, v >> 16, v >> 24 };
        panel_data(p, b, n < 4 ? n : 4);
        R(s, LCD_STATUS) |= LCD_DONE;
        return;
    }
    const uint8_t *from = guest_ptr(&s->m, R(s, DMA(ch, 4)), n);
    if (from)
        panel_data(p, from, n);
    R(s, LCD_STATUS) |= LCD_BUSY;
    /* measured: the YP3's frame in 5.2 ms with the 96 MHz divided by 6 */
    schedule(s, EV_LCD, s->m.now + n * 127ull * (((R(s, CLK_LCD) >> 8) & 0xf) + 1) / 6);
}

static void lcd_done(struct sl6801 *s)
{
    int ch = dma_channel(s, 8, LCD_FIFO);
    R(s, LCD_STATUS) = (R(s, LCD_STATUS) & ~LCD_BUSY) | LCD_DONE;
    if (ch >= 0)
        dma_done(s, ch);
}

/* ---- SD controller (0x40003000) ---- */
#define SD(r)       (0x40003000u + (r))
#define SD_CMD_DONE (1u << 2)
#define SD_DATA_DONE (1u << 3)
#define SD_TIMEOUT  (1u << 8)
#define SD_AUTOSTOP (1u << 14)



static void sd_command(struct sl6801 *s, uint32_t v)
{
    uint32_t r[4] = { 0 };
    unsigned index = v & 63;
    enum sd_response kind;

    R(s, SD(4)) = v & ~0x80000000u;
    if (v & (1u << 21))                 /* the controller's own clock only */
        return;
    kind = s->m.card ? sdcard_command(s->m.card, index, R(s, SD(8)), r)
                     : index ? SD_NO_REPLY : SD_NONE;
    if (kind == SD_NO_REPLY) {
        R(s, SD(0x34)) |= SD_TIMEOUT | SD_CMD_DONE;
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
    switch (a) {
    case SD(0x00):
        R(s, a) = v & ~7u;              /* the reset bits clear themselves */
        if (v & 7) {
            R(s, SD(0x34)) = 0;
            schedule(s, EV_SD, NEVER);
        }
        return true;
    case SD(0x04):
        if (v >> 31)
            sd_command(s, v);
        return true;
    case SD(0x34): case SD(0x8c):
        R(s, a) &= ~v;
        return true;
    case SD(0x84):
        sd_dma(s);
        return true;
    }
    return false;
}

/* ---- PMU: an 8-bit register file behind a bridge (0x40085100) ---- */
#define P(r)        (0x40085000u + (r))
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
    if (reg == 0x20 && v & 0x80)
        s->m.stop = s->pmu[0x00] & 1 && s->pmu[0x23] >> 6 == 3
                    ? STOP_DOWNLOAD_MODE : STOP_REBOOT;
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
    switch (a) {
    case P(0x04): rtc_write(s, v); return true;
    case P(0x08): s->rtc_time = v; return true;
    case P(0x104):
        R(s, a) = v;
        if (v & PMU_START)
            schedule(s, EV_PMU, s->m.now + 400 * US);
        return true;
    case P(0x80):                       /* count the slow oscillator */
        R(s, a) = v;
        if (v >> 31)
            schedule(s, EV_SLOW_CLOCK, s->m.now + 19 * MS);
        return true;
    case P(0x98):                       /* core LDO: ready when on */
        v &= ~0x82000000u;
        if (v & 0x10000)
            v |= 0x02000000u;
        if (!(v & 0x80000))
            v &= ~0x20000000u;
        R(s, a) = v;
        return true;
    case P(0xd0):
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

static bool gpio_write(struct sl6801 *s, uint32_t a, uint32_t v)
{
    if (a == 0x40081290u || a == 0x40081294u) {
        R(s, a) = a == 0x40081294u ? R(s, a) & ~v : v;
        irq_line(&s->m, 3, R(s, 0x40081294u) & R(s, 0x40081290u) & 4);
        return true;
    }
    return false;
}

/* ---- I2C (0x40089000) ---- */
#define I2C(r)      (0x40089000u + (r))
#define I2C_GO      0x80000000u
#define I2C_NACK    (1u << 15)
enum { I2C_START = 1, I2C_READ = 2, I2C_STOP = 8 };

static void i2c_command(struct sl6801 *s, uint32_t v)
{
    uint8_t byte = R(s, I2C(8));
    unsigned bits = v & (I2C_START | I2C_READ) || s->talking ? 9 : 1;

    R(s, I2C(4)) = v;
    if (v & I2C_START) {
        struct i2c_device *d = s->i2c;
        s->talking = d && d->address == byte >> 1 && d->start(d, byte & 1) ? d : NULL;
        if (!s->talking)
            R(s, I2C(0x10)) |= I2C_NACK;
    } else if (v & I2C_READ) {
        R(s, I2C(0xc)) = s->talking ? s->talking->read(s->talking) : 0xff;
    } else if (s->talking) {            /* else a STOP alone, after a NACK */
        s->talking->write(s->talking, byte);
    }
    if (v & I2C_STOP)
        s->talking = NULL;
    schedule(s, EV_I2C, s->m.now +
             bits * 1000000000ull / (24000000u >> ((R(s, I2C(0)) & 0xf) + 1)));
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
    case P(0x04): return rtc_read(s, true);
    case P(0x08): return rtc_read(s, false);
    case 0x40081010u: case 0x40081050u: case 0x40081090u: case 0x400810d0u:
        return gpio_input(s, (a - 0x40081000u) / 0x40);
    case 0x40096024u: case 0x40096034u:
        return s->board->adc(s, (a - 0x40096024u) / 0x10);
    }
    return R(s, a);
}

static uint32_t io_read(struct machine *m, uint32_t a, unsigned size)
{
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
    switch (a >> 12) {
    case 0x40001: if (dma_write(s, a, v)) return; break;
    case 0x40003: if (sd_write(s, a, v)) return; break;
    case 0x40081: if (gpio_write(s, a, v)) return; break;
    case 0x40085: if (pmu_block_write(s, a, v)) return; break;
    }
    switch (a) {
    case PLL2: case CLK_CPU: case CLK_NOR:
        R(s, a) = v;
        clocks(s);
        return;
    case AUDIO_PLL0:
        R(s, a) = v >> 30 ? v | 1u << 28 : v & ~(1u << 28);
        return;
    case 0x40009114u:                   /* the DAC's handshake */
        R(s, a) = v & ~2u;
        return;
    case LCD_STATUS:
        R(s, a) &= ~(v & LCD_DONE);
        return;
    case LCD_CONTROL:
        R(s, a) = v & ~1u;
        if (v & 1)
            lcd_start(s, v);
        return;
    case 0x40081034u: case 0x40081038u: case 0x40081074u: case 0x40081078u:
    case 0x400810b4u: case 0x400810b8u: case 0x400810f4u: case 0x400810f8u: {
        unsigned bank = (a - 0x40081000u) / 0x40;       /* output latches */
        bool high = (a & 0x3f) == 0x34;
        if (bank == 1 && !high && v & (1u << 10))
            panel_reset(s->m.panel);
        if (s->board->out)
            s->board->out(s, bank, v, high);
        return;
    }
    case 0x40083010u: case 0x40083018u: /* watchdog feed and enable */
        R(s, a) = v;
        schedule(s, EV_WATCHDOG, R(s, 0x40083018u) & 1 ? s->m.now + 16000 * MS
                                                       : NEVER);
        return;
    case 0x40084084u: {                 /* the backlight's PWM */
        uint32_t period = v >> 16;
        R(s, a) = v;
        s->m.brightness = period ? (v & 0xffff) * 100 / period : 0;
        return;
    }
    case I2C(0):
        R(s, a) = v & ~I2C_GO;          /* its reset is over at once */
        return;
    case I2C(4):
        if (v & I2C_GO)
            i2c_command(s, v);
        return;
    case I2C(0x10):
        R(s, a) &= ~v;
        return;
    }
    R(s, a) = v;
}

static void io_write(struct machine *m, uint32_t a, uint32_t v, unsigned size)
{
    struct sl6801 *s = (struct sl6801 *)m;
    if (size != 4) {                    /* byte registers: the USB block */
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
            if ((ch = dma_channel(s, 4, 0x4000920cu)) >= 0)
                dma_done(s, ch);
            break;
        case EV_PMU: pmu_done(s); break;
        case EV_SLOW_CLOCK:
            R(s, P(0x80)) &= ~0x80000000u;
            R(s, P(0x84)) = 0xd1dd;
            break;
        case EV_WATCHDOG: m->stop = STOP_WATCHDOG; break;
        case EV_SD: sd_done(s); break;
        case EV_I2C: R(s, I2C(4)) &= ~(I2C_GO | I2C_START | I2C_STOP); break;
        case EV_KEY_LONG: pmu_event(s, 0x31, 0x20); break;
        }
    }
}

static void key(struct machine *m, const char *name, bool down)
{
    struct sl6801 *s = (struct sl6801 *)m;
    s->board->key(s, name, down);
}

static void reset(struct machine *m)
{
    struct sl6801 *s = (struct sl6801 *)m;
    memset(m->ram, 0, m->ram_size);
    memset(s->io, 0, sizeof s->io);
    memset(s->nor, 0, sizeof s->nor);
    for (int i = 0; i < EVENTS; i++)
        s->at[i] = NEVER;
    m->next_event = NEVER;
    memset(m->irq_level, 0, sizeof m->irq_level);
    m->stop = RUNNING;
    m->brightness = 0;
    panel_reset(m->panel);

    /* As the boot loader leaves it */
    R(s, PLL2) = 0xd0010801u;
    R(s, 0x40080030u) = 0x51;
    R(s, CLK_CPU) = 5;
    R(s, 0x40080048u) = 0xb1;
    R(s, CLK_NOR) = 0x801;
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
    s->pmu[0x2a] = 0x48;                /* on battery */
    s->pmu[0x2e] = 0x54;                /* 3.99 V */
    s->pmu[0x47] = 1;
    clocks(s);

    /* and it copies the image's first 4 KiB to RAM and calls it */
    memcpy(m->ram + 0x4c00, m->flash + 0xe430, 0x1000);
}

static void free_machine(struct machine *m)
{
    panel_free(m->panel);
    sdcard_free(m->card);
    free(m->ram);
    free(m->flash);
    free(((struct sl6801 *)m)->i2c);
    free(m);
}

struct sl6801 *sl6801_new(const struct sl6801_board *board, uint8_t *flash,
                          uint32_t flash_size, struct sdcard *card)
{
    struct sl6801 *s = calloc(1, sizeof *s);
    struct machine *m = &s->m;
    s->board = board;
    m->ram = calloc(1, RAM_SIZE);
    m->ram_base = RAM_BASE;
    m->ram_size = RAM_SIZE;
    m->flash = flash;
    m->flash_base = FLASH_BASE;
    m->flash_size = flash_size;
    /* Rockbox checks it was called as the boot loader calls it. */
    m->entry = 0x00804c00u;
    m->sp = 0x0083be58u;
    m->lr = 0x008204d3u;
    m->vtor = RAM_BASE;
    m->cpuid = 0x410fc241u;
    m->irqs = 128;
    m->systick_ref_hz = 1000000;
    m->rom_size = 0x5c000;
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
    m->panel = panel_new(board->width, board->height, board->col_offset,
                         board->row_offset, board->normal_inverted);
    m->card = card;

    /* The partition table's firmware entry names the board; an image of
     * our own flash range has none. */
    uint32_t entry[3] = { 0x4d524946u, 0xe000, board->stock_firm_len };
    if (!memcmp(flash + 0xd010, "\xff\xff\xff\xff", 4))
        memcpy(flash + 0xd010, entry, sizeof entry);
    reset(m);
    return s;
}

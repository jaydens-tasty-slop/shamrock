/* SPDX-License-Identifier: GPL-2.0-or-later */
/* As far as Rockbox's rda5802.c uses it: the sequential address, where writes
 * begin at register 2 and reads at 10, tuning, the signal and RDS. Its own
 * seek isn't there: Rockbox steps through the band itself. What a read gives
 * follows from the guest's clock alone. The sound is one oscillator and a table
 * of notes for each station. */
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "rda5807.h"

enum { CHIP_ID = 0, CONTROL = 2, CHANNEL = 3, FIRST_READ = 10, STATUS = 10,
       SIGNAL = 11, RDS_A = 12 };
#define ENABLE      (1u << 0)           /* CONTROL */
#define SOFT_RESET  (1u << 1)
#define RDS_EN      (1u << 3)
#define MONO        (1u << 13)
#define UNMUTED     (1u << 14)
#define TUNE        (1u << 4)           /* CHANNEL */
#define RDS_READY   (1u << 15)          /* STATUS */
#define TUNED       (1u << 14)
#define RDS_SYNC    (1u << 12)
#define STEREO      (1u << 10)
#define IS_STATION  (1u << 8)           /* SIGNAL */

#define TUNE_NS     40000000u           /* a guess: Rockbox waits for 70 ms */
#define GROUP_NS    87578947u           /* 104 bits at 1187.5 a second */
#define NOISE       6                   /* signal strengths, 0 to 127 */

struct note { uint16_t hz, ms; };       /* 0 Hz: a rest */

/* On frequencies that every region's steps meet. The PI codes are none that
 * stand for American call letters. */
static const struct station {
    unsigned khz, strength;
    bool stereo;
    uint8_t type;                       /* RDS programme type */
    uint16_t pi;                        /* 0: a station without RDS */
    const char *name, *text;            /* the name: 8 characters */
    float level, colour;                /* 0: a sine, 1: nearly a square */
    unsigned edge_ms;                   /* a note's rise, and its end */
    bool plucked;                       /* dies away, or holds until its end */
    struct note tune[16];
} stations[] = {
    {  89100, 52, true, 10, 0xb101, "LOW TIDE", "Low Tide: slow songs for the walk home",
      .26f, .15f, 60, true, { { 311, 900 }, { 277, 600 }, { 247, 1200 }, { 208, 1500 },
        { 0, 600 }, { 247, 900 }, { 277, 600 }, { 233, 1800 }, { 0, 900 } } },
    {  93700, 61, true, 11, 0xb102, "TIN ROOF", "Tin Roof: guitars, rain and more guitars",
      .3f, .7f, 3, true, { { 147, 340 }, { 220, 340 }, { 294, 340 }, { 370, 680 },
        { 294, 340 }, { 220, 680 }, { 131, 340 }, { 196, 340 }, { 262, 340 }, { 330, 680 },
        { 262, 340 }, { 196, 680 } } },
    {  97500, 34, false, 1, 0xb103, "MOTH 975", "Moth 97.5: the news, read by lamplight",
      .22f, .8f, 25, false, { { 165, 170 }, { 185, 110 }, { 156, 240 }, { 0, 60 },
        { 175, 130 }, { 165, 90 }, { 147, 310 }, { 0, 350 }, { 196, 150 }, { 175, 100 },
        { 165, 120 }, { 185, 210 }, { 0, 50 }, { 156, 140 }, { 139, 380 }, { 0, 700 } } },
    { 101900, 38, false, 15, 0xb105, "HUMANMUS", "Human Music: beeps, for humans",
      .2f, 1, 3, false, { { 392, 250 }, { 0, 250 }, { 392, 250 }, { 0, 250 }, { 392, 250 },
        { 0, 750 }, { 494, 250 }, { 0, 250 }, { 392, 250 }, { 0, 1250 } } },
    { 105300, 47, true, 14, 0xb104, "NINE OWL", "Nine Owl: string quartets until dawn",
      .2f, .6f, 400, false, { { 175, 2400 }, { 208, 2400 }, { 196, 2400 }, { 277, 3200 },
        { 233, 2400 }, { 165, 3200 }, { 0, 800 } } },
    { 107100, 29, false, 0, 0, "", "",
      .22f, 0, 20, false, { { 349, 1500 }, { 0, 1500 }, { 415, 1500 }, { 0, 3500 } } },
};

struct rda5807 {
    struct i2c_device bus;              /* first */
    const struct machine *m;
    uint16_t reg[16];
    unsigned at;                        /* bytes since the START */
    uint8_t high;                       /* the register's first byte */
    unsigned khz;                       /* 0: never tuned */
    uint64_t tuned;                     /* when the last tune ends, or ended */
    uint64_t played;                    /* samples since the clock's zero */
    uint32_t noise;
};

static bool on_air(const struct rda5807 *c)
{
    return c->reg[CONTROL] & ENABLE && c->khz && c->m->now >= c->tuned;
}

/* The station heard, and how strongly: beside its own frequency it is weak. */
static const struct station *heard(const struct rda5807 *c, unsigned *strength)
{
    *strength = NOISE;
    for (unsigned i = 0; i < sizeof stations / sizeof *stations; i++) {
        unsigned off = abs((int)c->khz - (int)stations[i].khz);
        if (off <= 100)
            *strength = off ? NOISE + stations[i].strength / 8 : stations[i].strength;
        if (!off)
            return &stations[i];
    }
    return NULL;
}

/* Group n since the tune: the name's four, two characters each (0A), then
 * four of the text, four characters each (2A). */
static void rds_group(const struct station *t, uint64_t n, uint16_t block[4])
{
    unsigned length = strlen(t->text), segments = length / 4 + 1;
    unsigned part = n & 3;
    block[0] = t->pi;
    if (!(n & 4)) {
        block[1] = t->type << 5 | 1 << 3 | part;   /* 1 << 3: music */
        block[2] = 0xe0cd;                      /* no other frequencies */
        block[3] = t->name[2 * part] << 8 | t->name[2 * part + 1];
        return;
    }
    part = (n / 8 * 4 + part) % segments;
    block[1] = 0x2000 | t->type << 5 | part;
    uint8_t c[4];
    for (unsigned i = 0; i < 4; i++) {
        unsigned at = 4 * part + i;
        c[i] = at < length ? t->text[at] : at == length ? '\r' : ' ';
    }
    block[2] = c[0] << 8 | c[1];
    block[3] = c[2] << 8 | c[3];
}

/* The registers from 10 on, as a read finds them */
static void look(struct rda5807 *c)
{
    unsigned strength;
    const struct station *t = heard(c, &strength);
    memset(&c->reg[FIRST_READ], 0, 6 * sizeof *c->reg);
    c->reg[STATUS] = c->reg[CHANNEL] >> 6;
    if (!on_air(c))
        return;
    c->reg[STATUS] |= TUNED;
    c->reg[SIGNAL] = strength << 9 | (t ? IS_STATION : 0);
    if (!t)
        return;
    if (t->stereo && !(c->reg[CONTROL] & MONO))
        c->reg[STATUS] |= STEREO;
    uint64_t heard_ns = c->m->now - c->tuned;
    if (t->pi && c->reg[CONTROL] & RDS_EN && heard_ns >= GROUP_NS) {
        rds_group(t, heard_ns / GROUP_NS - 1, &c->reg[RDS_A]);
        c->reg[STATUS] |= RDS_SYNC;
        if (heard_ns % GROUP_NS < GROUP_NS / 2)
            c->reg[STATUS] |= RDS_READY;
    }
}

/* Of a turn's 2^32 parts */
static float sine(uint32_t phase)
{
    float x = (float)(int32_t)phase * 0x1p-31f, y = 4 * x * (1 - fabsf(x));
    return y + .225f * (y * fabsf(y) - y);
}

/* Every station has been on since the clock's zero, whoever listens. */
static void sound(struct i2c_device *d, uint64_t at, int16_t *out, unsigned frames,
                  unsigned rate)
{
    struct rda5807 *c = (struct rda5807 *)d;
    unsigned strength;
    const struct station *t = heard(c, &strength);
    uint64_t sample = (uint64_t)((double)at * 1e-9 * rate);

    /* one after the other, though `at` is rounded */
    if (sample > c->played + 2 || c->played > sample + 2)
        c->played = sample;
    sample = c->played;
    c->played += frames;
    if (!on_air(c) || !(c->reg[CONTROL] & UNMUTED)) {
        memset(out, 0, frames * 4);
        return;
    }

    const struct note *note = NULL;
    uint32_t from = 0, length = 0, turn = 0;    /* the note's, in samples; phase a sample */
    float edge = 0;
    bool stereo = t && t->stereo && !(c->reg[CONTROL] & MONO);
    float hiss = strength < 40 ? .02f * (float)(40 - strength) / 40 : 0;
    if (t) {
        uint32_t loop = 0;
        for (unsigned i = 0; i < 16; i++)
            loop += t->tune[i].ms * rate / 1000;
        from = sample % loop;
        note = t->tune;
        edge = 1000 / ((float)t->edge_ms * (float)rate);
    }
    for (unsigned i = 0; i < frames; i++, from++) {
        float v = 0, side = 0;
        while (note && (!length || from >= length)) {   /* the next one */
            if (length) {
                from -= length;
                note = note + 1 < t->tune + 16 && note[1].ms ? note + 1 : t->tune;
            }
            length = note->ms * rate / 1000;
            turn = ((uint64_t)note->hz << 32) / rate;
        }
        if (note && note->hz) {
            uint32_t phase = from * turn;
            float rise = (float)from * edge, fall = (float)(length - from) * edge;
            float left = 1 - (float)from / (float)length;
            v = sine(phase) + t->colour * (sine(phase * 3) / 3 + sine(phase * 5) / 5);
            v *= t->level * fminf(1, fminf(rise, fall)) * (t->plucked ? left * left : 1);
            if (stereo)                 /* the notes from here and there */
                side = (note - t->tune) % 2 ? .3f : -.3f;
        }
        c->noise = c->noise * 1664525 + 1013904223;
        v += hiss * (float)(int32_t)c->noise * 0x1p-31f;
        out[2 * i] = (int16_t)(v * (1 - side) * 32767);
        out[2 * i + 1] = (int16_t)(v * (1 + side) * 32767);
    }
}

static bool start(struct i2c_device *d, bool read)
{
    struct rda5807 *c = (struct rda5807 *)d;
    c->at = 0;
    if (read)
        look(c);
    return true;
}

static void set(struct rda5807 *c, unsigned reg, uint16_t v)
{
    static const unsigned from[] = { 87000, 76000, 76000, 65000 };
    static const unsigned step[] = { 100, 200, 50, 25 };
    if (reg >= FIRST_READ)
        return;
    c->reg[reg] = v;
    if (reg == CONTROL && v & SOFT_RESET) {
        memset(&c->reg[CONTROL + 1], 0, (FIRST_READ - CONTROL - 1) * sizeof *c->reg);
        c->khz = 0;
    }
    if (reg == CHANNEL && v & TUNE) {
        c->khz = from[v >> 2 & 3] + (v >> 6) * step[v & 3];
        c->tuned = c->m->now + TUNE_NS;
    }
}

static void write(struct i2c_device *d, uint8_t byte)
{
    struct rda5807 *c = (struct rda5807 *)d;
    if (c->at++ % 2 == 0)
        c->high = byte;
    else
        set(c, CONTROL + (c->at - 1) / 2, c->high << 8 | byte);
}

/* Reads go on past the last register: 48 of nothing, then from 0 again. */
static uint8_t read(struct i2c_device *d)
{
    struct rda5807 *c = (struct rda5807 *)d;
    unsigned reg = (FIRST_READ + c->at / 2) % 64;
    uint16_t v = reg < sizeof c->reg / sizeof *c->reg ? c->reg[reg] : 0;
    return c->at++ % 2 ? v : v >> 8;
}

struct i2c_device *rda5807_new(const struct machine *m)
{
    struct rda5807 *c = calloc(1, sizeof *c);
    c->bus = (struct i2c_device){ .address = RDA5807_ADDRESS, .start = start,
                                  .write = write, .read = read, .sound = sound };
    c->m = m;
    c->reg[CHIP_ID] = 0x5808;
    return &c->bus;
}

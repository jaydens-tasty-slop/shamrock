/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What the web worker calls. One player per wasm instance. */
#include <stdlib.h>
#include <string.h>
#include "air.h"
#include "bench.h"
#include "btc.h"
#include "headset.h"
#include "mic.h"
#include "panel.h"
#include "sbc.h"
#include "session.h"

#define EXPORT(name) __attribute__((export_name(#name), used)) name
#define AUDIO_FRAMES 16384u

static struct package_reader *reader;
static struct session s;
static uint16_t *view;              /* the last picture, taken at guest time `taken` */
static uint64_t taken;
static bool picture;                /* the page hasn't had it */
static unsigned seen_brightness = ~0u;
static struct headset *headset;
static int16_t audio[AUDIO_FRAMES * 2];
static unsigned audio_n, audio_rate;

void *EXPORT(shamrock_alloc)(unsigned n) { return malloc(n); }
void EXPORT(shamrock_dealloc)(void *p) { free(p); }

/* Loading: strings returned are NULL or an error. */
void EXPORT(load_begin)(unsigned card_mib)
{
    reader = package_begin(session_flash_size, (uint64_t)card_mib << 20);
}
const char *EXPORT(load_feed)(const uint8_t *p, unsigned n) { return package_feed(reader, p, n); }

const char *EXPORT(load_add)(const char *path, const uint8_t *p, unsigned n)
{
    return package_add(reader, path, p, n);
}

/* Is there a file or directory of that name on the card so far? */
int EXPORT(load_has)(const char *path) { return package_has(reader, path); }

void EXPORT(load_setting)(const char *line) { package_setting(reader, line); }
/* Start with that plugin: after all other files. */
const char *EXPORT(load_open)(const char *plugin, const char *file)
{
    return package_open(reader, plugin, file);
}

static void on_audio(void *ctx, const int16_t *stereo, unsigned frames, unsigned rate)
{
    (void)ctx;
    audio_rate = rate;
    if (frames > AUDIO_FRAMES - audio_n)
        frames = AUDIO_FRAMES - audio_n;
    memcpy(audio + audio_n * 2, stereo, frames * 4);
    audio_n += frames;
}

const char *EXPORT(start)(const char *player, double wall_epoch)
{
    struct package p;
    const char *error = package_end(reader, &p);
    reader = NULL;
    if (!error)
        error = session_start(&s, player, &p, (int64_t)wall_epoch);
    if (error)
        return error;
    s.m->audio = on_audio;
    s.m->mic = mic_live();
    view = malloc(s.m->panel->width * s.m->panel->height * sizeof *view);
    return NULL;
}

static uint64_t next_picture(void)
{
    uint64_t at = panel_picture_at(s.m->panel, taken), refresh = taken + s.m->panel->te_period_ns;
    return s.m->brightness != seen_brightness && refresh < at ? refresh : at;
}

static void take_picture(void)
{
    panel_view(s.m->panel, view);
    s.m->panel->changed = false;
    seen_brightness = s.m->brightness;
    taken = s.m->now;
    picture = true;
}

#define LOOK_NS 1000000u        /* a picture can be whole for no longer than this */

/* Up to guest time `ms`: 1 while the player is on. */
int EXPORT(run)(double ms)
{
    const uint64_t until = (uint64_t)(ms * 1e6);
    while (s.m->now < until) {
        uint64_t to = s.m->now + LOOK_NS, at = next_picture();
        if (at > s.m->now && at < to)
            to = at;
        bool on = session_run(&s, to < until ? to : until);
        if (headset)
            headset_run(headset, s.m->now);
        if (!on || next_picture() <= s.m->now)
            take_picture();
        if (!on)
            return 0;
    }
    return 1;
}
/* A slower CPU for a slow host, 10 to 100 %: the player's clocks, sound and
 * screen keep their pace. */
void EXPORT(cpu_percent)(unsigned percent)
{
    s.m->cpu_percent = percent;
    s.m->clock_changed = true;
}
const char *EXPORT(end_reason)(void) { return session_end_reason(&s); }

/* The last whole picture, or NULL when the last call gave it. */
const uint16_t *EXPORT(frame)(void)
{
    if (!picture)
        return NULL;
    picture = false;
    return view;
}
int EXPORT(frame_ready)(void) { return picture; }
unsigned EXPORT(width)(void) { return s.m->panel->width; }
unsigned EXPORT(height)(void) { return s.m->panel->height; }
/* Of the glass, whose round corners hide some of the picture; 0: they are square. */
unsigned EXPORT(corner_radius)(void) { return s.m->panel->corner_radius; }
unsigned EXPORT(brightness)(void) { return s.m->brightness; }

/* The speed test: instructions run in all, in millions. */
double EXPORT(speed_test)(unsigned which, unsigned millions)
{
    return bench_run(which, millions) / 1e6;
}

void EXPORT(key)(const char *name, int down) { s.m->key(s.m, name, down); }
void EXPORT(touch)(int id, int x, int y, int down)
{
    if (s.m->touch)
        s.m->touch(s.m, id, x, y, down);
}

/* Sound made since the last audio_take: frames of stereo 16-bit. */
const int16_t *EXPORT(audio_data)(void) { return audio; }
unsigned EXPORT(audio_rate_hz)(void) { return audio_rate; }
unsigned EXPORT(audio_take)(void)
{
    unsigned n = audio_n;
    audio_n = 0;
    return n;
}

/* Does the player listen to its microphone? And what that hears, as it comes */
int EXPORT(mic_on)(void) { return s.m->mic_on; }
void EXPORT(mic_in)(const int16_t *mono, unsigned n, unsigned rate)
{
    mic_feed(s.m->mic, mono, n, rate);
}

/* Bluetooth, for a player that has it. The other players are other instances: the
 * worker takes what this one says from air_out, `air_said` bytes of messages,
 * each behind its length and how many us it takes, 32 bits each; and hands in
 * what the others said. */
#define AIR_BYTES 65536u
static struct air *air;
static uint32_t air_buffer[AIR_BYTES / 4];
static unsigned air_n;
static uint64_t link_heard[256];    /* by the sender's last byte: a link's messages stay in order */

static void on_air(void *ctx, const uint8_t *message, unsigned n, unsigned us)
{
    (void)ctx;
    unsigned words = 2 + (n + 3) / 4;
    if (air_n + words > AIR_BYTES / 4)
        return;
    air_buffer[air_n] = n;
    air_buffer[air_n + 1] = us;
    memcpy(air_buffer + air_n + 2, message, n);
    air_n += words;
}

/* On the air from now on, as the player with that number (1 to 255). 0: it has no Bluetooth */
int EXPORT(air_on)(unsigned number)
{
    if (!s.m->bt)
        return 0;
    uint8_t address[6];
    memcpy(address, btc_address(s.m->bt), 6);
    address[0] = number;
    btc_set_address(s.m->bt, address);
    air = air_new();
    air->elsewhere = on_air;
    return air_join(air, s.m->bt);
}
static void headset_got(void *ctx, const uint8_t *sbc, const struct sbc_frame *f,
                        const int16_t *stereo)
{
    (void)sbc;
    on_audio(ctx, stereo, f->samples, f->rate);
}
/* A headset beside the player, whose sound comes out with the player's own */
int EXPORT(headset_on)(int on)
{
    if (!on) {
        headset_free(headset);
        headset = NULL;
    } else if (!headset && air) {
        headset = headset_new(air, btc_address(s.m->bt)[0], s.m->now, headset_got, NULL);
    }
    return headset != NULL;
}
/* What to show of it: 0 off, 1 waiting, 2 linked, 3 playing */
int EXPORT(headset_doing)(void)
{
    struct headset_state h = headset ? headset_state(headset) : (struct headset_state){ 0 };
    return !headset ? 0 : h.streaming ? 3 : h.linked ? 2 : 1;
}
const uint32_t *EXPORT(air_out)(void) { return air_buffer; }
unsigned EXPORT(air_said)(void)
{
    unsigned n = air_n * 4;
    air_n = 0;
    return n;
}
void EXPORT(air_in)(const uint8_t *message, unsigned n, unsigned us)
{
    if (n < AIR_HEADER || n > AIR_MESSAGE)
        return;
    uint64_t at = s.m->now + us * 1000ull, *last = &link_heard[message[1]];
    if (message[13] | message[14]) {
        if (at < *last)
            at = *last;
        *last = at;
    }
    air_receive(air, at, message, n);
}
void EXPORT(air_set)(unsigned delay_ms, unsigned loss, unsigned distance)
{
    air->delay_us = delay_ms * 1000;
    air->loss = loss;
    air->distance = distance;
}
/* What to show of it: 0 on, 1 links, 2 sent, 3 received, 4 repeated */
unsigned EXPORT(air_state)(unsigned what)
{
    struct btc_state b = btc_state(s.m->bt);
    const unsigned v[] = { b.on, b.links, b.sent, b.received, b.repeated };
    return v[what % 5];
}

double EXPORT(instructions)(void) { return cpu_instructions(s.cpu); }
double EXPORT(guest_ms)(void) { return s.m->now / 1e6; }
double EXPORT(idle_ms)(void) { return cpu_idle(s.cpu) / 1e6; }

/* The card, for saving: the next 64 KiB chunk from `i` written to since it was
 * last returned here, or -1; and a chunk's bytes. */
int EXPORT(card_next_change)(unsigned i)
{
    struct sdcard *c = s.m->card;
    for (; i < c->blocks / (SD_CHUNK / SD_BLOCK); i++)
        if (c->written[i]) {
            c->written[i] = 0;
            return i;
        }
    return -1;
}
const uint8_t *EXPORT(card_chunk)(unsigned i) { return s.m->card->chunks[i]; }

/* Before the first run: a chunk as it was saved. */
void EXPORT(card_restore)(unsigned i, const uint8_t *p)
{
    struct sdcard *c = s.m->card;
    for (unsigned b = 0; b < SD_CHUNK / SD_BLOCK; b++)
        sdcard_write(c, i * (SD_CHUNK / SD_BLOCK) + b, p + b * SD_BLOCK);
    if (i < c->blocks / (SD_CHUNK / SD_BLOCK))
        c->written[i] = 0;
}

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shamrock without a window: commands on stdin, one line of answer each on
 * stdout ("ok ..." or "error ..."). Guest time only passes in `run`, so a
 * script always gives the same result. See usage(). */
#define _GNU_SOURCE
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "air.h"
#include "btc.h"
#include "gdb.h"
#include "headset.h"
#include "mic.h"
#include "panel.h"
#include "sbc.h"
#include "session.h"
#include "usbip.h"
#include "window.h"

struct trap {
    uint32_t addr, value;
    FILE *text;
};
static struct player {
    struct session s;
    struct trap traps[8];
    FILE *wav;
    uint32_t wav_frames, wav_rate;
} player[AIR_MEMBERS], *who = player;   /* who: the one that commands are for */
static unsigned players;
static struct session *s = &player[0].s;
static struct air *air;
static struct headset *headset;
static FILE *headset_file;              /* what it got: the frames, or their sound */
static bool headset_decoded;
static uint64_t together;               /* the time they have all reached */
/* These are the first one's, and only without a second. */
static struct gdb *gdb;
static struct window *window;
static struct usbip *usbip;
static bool window_closed;
enum { USB_SLICE = 250000 };         /* ns between looks at the USB/IP socket */

static void usage(void)
{
    fprintf(stderr,
        "usage: shamrock PLAYER [package=PACKAGE.tar.xz] [flash=FLASH.bin]\n"
        "                [card=CARD.img] [mib=1024] [time=EPOCH|now] [add=/CARD/PATH=FILE]...\n"
        "                [open=PLUGIN[:/CARD/PATH]] [set=SETTING]... [gdb=PORT] [usbip=PORT]\n"
        "                [usb=full] [window=SCALE] [mic=FILE.wav] [and PLAYER ...]\n"
        "A package gives the flash and the card; flash= and card= take their place.\n"
        "nocard=1: none is in.\n"
        "time: the player's clock at the start, seconds since 1970, local; now: this PC's,\n"
        "  as with window= and usbip=. Without: always the same, 2025-12-22 19:00.\n"
        "open: the package's player starts with that plugin, for example apps/clock,\n"
        "  and it with that file; games/sgt_puzzles/: with that folder.\n"
        "set: a setting of the package's player as in config.cfg, for example\n"
        "  \"set=bluetooth: on\".\n"
        "gdb: waits for a debugger there before the first instruction (docs/debugging.md).\n"
        "usbip: the USB cable leads to a PC there, 127.0.0.1:PORT (docs/usb.md);\n"
        "  usb=full: into a port without high speed.\n"
        "window: (shamrock-window) runs at the player's pace until it is closed; 0: a good\n"
        "  scale. C: the picture without the glass's round corners, and with them again.\n"
        "  step=1: no, it obeys the commands below, and `run` keeps that pace.\n"
        "mic: what its microphone hears, over and over; silence without. In a window: this\n"
        "  PC's own microphone, while the player records; mic=none: silence there too.\n"
        "and: another player beside it, up to %u. Their time passes together, and those with\n"
        "  Bluetooth can find each other (docs/bluetooth.md). Without gdb, usbip and window.\n"
        "commands on stdin:\n"
        "  run MS [usb]      let guest time pass; answers the time and the state. usb: no\n"
        "                    longer than until there is something new from the player's USB\n"
        "  key NAME down|up  up down left right select power volup voldown ... usb\n"
        "  touch ID X Y down|up\n"
        "  fb FILE           the panel as a PPM; answers the backlight, 0-100\n"
        "  panel             its width, height and the radius of the glass's corners, which\n"
        "                    hide some of what fb shows\n"
        "  peek ADDR LEN FILE   guest RAM; poke ADDR FILE\n"
        "  pmu REG [VALUE]      a SmartLink player's power chip, for example 0x2e: the battery\n"
        "  cpu PERCENT          a slower CPU, 10 to 100: its clock, sound and screen keep pace\n"
        "  wav FILE | wav -  record the sound; stop\n"
        "  mic FILE | mic -  what its microphone hears from now on, a WAV file over and\n"
        "                    over; silence. mic: does the player listen?\n"
        "  trap ADDR FILE    the guest function there no longer runs: the text it is\n"
        "                    given (r0, r1 bytes) goes to the end of FILE\n"
        "  trap ADDR =VALUE  or it only answers VALUE\n"
        "  call ADDR R0 R1   an interrupt that calls the guest function there\n"
        "  card FILE         the card's image as it is now\n"
        "  pull              takes the card out; insert [FILE]: it is back, or the image\n"
        "                    FILE is in its place\n"
        "  gdb PORT [ADDR]   let GDB connect to 127.0.0.1:PORT, during run too; ADDR: of\n"
        "                    __threads, so that its first stop names the right thread\n"
        "  usb               what the PC at the end of the cable sees\n"
        "  gdb               is one connected or are we waiting?\n"
        "  player N          the one that the commands after it are for; run is for all\n"
        "  bluetooth         what its controller does\n"
        "  air [delay MS | loss PERCENT | distance METRES]   what is between them\n"
        "  headset on | off     a Bluetooth headset beside the player; headset: what it got\n"
        "  headset record FILE | -    the SBC frames that come from now on; FILE.pcm:\n"
        "                    their sound, 16-bit stereo\n"
        "  headset press BUTTON       play pause stop next previous volup voldown\n"
        "  regs, stats, quit\n", AIR_MEMBERS);
    exit(2);
}

static const char CANT_WRITE[] = "can't write the file";

static struct sdcard *read_card(const char *name);

/* A full disk shows only here. */
static const char *closed(FILE *f)
{
    bool failed = ferror(f);
    return fclose(f) || failed ? CANT_WRITE : NULL;
}

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

static const char *wav_close(struct player *who)
{
    FILE *wav = who->wav;
    if (!wav)
        return NULL;
    fseek(wav, 0, SEEK_SET);
    fwrite("RIFF", 4, 1, wav);
    put32(wav, 36 + who->wav_frames * 4);
    fwrite("WAVEfmt ", 8, 1, wav);
    put32(wav, 16);
    put32(wav, 0x00020001);
    put32(wav, who->wav_rate);
    put32(wav, who->wav_rate * 4);
    put32(wav, 0x00100004);
    fwrite("data", 4, 1, wav);
    put32(wav, who->wav_frames * 4);
    const char *e = closed(wav);
    who->wav = NULL;
    return e;
}

static void on_audio(void *ctx, const int16_t *stereo, unsigned frames, unsigned rate)
{
    struct player *p = ctx;
    if (window)
        window_sound(window, stereo, frames, rate);
    if (!p->wav)
        return;
    p->wav_rate = rate;
    p->wav_frames += frames;
    fwrite(stereo, 4, frames, p->wav);
}

static void on_log(void *ctx, const char *text)
{
    const struct player *p = ctx;
    if (players > 1)
        fprintf(stderr, "player %d: ", (int)(p - player) + 1);
    fprintf(stderr, "[%.3f] %s\n", p->s.m->now / 1e9, text);
}

static bool on_trap(struct machine *m, uint32_t addr, uint32_t *r)
{
    struct player *p = m->ctx;
    for (struct trap *t = p->traps; t < p->traps + sizeof p->traps / sizeof *p->traps; t++) {
        if (t->addr != addr)
            continue;
        uint8_t *text = t->text ? guest_ptr(m, r[0], r[1]) : NULL;
        if (text) {
            fwrite(text, 1, r[1], t->text);
            fflush(t->text);
        }
        r[0] = t->value;
        return true;
    }
    return false;
}

static const char *set_trap(uint32_t addr, const char *does)
{
    static const uint8_t breakpoint[2] = { 0xab, 0xbe };
    struct trap *const traps = who->traps, *t = traps;
    addr &= ~1u;
    while (t < traps + sizeof who->traps / sizeof *traps && t->addr && t->addr != addr)
        t++;
    if (t == traps + sizeof who->traps / sizeof *traps)
        return "too many traps";
    uint8_t *p = guest_ptr(s->m, addr, sizeof breakpoint);
    if (!p)
        return "not in RAM or flash";
    FILE *text = *does == '=' ? NULL : fopen(does, "ab");
    if (*does != '=' && !text)
        return CANT_WRITE;
    if (t->text)
        fclose(t->text);
    *t = (struct trap){ addr, *does == '=' ? strtoul(does + 1, NULL, 0) : 0, text };
    memcpy(p, breakpoint, sizeof breakpoint);
    guest_wrote(s->m, addr, sizeof breakpoint);
    return NULL;
}

static uint8_t *read_file(const char *name, size_t *n)
{
    FILE *f = fopen(name, "rb");
    if (!f || fseek(f, 0, SEEK_END)) {
        fprintf(stderr, "can't read %s\n", name);
        exit(1);
    }
    *n = ftell(f);
    rewind(f);
    uint8_t *d = malloc(*n + 1);
    if (fread(d, 1, *n, f) != *n)
        exit(1);
    fclose(f);
    return d;
}

/* What a microphone hears: a file from now on, or silence (NULL) */
static const char *set_mic(struct machine *m, const char *file)
{
    const char *error = NULL;
    struct mic *mic = NULL;
    if (file) {
        size_t n;
        uint8_t *d = read_file(file, &n);
        mic = mic_file(d, n, m->now, &error);
        free(d);
    }
    if (error)
        return error;
    mic_free(m->mic);
    m->mic = mic;
    return NULL;
}

static const char *fb(const char *name)
{
    struct panel *p = s->m->panel;
    uint16_t *px = malloc(p->width * p->height * sizeof *px);
    FILE *f = fopen(name, "wb");
    if (!f) {
        free(px);
        return CANT_WRITE;
    }
    panel_view(p, px);
    fprintf(f, "P6 %u %u 255\n", p->width, p->height);
    for (unsigned i = 0; i < p->width * p->height; i++) {
        unsigned r = px[i] >> 11, g = px[i] >> 5 & 63, b = px[i] & 31;
        fputc(r << 3 | r >> 2, f);
        fputc(g << 2 | g >> 4, f);
        fputc(b << 3 | b >> 2, f);
    }
    free(px);
    return closed(f);
}

/* The card as a sparse file: only the pieces that hold something. In a file
 * that is there already only those that changed are written: most of a card
 * stays as it was from one run to the next. */
static const char *write_card(const char *name)
{
    static uint8_t there[SD_CHUNK];
    static const uint8_t zeros[SD_CHUNK];
    struct sdcard *c = s->m->card;
    if (!c)
        return "no card";
    int f = open(name, O_RDWR | O_CREAT, 0666);
    if (f < 0)
        return CANT_WRITE;
    const off_t size = (off_t)c->blocks * SD_BLOCK;
    bool ok = !ftruncate(f, size);
    off_t data = lseek(f, 0, SEEK_DATA);        /* the file's next piece, or -1 */
    for (off_t at = 0; ok && at < size; at += SD_CHUNK) {
        const uint8_t *now = c->chunks[at / SD_CHUNK];
        if (data >= 0 && data < at)
            data = lseek(f, at, SEEK_DATA);
        const bool old = data >= 0 && data < at + SD_CHUNK;
        if (!now && !old)
            continue;
        if (!now)
            now = zeros;
        if (old && pread(f, there, SD_CHUNK, at) == SD_CHUNK && !memcmp(there, now, SD_CHUNK))
            continue;
        ok = pwrite(f, now, SD_CHUNK, at) == SD_CHUNK;
    }
    return close(f) || !ok ? CANT_WRITE : NULL;
}

static const char *const NO_COMMAND = "unknown command or wrong number of words";

static unsigned split(char *line, char *word[6])
{
    unsigned n = 0;
    for (char *w = strtok(line, " \r\n"); w && n < 6; w = strtok(NULL, " \r\n"))
        word[n++] = w;
    return n;
}

/* key and touch, which the debugger can use as well */
static const char *input(char *word[6], unsigned n)
{
    if (n == 3 && !strcmp(word[0], "key")) {
        s->m->key(s->m, word[1], !strcmp(word[2], "down"));
    } else if (n == 5 && !strcmp(word[0], "touch")) {
        if (!s->m->touch)
            return "this player has no touch panel";
        s->m->touch(s->m, atoi(word[1]), atoi(word[2]), atoi(word[3]),
                   !strcmp(word[4], "down"));
    } else {
        return NO_COMMAND;
    }
    return NULL;
}

static const char *monitor(char *line)
{
    char *word[6];
    return input(word, split(line, word));
}

static bool turn(void)
{
    if (window && !window_turn(window)) {
        window_closed = true;
        window_close(window);
        window = NULL;
    }
    return !window_closed;
}

/* Several players: a little of each in turn, always in the same order, so that
 * what one sends is there before the other has come to that time. */
static void run_all(uint64_t until)
{
    while (together < until) {
        together = until - together > AIR_SLICE ? together + AIR_SLICE : until;
        for (unsigned i = 0; i < players; i++)
            if (!player[i].s.m->stop)
                session_run(&player[i].s, together);
        if (headset)
            headset_run(headset, together);
    }
}

/* To guest time until; at a player's pace in a window. for_usb: or to its next news. */
static void run(uint64_t until, bool for_usb)
{
    unsigned news = usbip ? usbip_news(usbip) : 0;
    if (usbip)
        usbip_turn(usbip);
    while (s->m->now < until && !s->m->stop && turn() &&
           !(for_usb && usbip && usbip_news(usbip) != news)) {
        uint64_t slice = window ? s->m->now + 5000000 : until;
        if (usbip && slice > s->m->now + USB_SLICE)
            slice = s->m->now + USB_SLICE;
        if (headset && slice > s->m->now + AIR_SLICE)
            slice = s->m->now + AIR_SLICE;
        if (slice > until)
            slice = until;
        if (gdb)
            gdb_run(gdb, slice);
        else
            session_run(s, slice);
        if (headset)
            headset_run(headset, s->m->now);
        if (usbip)
            usbip_turn(usbip);
        if (window)
            window_pace(window);
    }
}

static const char *open_gdb(const char *port, const char *threads)
{
    if (gdb)
        gdb_close(gdb);
    gdb = gdb_open(s, atoi(port), threads ? strtoul(threads, NULL, 0) : 0, monitor);
    if (gdb && window)
        gdb_meanwhile(gdb, turn);
    return gdb ? NULL : "can't listen on that port";
}

static void headset_got(void *ctx, const uint8_t *sbc, const struct sbc_frame *f,
                        const int16_t *stereo)
{
    (void)ctx;
    if (headset_file && headset_decoded)
        fwrite(stereo, 4, f->samples, headset_file);
    else if (headset_file)
        fwrite(sbc, 1, f->bytes, headset_file);
}

static const char *headset_command(char **word, int n)
{
    if (n == 2 && !strcmp(word[1], "on") && !headset) {
        headset = headset_new(air, 1, players > 1 ? together : s->m->now, headset_got, NULL);
        if (!headset)
            return "the air is full";
    } else if (n == 2 && !strcmp(word[1], "off")) {
        headset_free(headset);
        headset = NULL;
    } else if (n == 3 && !strcmp(word[1], "record")) {
        const char *e = headset_file ? closed(headset_file) : NULL;
        headset_file = NULL;
        if (e)
            return e;
        if (strcmp(word[2], "-") && !(headset_file = fopen(word[2], "wb")))
            return CANT_WRITE;
        const char *end = strrchr(word[2], '.');
        headset_decoded = end && !strcmp(end, ".pcm");
    } else if (n == 3 && !strcmp(word[1], "press")) {
        if (!headset || !headset_press(headset, word[2]))
            return "no such button, or no player that listens";
    } else if (n != 1) {
        return NO_COMMAND;
    }
    if (!headset) {
        puts("ok off");
        return NULL;
    }
    struct headset_state h = headset_state(headset);
    printf("ok %s remote=%d packets=%u frames=%u seconds=%.2f rate=%u bitpool=%u missing=%u bad=%u "
           "gaps=%u gap_ms=%.0f longest_ms=%.0f least_ms=%.0f\n",
           h.streaming ? "streaming" : h.open ? "open" : h.linked ? "linked" : "waiting", h.remote,
           h.packets, h.frames, h.seconds, h.rate, h.bitpool, h.missing, h.bad, h.gaps, h.gap_ms,
           h.longest_ms, h.least_ms);
    return NULL;
}

static const char *command(char *line)
{
    char *word[6] = { 0 };
    unsigned n = split(line, word);
    if (!n)
        return "no command";
    if (!strcmp(word[0], "run") && (n == 2 || (n == 3 && !strcmp(word[2], "usb")))) {
        uint64_t ns = (uint64_t)(atof(word[1]) * 1e6);
        if (players > 1)
            run_all(together + ns);
        else
            run(s->m->now + ns, n == 3);
        printf("ok %.3f %s\n", s->m->now / 1e6, window_closed ? "window closed" : session_end_reason(s));
    } else if (!strcmp(word[0], "key") || !strcmp(word[0], "touch")) {
        const char *e = input(word, n);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "gdb") && n == 1) {
        puts(gdb && gdb_connected(gdb) ? "ok connected" : "ok waiting");
    } else if (!strcmp(word[0], "gdb") && (n == 2 || n == 3)) {
        if (players > 1)
            return "not with several players";
        const char *e = open_gdb(word[1], word[2]);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "usb") && n == 1) {
        if (!usbip)
            return "not started with usbip=PORT";
        printf("ok %s\n", usbip_state(usbip));
    } else if (!strcmp(word[0], "pmu") && (n == 2 || n == 3)) {
        if (!s->m->pmu)
            return "no such power chip";
        uint8_t *reg = &s->m->pmu[strtoul(word[1], NULL, 0) & 0xff];
        if (n == 3)
            *reg = strtoul(word[2], NULL, 0);
        printf("ok %u\n", *reg);
    } else if (!strcmp(word[0], "fb") && n == 2) {
        const char *e = fb(word[1]);
        if (e)
            return e;
        printf("ok %u\n", s->m->brightness);
    } else if (!strcmp(word[0], "panel") && n == 1) {
        const struct panel *p = s->m->panel;
        printf("ok %u %u %u\n", p->width, p->height, p->corner_radius);
    } else if (!strcmp(word[0], "peek") && n == 4) {
        uint32_t at = strtoul(word[1], NULL, 0), len = strtoul(word[2], NULL, 0);
        uint8_t *p = guest_ptr(s->m, at, len);
        FILE *f = p ? fopen(word[3], "wb") : NULL;
        if (!f)
            return p ? CANT_WRITE : "not in RAM or flash";
        fwrite(p, 1, len, f);
        const char *e = closed(f);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "poke") && n == 3) {
        uint32_t at = strtoul(word[1], NULL, 0);
        size_t len;
        uint8_t *d = read_file(word[2], &len), *p = guest_ptr(s->m, at, len);
        if (p) {
            memcpy(p, d, len);
            guest_wrote(s->m, at, len);
        }
        free(d);
        if (!p)
            return "not in RAM or flash";
        puts("ok");
    } else if (!strcmp(word[0], "wav") && n == 2) {
        const char *e = wav_close(who);
        if (e)
            return e;
        if (strcmp(word[1], "-")) {
            who->wav = fopen(word[1], "wb");
            if (!who->wav)
                return CANT_WRITE;
            who->wav_frames = 0;
            who->wav_rate = 44100;
            fseek(who->wav, 44, SEEK_SET);
        }
        puts("ok");
    } else if (!strcmp(word[0], "mic") && n == 1) {
        puts(s->m->mic_on ? "ok on" : "ok off");
    } else if (!strcmp(word[0], "mic") && n == 2) {
        const char *file = strcmp(word[1], "-") ? word[1] : NULL;
        if (file && access(file, R_OK))
            return "can't read the file";
        const char *e = set_mic(s->m, file);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "trap") && n == 3) {
        const char *e = set_trap(strtoul(word[1], NULL, 0), word[2]);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "call") && n == 4) {
        cpu_interrupt(s->cpu, strtoul(word[1], NULL, 0), strtoul(word[2], NULL, 0),
                      strtoul(word[3], NULL, 0));
        puts("ok");
    } else if (!strcmp(word[0], "card") && n == 2) {
        const char *e = write_card(word[1]);
        if (e)
            return e;
        puts("ok");
    } else if (!strcmp(word[0], "pull") || !strcmp(word[0], "insert")) {
        if (!s->m->card)
            return "no card";
        if (n == 2 && word[0][0] == 'i') {
            if (access(word[1], R_OK))
                return "can't read the file";
            sdcard_swap(s->m->card, read_card(word[1]));
        }
        sdcard_pull(s->m->card, word[0][0] == 'p');
        puts("ok");
    } else if (!strcmp(word[0], "player") && n == 2) {
        unsigned i = atoi(word[1]);
        if (i < 1 || i > players)
            return "no such player";
        who = &player[i - 1];
        s = &who->s;
        puts("ok");
    } else if (!strcmp(word[0], "air") && (n == 1 || n == 3)) {
        unsigned v = n == 3 ? strtoul(word[2], NULL, 0) : 0;
        if (n == 3 && !strcmp(word[1], "delay") && v <= 10000)
            air->delay_us = v * 1000;
        else if (n == 3 && !strcmp(word[1], "loss") && v <= 100)
            air->loss = v;
        else if (n == 3 && !strcmp(word[1], "distance"))
            air->distance = v;
        else if (n == 3)
            return NO_COMMAND;
        printf("ok delay=%u loss=%u distance=%u rssi=%d lost=%u\n", air->delay_us / 1000,
               air->loss, air->distance, air_rssi(air), air_loss(air));
    } else if (!strcmp(word[0], "bluetooth") && n == 1) {
        if (!s->m->bt)
            return "this player has no Bluetooth here";
        struct btc_state b = btc_state(s->m->bt);
        printf("ok %s%s%s links=%u%s sent=%u received=%u repeated=%u\n", b.on ? "on" : "off",
               b.discoverable ? " discoverable" : "", b.connectable ? " connectable" : "",
               b.links, b.encrypted ? " encrypted" : "", b.sent, b.received, b.repeated);
    } else if (!strcmp(word[0], "headset")) {
        const char *e = headset_command(word, n);
        if (e)
            return e;
    } else if (!strcmp(word[0], "regs")) {
        uint32_t r[17];
        cpu_registers(s->cpu, r);
        printf("ok");
        for (unsigned i = 0; i < 17; i++)
            printf(" %08x", r[i]);
        puts("");
    } else if (!strcmp(word[0], "cpu") && n == 2) {
        int percent = atoi(word[1]);
        if (percent < 10 || percent > 100)
            return "a CPU of 10 to 100 percent";
        s->m->cpu_percent = percent;
        s->m->clock_changed = true;
        puts("ok");
    } else if (!strcmp(word[0], "stats")) {
        printf("ok instructions=%llu guest_ms=%.3f idle_ms=%.3f host_ms=%.1f\n",
               (unsigned long long)cpu_instructions(s->cpu), s->m->now / 1e6,
               cpu_idle(s->cpu) / 1e6, clock() * 1e3 / CLOCKS_PER_SEC);
    } else {
        return NO_COMMAND;
    }
    return NULL;
}

/* The next line of stdin; the debugger gets its answers meanwhile. */
static bool next_line(char *line, int size)
{
    while ((gdb || window || usbip) && turn()) {
        struct pollfd p[2 + USBIP_FDS] = { { 0, POLLIN, 0 },
                                           { gdb ? gdb_fd(gdb) : -1, POLLIN, 0 } };
        unsigned n = usbip ? usbip_fds(usbip, p + 2) : 0;
        if (poll(p, 2 + n, window ? 20 : -1) > 0 && p[1].revents)
            gdb_poll(gdb);
        if (usbip)
            usbip_turn(usbip);
        if (p[0].revents)
            break;
    }
    return fgets(line, size, stdin);
}

static struct sdcard *read_card(const char *name)
{
    static uint8_t b[SD_CHUNK];
    int f = open(name, O_RDONLY);
    off_t size = f < 0 ? -1 : lseek(f, 0, SEEK_END), at = 0;
    if (size < 0) {
        fprintf(stderr, "can't read %s\n", name);
        exit(1);
    }
    struct sdcard *c = sdcard_new(size);
    while ((at = lseek(f, at, SEEK_DATA)) >= 0) {
        at -= at % SD_CHUNK;
        ssize_t n = pread(f, b, sizeof b, at);
        for (ssize_t i = 0; i + SD_BLOCK <= n; i += SD_BLOCK)
            sdcard_write(c, (at + i) / SD_BLOCK, b + i);
        at += SD_CHUNK;
    }
    close(f);
    return c;
}

/* 2025-12-22 19:00, so that a script gives the same result on any day */
#define FIXED_START 1766430000

static int64_t local_now(void)
{
    time_t now = time(NULL);
    return now + localtime(&now)->tm_gmtoff;
}

/* The value of the last argument KEY=VALUE, or NULL. */
static const char *option(int argc, char **argv, const char *key)
{
    size_t n = strlen(key);
    for (int i = argc - 1; i > 1; i--)
        if (!strncmp(argv[i], key, n) && argv[i][n] == '=')
            return argv[i] + n + 1;
    return NULL;
}

/* The next player: argv[1] and its options */
static void start_player(int argc, char **argv)
{
    struct package p = { 0 };
    const char *error = NULL, *package, *flash, *card, *value;
    unsigned mib = 1024;
    uint8_t *d;
    size_t n;

    for (int i = 2; i < argc; i++) {
        static const char *const known[] = { "package=", "flash=", "card=", "mib=",
                                             "time=", "add=/", "open=", "gdb=", "usbip=", "usb=",
                                             "window=", "step=", "nocard=", "set=", "mic=" };
        bool found = false;
        for (size_t k = 0; k < sizeof known / sizeof *known; k++)
            found |= !strncmp(argv[i], known[k], strlen(known[k]));
        if (!found)
            usage();
    }
    package = option(argc, argv, "package");
    flash = option(argc, argv, "flash");
    card = option(argc, argv, "card");
    if (argc < 3 || (!package && !flash))
        usage();
    if ((value = option(argc, argv, "mib")))
        mib = atoi(value);
    /* a window and a PC at the cable go by real time */
    bool live = (option(argc, argv, "window") && !option(argc, argv, "step")) ||
                option(argc, argv, "usbip");
    value = option(argc, argv, "time");
    int64_t epoch = !value ? (live ? local_now() : FIXED_START) :
                    !strcmp(value, "now") ? local_now() : atoll(value);
    if (package) {
        struct package_reader *r = package_begin(session_flash_size, (uint64_t)mib << 20);
        d = read_file(package, &n);
        package_feed(r, d, n);
        free(d);
        for (int i = 2; i < argc; i++) {
            char *path = argv[i] + 4, *file = strchr(path, '=');
            if (strncmp(argv[i], "add=", 4) || !file)
                continue;
            *file++ = 0;
            d = read_file(file, &n);
            package_add(r, path, d, n);
            free(d);
        }
        for (int i = 2; i < argc; i++)
            if (!strncmp(argv[i], "set=", 4))
                package_setting(r, argv[i] + 4);
        if ((value = option(argc, argv, "open")))
        {
            const char *file = strchr(value, ':');
            char *plugin = strndup(value, strcspn(value, ":"));
            package_open(r, plugin, file ? file + 1 : "");
            free(plugin);
        }
        error = package_end(r, &p);
    } else {
        p.flash_size = session_flash_size;
        p.flash = malloc(p.flash_size);
    }
    if (!error && flash) {
        d = read_file(flash, &n);
        memset(p.flash, 0xff, p.flash_size);
        memcpy(p.flash, d, n < p.flash_size ? n : p.flash_size);
        p.flash_used = n;
        free(d);
    }
    if (!error && card) {
        sdcard_free(p.card);
        p.card = read_card(card);
    }
    if (!error && option(argc, argv, "nocard")) {
        sdcard_free(p.card);
        p.card = NULL;
    }
    if (!error)
        error = session_start(&player[players].s, argv[1], &p, epoch);
    if (error) {
        printf("error %s\n", error);
        exit(1);
    }
    struct machine *m = player[players++].s.m;
    m->audio = on_audio;
    m->log = on_log;
    m->trap = on_trap;
    m->ctx = &player[players - 1];
    value = option(argc, argv, "mic");
    if (value && strcmp(value, "none") && (error = set_mic(m, value))) {
        printf("error %s\n", error);
        exit(1);
    }
    if (!value && option(argc, argv, "window"))
        m->mic = mic_live();                    /* window.c feeds it */
    if (m->bt) {
        uint8_t address[6];
        memcpy(address, btc_address(m->bt), 6);
        address[0] = players;           /* one of its own for each */
        btc_set_address(m->bt, address);
        air_join(air, m->bt);
    }
}

/* These need the program for one player alone. */
static bool alone(int argc, char **argv)
{
    static const char *const keys[] = { "gdb", "usbip", "usb", "window", "step" };
    for (unsigned k = 0; k < sizeof keys / sizeof *keys; k++)
        if (option(argc, argv, keys[k]))
            return true;
    return false;
}

int main(int argc, char **argv)
{
    static char line[1024];
    const char *error = NULL, *value;

    air = air_new();
    for (int from = 0, to; from < argc; from = to) {
        for (to = from + 1; to < argc && strcmp(argv[to], "and"); to++)
            ;
        if (players == AIR_MEMBERS || ((from || to < argc) && alone(argc, argv)))
            usage();
        start_player(to - from, argv + from);
    }
    if ((value = option(argc, argv, "window")) &&
        !(window = window_open(s, argv[1], atoi(value), &error))) {
        printf("error %s\n", error);
        return 1;
    }
    bool full_speed = (value = option(argc, argv, "usb"));
    if (full_speed && strcmp(value, "full"))
        usage();
    if ((value = option(argc, argv, "usbip")) &&
        !(usbip = usbip_open(s->m, argv[1], atoi(value), full_speed, &error))) {
        printf("error %s\n", error);
        return 1;
    }
    if ((value = option(argc, argv, "gdb"))) {
        if ((error = open_gdb(value, NULL))) {
            printf("error %s\n", error);
            return 1;
        }
        fprintf(stderr, "waiting for GDB on 127.0.0.1:%s\n", value);
        gdb_wait(gdb);
    }
    setvbuf(stdin, NULL, _IONBF, 0);    /* next_line() asks poll() */
    puts("ok ready");
    fflush(stdout);
    if (window && !option(argc, argv, "step")) {
        run(UINT64_MAX, false);
        fprintf(stderr, "%s\n", window_closed ? "window closed" : session_end_reason(s));
        strcpy(line, "quit");
    }
    while (strncmp(line, "quit", 4) && next_line(line, sizeof line) && strncmp(line, "quit", 4)) {
        const char *e = command(line);
        if (e)
            printf("error %s\n", e);
        fflush(stdout);
    }
    for (unsigned i = 0; i < players; i++)
        wav_close(&player[i]);
    if (gdb)
        gdb_close(gdb);
    if (usbip)
        usbip_close(usbip);
    if (window)
        window_close(window);
    for (unsigned i = 0; i < players; i++) {
        mic_free(player[i].s.m->mic);
        session_free(&player[i].s);
    }
    headset_free(headset);
    if (headset_file)
        fclose(headset_file);
    air_free(air);
    return 0;
}

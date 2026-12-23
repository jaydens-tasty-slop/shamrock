/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Shamrock without a window: commands on stdin, one line of answer each on
 * stdout ("ok ..." or "error ..."). Guest time only passes in `run`, so a
 * script always gives the same result. See usage(). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "panel.h"
#include "session.h"

static struct session s;
static FILE *wav;
static uint32_t wav_frames, wav_rate;

static void usage(void)
{
    fprintf(stderr,
        "usage: shamrock PLAYER PACKAGE.tar.xz [card=MIB] [time=EPOCH]\n"
        "                [add=/CARD/PATH=FILE]...\n"
        "       shamrock PLAYER flash=FLASH.bin [cardimg=CARD.img] [time=EPOCH]\n"
        "commands on stdin:\n"
        "  run MS            let guest time pass; answers the time and the state\n"
        "  key NAME down|up  up down left right select power volup voldown ...\n"
        "  touch ID X Y down|up\n"
        "  fb FILE           the panel as a PPM; answers the backlight, 0-100\n"
        "  peek ADDR LEN FILE   guest RAM\n"
        "  wav FILE | wav -  record the sound; stop\n"
        "  card FILE         the card's image as it is now\n"
        "  regs, stats, quit\n");
    exit(2);
}

static void put32(FILE *f, uint32_t v) { fwrite(&v, 4, 1, f); }

static void wav_close(void)
{
    if (!wav)
        return;
    fseek(wav, 0, SEEK_SET);
    fwrite("RIFF", 4, 1, wav);
    put32(wav, 36 + wav_frames * 4);
    fwrite("WAVEfmt ", 8, 1, wav);
    put32(wav, 16);
    put32(wav, 0x00020001);
    put32(wav, wav_rate);
    put32(wav, wav_rate * 4);
    put32(wav, 0x00100004);
    fwrite("data", 4, 1, wav);
    put32(wav, wav_frames * 4);
    fclose(wav);
    wav = NULL;
}

static void on_audio(void *ctx, const int16_t *stereo, unsigned frames, unsigned rate)
{
    (void)ctx;
    if (!wav)
        return;
    wav_rate = rate;
    wav_frames += frames;
    fwrite(stereo, 4, frames, wav);
}

static void on_log(void *ctx, const char *text)
{
    (void)ctx;
    fprintf(stderr, "[%.3f] %s\n", s.m->now / 1e9, text);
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

static const char *fb(const char *name)
{
    struct panel *p = s.m->panel;
    uint16_t *px = malloc(p->width * p->height * sizeof *px);
    FILE *f = fopen(name, "wb");
    if (!f) {
        free(px);
        return "can't write the file";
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
    fclose(f);
    return NULL;
}

static const char *command(char *line)
{
    char *word[6] = { 0 };
    unsigned n = 0;
    for (char *w = strtok(line, " \r\n"); w && n < 6; w = strtok(NULL, " \r\n"))
        word[n++] = w;
    if (!n)
        return "no command";
    if (!strcmp(word[0], "run") && n == 2) {
        session_run(&s, s.m->now + (uint64_t)(atof(word[1]) * 1e6));
        printf("ok %.3f %s\n", s.m->now / 1e6, session_end_reason(&s));
    } else if (!strcmp(word[0], "key") && n == 3) {
        s.m->key(s.m, word[1], !strcmp(word[2], "down"));
        puts("ok");
    } else if (!strcmp(word[0], "touch") && n == 5) {
        if (!s.m->touch)
            return "this player has no touch panel";
        s.m->touch(s.m, atoi(word[1]), atoi(word[2]), atoi(word[3]),
                   !strcmp(word[4], "down"));
        puts("ok");
    } else if (!strcmp(word[0], "fb") && n == 2) {
        const char *e = fb(word[1]);
        if (e)
            return e;
        printf("ok %u\n", s.m->brightness);
    } else if (!strcmp(word[0], "peek") && n == 4) {
        uint32_t at = strtoul(word[1], NULL, 0), len = strtoul(word[2], NULL, 0);
        uint8_t *p = guest_ptr(s.m, at, len);
        FILE *f = p ? fopen(word[3], "wb") : NULL;
        if (!f)
            return p ? "can't write the file" : "not in RAM or flash";
        fwrite(p, 1, len, f);
        fclose(f);
        puts("ok");
    } else if (!strcmp(word[0], "wav") && n == 2) {
        wav_close();
        if (strcmp(word[1], "-")) {
            wav = fopen(word[1], "wb");
            if (!wav)
                return "can't write the file";
            wav_frames = 0;
            wav_rate = 44100;
            fseek(wav, 44, SEEK_SET);
        }
        puts("ok");
    } else if (!strcmp(word[0], "card") && n == 2) {
        static uint8_t b[SD_BLOCK];
        FILE *f = fopen(word[1], "wb");
        if (!f || !s.m->card)
            return f ? "no card" : "can't write the file";
        for (uint32_t i = 0; sdcard_read(s.m->card, i, b); i++)
            fwrite(b, 1, sizeof b, f);
        fclose(f);
        puts("ok");
    } else if (!strcmp(word[0], "regs")) {
        uint32_t r[17];
        cpu_registers(s.cpu, r);
        printf("ok");
        for (unsigned i = 0; i < 17; i++)
            printf(" %08x", r[i]);
        puts("");
    } else if (!strcmp(word[0], "stats")) {
        printf("ok instructions=%llu guest_ms=%.3f idle_ms=%.3f host_ms=%.1f\n",
               (unsigned long long)cpu_instructions(s.cpu), s.m->now / 1e6,
               cpu_idle(s.cpu) / 1e6, clock() * 1e3 / CLOCKS_PER_SEC);
    } else {
        return "unknown command or wrong number of words";
    }
    return NULL;
}

int main(int argc, char **argv)
{
    struct package p = { 0 };
    const char *error = NULL, *cardimg = NULL;
    unsigned card_mib = 1024;
    bool adding = false;
    time_t clock_now = time(NULL);
    struct tm local = *localtime(&clock_now);
    int64_t epoch = clock_now + local.tm_gmtoff;
    static char line[1024];
    size_t n;

    if (argc < 3)
        usage();
    for (int i = 3; i < argc; i++) {
        if (!strncmp(argv[i], "card=", 5))
            card_mib = atoi(argv[i] + 5);
        else if (!strncmp(argv[i], "cardimg=", 8))
            cardimg = argv[i] + 8;
        else if (!strncmp(argv[i], "add=", 4) && strchr(argv[i] + 4, '='))
            adding = true;
        else if (!strncmp(argv[i], "time=", 5))
            epoch = atoll(argv[i] + 5);
        else
            usage();
    }
    if (!strncmp(argv[2], "flash=", 6)) {
        uint8_t *d = read_file(argv[2] + 6, &n);
        p.flash_size = session_flash_size;
        p.flash = malloc(p.flash_size);
        memset(p.flash, 0xff, p.flash_size);
        memcpy(p.flash, d, n < p.flash_size ? n : p.flash_size);
        free(d);
        if (cardimg) {
            d = read_file(cardimg, &n);
            static const uint8_t zero[SD_BLOCK];
            p.card = sdcard_new(n);
            for (uint32_t i = 0; i < p.card->blocks; i++)
                if (memcmp(d + (size_t)i * SD_BLOCK, zero, SD_BLOCK))
                    sdcard_write(p.card, i, d + (size_t)i * SD_BLOCK);
            free(d);
        }
    } else {
        uint8_t *d = read_file(argv[2], &n);
        struct package_reader *r = package_begin(session_flash_size,
                                                 (uint64_t)card_mib << 20);
        package_feed(r, d, n);
        free(d);
        for (int i = 3; adding && i < argc; i++) {
            char *path = argv[i] + 4, *file;
            if (strncmp(argv[i], "add=", 4))
                continue;
            file = strchr(path, '=');
            *file++ = 0;
            d = read_file(file, &n);
            package_add(r, path, d, n);
            free(d);
        }
        error = package_end(r, &p);
    }
    if (!error)
        error = session_start(&s, argv[1], &p, epoch);
    if (error) {
        printf("error %s\n", error);
        return 1;
    }
    s.m->audio = on_audio;
    s.m->log = on_log;
    puts("ok ready");
    fflush(stdout);
    while (fgets(line, sizeof line, stdin) && strncmp(line, "quit", 4)) {
        const char *e = command(line);
        if (e)
            printf("error %s\n", e);
        fflush(stdout);
    }
    wav_close();
    session_free(&s);
    return 0;
}

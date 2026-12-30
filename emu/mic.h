/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What a player's microphone hears: a WAV file, or sound that comes in as it
 * happens. A machine without one (NULL) records silence. */
#ifndef SHAMROCK_MIC_H
#define SHAMROCK_MIC_H
#include "machine.h"

struct mic;
/* A WAV file of 16-bit samples, over and over from guest time `from` on: what is
 * recorded depends on the time alone. NULL and *error: it isn't one. */
struct mic *mic_file(const uint8_t *wav, size_t n, uint64_t from, const char **error);
/* Sound fed as it happens, played back a little later: what comes in uneven
 * pieces has to last. It never falls further behind than MIC_MOST_MS. */
struct mic *mic_live(void);
bool mic_is_live(const struct mic *mic);
/* Rate 0: what is left belongs to a recording that is over. */
void mic_feed(struct mic *mic, const int16_t *mono, unsigned n, unsigned rate);
void mic_free(struct mic *mic);
/* n samples from guest time `at` on; mic may be NULL */
void mic_hear(struct mic *mic, uint64_t at, int16_t *mono, unsigned n, unsigned rate);

#define MIC_MOST_MS 120

/* An ADC's transfer under way: the sound is there when it ends. */
struct capture {
    uint32_t to, bytes;             /* 0 bytes: none */
    uint64_t from;
    unsigned channels, rate;
    float gain;
};
/* It has ended: the microphone's sound on all its channels */
void capture_done(struct machine *m, struct capture *c);
#endif

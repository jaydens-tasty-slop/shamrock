/* SPDX-License-Identifier: GPL-2.0-or-later */
/* An SBC decoder: what a Bluetooth headset hears. */
#ifndef SHAMROCK_SBC_H
#define SHAMROCK_SBC_H
#include <stdbool.h>
#include <stdint.h>

#define SBC_SAMPLES 128u        /* of each channel, at most in a frame */

struct sbc_frame {
    unsigned rate, blocks, bands, channels, pool, bytes, samples;
    enum { SBC_MONO, SBC_DUAL, SBC_STEREO, SBC_JOINT } mode;
    bool snr;                   /* how it gives out the bits; else by loudness */
};
struct sbc {                    /* zeroed: at the start */
    float v[2][160];
};

/* What the header says; false: there is no whole frame at p */
bool sbc_header(const uint8_t *p, unsigned n, struct sbc_frame *f);
/* A frame that sbc_header() was content with: f->samples of stereo to out */
void sbc_decode(struct sbc *s, const uint8_t *p, const struct sbc_frame *f, int16_t *out);
#endif

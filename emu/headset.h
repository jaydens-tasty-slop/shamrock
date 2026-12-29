/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A Bluetooth headset made of software: a controller (btc.h) with a small host
 * on it, an A2DP sink that takes SBC and answers whoever pairs with it. It
 * counts, notices where a real one would have had nothing to play, and hands on
 * the frames and their sound. */
#ifndef SHAMROCK_HEADSET_H
#define SHAMROCK_HEADSET_H
#include <stdbool.h>
#include <stdint.h>

struct air;
struct headset;
struct sbc_frame;
#define HEADSET_NAME "Shamrock Headset"

struct headset_state {
    bool linked, open, streaming, remote;   /* remote: its buttons reach the player */
    unsigned rate, bitpool;                 /* of the last frame */
    unsigned packets, frames;
    double seconds;                         /* of music */
    unsigned missing;                       /* packets, by their numbers */
    unsigned bad;                           /* frames whose header or length is wrong */
    unsigned gaps;                          /* it had nothing to play, for gap_ms in all */
    double gap_ms, longest_ms;
    double least_ms;                        /* the least it had in store since the stream began */
};

/* Each SBC frame as it came, and its stereo samples */
typedef void headset_frame(void *ctx, const uint8_t *sbc, const struct sbc_frame *f,
                           const int16_t *stereo);
/* number: for its address, if there are several */
struct headset *headset_new(struct air *air, unsigned number, uint64_t now, headset_frame *frame,
                            void *ctx);
void headset_free(struct headset *h);
/* As a machine: in steps of AIR_SLICE at most, after or before the others. */
void headset_run(struct headset *h, uint64_t until);
struct headset_state headset_state(const struct headset *h);
/* A button of the headset: play, pause, stop, next, previous, volup, voldown.
 * false: there is none of that name, or nobody to tell. */
bool headset_press(struct headset *h, const char *button);
#endif

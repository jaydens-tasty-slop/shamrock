/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdlib.h>
#include "air.h"
#include "btc.h"

struct air *air_new(void)
{
    struct air *a = calloc(1, sizeof *a);
    a->delay_us = 3000;
    a->distance = 1;
    return a;
}

void air_free(struct air *a) { free(a); }

bool air_join(struct air *a, struct btc *c)
{
    for (unsigned i = 0; i < AIR_MEMBERS; i++)
        if (!a->member[i]) {
            a->member[i] = c;
            btc_set_air(c, a);
            return true;
        }
    return false;
}

void air_leave(struct air *a, struct btc *c)
{
    for (unsigned i = 0; i < AIR_MEMBERS; i++)
        if (a->member[i] == c)
            a->member[i] = NULL;
    btc_set_air(c, NULL);
}

void air_transmit(struct air *a, struct btc *from, uint64_t arrives, uint64_t now,
                  const uint8_t *message, unsigned n)
{
    if (arrives < now + AIR_SLICE)
        arrives = now + AIR_SLICE;
    for (unsigned i = 0; i < AIR_MEMBERS; i++)
        if (a->member[i] && a->member[i] != from)
            btc_hear(a->member[i], arrives, message, n);
    if (a->elsewhere)
        a->elsewhere(a->ctx, message, n, (arrives - now) / 1000);
}

void air_receive(struct air *a, uint64_t at, const uint8_t *message, unsigned n)
{
    for (unsigned i = 0; i < AIR_MEMBERS; i++)
        if (a->member[i])
            btc_hear(a->member[i], at, message, n);
}

/* A guess, not measured: -45 dBm at a metre, 25 dB less for ten times the way. */
int air_rssi(const struct air *a)
{
    return -45 - (int)lrintf(25 * log10f(a->distance ? (float)a->distance : 1));
}

/* A guess as well: whole down to -75 dBm (16 m), nothing from -90 (63 m) */
unsigned air_loss(const struct air *a)
{
    int far = (-75 - air_rssi(a)) * 100 / 15;
    unsigned loss = a->loss + (far > 0 ? far : 0);
    return loss > 100 ? 100 : loss;
}

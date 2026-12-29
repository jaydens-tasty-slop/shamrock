/* SPDX-License-Identifier: GPL-2.0-or-later */
/* What is between Bluetooth controllers: it carries their messages, late and
 * with losses. Everything happens in guest time and with the controllers' own
 * random numbers, so two players in one program do the same in every run, as
 * long as each runs for no more than AIR_SLICE at a time. */
#ifndef SHAMROCK_AIR_H
#define SHAMROCK_AIR_H
#include <stdbool.h>
#include <stdint.h>

struct btc;
#define AIR_MEMBERS 8u
#define AIR_SLICE   2000000u    /* ns: nothing arrives sooner than this */
#define AIR_MESSAGE 1100u       /* bytes, the longest */
#define AIR_HEADER  15u

struct air {
    struct btc *member[AIR_MEMBERS];
    unsigned delay_us;          /* from one player to the other */
    unsigned loss;              /* percent of the transmissions, beside the distance's */
    unsigned distance;          /* metres */
    /* Players elsewhere (another tab): every message, and in how many us it
     * arrives. NULL: there are none. */
    void (*elsewhere)(void *ctx, const uint8_t *message, unsigned n, unsigned us);
    void *ctx;
};

struct air *air_new(void);
void air_free(struct air *a);   /* not its members */
bool air_join(struct air *a, struct btc *c);
void air_leave(struct air *a, struct btc *c);
void air_transmit(struct air *a, struct btc *from, uint64_t arrives, uint64_t now,
                  const uint8_t *message, unsigned n);
/* A message from elsewhere, for every member here. */
void air_receive(struct air *a, uint64_t at, const uint8_t *message, unsigned n);
int air_rssi(const struct air *a);          /* dBm */
unsigned air_loss(const struct air *a);     /* percent, the distance's too; 100: out of range */
#endif

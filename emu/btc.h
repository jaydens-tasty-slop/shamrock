/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A Bluetooth controller made of software: HCI packets on one side, the air
 * (air.h) on the other. It has no thread: whoever owns it calls btc_turn() at
 * btc_next(). Time is guest nanoseconds. */
#ifndef SHAMROCK_BTC_H
#define SHAMROCK_BTC_H
#include <stdbool.h>
#include <stdint.h>

struct air;
struct btc;

/* What a controller needs of its host. */
struct btc_host {
    void *ctx;
    /* A packet from the controller, its H4 type first. false: no room now, it
     * comes again a little later. */
    bool (*receive)(void *ctx, const uint8_t *h4, unsigned n);
    /* btc_next() is earlier than it was. */
    void (*wake)(void *ctx);
    /* A host that breaks the rules, for whoever writes one. */
    void (*log)(void *ctx, const char *text);
};

struct btc *btc_new(const struct btc_host *host, const uint8_t address[6]);
void btc_free(struct btc *c);
/* Addresses are least significant byte first, as HCI has them. */
const uint8_t *btc_address(const struct btc *c);
void btc_set_address(struct btc *c, const uint8_t address[6]);
/* Off: every link is gone without a word, as when the power goes. */
void btc_power(struct btc *c, bool on, uint64_t now);
/* A packet from the host, its H4 type first. */
void btc_send(struct btc *c, uint64_t now, const uint8_t *h4, unsigned n);
uint64_t btc_next(const struct btc *c);
void btc_turn(struct btc *c, uint64_t now);

/* The air's: where it is, and a message that arrives at `at`. */
void btc_set_air(struct btc *c, struct air *a);
void btc_hear(struct btc *c, uint64_t at, const uint8_t *message, unsigned n);
/* For a look from outside: how many links are up, packets of data sent and
 * received, and transmissions that were lost and repeated. */
struct btc_state {
    bool on, discoverable, connectable, encrypted;
    unsigned links, sent, received, repeated;
};
struct btc_state btc_state(const struct btc *c);
#endif

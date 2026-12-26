/* SPDX-License-Identifier: GPL-2.0-or-later */
/* USB/IP on 127.0.0.1: the player as a USB device of whoever attaches it. */
#ifndef SHAMROCK_USBIP_H
#define SHAMROCK_USBIP_H
#include <poll.h>
#include "machine.h"

enum { USBIP_FDS = 5 };
struct usbip;
/* player: goes into the serial number. full_speed: a port without high speed.
 * NULL and *error: it can't. */
struct usbip *usbip_open(struct machine *m, const char *player, unsigned port, bool full_speed,
                         const char **error);
void usbip_close(struct usbip *u);
/* What to poll(), and what to do then, or anyway between slices of guest time */
unsigned usbip_fds(const struct usbip *u, struct pollfd fds[USBIP_FDS]);
void usbip_turn(struct usbip *u);
/* The answers and changes so far: a script waits for the next. */
unsigned usbip_news(const struct usbip *u);
/* "not connected", "asking", "ready" or "attached" */
const char *usbip_state(const struct usbip *u);
#endif

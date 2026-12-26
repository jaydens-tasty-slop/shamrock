/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The PC's side of a USB port: it finds the player, asks what it is, and
 * carries transfers at the pace of the bus. */
#ifndef SHAMROCK_USBHOST_H
#define SHAMROCK_USBHOST_H
#include <stddef.h>
#include "usb.h"

/* A transfer, with Linux's fields and error numbers (they go over USB/IP). */
struct urb {
    struct urb *next;
    uint32_t id;
    unsigned ep;
    bool in, short_is_error, end_with_zero;
    uint8_t setup[8];               /* endpoint 0's */
    uint8_t *data;                  /* length bytes */
    unsigned length, done;
    int status;
    int stage, errors;              /* the host's own */
    void (*complete)(void *ctx, struct urb *);
    void *ctx;
};
enum { URB_STALL = -32, URB_NO_ANSWER = -71, URB_OVERFLOW = -75, URB_UNLINKED = -104,
       URB_GONE = -108, URB_SHORT = -121 };

struct usbhost;
/* full_speed: a port without high speed. came: the player has been asked
 * everything; gone: it left or was reset. */
struct usbhost *usbhost_new(struct usb_port *p, bool full_speed, void (*came)(void *ctx),
                            void (*gone)(void *ctx), void *ctx);
void usbhost_free(struct usbhost *h);
/* Its device descriptor (18 bytes) and its configuration's, or NULL. */
const uint8_t *usbhost_device(const struct usbhost *h);
const uint8_t *usbhost_config(const struct usbhost *h, size_t *n);
void usbhost_submit(struct usbhost *h, struct urb *u);
/* Without a complete(): NULL if it is over already. */
struct urb *usbhost_unlink(struct usbhost *h, uint32_t id);
/* As if just plugged in: ends every transfer. */
void usbhost_restart(struct usbhost *h);
#endif

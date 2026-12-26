/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The USB socket: a player's controller on one side, a host on the other,
 * and the packets of a full-speed or high-speed bus between them. */
#ifndef SHAMROCK_USB_H
#define SHAMROCK_USB_H
#include <stdbool.h>
#include <stdint.h>

enum usb_pid { USB_SETUP, USB_OUT, USB_IN };
/* What a packet gets for an answer when it isn't the number of its bytes */
enum { USB_NAK = -1, USB_STALL = -2, USB_NO_ANSWER = -3 };
enum { USB_PACKET_MAX = 512, USB_FULL_SPEED_MAX = 64 /* and endpoint 0's */ };

struct usb_port {
    /* the controller's */
    bool connected;                 /* the cable is in and the pull-up on */
    bool changed;                   /* a NAK from before may no longer hold */
    bool high;                      /* the speed, settled by bus_reset() */
    /* A packet starts: NAK, no answer, or how many bytes come (of an IN) */
    int (*start)(struct usb_port *p, enum usb_pid pid, unsigned address, unsigned ep);
    /* and has ended: what start() let through takes effect */
    int (*packet)(struct usb_port *p, enum usb_pid pid, unsigned address,
                  unsigned ep, uint8_t *data, unsigned n);
    void (*bus_reset)(struct usb_port *p);
    void (*wake)(struct usb_port *p);   /* the host has something to do again */
    void *owner;                    /* wake()'s */
    /* the host's turn: when it wants the next one (NEVER: after a change).
     * NULL: a charger. */
    uint64_t (*turn)(void *host, uint64_t now);
    void *host;
    bool offers_high;               /* its side of the port can do high speed */
    uint64_t busy;                  /* the bus, with a packet, until then */
    unsigned coming, coming_ep;     /* its bytes, if start() let an OUT through */
};
#endif

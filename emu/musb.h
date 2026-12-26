/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The SL6801's and SL6806's USB controller: a device with a control
 * endpoint and MUSB's register layout. */
#ifndef SHAMROCK_MUSB_H
#define SHAMROCK_MUSB_H
#include "machine.h"
#include "usb.h"

#define MUSB_SIZE 0x400u

struct musb;
/* sl6806: with high speed, and room for two packets in endpoint 1's OUT FIFO.
 * wake: the chip gives the host a turn. */
struct musb *musb_new(struct machine *m, unsigned irq, unsigned dma_irq, bool sl6806,
                      void (*wake)(struct usb_port *));
struct usb_port *musb_port(struct musb *u);
void musb_reset(struct musb *u);
void musb_clock(struct musb *u, bool on);   /* off: its registers are lost */
void musb_cable(struct musb *u, bool in);
uint32_t musb_read(struct musb *u, unsigned reg, unsigned size);
void musb_write(struct musb *u, unsigned reg, uint32_t v, unsigned size);
#endif

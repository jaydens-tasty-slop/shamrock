/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Registers and what was measured of them: Rockbox's usb-regs-yp3.h and the
 * driver beside it; the rest is as in Mentor's MUSB. One packet per FIFO, but
 * the SL6806's EP1 OUT FIFO holds two unless RXMAXP is more than half of it
 * (measured at both speeds; its size, 1024, is a guess from that). With two at
 * high speed RXCOUNT loses one now and then. What a release costs while the
 * next packet comes in isn't here, nor that its DMA misses packets that wait
 * when it starts. */
#include <stdlib.h>
#include <string.h>
#include "musb.h"

enum { FADDR = 0x00, POWER = 0x01, INTRTX = 0x02, INTRRX = 0x04, INTRTXE = 0x06,
       INTRRXE = 0x08, INTRUSB = 0x0a, INTRUSBE = 0x0b, FRAME = 0x0c, INDEX = 0x0e,
       TXMAXP = 0x10, TXCSR = 0x12, RXMAXP = 0x14, RXCSR = 0x16, RXCOUNT = 0x18,
       FIFO = 0x20, HWVERS = 0x6c,
       DMA_INTR = 0x200, DMA_CTRL = 0x204, DMA_ADDR = 0x208, DMA_COUNT = 0x20c };
enum { HSMODE = 0x10, HSENAB = 0x20, SOFTCONN = 0x40, INT_RESET = 0x04 };
/* EP0's CSR */
enum { C0_OUT_READY = 0x01, C0_IN_READY = 0x02, C0_SENT_STALL = 0x04,
       C0_DATA_END = 0x08, C0_SETUP_END = 0x10, C0_SEND_STALL = 0x20,
       C0_SERVICED_OUT = 0x40, C0_SERVICED_SETUP = 0x80 };
enum { TX_READY = 0x01, TX_NOT_EMPTY = 0x02, TX_FLUSH = 0x08, TX_SEND_STALL = 0x10,
       TX_SENT_STALL = 0x20, TX_DMA = 0x1000, TX_AUTO_SET = 0x8000 };
enum { RX_READY = 0x01, RX_FULL = 0x02, RX_FLUSH = 0x10, RX_SEND_STALL = 0x20,
       RX_SENT_STALL = 0x40, RX_DMA = 0x2000, RX_AUTO_CLEAR = 0x8000 };
enum { DMA_ON = 1, DMA_TX = 2, DMA_IRQ = 8 };
enum { ENDPOINTS = 4, EP1_FIFO = 1024 };
/* RXCOUNT was wrong after 1 to 8 MB of 512-byte packets; what makes it so is
 * not known: here every so many releases with the second packet in */
enum { LOSES_COUNT = 4000 };

/* n bytes in it, those before at read. An OUT FIFO's oldest packet is its first
 * bytes; endpoint 0 has only one and doesn't count it. */
struct fifo { uint8_t data[2 * USB_PACKET_MAX]; unsigned n, at, first, packets, lost; };
struct endpoint {
    uint16_t txmaxp, txcsr, rxmaxp, rxcsr;
    struct fifo tx, rx;
};
struct musb {
    struct usb_port port;           /* first */
    struct machine *m;
    unsigned irq, dma_irq;
    bool sl6806, clock, cable;
    unsigned seconds;               /* releases with a second packet in, at high speed */
    uint8_t r[MUSB_SIZE];           /* those that only hold what was written */
    uint16_t intrtx, intrrx;
    uint8_t intrusb, dma_intr;
    struct endpoint ep[ENDPOINTS];
    /* the control transfer under way */
    bool control, control_in, no_data;
};

static uint32_t get(const struct musb *u, unsigned reg, unsigned size)
{
    uint32_t v = 0;
    memcpy(&v, u->r + reg, size);
    return v;
}
static void put(struct musb *u, unsigned reg, uint32_t v, unsigned size)
{
    memcpy(u->r + reg, &v, size);
}

static void lines(struct musb *u)
{
    irq_line(u->m, u->irq, (u->intrtx & get(u, INTRTXE, 2)) || (u->intrrx & get(u, INTRRXE, 2)) ||
                           (u->intrusb & u->r[INTRUSBE]));
    irq_line(u->m, u->dma_irq, u->dma_intr && get(u, DMA_CTRL, 2) & DMA_IRQ);
}

static void changed(struct musb *u)
{
    u->port.changed = true;
    u->port.wake(&u->port);
}

static void connection(struct musb *u)
{
    bool on = u->clock && u->cable && u->r[POWER] & SOFTCONN;
    if (on != u->port.connected) {
        u->port.connected = on;
        u->port.high = false;
        u->r[POWER] &= ~HSMODE;
        changed(u);
    }
}

/* ---- an OUT FIFO's packets ---- */
static bool full(const struct musb *u, unsigned ep)
{
    const struct endpoint *e = &u->ep[ep];
    return e->rx.packets >= (u->sl6806 && ep == 1 && e->rxmaxp <= EP1_FIFO / 2 ? 2 : 1);
}

/* RXCOUNT: what there is to read, with what has come of a packet still on the
 * bus (measured). With two in it reads 64 (measured, at full speed, only with
 * full 64-byte packets): that it never says more than one packet's size is a
 * guess from that. Behind a short packet nothing is counted: 31 bytes and then
 * a write's data, sent in one go, read 31 at once and up to 3 ms later, every
 * time (one real YP4 and one D30, full speed, 2026-12-29). Whether the
 * chip refuses the second packet meanwhile isn't known: here it waits. Once it
 * has lost a packet it stays that much short, below 0 too (measured). */
static unsigned count(const struct musb *u, unsigned ep)
{
    const struct fifo *f = &u->ep[ep].rx;
    const struct usb_port *p = &u->port;
    unsigned n = f->n - f->at, max = u->ep[ep].rxmaxp;
    if (!u->sl6806 || !ep)
        return n;
    if (f->packets && f->first < max)
        return ((f->at < f->first ? f->first - f->at : 0) - f->lost) & 0xffff;
    if (p->coming && p->coming_ep == ep && p->busy > u->m->now) {
        uint64_t left = (p->busy - u->m->now) * (p->high ? 480 : 12) / 8000;
        n += left < p->coming ? p->coming - left : 0;
    }
    return ((n < max ? n : max) - f->lost) & 0xffff;
}

static void comes_in(struct musb *u, unsigned ep, const uint8_t *data, unsigned n)
{
    struct endpoint *e = &u->ep[ep];
    struct fifo *f = &e->rx;
    memcpy(f->data + f->n, data, n);
    f->n += n;
    if (f->packets++)
        return;                     /* it waits behind the first */
    f->first = n;
    e->rxcsr |= RX_READY;
    if (!(e->rxcsr & RX_DMA))
        u->intrrx |= 1u << ep;
}

/* The oldest packet goes; the next one is ready at once. */
static void release(struct musb *u, unsigned ep)
{
    struct endpoint *e = &u->ep[ep];
    struct fifo *f = &e->rx;
    if (!f->packets)
        return;
    f->n -= f->first;
    memmove(f->data, f->data + f->first, f->n);
    f->at = f->at > f->first ? f->at - f->first : 0;
    f->first = f->n;
    if (--f->packets && u->port.high && ++u->seconds % LOSES_COUNT == 0)
        f->lost += f->first;
    if (!f->packets)
        e->rxcsr &= ~RX_READY;
    else if (!(e->rxcsr & RX_DMA))
        u->intrrx |= 1u << ep;
    changed(u);
}

/* ---- its DMA: channel 0, a request per packet ---- */
static bool dma_packet(struct musb *u)
{
    uint32_t ctrl = get(u, DMA_CTRL, 2), at = get(u, DMA_ADDR, 4), left = get(u, DMA_COUNT, 4);
    unsigned ep = ctrl >> 4 & (ENDPOINTS - 1);
    struct endpoint *e = &u->ep[ep];
    bool tx = ctrl & DMA_TX;
    struct fifo *f = tx ? &e->tx : &e->rx;
    if (!(ctrl & DMA_ON) || !left ||
        (tx ? !(e->txcsr & TX_DMA) || e->txcsr & TX_READY
            : !(e->rxcsr & RX_DMA) || !(e->rxcsr & RX_READY)))
        return false;
    unsigned max = tx ? e->txmaxp : e->rxmaxp, n = left < max ? left : max;
    if (n > USB_PACKET_MAX)
        n = USB_PACKET_MAX;
    if (!n || (!tx && f->first < f->at + n))
        return false;           /* a short packet stays, without an interrupt (measured) */
    uint8_t *p = guest_ptr(u->m, at, n);
    if (!p) {
        machine_log(u->m, "USB DMA outside of RAM: %08x", (unsigned)at);
        return false;
    }
    if (tx) {
        memcpy(f->data, p, n);
        f->n = n;
        if (e->txcsr & TX_AUTO_SET && n == max)
            e->txcsr |= TX_READY | TX_NOT_EMPTY;
    } else {
        memcpy(p, f->data + f->at, n);
        guest_wrote(u->m, at, n);
        f->at += n;
        if (e->rxcsr & RX_AUTO_CLEAR)
            release(u, ep);
    }
    put(u, DMA_ADDR, at + n, 4);
    put(u, DMA_COUNT, left - n, 4);
    if (left == n) {
        put(u, DMA_CTRL, ctrl & ~DMA_ON, 2);
        u->dma_intr |= 1;
    }
    changed(u);
    return !tx;             /* the FIFO's other packet may wait */
}

static void dma(struct musb *u)
{
    while (dma_packet(u))
        ;
}

/* ---- packets from the host ---- */
static int take(struct fifo *f, uint8_t *data)
{
    unsigned n = f->n;
    memcpy(data, f->data, n);
    f->n = f->at = 0;
    return n;
}

static void give(struct fifo *f, const uint8_t *data, unsigned n)
{
    memcpy(f->data, data, n);
    f->n = n;
    f->at = 0;
}

static void control_ends(struct musb *u, bool early)
{
    struct endpoint *e = &u->ep[0];
    e->txcsr &= ~(C0_DATA_END | C0_IN_READY);
    e->tx.n = 0;
    if (early)
        e->txcsr |= C0_SETUP_END;
    u->control = false;
}

static int control_packet(struct musb *u, enum usb_pid pid, uint8_t *data, unsigned n)
{
    struct endpoint *e = &u->ep[0];
    int answer = 0;
    if (pid == USB_SETUP) {
        if (n != 8)
            return USB_NO_ANSWER;
        control_ends(u, u->control);
        e->txcsr &= ~C0_SEND_STALL;
        e->txcsr |= C0_OUT_READY;
        give(&e->rx, data, n);
        u->control = true;
        u->no_data = !data[6] && !data[7];
        u->control_in = data[0] & 0x80 && !u->no_data;
    } else if (e->txcsr & C0_SEND_STALL) {
        e->txcsr = (e->txcsr & ~C0_SEND_STALL) | C0_SENT_STALL;
        control_ends(u, false);
        answer = USB_STALL;
    } else if (e->txcsr & C0_OUT_READY || !u->control) {
        return USB_NAK;
    } else if (pid == USB_IN && u->control_in) {
        if (!(e->txcsr & C0_IN_READY))
            return USB_NAK;
        answer = take(&e->tx, data);
        e->txcsr &= ~C0_IN_READY;
    } else if (pid == USB_IN) {                 /* the status of an OUT request */
        if (!(e->txcsr & C0_DATA_END) && !u->no_data)
            return USB_NAK;
        /* one without data must have been acknowledged together with its end,
         * and without a packet (measured) */
        control_ends(u, !(e->txcsr & C0_DATA_END) || e->txcsr & C0_IN_READY);
    } else if (u->control_in) {                 /* the status of an IN request */
        control_ends(u, !(e->txcsr & C0_DATA_END) || e->txcsr & C0_IN_READY);
    } else {
        give(&e->rx, data, n);
        e->txcsr |= C0_OUT_READY;
    }
    u->intrtx |= 1;
    return answer;
}

/* Whether a FIFO is free for a packet is decided before its data comes. */
static int start(struct usb_port *p, enum usb_pid pid, unsigned address, unsigned ep)
{
    const struct musb *u = (const struct musb *)p;
    if (!p->connected || address != (u->r[FADDR] & 0x7fu) || ep >= ENDPOINTS)
        return USB_NO_ANSWER;
    const struct endpoint *e = &u->ep[ep];
    if (pid == USB_SETUP)
        return 0;
    if (!ep)
        return e->txcsr & C0_SEND_STALL ? 0 : e->txcsr & C0_OUT_READY || !u->control ? USB_NAK :
               pid == USB_IN && u->control_in && !(e->txcsr & C0_IN_READY) ? USB_NAK :
               pid == USB_IN ? (int)e->tx.n : 0;
    if (pid == USB_IN)
        return e->txcsr & TX_SEND_STALL ? 0 : e->txcsr & TX_READY ? (int)e->tx.n : USB_NAK;
    return !(e->rxcsr & RX_SEND_STALL) && full(u, ep) ? USB_NAK : 0;
}

static int packet(struct usb_port *p, enum usb_pid pid, unsigned address,
                  unsigned ep, uint8_t *data, unsigned n)
{
    struct musb *u = (struct musb *)p;
    int answer = 0;
    if (!p->connected || address != (u->r[FADDR] & 0x7fu) || ep >= ENDPOINTS ||
        n > USB_PACKET_MAX)
        return USB_NO_ANSWER;
    struct endpoint *e = &u->ep[ep];
    if (!ep) {
        answer = control_packet(u, pid, data, n);
    } else if (pid == USB_IN) {
        if (e->txcsr & TX_SEND_STALL) {
            e->txcsr |= TX_SENT_STALL;
            answer = USB_STALL;
        } else if (!(e->txcsr & TX_READY)) {
            return USB_NAK;
        } else {
            answer = take(&e->tx, data);
            e->txcsr &= ~(TX_READY | TX_NOT_EMPTY);
        }
        u->intrtx |= 1u << ep;
        dma(u);
    } else if (pid == USB_OUT) {
        if (e->rxcsr & RX_SEND_STALL) {
            e->rxcsr |= RX_SENT_STALL;
            u->intrrx |= 1u << ep;
            answer = USB_STALL;
        } else if (full(u, ep)) {
            return USB_NAK;
        } else {
            comes_in(u, ep, data, n);
            dma(u);
        }
    } else {
        return USB_NO_ANSWER;
    }
    lines(u);
    return answer;
}

static void bus_reset(struct usb_port *p)
{
    struct musb *u = (struct musb *)p;
    u->r[FADDR] = u->r[INDEX] = 0;
    for (unsigned i = 0; i < ENDPOINTS; i++) {
        struct endpoint *e = &u->ep[i];
        e->txcsr = e->rxcsr = 0;
        e->tx.n = e->rx.n = e->rx.at = e->rx.packets = e->rx.lost = 0;
    }
    p->high = p->offers_high && u->sl6806 && u->r[POWER] & HSENAB;
    u->r[POWER] = (u->r[POWER] & ~HSMODE) | (p->high ? HSMODE : 0);
    u->control = false;
    u->intrtx = u->intrrx = 0;
    u->intrusb |= INT_RESET;
    lines(u);
}

/* ---- the registers ---- */
static uint32_t fifo_read(struct musb *u, unsigned reg, unsigned size)
{
    unsigned ep = (reg - FIFO) / 4 & (ENDPOINTS - 1);
    struct endpoint *e = &u->ep[ep];
    struct fifo *f = &e->rx;
    uint32_t v = 0;
    if (reg & 3)
        return 0xa5a5a5a5u;         /* garbage there (measured) */
    for (unsigned i = 0; i < size && f->at < f->n; i++)
        v |= (uint32_t)f->data[f->at++] << i * 8;
    if (ep && e->rxcsr & RX_AUTO_CLEAR && f->packets && f->first == e->rxmaxp &&
        f->at >= f->first) {
        release(u, ep);             /* a full packet read to its end (measured, SL6806) */
        lines(u);
    }
    return v;
}

uint32_t musb_read(struct musb *u, unsigned reg, unsigned size)
{
    struct endpoint *e = &u->ep[u->r[INDEX] & (ENDPOINTS - 1)];
    uint32_t v;
    if (!u->clock)
        return 0;
    if (reg >= FIFO && reg < FIFO + 4 * ENDPOINTS)
        return fifo_read(u, reg, size);
    switch (reg & ~1u) {
    case INTRTX: v = u->intrtx; u->intrtx = 0; break;
    case INTRRX: v = u->intrrx; u->intrrx = 0; break;
    case INTRUSB:
        v = u->intrusb | u->r[INTRUSBE] << 8;
        if (reg == INTRUSB)
            u->intrusb = 0;
        break;
    case FRAME:     /* a charger starts none */
        v = u->port.connected && u->port.turn ? u->m->now / 1000000 & 0x7ff : 0;
        break;
    case TXMAXP: v = e->txmaxp; break;
    case TXCSR: v = e->txcsr; break;
    case RXMAXP: v = e->rxmaxp; break;
    case RXCSR: v = e->rxcsr | (e->rx.packets == 2 ? RX_FULL : 0); break;
    case RXCOUNT: v = count(u, u->r[INDEX] & (ENDPOINTS - 1)); break;
    case HWVERS: v = 0x0784; break;
    case DMA_INTR: v = u->dma_intr; u->dma_intr = 0; break;
    default: return get(u, reg, size);
    }
    lines(u);
    return size == 1 ? v >> (reg & 1) * 8 & 0xff : v;
}

static void csr0_write(struct endpoint *e, uint8_t v)
{
    if (v & C0_SERVICED_OUT) {
        e->txcsr &= ~C0_OUT_READY;
        e->rx.n = e->rx.at = 0;
    }
    if (v & C0_SERVICED_SETUP)
        e->txcsr &= ~C0_SETUP_END;
    e->txcsr = (e->txcsr & ~C0_SEND_STALL & ~(v & C0_SENT_STALL ? 0 : C0_SENT_STALL)) |
               (v & (C0_IN_READY | C0_DATA_END | C0_SEND_STALL));
}

static void txcsr_write(struct endpoint *e, uint16_t v)
{
    uint16_t status = e->txcsr & (TX_READY | TX_NOT_EMPTY);
    if (v & TX_FLUSH) {
        status = 0;
        e->tx.n = 0;
    } else if (v & TX_READY) {
        status = TX_READY | TX_NOT_EMPTY;
    }
    e->txcsr = (v & (0xff00 | TX_SEND_STALL)) | (e->txcsr & v & TX_SENT_STALL) | status;
}

static void rxcsr_write(struct musb *u, unsigned ep, uint16_t v)
{
    struct endpoint *e = &u->ep[ep];
    e->rxcsr = (v & (0xff00 | RX_SEND_STALL)) | (e->rxcsr & v & RX_SENT_STALL) |
               (e->rxcsr & RX_READY);
    if (v & RX_FLUSH || !(v & RX_READY))
        release(u, ep);
}

void musb_write(struct musb *u, unsigned reg, uint32_t v, unsigned size)
{
    unsigned index = u->r[INDEX] & (ENDPOINTS - 1);
    struct endpoint *e = &u->ep[index];
    if (!u->clock)
        return;
    if (reg >= FIFO && reg < FIFO + 4 * ENDPOINTS) {
        struct fifo *f = &u->ep[(reg - FIFO) / 4].tx;
        for (unsigned i = 0; i < size && f->n < USB_PACKET_MAX; i++)
            f->data[f->n++] = v >> i * 8;
        return;
    }
    switch (reg) {
    case TXCSR:
        if (!index)
            csr0_write(e, v);
        else
            txcsr_write(e, size == 1 ? (e->txcsr & 0xff00) | v : v);
        break;
    case RXCSR:
        if (index)
            rxcsr_write(u, index, size == 1 ? (e->rxcsr & 0xff00) | v : v);
        break;
    case TXCSR + 1:                 /* what the endpoint does: no command in it */
        e->txcsr = (e->txcsr & 0xff) | v << 8;
        break;
    case RXCSR + 1:
        e->rxcsr = (e->rxcsr & 0xff) | v << 8;
        break;
    case TXMAXP: e->txmaxp = v; return;
    case RXMAXP: e->rxmaxp = v; return;
    case INTRTX: case INTRRX: case INTRUSB: case FRAME: case RXCOUNT: case DMA_INTR:
        return;
    default:
        if (reg == POWER)           /* the speed is the controller's to say */
            v = (v & ~HSMODE) | (u->r[POWER] & HSMODE);
        put(u, reg, v, size);
        connection(u);
        lines(u);
        if (reg != DMA_CTRL)
            return;
    }
    dma(u);
    lines(u);
    changed(u);
}

void musb_reset(struct musb *u)
{
    memset(u->r, 0, sizeof u->r);
    memset(u->ep, 0, sizeof u->ep);
    u->r[POWER] = HSENAB;
    u->r[INTRUSBE] = 0x06;
    put(u, INTRTXE, 0xffff, 2);
    put(u, INTRRXE, 0xfffe, 2);
    u->intrtx = u->intrrx = u->intrusb = u->dma_intr = 0;
    u->control = false;
    connection(u);
    lines(u);
}

void musb_clock(struct musb *u, bool on)
{
    if (u->clock == on)
        return;
    u->clock = on;
    if (!on)
        musb_reset(u);
}

void musb_cable(struct musb *u, bool in)
{
    u->cable = in;
    connection(u);
}

struct usb_port *musb_port(struct musb *u) { return &u->port; }

struct musb *musb_new(struct machine *m, unsigned irq, unsigned dma_irq, bool sl6806,
                      void (*wake)(struct usb_port *))
{
    struct musb *u = calloc(1, sizeof *u);
    u->m = m;
    u->irq = irq;
    u->dma_irq = dma_irq;
    u->sl6806 = sl6806;
    u->port = (struct usb_port){ .start = start, .packet = packet, .bus_reset = bus_reset, .wake = wake };
    return u;
}

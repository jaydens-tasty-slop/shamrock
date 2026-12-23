/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Registers and what is known of them: Rockbox's usb-drv-lark.c. What its
 * driver doesn't depend on is a guess, marked as one. A full-speed bus only,
 * so high speed is never negotiated; the PHY's registers just hold. */
#include <stdlib.h>
#include <string.h>
#include "larkusb.h"

enum { EP0_OUTCNT = 0x000, EP0_INCNT = 0x001, EP0_CS = 0x002, EP0_IN_BUF = 0x100,
       EP0_OUT_BUF = 0x140, SETUP_BUF = 0x180,
       IN_PEND = 0x188, OUT_PEND = 0x18a, USB_PEND = 0x18c, IN_NAK_PEND = 0x190,
       OUT_NAK_PEND = 0x191, IN_IE = 0x194, OUT_IE = 0x196, USB_IE = 0x198,
       VECTOR = 0x1a0, EP_RESET = 0x1a2, CONNECT = 0x1a3,
       OTG_PEND = 0x1bc, OTG_STATE = 0x1bd, OTG_IE = 0x1c0,
       LOWPOWER = 0x400, EC_PEND = 0x401, F0_PEND = 0x402, PHY_BUSY = 0x422 };
/* of endpoint n, at 8 * n, the IN side's 4 further on */
enum { COUNT = 0, CON = 2, CS = 3 };
enum { FIFOS = 0x080 };                         /* + 4 * n */
enum { C0_STALL = 0x01, C0_STATUS = 0x02, C0_IN_BUSY = 0x04, C0_OUT_BUSY = 0x08 };
enum { CON_VALID = 0x80, CON_STALL = 0x40, CS_BUSY = 0x02 };
enum { RESET_IN = 0x10, RESET_FIFO = 0x40, RESET_COMMANDS = 0x60 };
enum { USB_SETUP_CAME = 0x01, USB_RESET_CAME = 0x10, OTG_CHANGED = 0x10,
       DISCONNECTED = 0x40, PERIPHERAL = 9, OTG_IDLE = 0 /* a guess */ };
enum { V_SETUP = 0x00, V_RESET = 0x10, V_IN = 0x18, V_OUT = 0x1c, V_STEP = 0xc, V_OTG = 0xd8,
       V_NONE = 0xec /* a guess: one that asks for nothing */ };
enum { ENDPOINTS = 5, SET_ADDRESS = 5 };

struct fifo { uint8_t data[USB_PACKET_MAX]; unsigned n, at; };
struct larkusb {
    struct usb_port port;                       /* first */
    struct machine *m;
    unsigned irq;
    bool on, cable;
    uint8_t r[LARKUSB_SIZE];                    /* all of them */
    struct fifo in[ENDPOINTS], out[ENDPOINTS];  /* not the control endpoint's */
    unsigned address;
    /* the control transfer under way */
    bool control, control_in, set_address;
};

static uint8_t *side(struct larkusb *u, unsigned ep, bool in) { return u->r + 8 * ep + (in ? 4 : 0); }

/* The interrupt source to serve first, or V_NONE */
static unsigned vector(const struct larkusb *u)
{
    const uint8_t *r = u->r;
    if (r[OTG_PEND] & r[OTG_IE])
        return V_OTG;
    if (r[USB_PEND] & r[USB_IE] & USB_RESET_CAME)
        return V_RESET;
    if (r[USB_PEND] & r[USB_IE] & USB_SETUP_CAME)
        return V_SETUP;
    for (unsigned n = 0; n < ENDPOINTS; n++) {
        if (r[IN_PEND] & r[IN_IE] & 1u << n)
            return V_IN + V_STEP * n;
        if (r[OUT_PEND] & r[OUT_IE] & 1u << n)
            return V_OUT + V_STEP * n;
    }
    return V_NONE;
}

static void changed(struct larkusb *u)
{
    irq_line(u->m, u->irq, vector(u) != V_NONE);
    u->port.changed = true;
    u->port.wake(&u->port);
}

static void connection(struct larkusb *u)
{
    bool on = u->on && u->cable && !(u->r[CONNECT] & DISCONNECTED);
    if (on == u->port.connected)
        return;
    u->port.connected = on;
    u->r[OTG_STATE] = on ? PERIPHERAL : OTG_IDLE;
    u->r[OTG_PEND] |= OTG_CHANGED;
    changed(u);
}

/* ---- packets from the host ---- */
/* What a packet will get: decided before its data comes. */
static int start(struct usb_port *p, enum usb_pid pid, unsigned address, unsigned ep)
{
    struct larkusb *u = (struct larkusb *)p;
    uint8_t cs = u->r[EP0_CS];
    if (!p->connected || address != u->address || ep >= ENDPOINTS || (pid == USB_SETUP && ep))
        return USB_NO_ANSWER;
    if (pid == USB_SETUP)
        return 0;
    if (!ep) {
        if (cs & C0_STALL)
            return 0;
        if (!u->control)
            return USB_NAK;
        if (pid == USB_IN && u->control_in)
            return cs & C0_IN_BUSY ? u->r[EP0_INCNT] : USB_NAK;
        if (pid == USB_OUT && !u->control_in && cs & C0_OUT_BUSY)
            return 0;
        return cs & C0_STATUS ? 0 : USB_NAK;
    }
    const uint8_t *e = side(u, ep, pid == USB_IN);
    if (!(e[CON] & CON_VALID))
        return USB_NO_ANSWER;
    if (e[CON] & CON_STALL)
        return 0;
    return !(e[CS] & CS_BUSY) ? USB_NAK : pid == USB_IN ? (int)u->in[ep].n : 0;
}

static int control_packet(struct larkusb *u, enum usb_pid pid, uint8_t *data, unsigned n)
{
    uint8_t *r = u->r;
    if (pid == USB_SETUP) {
        if (n != 8)
            return USB_NO_ANSWER;
        memcpy(r + SETUP_BUF, data, 8);
        u->control = true;
        u->control_in = data[0] & 0x80 && (data[6] || data[7]);
        u->set_address = !data[0] && data[1] == SET_ADDRESS;
        /* it ends a stall by itself (a guess), and answers this one itself */
        r[EP0_CS] = u->set_address ? C0_STATUS : 0;
        r[USB_PEND] |= USB_SETUP_CAME;
        return 0;
    }
    if (r[EP0_CS] & C0_STALL) {
        u->control = false;
        return USB_STALL;
    }
    if (pid == USB_IN && u->control_in) {
        n = r[EP0_INCNT];
        memcpy(data, r + EP0_IN_BUF, n);
        r[EP0_CS] &= ~C0_IN_BUSY;
        r[IN_PEND] |= 1;
        return n;
    }
    if (pid == USB_OUT && !u->control_in && r[EP0_CS] & C0_OUT_BUSY) {
        memcpy(r + EP0_OUT_BUF, data, n);
        r[EP0_OUTCNT] = n;
        r[EP0_CS] &= ~C0_OUT_BUSY;
        r[OUT_PEND] |= 1;
        return 0;
    }
    /* the status stage */
    r[EP0_CS] &= ~C0_STATUS;
    u->control = false;
    if (u->set_address)
        u->address = r[SETUP_BUF + 2] & 0x7f;
    return 0;
}

static int packet(struct usb_port *p, enum usb_pid pid, unsigned address, unsigned ep,
                  uint8_t *data, unsigned n)
{
    struct larkusb *u = (struct larkusb *)p;
    int answer = start(p, pid, address, ep);    /* it may have changed since */
    if (answer < 0)
        return answer;
    if (!ep) {
        answer = control_packet(u, pid, data, n);
    } else {
        uint8_t *e = side(u, ep, pid == USB_IN);
        if (e[CON] & CON_STALL)
            return USB_STALL;
        e[CS] &= ~CS_BUSY;
        if (pid == USB_IN) {
            struct fifo *f = &u->in[ep];
            memcpy(data, f->data, f->n);
            answer = f->n;
            f->n = 0;
            u->r[IN_PEND] |= 1u << ep;
        } else {
            memcpy(u->out[ep].data, data, n);
            u->out[ep].n = n;
            u->out[ep].at = 0;
            e[COUNT] = n;
            e[COUNT + 1] = 0;
            u->r[OUT_PEND] |= 1u << ep;
        }
    }
    irq_line(u->m, u->irq, vector(u) != V_NONE);
    return answer;
}

static void bus_reset(struct usb_port *p)
{
    struct larkusb *u = (struct larkusb *)p;
    u->address = 0;
    u->control = false;
    u->r[EP0_CS] = C0_OUT_BUSY;
    u->r[USB_PEND] |= USB_RESET_CAME;
    irq_line(u->m, u->irq, vector(u) != V_NONE);
}

/* ---- the registers ---- */
static uint8_t read_byte(struct larkusb *u, unsigned reg)
{
    if (reg >= FIFOS + 4 && reg < FIFOS + 4 * ENDPOINTS) {
        struct fifo *f = &u->out[(reg - FIFOS) / 4];
        return f->at < f->n ? f->data[f->at++] : 0;
    }
    return reg == VECTOR ? vector(u) : reg == PHY_BUSY ? 0 : u->r[reg];
}

uint32_t larkusb_read(struct larkusb *u, unsigned reg, unsigned size)
{
    uint32_t v = 0;
    for (unsigned i = 0; u->on && i < size && reg + i < LARKUSB_SIZE; i++)
        v |= (uint32_t)read_byte(u, reg + i) << i * 8;
    return v;
}

static void endpoint_reset(struct larkusb *u, uint8_t v)
{
    unsigned ep = v & 0xf;
    bool in = v & RESET_IN;
    if (v & RESET_FIFO && ep && ep < ENDPOINTS) {
        (in ? u->in : u->out)[ep].n = 0;
        side(u, ep, in)[CS] &= ~CS_BUSY;
    }
    u->r[EP_RESET] = v & ~RESET_COMMANDS;
}

static void write_byte(struct larkusb *u, unsigned reg, uint8_t v)
{
    uint8_t *r = u->r;
    if (reg >= FIFOS + 4 && reg < FIFOS + 4 * ENDPOINTS) {
        struct fifo *f = &u->in[(reg - FIFOS) / 4];
        if (f->n < sizeof f->data)
            f->data[f->n++] = v;
        return;
    }
    if (reg >= 8 && reg < 8 * ENDPOINTS && (reg & 3) == CS) {
        r[reg] = v | (r[reg] & CS_BUSY);        /* the hardware gives it back */
        return;
    }
    switch (reg) {
    case EP0_OUTCNT:
        r[reg] = 0;
        r[EP0_CS] |= C0_OUT_BUSY;
        break;
    case EP0_INCNT:
        r[reg] = v < USB_PACKET_MAX ? v : USB_PACKET_MAX;
        r[EP0_CS] |= C0_IN_BUSY;
        break;
    case EP0_CS:
        r[reg] = (r[reg] & (C0_IN_BUSY | C0_OUT_BUSY)) | (v & (C0_STALL | C0_STATUS));
        break;
    case IN_PEND: case OUT_PEND: case USB_PEND: case IN_NAK_PEND: case OUT_NAK_PEND:
    case OTG_PEND: case EC_PEND: case F0_PEND:
        r[reg] &= ~v;
        break;
    case EP_RESET: endpoint_reset(u, v); break;
    case OTG_STATE: case VECTOR: break;
    case LOWPOWER: r[reg] = v & 0x7f; break;    /* the bus never sleeps here */
    default: r[reg] = v;
    }
}

void larkusb_write(struct larkusb *u, unsigned reg, uint32_t v, unsigned size)
{
    if (!u->on)
        return;
    for (unsigned i = 0; i < size && reg + i < LARKUSB_SIZE; i++)
        write_byte(u, reg + i, v >> i * 8);
    connection(u);
    changed(u);
}

void larkusb_reset(struct larkusb *u)
{
    memset(u->r, 0, sizeof u->r);
    memset(u->in, 0, sizeof u->in);
    memset(u->out, 0, sizeof u->out);
    u->r[CONNECT] = DISCONNECTED;
    u->address = 0;
    u->control = false;
    connection(u);
    u->r[OTG_PEND] = 0;
    changed(u);
}

void larkusb_power(struct larkusb *u, bool clock, bool out_of_reset)
{
    bool on = clock && out_of_reset;
    if (u->on == on)
        return;
    u->on = on;
    if (!on)
        larkusb_reset(u);
}

void larkusb_cable(struct larkusb *u, bool in)
{
    u->cable = in;
    connection(u);
}

struct usb_port *larkusb_port(struct larkusb *u) { return &u->port; }

struct larkusb *larkusb_new(struct machine *m, unsigned irq, void (*wake)(struct usb_port *))
{
    struct larkusb *u = calloc(1, sizeof *u);
    u->m = m;
    u->irq = irq;
    u->port = (struct usb_port){ .start = start, .packet = packet, .bus_reset = bus_reset, .wake = wake };
    return u;
}

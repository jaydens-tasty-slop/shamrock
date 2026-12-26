/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdlib.h>
#include <string.h>
#include "machine.h"
#include "usbhost.h"

#define MS 1000000ull
#define TIMEOUT (5000 * MS)          /* of a request while enumerating: Linux's default */
enum { ADDRESS = 1, QUEUES = 32, CONFIG_MAX = 1024, TRIES = 3 };
enum { SETUP, DATA, STATUS };
enum step { AWAY, SEEN, RESET, GET_DEVICE, SET_ADDRESS, ADDRESSED, GET_HEADER,
            GET_CONFIG, READY, GIVEN_UP };

struct usbhost {
    struct usb_port *port;
    void (*came)(void *), (*gone)(void *);
    void *ctx;
    struct urb *queue[QUEUES];      /* by endpoint, IN at 16 */
    bool nak[QUEUES];               /* and nothing has changed since */
    uint16_t packet_max[QUEUES];
    unsigned last;                  /* the queue served last */
    bool under_way;                 /* a packet of it is on the bus */
    enum step step;
    uint64_t next;                  /* the next step's time */
    unsigned address, tries;
    struct urb ask;                 /* the host's own questions */
    uint64_t deadline;              /* for the answer; 0: just asked */
    uint8_t device[18], config[CONFIG_MAX];
    size_t config_n;
};

static void finish(struct usbhost *h, unsigned q, int status)
{
    struct urb *u = h->queue[q];
    h->queue[q] = u->next;
    u->next = NULL;
    u->status = status;
    u->complete(u->ctx, u);
}

static void end_all(struct usbhost *h)
{
    h->under_way = false;
    h->port->coming = 0;
    for (unsigned q = 0; q < QUEUES; q++) {
        while (h->queue[q])
            finish(h, q, URB_GONE);
        h->nak[q] = false;
    }
}

static unsigned queue_of(const struct urb *u)
{
    return u->ep ? (u->ep & 15) | (u->in ? 16 : 0) : 0;
}

static void enqueue(struct usbhost *h, struct urb *u)
{
    struct urb **at = &h->queue[queue_of(u)];
    while (*at)
        at = &(*at)->next;
    u->next = NULL;
    u->done = u->stage = u->errors = 0;
    *at = u;
}

/* ---- transfers ---- */

/* How long a packet takes on the bus: token, data, handshake and the gaps
 * between them (the USB 2.0 specification's overhead of a bulk packet). */
static uint64_t bus_time(const struct usbhost *h, unsigned bytes)
{
    return h->port->high ? (bytes + 55) * 8 * 1000ull / 480 : (bytes + 13) * 8 * 1000ull / 12;
}

/* The next packet of the transfer: its kind, its bytes and their number. */
static enum usb_pid next_packet(const struct usbhost *h, const struct urb *u, uint8_t *b,
                                unsigned *n)
{
    unsigned max = h->packet_max[queue_of(u)];
    *n = 0;
    if (!u->ep && u->stage == SETUP) {
        *n = 8;
        memcpy(b, u->setup, 8);
        return USB_SETUP;
    }
    if (!u->ep && u->stage == STATUS)
        return u->in && u->length ? USB_OUT : USB_IN;
    if (u->in)
        return USB_IN;
    *n = u->length - u->done < max ? u->length - u->done : max;
    memcpy(b, u->data + u->done, *n);
    return USB_OUT;
}

/* A packet that didn't get through */
static void refused(struct usbhost *h, unsigned q, int answer)
{
    if (answer == USB_NAK) {
        h->nak[q] = true;
    } else if (++h->queue[q]->errors == TRIES) {
        finish(h, q, URB_NO_ANSWER);
    }
}

/* One for the head of queue q starts: its time. */
static uint64_t start_packet(struct usbhost *h, unsigned q)
{
    struct urb *u = h->queue[q];
    uint8_t b[USB_PACKET_MAX];
    unsigned n;
    enum usb_pid pid = next_packet(h, u, b, &n);
    int answer = h->port->start(h->port, pid, h->address, u->ep);
    h->last = q;
    h->port->coming = 0;
    if (answer < 0) {
        refused(h, q, answer);
    } else {
        h->under_way = true;
        h->port->coming_ep = u->ep;
        h->port->coming = pid == USB_OUT ? n : 0;
    }
    return bus_time(h, answer > 0 ? (unsigned)answer : n);
}

/* And has ended. */
static void end_packet(struct usbhost *h)
{
    unsigned q = h->last, max = h->packet_max[q], n;
    struct urb *u = h->queue[q];
    uint8_t b[USB_PACKET_MAX];
    enum usb_pid pid = next_packet(h, u, b, &n);
    int answer = h->port->packet(h->port, pid, h->address, u->ep, b, n);
    h->under_way = false;
    h->port->coming = 0;
    if (answer == USB_NAK || answer == USB_NO_ANSWER) {
        refused(h, q, answer);
        return;
    }
    u->errors = 0;
    if (answer == USB_STALL) {
        finish(h, q, URB_STALL);
        return;
    }
    if (pid == USB_SETUP) {
        u->stage = u->length ? DATA : STATUS;
    } else if (!u->ep && u->stage == STATUS) {
        finish(h, q, 0);
    } else {
        bool over;
        if (pid == USB_IN) {
            n = answer;
            if (n > u->length - u->done) {
                finish(h, q, URB_OVERFLOW);
                return;
            }
            memcpy(u->data + u->done, b, n);
        }
        u->done += n;
        over = n < max || (u->done == u->length && !(pid == USB_OUT && u->end_with_zero));
        if (over && !u->ep)
            u->stage = STATUS;
        else if (over)
            finish(h, q, u->short_is_error && u->done < u->length ? URB_SHORT : 0);
    }
}

/* ---- a player on the port ---- */
static void step(struct usbhost *h, enum step s, uint64_t at)
{
    h->step = s;
    h->next = at;
    h->port->wake(h->port);
}

static void answered(void *ctx, struct urb *u);

static void ask(struct usbhost *h, enum step s, uint8_t request, unsigned value, unsigned length,
                uint8_t *data)
{
    h->step = s;
    h->next = NEVER;
    h->deadline = 0;
    h->ask = (struct urb){
        .in = length, .data = data, .length = length, .complete = answered, .ctx = h,
        .setup = { length ? 0x80 : 0, request, value, value >> 8, 0, 0, length, length >> 8 },
    };
    enqueue(h, &h->ask);
}

static void answered(void *ctx, struct urb *u)
{
    struct usbhost *h = ctx;
    if (u->status == URB_GONE)
        return;
    if (u->status || u->done < u->length) {
        step(h, h->tries++ < TRIES ? SEEN : GIVEN_UP, 0);
        return;
    }
    switch (h->step) {
    case GET_DEVICE:
        h->packet_max[0] = h->device[7] < USB_FULL_SPEED_MAX ? h->device[7] : USB_FULL_SPEED_MAX;
        ask(h, SET_ADDRESS, 5, ADDRESS, 0, NULL);
        break;
    case SET_ADDRESS:
        h->address = ADDRESS;
        step(h, ADDRESSED, 0);
        break;
    case GET_HEADER: {
        unsigned n = h->config[2] | h->config[3] << 8;
        ask(h, GET_CONFIG, 6, 0x200, n < CONFIG_MAX ? n : CONFIG_MAX, h->config);
        break;
    }
    case GET_CONFIG:
        h->config_n = u->done;
        for (size_t i = 0; i + 7 <= h->config_n && h->config[i]; i += h->config[i])
            if (h->config[i + 1] == 5) {
                uint8_t ep = h->config[i + 2];
                unsigned max = (h->config[i + 4] | h->config[i + 5] << 8) & 0x7ff;
                unsigned most = h->port->high ? USB_PACKET_MAX : USB_FULL_SPEED_MAX;
                h->packet_max[(ep & 15) | (ep & 0x80 ? 16 : 0)] =
                    max && max < most ? max : most;
            }
        h->step = READY;
        h->came(h->ctx);
        break;
    default:
        break;
    }
}

static void leave(struct usbhost *h, enum step s, uint64_t at)
{
    bool was_ready = h->step == READY;
    h->step = s;
    h->next = at;
    h->address = 0;
    end_all(h);
    if (was_ready)
        h->gone(h->ctx);
}

static uint64_t turn(void *host, uint64_t now)
{
    struct usbhost *h = host;
    if (!h->port->connected) {
        if (h->step != AWAY)
            leave(h, AWAY, NEVER);
        return NEVER;
    }
    if (h->step == AWAY) {
        h->tries = 0;
        h->step = SEEN;
        h->next = now + 100 * MS;       /* the contacts settle */
    }
    if (h->next != NEVER) {
        /* a pause after what the last step started, from now on */
        if (h->step == ADDRESSED && !h->next)
            h->next = now + 2 * MS;
        if (h->next > now)
            return h->next;
        switch (h->step) {
        case SEEN:
            h->address = 0;
            end_all(h);
            h->port->bus_reset(h->port);
            h->step = RESET;
            return h->next = now + 20 * MS;
        case RESET:
            for (unsigned q = 0; q < QUEUES; q++)
                h->packet_max[q] = USB_FULL_SPEED_MAX;
            ask(h, GET_DEVICE, 6, 0x100, sizeof h->device, h->device);
            break;
        case ADDRESSED:
            ask(h, GET_HEADER, 6, 0x200, 9, h->config);
            break;
        default:
            h->next = NEVER;
            return NEVER;
        }
    }
    if (h->under_way)
        end_packet(h);
    if (h->next == 0 && h->step != READY)   /* that ended a step */
        return now + 1;
    uint64_t next = NEVER;
    if (h->step >= GET_DEVICE && h->step < READY && h->step != ADDRESSED) {
        if (!h->deadline)
            h->deadline = now + TIMEOUT;
        if (now >= h->deadline) {
            step(h, h->tries++ < TRIES ? SEEN : GIVEN_UP, 0);
            return now + 1;
        }
        next = h->deadline;
    }
    if (h->port->changed) {
        h->port->changed = false;
        memset(h->nak, 0, sizeof h->nak);
    }
    for (unsigned i = 1; i <= QUEUES; i++) {
        unsigned q = (h->last + i) % QUEUES;
        if (!h->queue[q] || h->nak[q])
            continue;
        return h->port->busy = now + start_packet(h, q);
    }
    return next;
}

const uint8_t *usbhost_device(const struct usbhost *h)
{
    return h->step == READY ? h->device : NULL;
}

const uint8_t *usbhost_config(const struct usbhost *h, size_t *n)
{
    *n = h->config_n;
    return h->step == READY ? h->config : NULL;
}

void usbhost_submit(struct usbhost *h, struct urb *u)
{
    enqueue(h, u);
    h->port->wake(h->port);
}

struct urb *usbhost_unlink(struct usbhost *h, uint32_t id)
{
    for (unsigned q = 0; q < QUEUES; q++)
        for (struct urb **at = &h->queue[q]; *at; at = &(*at)->next)
            if ((*at)->id == id && *at != &h->ask) {
                struct urb *u = *at;
                if (at == &h->queue[q] && q == h->last) {
                    h->under_way = false;
                    h->port->coming = 0;
                }
                *at = u->next;
                h->nak[q] = false;
                return u;
            }
    return NULL;
}

void usbhost_restart(struct usbhost *h)
{
    if (h->step == AWAY)
        return;
    h->tries = 0;
    leave(h, SEEN, 0);
    h->port->wake(h->port);
}

struct usbhost *usbhost_new(struct usb_port *p, bool full_speed, void (*came)(void *ctx),
                            void (*gone)(void *ctx), void *ctx)
{
    struct usbhost *h = calloc(1, sizeof *h);
    *h = (struct usbhost){ .port = p, .came = came, .gone = gone, .ctx = ctx, .next = NEVER };
    p->turn = turn;
    p->host = h;
    p->offers_high = !full_speed;
    p->wake(p);
    return h;
}

void usbhost_free(struct usbhost *h)
{
    end_all(h);
    h->port->turn = NULL;
    free(h);
}

/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The protocol: Linux's Documentation/usb/usbip_protocol.rst. One bus with one
 * port; every number goes big-endian. */
#define _GNU_SOURCE
#include <arpa/inet.h>
#include <errno.h>
#include <netinet/tcp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include "usbhost.h"
#include "usbip.h"

enum { VERSION = 0x0111, REQ_LIST = 0x8005, REQ_IMPORT = 0x8003, REP = 0x7fff,
       CMD_SUBMIT = 1, CMD_UNLINK = 2, RET_SUBMIT = 3, RET_UNLINK = 4 };
enum { FULL_SPEED = 2, HIGH_SPEED = 3, DEVICE_ID = 1 << 16 | 1, HEADER = 48,
       SHORT_NOT_OK = 0x01, ZERO_PACKET = 0x40, TRANSFER_MAX = 1 << 20 };
/* The firmware has no serial number (Rockbox asks a disk for one). This one
 * tells an emulated player from a real one. */
enum { SERIAL_STRING = 0xee };
#define BUS_ID "1-1"

struct client {
    int fd;                         /* -1: free */
    bool attached;
    uint8_t *in, *out;
    size_t in_n, out_n, out_at;
};
struct usbip {
    struct usbhost *host;
    struct usb_port *port;
    int listener;
    struct client clients[USBIP_FDS - 1];
    char serial[40];
    unsigned news;
};
struct request { struct urb u; struct usbip *owner; struct client *client; };

static uint32_t be32(const uint8_t *b) { uint32_t v; memcpy(&v, b, 4); return ntohl(v); }
static void set32(uint8_t *b, uint32_t v) { v = htonl(v); memcpy(b, &v, 4); }

static void send_bytes(struct client *c, const void *d, size_t n)
{
    c->out = realloc(c->out, c->out_n + n + 1);
    memcpy(c->out + c->out_n, d, n);
    c->out_n += n;
}

static void drop(struct usbip *u, struct client *c)
{
    if (c->fd < 0)
        return;
    close(c->fd);
    c->fd = -1;
    u->news++;
    free(c->in);
    free(c->out);
    c->in = c->out = NULL;
    c->in_n = c->out_n = c->out_at = 0;
    if (c->attached) {
        c->attached = false;
        usbhost_restart(u->host);   /* the next one finds it as if plugged in */
    }
}

static void reply(struct client *c, uint32_t command, uint32_t id, int status,
                  const uint8_t *data, unsigned length, bool in)
{
    uint8_t h[HEADER] = { 0 };
    set32(h, command);
    set32(h + 4, id);
    set32(h + 20, status);
    set32(h + 24, length);
    send_bytes(c, h, sizeof h);
    if (in)
        send_bytes(c, data, length);
}

static bool asks_descriptor(const struct urb *u, uint8_t type, int index)
{
    return !u->ep && u->setup[0] == 0x80 && u->setup[1] == 6 && u->setup[3] == type &&
           (index < 0 || u->setup[2] == index);
}

static void complete(void *ctx, struct urb *urb)
{
    struct request *r = ctx;
    if (asks_descriptor(urb, 1, -1) && urb->done > 16)
        urb->data[16] = SERIAL_STRING;
    if (r->client->fd >= 0)
        reply(r->client, RET_SUBMIT, urb->id, urb->status, urb->data, urb->done, urb->in);
    r->owner->news++;
    free(urb->data);
    free(r);
}

static void serial_string(struct usbip *u, struct urb *urb)
{
    uint8_t b[2 + 2 * sizeof u->serial] = { 0 };
    unsigned n = strlen(u->serial);
    b[0] = 2 + 2 * n;
    b[1] = 3;
    for (unsigned i = 0; i < n; i++)
        b[2 + 2 * i] = u->serial[i];
    urb->done = b[0] < urb->length ? b[0] : urb->length;
    memcpy(urb->data, b, urb->done);
    urb->status = 0;
    complete(urb->ctx, urb);
}

/* One command of the attached client's, if all of it is there: its size; 0: not
 * yet; -1: nonsense. */
static long urb_command(struct usbip *u, struct client *c)
{
    const uint8_t *b = c->in;
    if (c->in_n < HEADER)
        return 0;
    uint32_t command = be32(b), id = be32(b + 4), length = be32(b + 24);
    if (command == CMD_UNLINK) {
        struct urb *found = usbhost_unlink(u->host, be32(b + 20));
        if (found) {
            free(found->data);
            free(found->ctx);
        }
        reply(c, RET_UNLINK, id, found ? URB_UNLINKED : 0, NULL, 0, false);
        u->news++;
        return HEADER;
    }
    bool in = be32(b + 12);
    if (command != CMD_SUBMIT || length > TRANSFER_MAX || be32(b + 16) > 15)
        return -1;
    size_t all = HEADER + (in ? 0 : length);
    if (c->in_n < all)
        return 0;
    struct request *r = calloc(1, sizeof *r);
    uint32_t flags = be32(b + 20);
    r->owner = u;
    r->client = c;
    r->u = (struct urb){ .id = id, .ep = be32(b + 16), .in = in, .length = length,
                         .short_is_error = flags & SHORT_NOT_OK,
                         .end_with_zero = flags & ZERO_PACKET && length,
                         .data = calloc(1, length + 1), .complete = complete, .ctx = r };
    memcpy(r->u.setup, b + 40, 8);
    if (!in)
        memcpy(r->u.data, b + HEADER, length);
    if (asks_descriptor(&r->u, 3, SERIAL_STRING))
        serial_string(u, &r->u);
    else
        usbhost_submit(u->host, &r->u);
    return all;
}

/* The device as both answers describe it: 312 bytes. */
static void describe(struct usbip *u, struct client *c)
{
    const uint8_t *d = usbhost_device(u->host);
    size_t n;
    const uint8_t *config = usbhost_config(u->host, &n);
    uint8_t b[312] = { 0 };
    strcpy((char *)b, "/sys/devices/shamrock/usb1/" BUS_ID);
    strcpy((char *)b + 256, BUS_ID);
    set32(b + 288, 1);
    set32(b + 292, 1);
    set32(b + 296, u->port->high ? HIGH_SPEED : FULL_SPEED);
    for (unsigned i = 0; i < 6; i += 2) {   /* vendor, product, version */
        b[300 + i] = d[9 + i];
        b[301 + i] = d[8 + i];
    }
    memcpy(b + 306, d + 4, 3);              /* class, subclass, protocol */
    b[310] = d[17];
    b[311] = config[4];
    send_bytes(c, b, sizeof b);
}

/* What a client asks before it is attached; answers as urb_command(). */
static long first_command(struct usbip *u, struct client *c)
{
    const uint8_t *b = c->in;
    uint8_t h[8] = { VERSION >> 8, VERSION & 0xff };
    bool ready = usbhost_device(u->host);
    if (c->in_n < 8)
        return 0;
    unsigned code = b[2] << 8 | b[3];
    h[2] = (code & REP) >> 8;
    h[3] = code & 0xff;
    if (code == REQ_LIST) {
        uint8_t count[4] = { 0, 0, 0, ready };
        send_bytes(c, h, sizeof h);
        send_bytes(c, count, sizeof count);
        if (ready) {
            size_t n;
            const uint8_t *d = usbhost_config(u->host, &n);
            describe(u, c);
            uint8_t left = d[4];
            for (size_t i = 0; i + 9 <= n && d[i] && left; i += d[i])
                if (d[i + 1] == 4 && !d[i + 3]) {   /* not the alternatives */
                    uint8_t interface[4] = { d[i + 5], d[i + 6], d[i + 7] };
                    send_bytes(c, interface, sizeof interface);
                    left--;
                }
            for (; left; left--)
                send_bytes(c, "\0\0\0", 4);
        }
        return 8;
    }
    if (code != REQ_IMPORT)
        return -1;
    if (c->in_n < 40)
        return 0;
    for (struct client *o = u->clients; o < u->clients + USBIP_FDS - 1; o++)
        ready &= !o->attached;
    ready &= !strncmp((const char *)b + 8, BUS_ID, 32);
    h[7] = !ready;
    send_bytes(c, h, sizeof h);
    if (ready) {
        describe(u, c);
        c->attached = true;
    }
    return 40;
}

static void serve(struct usbip *u, struct client *c)
{
    static uint8_t b[65536];
    ssize_t n;
    long used;
    while ((n = recv(c->fd, b, sizeof b, 0)) > 0) {
        c->in = realloc(c->in, c->in_n + n);
        memcpy(c->in + c->in_n, b, n);
        c->in_n += n;
    }
    bool gone = !n || (errno != EAGAIN && errno != EINTR);
    while ((used = c->attached ? urb_command(u, c) : first_command(u, c)) > 0) {
        c->in_n -= used;
        memmove(c->in, c->in + used, c->in_n);
    }
    if (used < 0 || gone)
        drop(u, c);
}

static void flush(struct usbip *u, struct client *c)
{
    while (c->out_at < c->out_n) {
        ssize_t n = send(c->fd, c->out + c->out_at, c->out_n - c->out_at, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno != EAGAIN && errno != EINTR)
                drop(u, c);
            return;
        }
        c->out_at += n;
    }
    c->out_at = c->out_n = 0;
}

void usbip_turn(struct usbip *u)
{
    int fd = accept4(u->listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
    if (fd >= 0) {
        struct client *c = u->clients;
        while (c < u->clients + USBIP_FDS - 1 && c->fd >= 0)
            c++;
        if (c == u->clients + USBIP_FDS - 1) {
            close(fd);
        } else {
            setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &(int){ 1 }, sizeof(int));
            c->fd = fd;
        }
    }
    for (struct client *c = u->clients; c < u->clients + USBIP_FDS - 1; c++) {
        if (c->fd >= 0)
            serve(u, c);
        if (c->fd >= 0)
            flush(u, c);
    }
}

unsigned usbip_fds(const struct usbip *u, struct pollfd fds[USBIP_FDS])
{
    unsigned n = 0;
    fds[n++] = (struct pollfd){ u->listener, POLLIN, 0 };
    for (const struct client *c = u->clients; c < u->clients + USBIP_FDS - 1; c++)
        if (c->fd >= 0)
            fds[n++] = (struct pollfd){ c->fd, POLLIN | (c->out_n ? POLLOUT : 0), 0 };
    return n;
}

unsigned usbip_news(const struct usbip *u) { return u->news; }

const char *usbip_state(const struct usbip *u)
{
    for (const struct client *c = u->clients; c < u->clients + USBIP_FDS - 1; c++)
        if (c->fd >= 0 && c->attached)
            return "attached";
    return !u->port->connected ? "not connected" : usbhost_device(u->host) ? "ready" : "asking";
}

static void came(void *ctx) { ((struct usbip *)ctx)->news++; }

static void gone(void *ctx)
{
    struct usbip *u = ctx;
    u->news++;
    for (struct client *c = u->clients; c < u->clients + USBIP_FDS - 1; c++)
        if (c->fd >= 0 && c->attached) {
            flush(u, c);
            c->attached = false;        /* the host knows already */
            drop(u, c);
        }
}

struct usbip *usbip_open(struct machine *m, const char *player, unsigned port, bool full_speed,
                         const char **error)
{
    struct sockaddr_in at = { .sin_family = AF_INET, .sin_port = htons(port),
                              .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    if (!m->usb) {
        *error = "this player's USB isn't modelled";
        return NULL;
    }
    int fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &(int){ 1 }, sizeof(int));
    if (fd < 0 || bind(fd, (struct sockaddr *)&at, sizeof at) || listen(fd, 4)) {
        close(fd);
        *error = "can't listen on that port";
        return NULL;
    }
    struct usbip *u = calloc(1, sizeof *u);
    u->listener = fd;
    u->port = m->usb;
    for (unsigned i = 0; i < USBIP_FDS - 1; i++)
        u->clients[i].fd = -1;
    snprintf(u->serial, sizeof u->serial, "SHAMROCK-%s", player);
    u->host = usbhost_new(m->usb, full_speed, came, gone, u);
    return u;
}

void usbip_close(struct usbip *u)
{
    for (struct client *c = u->clients; c < u->clients + USBIP_FDS - 1; c++)
        if (c->fd >= 0) {
            flush(u, c);
            c->attached = false;
            close(c->fd);
            c->fd = -1;
            free(c->in);
            free(c->out);
        }
    usbhost_free(u->host);
    close(u->listener);
    free(u);
}

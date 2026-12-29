/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The rings in shared memory are as Rockbox's driver has them (bt-lark.c). */
#include <stdlib.h>
#include <string.h>
#include "larkbt.h"

#define MS 1000000ull
#define SHM         0x01068000u     /* RAM2, shared */
#define CODE        0x01200000u     /* RAM5: the table, and the patch behind it */
#define PATCH       (CODE + 0x1310)
#define MSG_IN_ID   (SHM + 0x04)    /* where the ring of the core's messages is */
#define MSG_OUT_ID  (SHM + 0x10)    /* and that of ours */
#define START_NS    (270 * MS)      /* measured */
enum { MSG_ADDRESS = 0x401, MSG_RINGS = 0x402, MSG_READY = 0x403 };
#define SDFS        0x1bb000u       /* the file store in the flash */
#define PACKET_MAX  1100u

static const char table_mark[] = "Shamrock's table: no code, its controller is virtual";
static const char patch_mark[] = "Shamrock's patch: no code, its controller is virtual";

struct ring { uint16_t head, tmp_head, tail, tmp_tail, data, size, hlen, next; };

struct larkbt {
    struct machine *m;
    unsigned irq;
    void (*wake)(struct machine *);
    struct btc *controller;
    uint64_t ready_at;              /* NEVER: it is off, or up */
    bool up;
    uint32_t in, out;               /* the HCI rings: from the core, to it */
};

/* ---- the files ---- */
struct entry { char name[12]; uint32_t offset, size, unused[2], sum; };
_Static_assert(sizeof(struct entry) == 32, "the store's entries are 32 bytes");

void larkbt_files(uint8_t *nor, uint32_t size)
{
    const struct entry e[3] = {
        { "sdfs.bin", 3, 0, { 0 }, 0 },
        { "bttbl_b.bin", 0x80, 0x80, { 0 }, 0 },    /* the driver edits words up to 0x5b */
        { { 'b', 't', '_', 'p', 't', 'h', '_', 'b', '.', 'b', 'i', 'n' }, 0x100, 0x40, { 0 }, 0 },
    };
    uint8_t *p = nor + SDFS;
    if (size < SDFS + 0x140)
        return;
    for (unsigned i = 0; i < 0x140; i++)
        if (p[i] != 0xff)
            return;
    memset(p, 0, 0x140);
    memcpy(p, e, sizeof e);
    memcpy(p + 0x80, table_mark, sizeof table_mark);
    memcpy(p + 0x100, patch_mark, sizeof patch_mark);
}

/* ---- rings ---- */
static uint8_t *shared(struct larkbt *b, uint32_t at, unsigned n)
{
    return guest_ptr(b->m, at, n);
}

static bool ring_get(struct larkbt *b, uint32_t at, struct ring *r)
{
    uint8_t *p = shared(b, at, sizeof *r);
    if (!p)
        return false;
    memcpy(r, p, sizeof *r);
    return r->size && r->head < r->size && r->tail < r->size && shared(b, SHM + r->data, r->size);
}

static void ring_moved(struct larkbt *b, uint32_t at, const struct ring *r)
{
    memcpy(shared(b, at, sizeof *r), r, sizeof *r);
}

static unsigned used(const struct ring *r) { return (r->tail + r->size - r->head) % r->size; }

static void take(struct larkbt *b, struct ring *r, void *to, unsigned n)
{
    const uint8_t *d = shared(b, SHM + r->data, r->size);
    for (uint8_t *p = to; n--; r->head = (r->head + 1) % r->size)
        if (p)
            *p++ = d[r->head];
    r->tmp_head = r->head;
}

static void give(struct larkbt *b, struct ring *r, const void *from, unsigned n)
{
    uint8_t *d = shared(b, SHM + r->data, r->size);
    for (const uint8_t *p = from; n--; r->tail = (r->tail + 1) % r->size)
        d[r->tail] = p ? *p++ : 0;
    r->tmp_tail = r->tail;
}

/* ---- messages ---- */
static uint32_t ring_named(struct larkbt *b, uint32_t id)
{
    uint16_t v;
    memcpy(&v, shared(b, id, 2), 2);
    return SHM + v;
}

static void messages(struct larkbt *b)
{
    uint32_t at = ring_named(b, MSG_IN_ID), m[5];
    struct ring r;
    if (!ring_get(b, at, &r))
        return;
    while (used(&r) >= 4 + sizeof m) {
        uint32_t n;
        take(b, &r, &n, 4);
        if (n < sizeof m || n > used(&r))
            break;
        take(b, &r, m, sizeof m);
        take(b, &r, NULL, ((n + 3) & ~3u) - sizeof m);
        if ((uint16_t)m[0] == MSG_ADDRESS) {
            uint8_t a[6] = { m[1], m[1] >> 8, m[1] >> 16, m[1] >> 24, m[2], m[2] >> 8 };
            btc_set_address(b->controller, a);
        } else if ((uint16_t)m[0] == MSG_RINGS) {
            b->out = SHM + (uint16_t)m[1];
            b->in = SHM + (uint16_t)m[2];
        }
    }
    ring_moved(b, at, &r);
}

static bool same(struct larkbt *b, uint32_t at, const char *mark, unsigned n)
{
    uint8_t *p = shared(b, at, n);
    return p && !memcmp(p, mark, n);
}

static void started(struct larkbt *b)
{
    const uint32_t ready[6] = { 0x14, MSG_READY };
    uint32_t at = ring_named(b, MSG_OUT_ID);
    struct ring r;
    if (!same(b, CODE, table_mark, sizeof table_mark) ||
        !same(b, PATCH, patch_mark, sizeof patch_mark)) {
        machine_log(b->m, "bluetooth: its RAM holds other code, which nothing here runs");
        return;
    }
    messages(b);
    if (!b->out || !ring_get(b, at, &r)) {
        machine_log(b->m, "bluetooth: started without its rings");
        return;
    }
    give(b, &r, ready, sizeof ready);
    ring_moved(b, at, &r);
    b->up = true;
    btc_power(b->controller, true, b->m->now);
    irq_line(b->m, b->irq, true);
}

/* ---- HCI ---- */
static bool receive(void *ctx, const uint8_t *h4, unsigned n)
{
    struct larkbt *b = ctx;
    struct ring r;
    unsigned body = n - 1, even = (body + 3) & ~3u;
    uint8_t head[4] = { even, even >> 8, h4[0], 0 };
    if (!ring_get(b, b->out, &r) || r.size - 1u - used(&r) < 4 + even)
        return false;
    give(b, &r, head, 4);
    give(b, &r, h4 + 1, body);
    give(b, &r, NULL, even - body);
    ring_moved(b, b->out, &r);
    irq_line(b->m, b->irq, true);
    return true;
}

void larkbt_doorbell(struct larkbt *b)
{
    uint8_t head[4], p[PACKET_MAX];
    struct ring r;
    if (!b->up || !ring_get(b, b->in, &r))
        return;
    while (used(&r) >= 4) {
        take(b, &r, head, 4);
        unsigned n = head[0] | head[1] << 8;
        if (n > used(&r) || n >= sizeof p) {
            machine_log(b->m, "bluetooth: a packet of %u bytes in the ring", n);
            r.head = r.tmp_head = r.tail;
            break;
        }
        p[0] = head[2];
        take(b, &r, p + 1, n);
        ring_moved(b, b->in, &r);
        btc_send(b->controller, b->m->now, p, 1 + n);
    }
    ring_moved(b, b->in, &r);
}

void larkbt_clear_irq(struct larkbt *b) { irq_line(b->m, b->irq, false); }

/* ---- */
static void woken(void *ctx)
{
    struct larkbt *b = ctx;
    b->wake(b->m);
}

static void log_text(void *ctx, const char *text)
{
    struct larkbt *b = ctx;
    machine_log(b->m, "%s", text);
}

struct larkbt *larkbt_new(struct machine *m, unsigned irq, void (*wake)(struct machine *))
{
    static const uint8_t address[6] = { 1, 0, 0, 0x48, 0x53, 0x02 };    /* nobody's */
    struct larkbt *b = calloc(1, sizeof *b);
    const struct btc_host host = { b, receive, woken, log_text };
    b->m = m;
    b->irq = irq;
    b->wake = wake;
    b->ready_at = NEVER;
    b->controller = btc_new(&host, address);
    return b;
}

void larkbt_free(struct larkbt *b)
{
    btc_free(b->controller);
    free(b);
}

struct btc *larkbt_controller(struct larkbt *b) { return b->controller; }

void larkbt_run(struct larkbt *b, bool on)
{
    if (on == (b->up || b->ready_at != NEVER))
        return;
    b->up = false;
    b->in = b->out = 0;
    b->ready_at = on ? b->m->now + START_NS : NEVER;
    btc_power(b->controller, false, b->m->now);
    larkbt_clear_irq(b);
    b->wake(b->m);
}

uint64_t larkbt_next(const struct larkbt *b)
{
    return b->ready_at != NEVER ? b->ready_at : btc_next(b->controller);
}

void larkbt_turn(struct larkbt *b)
{
    if (b->ready_at <= b->m->now) {
        b->ready_at = NEVER;
        started(b);
    }
    btc_turn(b->controller, b->m->now);
}

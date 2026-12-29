/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A Bluetooth BR/EDR controller, written from the Core Specification (Vol 4,
 * Part E: HCI) and from what Rockbox's stack sends. It is one towards its
 * host; the air has no radio. Two of these exchange messages of their own in
 * the place of baseband packets and LMP, and what a host can't see is left out:
 * hopping, clocks, real ciphers. "Encrypted" is a state, a link key a number
 * that both sides reach the same way.
 *
 * A transmission takes the slots a 2-DH packet of that size takes; a lost one
 * is made again, so a bad link is slow and never drops data, until the
 * supervision timeout. */
#include <stdlib.h>
#include <string.h>
#include "air.h"
#include "btc.h"
#include "machine.h"

#define US 1000ull
#define MS 1000000ull
#define SLOT (625 * US)
#define LINKS 7u
#define ACL_BYTES 1021u         /* as the Lark's own controller says */
#define ACL_PACKETS 6u
#define NAME_BYTES 248u
#define EIR_BYTES 240u
#define EVENT_MAX 260u
#define WAITING_MAX 256u        /* packets for a host that takes none */
#define COMMAND_NS (200 * US)
#define PAGE_NS (640 * MS)      /* between a page's or a name's tries */
#define INQUIRY_NS (1280 * MS)
#define POLL_NS (400 * MS)      /* a word on a silent link */
#define PAIRING_NS (300 * MS)   /* what the key agreement takes: a guess */
#define SECURITY_NS (30000 * MS)
#define SETUP_NS (5000 * MS)

enum { H4_COMMAND = 1, H4_ACL = 2, H4_EVENT = 4 };
enum { OK = 0, UNKNOWN_COMMAND = 0x01, UNKNOWN_CONNECTION = 0x02, PAGE_TIMEOUT = 0x04,
       AUTH_FAILURE = 0x05, KEY_MISSING = 0x06, CONNECTION_TIMEOUT = 0x08,
       CONNECTION_LIMIT = 0x09, CONNECTION_EXISTS = 0x0b, DISALLOWED = 0x0c,
       ACCEPT_TIMEOUT = 0x10, INVALID_PARAMETERS = 0x12, LOCAL_HOST_ENDED = 0x16,
       PAIRING_NOT_ALLOWED = 0x18, UNSUPPORTED_REMOTE = 0x1a, RESPONSE_TIMEOUT = 0x22,
       COLLISION = 0x23, NOT_NOW = 0x24 };
enum { EV_INQUIRY_COMPLETE = 0x01, EV_INQUIRY_RESULT = 0x02, EV_CONNECTION_COMPLETE = 0x03,
       EV_CONNECTION_REQUEST = 0x04, EV_DISCONNECTION_COMPLETE = 0x05, EV_AUTH_COMPLETE = 0x06,
       EV_REMOTE_NAME = 0x07, EV_ENCRYPTION_CHANGE = 0x08, EV_REMOTE_FEATURES = 0x0b,
       EV_REMOTE_VERSION = 0x0c, EV_COMMAND_COMPLETE = 0x0e, EV_COMMAND_STATUS = 0x0f,
       EV_ROLE_CHANGE = 0x12, EV_COMPLETED_PACKETS = 0x13, EV_MODE_CHANGE = 0x14,
       EV_LINK_KEY_REQUEST = 0x17, EV_LINK_KEY = 0x18, EV_PACKET_TYPE = 0x1d,
       EV_INQUIRY_RESULT_RSSI = 0x22, EV_INQUIRY_RESULT_EXTENDED = 0x2f,
       EV_IO_REQUEST = 0x31, EV_IO_RESPONSE = 0x32, EV_CONFIRM_REQUEST = 0x33,
       EV_PAIRING_COMPLETE = 0x36 };

/* The messages. The first ones are not on a link. */
enum { M_INQUIRY, M_HERE, M_NAME_REQUEST, M_NAME, M_PAGE, M_ACCEPT, M_REJECT, M_LINK,
       M_SETUP = M_LINK, M_POLL, M_DETACH, M_SUPERVISION, M_CHALLENGE, M_ANSWER, M_NO_KEY,
       M_IO_REQUEST, M_IO_ANSWER, M_IO_REFUSED, M_CONFIRM, M_COLLISION, M_ENCRYPT, M_ENCRYPTED,
       M_SWITCH, M_SWITCHED, M_SNIFF, M_SNIFFING, M_REFUSED, M_ACL, MESSAGES };
/* The bytes after the header, at least */
static const uint8_t message_bytes[MESSAGES] = {
    [M_INQUIRY] = 3, [M_HERE] = 6 + EIR_BYTES, [M_NAME] = NAME_BYTES, [M_PAGE] = 4,
    [M_ACCEPT] = 1, [M_REJECT] = 1, [M_DETACH] = 1, [M_SUPERVISION] = 2, [M_CHALLENGE] = 16,
    [M_ANSWER] = 4, [M_IO_REQUEST] = 19, [M_IO_ANSWER] = 19, [M_IO_REFUSED] = 1,
    [M_CONFIRM] = 1, [M_ENCRYPT] = 1, [M_ENCRYPTED] = 1, [M_SNIFF] = 2, [M_SNIFFING] = 2,
    [M_REFUSED] = 2, [M_ACL] = 1,
};

struct item {                   /* a packet or a message that waits */
    struct item *next;
    uint64_t at;
    unsigned n;
    uint8_t data[];
};
struct queue { struct item *first; };

/* What security is waiting for; the side that began, then the other one */
enum security { S_NONE, S_KEY, S_ANSWER, S_IO, S_IO_ANSWER, S_CONFIRM, S_BEGAN = S_CONFIRM,
                R_KEY, R_IO, R_CONFIRM };
enum link_state { L_FREE, L_ASKED, L_ACCEPTED, L_UP };

struct link {
    enum link_state state;
    uint8_t peer[6];
    uint16_t number;            /* of this connection, the pager's choice */
    bool central, ending;
    uint8_t ending_why;
    uint16_t policy, sniff;     /* sniff: its interval in slots, 0: active */
    uint16_t timeout;           /* slots, 0: none */
    uint64_t heard, poll_at, security_until, confirm_at, setup_until;
    struct queue control, data;
    enum security security;
    bool here_ok, there_ok;     /* the pairing's confirmations */
    bool keyed, encrypted, encrypting;
    uint8_t key[16], challenge[16], nonce[16], their_nonce[16];
};

struct btc {
    struct btc_host host;
    struct air *air;
    uint8_t address[6];
    bool on;
    uint64_t now;
    uint32_t random;
    struct queue out, inbox;
    unsigned out_waiting;
    uint64_t out_last;

    /* what the host has set */
    uint64_t event_mask;
    uint8_t name[NAME_BYTES], eir[EIR_BYTES], cod[3], scan, inquiry_mode, pairing_mode;
    uint16_t page_timeout, accept_timeout, policy;

    struct {
        uint64_t until, next;   /* NEVER: none */
        uint8_t lap[3], max, count, seen[32][6];
    } inquiry;
    struct {
        uint64_t until, next;
        uint8_t address[6];
        uint16_t number;
        bool may_switch;
    } page, name_request;
    struct link link[LINKS];
    uint64_t tx_at;             /* when the transmission under way ends */
    unsigned tx_link;
    bool tx_control;
    struct btc_state state;     /* its totals */
};

static uint16_t get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static void put16(uint8_t *p, unsigned v) { p[0] = v, p[1] = v >> 8; }

static uint32_t rnd(struct btc *c)
{
    c->random ^= c->random << 13;
    c->random ^= c->random >> 17;
    c->random ^= c->random << 5;
    return c->random;
}

static void random_bytes(struct btc *c, uint8_t *p, unsigned n)
{
    while (n--)
        *p++ = rnd(c) >> 11;
}

/* ---- queues ---- */
static struct item *item_new(uint64_t at, unsigned room, unsigned n)
{
    struct item *i = calloc(1, sizeof *i + room);
    i->at = at;
    i->n = n;
    return i;
}

/* Behind all that are due no later */
static void put(struct queue *q, struct item *i)
{
    struct item **at = &q->first;
    while (*at && (*at)->at <= i->at)
        at = &(*at)->next;
    i->next = *at;
    *at = i;
}

static void drop_first(struct queue *q)
{
    struct item *i = q->first;
    q->first = i->next;
    free(i);
}

static void clear(struct queue *q)
{
    while (q->first)
        drop_first(q);
}

/* ---- to the host ---- */
static struct item *to_host(struct btc *c, uint64_t after, unsigned room, unsigned n)
{
    uint64_t at = c->now + after;
    if (at < c->out_last)       /* nothing overtakes */
        at = c->out_last;
    struct item *i = item_new(at, room, n);
    if (++c->out_waiting > WAITING_MAX) {
        c->out_waiting--;
        if (c->host.log)
            c->host.log(c->host.ctx, "bluetooth: the host takes no packets, one is lost");
        i->at = NEVER;          /* the caller still writes to it */
        put(&c->inbox, i);
        return i;
    }
    c->out_last = at;
    put(&c->out, i);
    return i;
}

/* An event, if the host wants to hear of it; its parameters: a, then b */
static void event2(struct btc *c, uint8_t code, const void *a, unsigned na, const void *b, unsigned nb)
{
    if (!(c->event_mask >> (code - 1) & 1) && code != EV_COMPLETED_PACKETS)
        return;
    struct item *i = to_host(c, 0, 3 + na + nb, 3 + na + nb);
    i->data[0] = H4_EVENT;
    i->data[1] = code;
    i->data[2] = na + nb;
    memcpy(i->data + 3, a, na);
    if (nb)
        memcpy(i->data + 3 + na, b, nb);
}
static void event(struct btc *c, uint8_t code, const void *p, unsigned n)
{
    event2(c, code, p, n, NULL, 0);
}

/* ---- links ---- */
static unsigned handle_of(const struct btc *c, const struct link *l) { return 0x0b + (l - c->link); }

static struct link *link_of_handle(struct btc *c, unsigned handle)
{
    unsigned i = (handle & 0xfff) - 0x0b;
    return i < LINKS && c->link[i].state == L_UP ? &c->link[i] : NULL;
}

static struct link *link_to(struct btc *c, const uint8_t *address)
{
    for (struct link *l = c->link; l < c->link + LINKS; l++)
        if (l->state && !memcmp(l->peer, address, 6))
            return l;
    return NULL;
}

static struct link *link_new(struct btc *c, const uint8_t *address, uint16_t number, bool central)
{
    struct link *l = c->link;
    while (l < c->link + LINKS && l->state)
        l++;
    if (l == c->link + LINKS)
        return NULL;
    memset(l, 0, sizeof *l);
    memcpy(l->peer, address, 6);
    l->number = number;
    l->central = central;
    l->policy = c->policy;
    l->timeout = 0x7d00;                    /* 20 s */
    l->heard = c->now;
    l->poll_at = c->now + POLL_NS;
    l->security_until = l->confirm_at = l->setup_until = NEVER;
    return l;
}

static void connection_complete(struct btc *c, const uint8_t *address, const struct link *l,
                                uint8_t status)
{
    uint8_t p[11] = { status };
    if (l)
        put16(p + 1, handle_of(c, l));
    memcpy(p + 3, address, 6);
    p[9] = 1;                               /* ACL; not encrypted yet */
    event(c, EV_CONNECTION_COMPLETE, p, sizeof p);
}

static void handle_event(struct btc *c, uint8_t code, const struct link *l, uint8_t status,
                         int more)
{
    uint8_t p[4] = { status, 0, 0, more };
    put16(p + 1, handle_of(c, l));
    event(c, code, p, more < 0 ? 3 : 4);
}

/* ---- the air ---- */
/* A message with `room` bytes behind its header */
static struct item *message(struct btc *c, uint8_t type, const uint8_t *to, uint16_t number,
                            const void *p, unsigned n)
{
    struct item *i = item_new(0, AIR_HEADER + n, AIR_HEADER + n);
    i->data[0] = type;
    memcpy(i->data + 1, c->address, 6);
    memcpy(i->data + 7, to, 6);
    put16(i->data + 13, number);
    if (n)
        memcpy(i->data + AIR_HEADER, p, n);
    return i;
}

static bool lost(struct btc *c)
{
    return !c->air || rnd(c) % 100 < air_loss(c->air);
}

/* Not on a link: it arrives or it doesn't. */
static void call(struct btc *c, uint8_t type, const uint8_t *to, uint16_t number,
                 const void *p, unsigned n, uint64_t after)
{
    if (lost(c))
        return;
    struct item *i = message(c, type, to, number, p, n);
    air_transmit(c->air, c, c->now + after + c->air->delay_us * US, c->now, i->data, i->n);
    free(i);
}

static const uint8_t everybody[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

/* How long a message is on the air, with the slot that answers it */
static uint64_t air_time(unsigned bytes)
{
    unsigned slots = 0;
    for (; bytes > 679; bytes -= 679)
        slots += 6;
    return (slots + (bytes <= 54 ? 2 : bytes <= 367 ? 4 : 6)) * SLOT;
}

/* The next transmission, if none is under way: the links take turns, and what
 * the controllers have to say goes before data. */
static void transmit(struct btc *c)
{
    for (unsigned k = 1; k <= LINKS && c->tx_at == NEVER; k++) {
        unsigned n = (c->tx_link + k) % LINKS;
        struct link *l = &c->link[n];
        struct item *i = l->control.first ? l->control.first : l->data.first;
        if (!l->state || !i)
            continue;
        c->tx_link = n;
        c->tx_control = l->control.first;
        c->tx_at = c->now + air_time(i->n - AIR_HEADER);
    }
}

static void say(struct btc *c, struct link *l, uint8_t type, const void *p, unsigned n)
{
    struct item *i = message(c, type, l->peer, l->number, p, n);
    put(type == M_ACL ? &l->data : &l->control, i);
    transmit(c);
}
static void say1(struct btc *c, struct link *l, uint8_t type, uint8_t v) { say(c, l, type, &v, 1); }

static void clear_data(struct btc *c, struct link *l)
{
    clear(&l->data);
    if (l == &c->link[c->tx_link] && c->tx_at != NEVER && !c->tx_control)
        c->tx_at = NEVER;
}

static void link_free(struct btc *c, struct link *l)
{
    clear_data(c, l);
    clear(&l->control);
    if (l == &c->link[c->tx_link])
        c->tx_at = NEVER;
    l->state = L_FREE;
    transmit(c);
}

static void link_end(struct btc *c, struct link *l, uint8_t reason)
{
    if (l->state == L_UP)
        handle_event(c, EV_DISCONNECTION_COMPLETE, l, OK, reason);
    else
        connection_complete(c, l->peer, NULL, reason);
    link_free(c, l);
}

static void detach(struct btc *c, struct link *l, uint8_t reason, uint8_t reason_here)
{
    if (l->ending)
        return;
    l->ending = true;
    l->ending_why = reason_here;
    clear_data(c, l);
    say1(c, l, M_DETACH, reason);
}

static void transmitted(struct btc *c)
{
    struct link *l = &c->link[c->tx_link];
    struct queue *q = c->tx_control ? &l->control : &l->data;
    struct item *i = q->first;
    c->tx_at = NEVER;
    if (lost(c)) {
        c->state.repeated++;
        transmit(c);
        return;
    }
    uint8_t type = i->data[0];
    uint64_t arrives = c->now + c->air->delay_us * US;
    if (l->sniff && type == M_ACL)          /* at the link's next meeting */
        arrives = (arrives / (l->sniff * SLOT) + 1) * (l->sniff * SLOT);
    air_transmit(c->air, c, arrives, c->now, i->data, i->n);
    drop_first(q);
    l->poll_at = c->now + POLL_NS;
    if (type == M_ACL) {
        uint8_t p[5] = { 1, 0, 0, 1, 0 };
        put16(p + 1, handle_of(c, l));
        event(c, EV_COMPLETED_PACKETS, p, sizeof p);
        c->state.sent++;
    } else if (type == M_DETACH) {
        link_end(c, l, l->ending_why);
    }
    transmit(c);
}

/* ---- roles and modes ---- */
static void role_change(struct btc *c, struct link *l, uint8_t status)
{
    uint8_t p[8] = { status };
    memcpy(p + 1, l->peer, 6);
    p[7] = !l->central;
    event(c, EV_ROLE_CHANGE, p, sizeof p);
}

static void mode_change(struct btc *c, struct link *l, uint8_t status)
{
    uint8_t p[6] = { status, 0, 0, l->sniff ? 2 : 0 };
    put16(p + 1, handle_of(c, l));
    put16(p + 4, l->sniff);
    event(c, EV_MODE_CHANGE, p, sizeof p);
}

/* ---- security ---- */
/* Four bytes of a number that both sides reach from the same things. No cipher. */
static uint32_t digest(const uint8_t *key, const uint8_t *a, const uint8_t *b, uint32_t h)
{
    h ^= 2166136261u;
    for (unsigned i = 0; i < 48; i++)
        h = (h ^ (i < 16 ? key[i] : i < 32 ? a[i - 16] : b[i - 32])) * 16777619u;
    h ^= h >> 15;
    return h * 2654435761u;
}

static void ask_host(struct btc *c, struct link *l, uint8_t code, enum security next)
{
    if (l->security_until == NEVER)
        l->security_until = c->now + SECURITY_NS;
    l->security = next;
    event(c, code, l->peer, 6);
}

/* It is over. The side that began is told how. */
static void security_done(struct btc *c, struct link *l, uint8_t status)
{
    bool began = l->security && l->security <= S_BEGAN;
    l->security = S_NONE;
    l->security_until = l->confirm_at = NEVER;
    if (began)
        handle_event(c, EV_AUTH_COMPLETE, l, status, -1);
}

static void pairing_failed(struct btc *c, struct link *l, uint8_t status)
{
    uint8_t p[7] = { AUTH_FAILURE };
    memcpy(p + 1, l->peer, 6);
    event(c, EV_PAIRING_COMPLETE, p, sizeof p);
    security_done(c, l, status);
}

/* Both have said what they can do. Only "Just Works" is here: the host is asked
 * to confirm a number that it needn't show. */
static void agree(struct btc *c, struct link *l, bool began)
{
    const uint8_t *a = began ? l->nonce : l->their_nonce, *b = began ? l->their_nonce : l->nonce;
    static const uint8_t none[16];
    for (unsigned i = 0; i < 4; i++) {
        uint32_t v = digest(none, a, b, i + 1);
        memcpy(l->key + 4 * i, &v, 4);
    }
    l->security = began ? S_CONFIRM : R_CONFIRM;
    l->here_ok = l->there_ok = false;
    l->confirm_at = c->now + PAIRING_NS;
}

static void ask_to_confirm(struct btc *c, struct link *l)
{
    uint8_t p[10];
    uint32_t v = digest(l->key, l->key, l->key, 0) % 1000000;
    memcpy(p, l->peer, 6);
    memcpy(p + 6, &v, 4);
    l->confirm_at = NEVER;
    event(c, EV_CONFIRM_REQUEST, p, sizeof p);
}

static void confirmed(struct btc *c, struct link *l)
{
    uint8_t p[23] = { OK };
    if (!l->here_ok || !l->there_ok)
        return;
    memcpy(p + 1, l->peer, 6);
    event(c, EV_PAIRING_COMPLETE, p, 7);
    memcpy(p, l->peer, 6);
    memcpy(p + 6, l->key, 16);
    p[22] = 4;                              /* made without protection from a third one */
    event(c, EV_LINK_KEY, p, sizeof p);
    l->keyed = true;
    security_done(c, l, OK);
}

static void answer_challenge(struct btc *c, struct link *l)
{
    static const uint8_t none[16];
    uint32_t v = digest(l->key, l->challenge, none, 0);
    say(c, l, M_ANSWER, &v, 4);
    l->security = S_NONE;
    l->security_until = NEVER;
}

/* The other side wants to begin while this one has: the central goes on. */
static bool gives_way(struct btc *c, struct link *l)
{
    if (l->security == S_NONE)
        return true;
    if (l->security > S_BEGAN || l->central) {
        say(c, l, M_COLLISION, NULL, 0);
        return false;
    }
    security_done(c, l, COLLISION);
    return true;
}

static void encryption(struct btc *c, struct link *l, bool on)
{
    bool tell = l->encrypted != on || l->encrypting;
    l->encrypted = on;
    l->encrypting = false;
    if (tell)
        handle_event(c, EV_ENCRYPTION_CHANGE, l, OK, on);
}

/* ---- messages that arrive ---- */
/* One that searches or pages hears little beside it. */
static bool listens(struct btc *c)
{
    return (c->inquiry.until == NEVER && c->page.until == NEVER) || rnd(c) % 4 == 0;
}

static void found(struct btc *c, const uint8_t *from, const uint8_t *p)
{
    uint8_t e[15] = { 1 };
    if (c->inquiry.until == NEVER)
        return;
    for (unsigned i = 0; i < c->inquiry.count; i++)
        if (!memcmp(c->inquiry.seen[i], from, 6))
            return;
    memcpy(c->inquiry.seen[c->inquiry.count++], from, 6);
    int8_t rssi = c->air ? air_rssi(c->air) + (int)(rnd(c) % 5) - 2 : 0;
    memcpy(e + 1, from, 6);
    e[7] = p[0];
    if (c->inquiry_mode == 0) {             /* two reserved bytes, the class, the clock */
        memcpy(e + 10, p + 1, 5);
        event(c, EV_INQUIRY_RESULT, e, 15);
    } else {
        memcpy(e + 9, p + 1, 5);
        e[14] = rssi;
        event2(c, c->inquiry_mode == 1 ? EV_INQUIRY_RESULT_RSSI : EV_INQUIRY_RESULT_EXTENDED,
               e, 15, p + 6, c->inquiry_mode == 1 ? 0 : EIR_BYTES);
    }
    if (c->inquiry.count == c->inquiry.max) {
        c->inquiry.until = c->inquiry.next = NEVER;
        event(c, EV_INQUIRY_COMPLETE, "", 1);
    }
}

static void paged(struct btc *c, const uint8_t *from, uint16_t number, const uint8_t *p)
{
    struct link *l = link_to(c, from);
    uint8_t e[10];
    if (l && l->number == number && l->state == L_ACCEPTED)     /* it didn't hear the answer */
        call(c, M_ACCEPT, from, number, &(uint8_t){ l->central }, 1, 0);
    if (l || !(c->scan & 2) || !listens(c))
        return;
    if (!(l = link_new(c, from, number, false)))
        return;
    l->state = L_ASKED;
    l->here_ok = p[3];                      /* a change of roles is allowed */
    l->setup_until = c->now + c->accept_timeout * SLOT;
    memcpy(e, from, 6);
    memcpy(e + 6, p, 3);
    e[9] = 1;
    event(c, EV_CONNECTION_REQUEST, e, sizeof e);
}

static void accepted(struct btc *c, const uint8_t *from, uint16_t number, bool switched)
{
    struct link *l;
    if (c->page.until == NEVER || c->page.number != number || memcmp(c->page.address, from, 6))
        return;
    c->page.until = c->page.next = NEVER;
    if (!(l = link_new(c, from, number, !switched))) {
        connection_complete(c, from, NULL, CONNECTION_LIMIT);
        return;
    }
    l->state = L_UP;
    say(c, l, M_SETUP, NULL, 0);
    if (switched)
        role_change(c, l, OK);
    connection_complete(c, from, l, OK);
}

static void refused(struct btc *c, struct link *l, uint8_t what, uint8_t why)
{
    if (what == M_SWITCH) {
        role_change(c, l, why);
    } else if (what == M_SNIFF) {
        mode_change(c, l, why);
    }
}

static void on_link(struct btc *c, struct link *l, uint8_t type, const uint8_t *p, unsigned n)
{
    struct item *i;
    l->heard = c->now;
    if (l->state == L_ACCEPTED) {           /* any word from the pager */
        l->state = L_UP;
        l->setup_until = NEVER;
        if (l->central)
            role_change(c, l, OK);
        connection_complete(c, l->peer, l, OK);
    }
    switch (type) {
    case M_DETACH:
        link_end(c, l, p[0]);
        break;
    case M_SUPERVISION:
        l->timeout = get16(p);
        break;
    case M_CHALLENGE:
        if (!gives_way(c, l))
            break;
        memcpy(l->challenge, p, 16);
        if (l->keyed)
            answer_challenge(c, l);
        else
            ask_host(c, l, EV_LINK_KEY_REQUEST, R_KEY);
        break;
    case M_ANSWER:
        if (l->security == S_ANSWER) {
            static const uint8_t none[16];
            uint32_t v = digest(l->key, l->challenge, none, 0);
            l->keyed = !memcmp(&v, p, 4);
            security_done(c, l, l->keyed ? OK : AUTH_FAILURE);
        }
        break;
    case M_NO_KEY:
        if (l->security == S_ANSWER)
            security_done(c, l, KEY_MISSING);
        break;
    case M_IO_REQUEST:
        if (!gives_way(c, l))
            break;
        if (!c->pairing_mode) {
            say1(c, l, M_IO_REFUSED, UNSUPPORTED_REMOTE);
            break;
        }
        memcpy(l->their_nonce, p + 3, 16);
        event2(c, EV_IO_RESPONSE, l->peer, 6, p, 3);
        ask_host(c, l, EV_IO_REQUEST, R_IO);
        break;
    case M_IO_ANSWER:
        if (l->security != S_IO_ANSWER)
            break;
        memcpy(l->their_nonce, p + 3, 16);
        event2(c, EV_IO_RESPONSE, l->peer, 6, p, 3);
        agree(c, l, true);
        break;
    case M_IO_REFUSED:
        if (l->security == S_IO_ANSWER)
            pairing_failed(c, l, p[0]);
        break;
    case M_CONFIRM:
        if (l->security != S_CONFIRM && l->security != R_CONFIRM)
            break;
        l->there_ok = p[0];
        if (!p[0])
            pairing_failed(c, l, AUTH_FAILURE);
        else
            confirmed(c, l);
        break;
    case M_COLLISION:
        if (l->security && l->security <= S_BEGAN)
            security_done(c, l, COLLISION);
        break;
    case M_ENCRYPT:
        encryption(c, l, p[0]);
        say1(c, l, M_ENCRYPTED, p[0]);
        break;
    case M_ENCRYPTED:
        if (l->encrypting)
            encryption(c, l, p[0]);
        break;
    case M_SWITCH:
        if (!(l->policy & 1)) {
            say(c, l, M_REFUSED, (uint8_t[]){ M_SWITCH, NOT_NOW }, 2);
            break;
        }
        /* fallthrough */
    case M_SWITCHED:
        if (type == M_SWITCH)
            say(c, l, M_SWITCHED, NULL, 0);
        l->central = !l->central;
        role_change(c, l, OK);
        break;
    case M_SNIFF:
        if (get16(p) && !(l->policy & 4)) {
            say(c, l, M_REFUSED, (uint8_t[]){ M_SNIFF, NOT_NOW }, 2);
            break;
        }
        say(c, l, M_SNIFFING, p, 2);
        /* fallthrough */
    case M_SNIFFING:
        l->sniff = get16(p);
        mode_change(c, l, OK);
        break;
    case M_REFUSED:
        refused(c, l, p[0], p[1]);
        break;
    case M_ACL:
        if (n < 1 + 1 || n > 1 + ACL_BYTES)
            break;
        c->state.received++;
        i = to_host(c, 0, n + 4, n + 4);
        i->data[0] = H4_ACL;
        put16(i->data + 1, handle_of(c, l) | (p[0] == 1 ? 1 : 2) << 12);
        put16(i->data + 3, n - 1);
        memcpy(i->data + 5, p + 1, n - 1);
        break;
    }
}

static void heard(struct btc *c, const uint8_t *m, unsigned n)
{
    const uint8_t *from = m + 1, *p = m + AIR_HEADER;
    unsigned type = m[0], number = get16(m + 13);
    struct link *l;

    if (n < AIR_HEADER || type >= MESSAGES || n - AIR_HEADER < message_bytes[type] ||
        !memcmp(from, c->address, 6) ||
        (memcmp(m + 7, c->address, 6) && memcmp(m + 7, everybody, 6)))
        return;
    n -= AIR_HEADER;
    switch (type) {
    case M_INQUIRY:
        if (c->scan & 1 && listens(c)) {
            uint8_t here[6 + EIR_BYTES] = { 1, c->cod[0], c->cod[1], c->cod[2],
                                            c->address[0], c->address[1] & 0x7f };
            memcpy(here + 6, c->eir, EIR_BYTES);
            call(c, M_HERE, from, 0, here, sizeof here, rnd(c) % 1000 * MS);
        }
        return;
    case M_HERE:
        found(c, from, p);
        return;
    case M_NAME_REQUEST:
        if (c->scan & 2 || link_to(c, from))
            call(c, M_NAME, from, 0, c->name, NAME_BYTES, rnd(c) % 200 * MS);
        return;
    case M_NAME:
        if (c->name_request.until != NEVER && !memcmp(c->name_request.address, from, 6)) {
            uint8_t head[7] = { OK };
            memcpy(head + 1, from, 6);
            c->name_request.until = c->name_request.next = NEVER;
            event2(c, EV_REMOTE_NAME, head, 7, p, NAME_BYTES);
        }
        return;
    case M_PAGE:
        paged(c, from, number, p);
        return;
    case M_ACCEPT:
        accepted(c, from, number, p[0]);
        return;
    case M_REJECT:
        if (c->page.until != NEVER && c->page.number == number &&
            !memcmp(c->page.address, from, 6)) {
            c->page.until = c->page.next = NEVER;
            connection_complete(c, from, NULL, p[0]);
        }
        return;
    }
    l = link_to(c, from);
    if (l && l->number == number && l->state >= L_ACCEPTED)
        on_link(c, l, type, p, n);
}

/* ---- commands ---- */
/* Each answers a status; one with a result writes it to r and its length to n.
 * Events that follow from it come after the answer. */
struct command {
    uint16_t op;
    uint8_t bytes;              /* of parameters, at least */
    bool status;                /* answered by Command Status */
    uint8_t (*run)(struct btc *c, const uint8_t *p, uint8_t *r, unsigned *n);
};
#define COMMAND(name) static uint8_t name(struct btc *c, const uint8_t *p, uint8_t *r, unsigned *n)
#define UNUSED (void)c, (void)p, (void)r, (void)n
#define THE_LINK link_of_handle(c, get16(p)); UNUSED; if (!l) return UNKNOWN_CONNECTION
/* The answers that name an address or a handle do so even when they fail. */
#define ADDRESS_BACK UNUSED, memcpy(r, p, 6), *n = 6
#define HANDLE_BACK UNUSED, memcpy(r, p, 2), *n = 2

static void defaults(struct btc *c)
{
    for (struct link *l = c->link; l < c->link + LINKS; l++)
        if (l->state)
            link_free(c, l);
    clear(&c->inbox);
    c->event_mask = 0x1fffffffffffull;
    memset(c->name, 0, sizeof c->name);
    memset(c->eir, 0, sizeof c->eir);
    memset(c->cod, 0, sizeof c->cod);
    c->scan = c->inquiry_mode = c->pairing_mode = 0;
    c->page_timeout = 0x2000;
    c->accept_timeout = 0x1fa0;
    c->policy = 0;
    c->inquiry.until = c->inquiry.next = c->page.until = c->page.next = NEVER;
    c->name_request.until = c->name_request.next = NEVER;
    c->tx_at = NEVER;
}

COMMAND(reset) { UNUSED; defaults(c); return OK; }

COMMAND(inquiry)
{
    UNUSED;
    if (c->inquiry.until != NEVER)
        return DISALLOWED;
    if (!p[3] || p[3] > 0x30)
        return INVALID_PARAMETERS;
    memcpy(c->inquiry.lap, p, 3);
    c->inquiry.until = c->now + p[3] * INQUIRY_NS;
    c->inquiry.next = c->now;
    c->inquiry.count = 0;
    c->inquiry.max = p[4] && p[4] < 32 ? p[4] : 32;
    return OK;
}

COMMAND(inquiry_cancel)
{
    UNUSED;
    if (c->inquiry.until == NEVER)
        return DISALLOWED;
    c->inquiry.until = c->inquiry.next = NEVER;
    return OK;
}

COMMAND(create_connection)
{
    UNUSED;
    if (link_to(c, p))
        return CONNECTION_EXISTS;
    if (c->page.until != NEVER)
        return DISALLOWED;
    memcpy(c->page.address, p, 6);
    c->page.may_switch = p[12];
    c->page.number = rnd(c) >> 8;
    c->page.until = c->now + c->page_timeout * SLOT;
    c->page.next = c->now + rnd(c) % 640 * MS;  /* its scan window comes round */
    return OK;
}

COMMAND(create_connection_cancel)
{
    ADDRESS_BACK;
    if (c->page.until == NEVER || memcmp(c->page.address, p, 6))
        return UNKNOWN_CONNECTION;
    c->page.until = c->page.next = NEVER;
    connection_complete(c, p, NULL, UNKNOWN_CONNECTION);
    return OK;
}

COMMAND(disconnect)
{
    struct link *l = THE_LINK;
    if (l->ending)
        return DISALLOWED;
    detach(c, l, p[2], LOCAL_HOST_ENDED);
    return OK;
}

COMMAND(accept_connection)
{
    struct link *l = link_to(c, p);
    UNUSED;
    if (!l || l->state != L_ASKED)
        return UNKNOWN_CONNECTION;
    l->central = p[6] == 0 && l->here_ok;
    l->state = L_ACCEPTED;
    l->setup_until = c->now + SETUP_NS;
    call(c, M_ACCEPT, p, l->number, &(uint8_t){ l->central }, 1, 0);
    return OK;
}

COMMAND(reject_connection)
{
    struct link *l = link_to(c, p);
    UNUSED;
    if (!l || l->state != L_ASKED)
        return UNKNOWN_CONNECTION;
    call(c, M_REJECT, p, l->number, p + 6, 1, 0);
    link_end(c, l, p[6]);
    return OK;
}

COMMAND(link_key)
{
    struct link *l = link_to(c, p);
    ADDRESS_BACK;
    if (!l || (l->security != S_KEY && l->security != R_KEY))
        return DISALLOWED;
    memcpy(l->key, p + 6, 16);
    if (l->security == R_KEY) {
        answer_challenge(c, l);
        return OK;
    }
    random_bytes(c, l->challenge, 16);
    l->security = S_ANSWER;
    say(c, l, M_CHALLENGE, l->challenge, 16);
    return OK;
}

COMMAND(no_link_key)
{
    struct link *l = link_to(c, p);
    ADDRESS_BACK;
    if (!l || (l->security != S_KEY && l->security != R_KEY))
        return DISALLOWED;
    if (l->security == R_KEY) {
        say(c, l, M_NO_KEY, NULL, 0);
        l->security = S_NONE;
        l->security_until = NEVER;
    } else if (c->pairing_mode) {
        ask_host(c, l, EV_IO_REQUEST, S_IO);
    } else {
        security_done(c, l, KEY_MISSING);   /* pairing with a PIN isn't here */
    }
    return OK;
}

COMMAND(authenticate)
{
    struct link *l = THE_LINK;
    if (l->security)
        return DISALLOWED;
    ask_host(c, l, EV_LINK_KEY_REQUEST, S_KEY);
    return OK;
}

COMMAND(io_capability)
{
    struct link *l = link_to(c, p);
    uint8_t m[19];
    ADDRESS_BACK;
    if (!l || (l->security != S_IO && l->security != R_IO))
        return DISALLOWED;
    random_bytes(c, l->nonce, 16);
    memcpy(m, p + 6, 3);
    memcpy(m + 3, l->nonce, 16);
    if (l->security == S_IO) {
        l->security = S_IO_ANSWER;
        say(c, l, M_IO_REQUEST, m, sizeof m);
    } else {
        say(c, l, M_IO_ANSWER, m, sizeof m);
        agree(c, l, false);
    }
    return OK;
}

COMMAND(no_io_capability)
{
    struct link *l = link_to(c, p);
    ADDRESS_BACK;
    if (!l || (l->security != S_IO && l->security != R_IO))
        return DISALLOWED;
    if (l->security == R_IO)
        say1(c, l, M_IO_REFUSED, p[6]);
    pairing_failed(c, l, p[6]);
    return OK;
}

static uint8_t confirm(struct btc *c, const uint8_t *address, bool yes)
{
    struct link *l = link_to(c, address);
    if (!l || (l->security != S_CONFIRM && l->security != R_CONFIRM) || l->confirm_at != NEVER)
        return DISALLOWED;
    l->here_ok = yes;
    say1(c, l, M_CONFIRM, yes);
    if (yes)
        confirmed(c, l);
    else
        pairing_failed(c, l, AUTH_FAILURE);
    return OK;
}
COMMAND(confirm_yes) { ADDRESS_BACK; return confirm(c, p, true); }
COMMAND(confirm_no) { ADDRESS_BACK; return confirm(c, p, false); }

COMMAND(encrypt)
{
    struct link *l = THE_LINK;
    if (!l->keyed)
        return KEY_MISSING;
    l->encrypting = true;
    say1(c, l, M_ENCRYPT, p[2]);
    return OK;
}

COMMAND(remote_name)
{
    UNUSED;
    if (c->name_request.until != NEVER)
        return DISALLOWED;
    memcpy(c->name_request.address, p, 6);
    c->name_request.until = c->now + c->page_timeout * SLOT;
    c->name_request.next = c->now;
    return OK;
}

/* Extended features, the EDR packets, inquiry responses and pairing: what the
 * code here does or a host may believe without harm. */
static const uint8_t features[8] = { 0xbf, 0x02, 0x00, 0x46, 0x80, 0x01, 0x09, 0x80 };

COMMAND(packet_type)
{
    struct link *l = THE_LINK;
    uint8_t e[5] = { OK };
    put16(e + 1, handle_of(c, l));
    memcpy(e + 3, p + 2, 2);
    event(c, EV_PACKET_TYPE, e, sizeof e);
    return OK;
}

COMMAND(remote_features)
{
    struct link *l = THE_LINK;
    uint8_t e[11] = { OK };
    put16(e + 1, handle_of(c, l));
    memcpy(e + 3, features, 8);
    event(c, EV_REMOTE_FEATURES, e, sizeof e);
    return OK;
}

#define VERSION 0x09            /* 5.0 */
#define NOBODY 0xff, 0xff       /* the manufacturer */
COMMAND(remote_version)
{
    struct link *l = THE_LINK;
    uint8_t e[8] = { OK, 0, 0, VERSION, NOBODY };
    put16(e + 1, handle_of(c, l));
    event(c, EV_REMOTE_VERSION, e, sizeof e);
    return OK;
}

COMMAND(sniff_mode)
{
    struct link *l = THE_LINK;
    uint16_t interval = get16(p + 2);
    if (interval < 2 || interval & 1 || get16(p + 4) > interval)
        return INVALID_PARAMETERS;
    if (!(l->policy & 4) || l->sniff)
        return DISALLOWED;
    say(c, l, M_SNIFF, p + 2, 2);
    return OK;
}

COMMAND(exit_sniff_mode)
{
    struct link *l = THE_LINK;
    if (!l->sniff)
        return DISALLOWED;
    say(c, l, M_SNIFF, "\0", 2);
    return OK;
}

COMMAND(role)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    r[(*n)++] = !l->central;
    return OK;
}

COMMAND(switch_role)
{
    struct link *l = link_to(c, p);
    UNUSED;
    if (!l || l->state != L_UP)
        return UNKNOWN_CONNECTION;
    if (!(l->policy & 1))
        return DISALLOWED;
    if (l->central == !p[6])
        role_change(c, l, OK);
    else
        say(c, l, M_SWITCH, NULL, 0);
    return OK;
}

COMMAND(read_policy)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    put16(r + 2, l->policy);
    *n = 4;
    return OK;
}

COMMAND(write_policy)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    l->policy = get16(p + 2);
    return OK;
}

COMMAND(write_supervision)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    if (!l->central)
        return DISALLOWED;
    l->timeout = get16(p + 2);
    say(c, l, M_SUPERVISION, p + 2, 2);
    return OK;
}

COMMAND(read_supervision)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    put16(r + 2, l->timeout);
    *n = 4;
    return OK;
}

COMMAND(read_rssi)
{
    struct link *l = link_of_handle(c, get16(p));
    HANDLE_BACK;
    if (!l)
        return UNKNOWN_CONNECTION;
    r[(*n)++] = c->air ? air_rssi(c->air) : 0;
    return OK;
}

COMMAND(set_event_mask) { UNUSED; memcpy(&c->event_mask, p, 8); return OK; }
COMMAND(write_name) { UNUSED; memcpy(c->name, p, NAME_BYTES); return OK; }
COMMAND(read_name) { UNUSED; memcpy(r, c->name, NAME_BYTES); *n = NAME_BYTES; return OK; }
COMMAND(write_page_timeout)
{
    UNUSED;
    if (!get16(p))
        return INVALID_PARAMETERS;
    c->page_timeout = get16(p);
    return OK;
}
COMMAND(write_accept_timeout) { UNUSED; c->accept_timeout = get16(p); return OK; }
COMMAND(read_scan) { UNUSED; r[0] = c->scan; *n = 1; return OK; }
COMMAND(write_scan)
{
    UNUSED;
    if (p[0] > 3)
        return INVALID_PARAMETERS;
    c->scan = p[0];
    return OK;
}
COMMAND(write_class) { UNUSED; memcpy(c->cod, p, 3); return OK; }
COMMAND(write_inquiry_mode)
{
    UNUSED;
    if (p[0] > 2)
        return INVALID_PARAMETERS;
    c->inquiry_mode = p[0];
    return OK;
}
COMMAND(write_eir) { UNUSED; memcpy(c->eir, p + 1, EIR_BYTES); return OK; }
COMMAND(write_pairing_mode) { UNUSED; c->pairing_mode = p[0]; return OK; }
COMMAND(write_default_policy) { UNUSED; c->policy = get16(p); return OK; }
COMMAND(read_version)
{
    UNUSED;
    memcpy(r, (uint8_t[]){ VERSION, 0, 0, VERSION, NOBODY, 0, 0 }, *n = 8);
    return OK;
}
COMMAND(read_features) { UNUSED; memcpy(r, features, *n = 8); return OK; }
COMMAND(read_buffers)
{
    UNUSED;
    put16(r, ACL_BYTES);
    put16(r + 3, ACL_PACKETS);
    *n = 7;                     /* nothing for speech channels */
    return OK;
}
COMMAND(read_address) { UNUSED; memcpy(r, c->address, *n = 6); return OK; }
COMMAND(taken) { UNUSED; return OK; }

static const struct command commands[] = {
    { 0x0401, 5, true, inquiry }, { 0x0402, 0, false, inquiry_cancel },
    { 0x0405, 13, true, create_connection }, { 0x0406, 3, true, disconnect },
    { 0x0408, 6, false, create_connection_cancel }, { 0x0409, 7, true, accept_connection },
    { 0x040a, 7, true, reject_connection }, { 0x040b, 22, false, link_key },
    { 0x040c, 6, false, no_link_key }, { 0x040f, 4, true, packet_type },
    { 0x0411, 2, true, authenticate }, { 0x0413, 3, true, encrypt },
    { 0x0419, 10, true, remote_name }, { 0x041b, 2, true, remote_features },
    { 0x041d, 2, true, remote_version }, { 0x042b, 9, false, io_capability },
    { 0x042c, 6, false, confirm_yes }, { 0x042d, 6, false, confirm_no },
    { 0x0434, 7, false, no_io_capability },
    { 0x0803, 10, true, sniff_mode }, { 0x0804, 2, true, exit_sniff_mode },
    { 0x0809, 2, false, role }, { 0x080b, 7, true, switch_role },
    { 0x080c, 2, false, read_policy }, { 0x080d, 4, false, write_policy },
    { 0x080f, 2, false, write_default_policy },
    { 0x0c01, 8, false, set_event_mask }, { 0x0c03, 0, false, reset },
    { 0x0c13, NAME_BYTES, false, write_name }, { 0x0c14, 0, false, read_name },
    { 0x0c16, 2, false, write_accept_timeout }, { 0x0c18, 2, false, write_page_timeout },
    { 0x0c19, 0, false, read_scan }, { 0x0c1a, 1, false, write_scan },
    { 0x0c1c, 4, false, taken }, { 0x0c1e, 4, false, taken },   /* page and inquiry scan activity */
    { 0x0c24, 3, false, write_class }, { 0x0c36, 2, false, read_supervision },
    { 0x0c37, 4, false, write_supervision }, { 0x0c43, 1, false, taken },   /* inquiry scan type */
    { 0x0c45, 1, false, write_inquiry_mode }, { 0x0c47, 1, false, taken },  /* page scan type */
    { 0x0c52, 1 + EIR_BYTES, false, write_eir }, { 0x0c56, 1, false, write_pairing_mode },
    { 0x1001, 0, false, read_version }, { 0x1003, 0, false, read_features },
    { 0x1005, 0, false, read_buffers }, { 0x1009, 0, false, read_address },
    { 0x1405, 2, false, read_rssi },
};

static void command(struct btc *c, const uint8_t *p, unsigned n)
{
    const struct command *k = commands, *end = commands + sizeof commands / sizeof *commands;
    uint16_t op = get16(p);
    while (k < end && k->op != op)
        k++;
    bool by_status = k < end && k->status;
    /* the answer first, filled in once it is known */
    struct item *i = to_host(c, COMMAND_NS, EVENT_MAX, 0);
    uint8_t *e = i->data, status = UNKNOWN_COMMAND;
    unsigned more = 0;
    if (k < end)
        status = p[2] > n - 3 || p[2] < k->bytes ? INVALID_PARAMETERS : k->run(c, p + 3, e + 7, &more);
    e[0] = H4_EVENT;
    e[1] = by_status ? EV_COMMAND_STATUS : EV_COMMAND_COMPLETE;
    e[2] = 4 + more;
    if (by_status) {
        e[3] = status;
        e[4] = 1;               /* one more may come */
        put16(e + 5, op);
    } else {
        e[3] = 1;
        put16(e + 4, op);
        e[6] = status;
    }
    i->n = 7 + more;
}

static void data(struct btc *c, const uint8_t *p, unsigned n)
{
    struct link *l = link_of_handle(c, get16(p));
    unsigned bytes = get16(p + 2), held = 0;
    if (!l || l->ending || bytes > n - 4 || !bytes || bytes > ACL_BYTES)
        return;                 /* the link has just gone, for example */
    for (struct link *k = c->link; k < c->link + LINKS; k++)
        for (struct item *i = k->state ? k->data.first : NULL; i; i = i->next)
            held++;
    if (held >= ACL_PACKETS && c->host.log)
        c->host.log(c->host.ctx, "bluetooth: the host sends more than the buffers hold");
    uint8_t m[1 + ACL_BYTES];
    m[0] = p[1] >> 4 & 3;
    memcpy(m + 1, p + 4, bytes);
    say(c, l, M_ACL, m, 1 + bytes);
}

/* ---- its owner's side ---- */
struct btc *btc_new(const struct btc_host *host, const uint8_t address[6])
{
    struct btc *c = calloc(1, sizeof *c);
    c->host = *host;
    c->tx_at = NEVER;
    btc_set_address(c, address);
    return c;
}

void btc_set_air(struct btc *c, struct air *a) { c->air = a; }
const uint8_t *btc_address(const struct btc *c) { return c->address; }

void btc_set_address(struct btc *c, const uint8_t address[6])
{
    memcpy(c->address, address, 6);
    c->random = 2463534242u;
    for (unsigned i = 0; i < 6; i++)
        c->random = (c->random ^ address[i]) * 16777619u;
    c->random |= 1;
}

void btc_power(struct btc *c, bool on, uint64_t now)
{
    c->now = now;
    c->on = on;
    defaults(c);
    clear(&c->out);
    c->out_waiting = 0;
    c->out_last = now;
}

void btc_free(struct btc *c)
{
    if (!c)
        return;
    btc_power(c, false, c->now);
    if (c->air)
        air_leave(c->air, c);
    free(c);
}

void btc_send(struct btc *c, uint64_t now, const uint8_t *h4, unsigned n)
{
    if (!c->on || n < 4)
        return;
    c->now = now;
    if (h4[0] == H4_COMMAND)
        command(c, h4 + 1, n - 1);
    else if (h4[0] == H4_ACL && n > 5)
        data(c, h4 + 1, n - 1);
    c->host.wake(c->host.ctx);
}

void btc_hear(struct btc *c, uint64_t at, const uint8_t *m, unsigned n)
{
    if (!c->on || n < AIR_HEADER || n > AIR_MESSAGE)
        return;
    struct item *i = item_new(at, n, n);
    memcpy(i->data, m, n);
    put(&c->inbox, i);
    c->host.wake(c->host.ctx);
}

static void sooner(uint64_t *at, uint64_t t)
{
    if (t < *at)
        *at = t;
}

static uint64_t silent_until(const struct link *l)
{
    return l->timeout && l->state == L_UP ? l->heard + l->timeout * SLOT : NEVER;
}

uint64_t btc_next(const struct btc *c)
{
    uint64_t at = NEVER;
    if (!c->on)
        return NEVER;
    if (c->out.first)
        sooner(&at, c->out.first->at);
    if (c->inbox.first)
        sooner(&at, c->inbox.first->at);
    sooner(&at, c->inquiry.next);
    sooner(&at, c->inquiry.until);
    sooner(&at, c->page.next);
    sooner(&at, c->page.until);
    sooner(&at, c->name_request.next);
    sooner(&at, c->name_request.until);
    sooner(&at, c->tx_at);
    for (const struct link *l = c->link; l < c->link + LINKS; l++) {
        if (!l->state)
            continue;
        if (l->state == L_UP && !l->control.first && !l->data.first)
            sooner(&at, l->poll_at);
        sooner(&at, silent_until(l));
        sooner(&at, l->security_until);
        sooner(&at, l->confirm_at);
        sooner(&at, l->setup_until);
    }
    return at;
}

static void link_turn(struct btc *c, struct link *l)
{
    if (l->state != L_UP && l->setup_until <= c->now) {
        if (l->state == L_ASKED)
            call(c, M_REJECT, l->peer, l->number, &(uint8_t){ ACCEPT_TIMEOUT }, 1, 0);
        link_end(c, l, l->state == L_ASKED ? ACCEPT_TIMEOUT : CONNECTION_TIMEOUT);
        return;
    }
    if (silent_until(l) <= c->now) {
        link_end(c, l, CONNECTION_TIMEOUT);
        return;
    }
    if (l->confirm_at <= c->now)
        ask_to_confirm(c, l);
    if (l->security_until <= c->now) {
        l->security_until = NEVER;
        detach(c, l, RESPONSE_TIMEOUT, RESPONSE_TIMEOUT);
    }
    if (l->state == L_UP && l->poll_at <= c->now && !l->control.first && !l->data.first)
        say(c, l, M_POLL, NULL, 0);
}

void btc_turn(struct btc *c, uint64_t now)
{
    c->now = now;
    while (c->on && c->inbox.first && c->inbox.first->at <= now) {
        struct item *i = c->inbox.first;
        c->inbox.first = i->next;
        heard(c, i->data, i->n);
        free(i);
    }
    if (!c->on)
        return;
    if (c->tx_at <= now)
        transmitted(c);
    if (c->inquiry.until <= now) {
        c->inquiry.until = c->inquiry.next = NEVER;
        event(c, EV_INQUIRY_COMPLETE, "", 1);
    } else if (c->inquiry.next <= now) {
        c->inquiry.next = now + INQUIRY_NS;
        call(c, M_INQUIRY, everybody, 0, c->inquiry.lap, 3, 0);
    }
    if (c->page.until <= now) {
        c->page.until = c->page.next = NEVER;
        connection_complete(c, c->page.address, NULL, PAGE_TIMEOUT);
    } else if (c->page.next <= now) {
        uint8_t p[4] = { c->cod[0], c->cod[1], c->cod[2], c->page.may_switch };
        c->page.next = now + PAGE_NS;
        call(c, M_PAGE, c->page.address, c->page.number, p, sizeof p, 0);
    }
    if (c->name_request.until <= now) {
        uint8_t p[7 + NAME_BYTES] = { PAGE_TIMEOUT };
        memcpy(p + 1, c->name_request.address, 6);
        c->name_request.until = c->name_request.next = NEVER;
        event(c, EV_REMOTE_NAME, p, sizeof p);
    } else if (c->name_request.next <= now) {
        c->name_request.next = now + PAGE_NS;
        call(c, M_NAME_REQUEST, c->name_request.address, 0, NULL, 0, 0);
    }
    for (struct link *l = c->link; l < c->link + LINKS; l++)
        if (l->state)
            link_turn(c, l);
    while (c->on && c->out.first && c->out.first->at <= now) {
        struct item *i = c->out.first;
        if (!c->host.receive(c->host.ctx, i->data, i->n)) {
            for (struct item *k = i; k && k->at <= now; k = k->next)
                k->at = now + MS;
            if (c->out_last < now + MS)
                c->out_last = now + MS;
            break;
        }
        drop_first(&c->out);
        c->out_waiting--;
    }
}

struct btc_state btc_state(const struct btc *c)
{
    struct btc_state s = c->state;
    s.on = c->on;
    s.discoverable = c->on && c->scan & 1;
    s.connectable = c->on && c->scan & 2;
    for (const struct link *l = c->link; l < c->link + LINKS; l++) {
        s.links += l->state == L_UP;
        s.encrypted |= l->state == L_UP && l->encrypted;
    }
    return s;
}

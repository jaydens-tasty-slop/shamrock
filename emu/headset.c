/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The host side is written from the specifications: L2CAP (Core, Vol 3, Part
 * A), SDP (Part B), AVDTP 1.3, A2DP 1.3, AVCTP 1.4 and AVRCP. It only answers:
 * the player pages, pairs, configures and starts the stream, as Rockbox does
 * with a headset that was switched on and waits. */
#include <stdlib.h>
#include <string.h>
#include "air.h"
#include "btc.h"
#include "headset.h"
#include "machine.h"

#define MS 1000000ull
#define STORE_NS (150 * MS)     /* a stream plays once it has been coming for this long */
#define MTU 895u                /* L2CAP: room for a 3-DH5 packet's worth of frames */
#define PDU_MAX 1100u
#define CHANNELS 8u
#define KEYS 8u

enum { PSM_SDP = 0x01, PSM_AVCTP = 0x17, PSM_AVDTP = 0x19 };
enum { SEID = 1 };

struct channel {
    uint16_t psm, here, there;  /* here 0: free */
    bool in_done, out_done, asked;
};

struct headset {
    struct btc *c;
    struct air *air;
    uint64_t now;
    void (*frame)(void *ctx, const uint8_t *sbc, unsigned n);
    void *ctx;
    uint16_t handle, next_cid;
    uint8_t ident, label;
    struct channel channel[CHANNELS];
    struct channel *signalling, *media, *control;
    uint8_t pdu[PDU_MAX];
    unsigned pdu_n;
    struct { bool used; uint8_t address[6], key[16]; } key[KEYS];
    bool configured;
    uint8_t config[32];
    unsigned config_n;
    uint16_t sequence;
    bool sequenced;
    uint64_t store_until;       /* what came lasts until then; 0: nothing yet */
    struct headset_state state;
};

static unsigned get16(const uint8_t *p) { return p[0] | p[1] << 8; }
static void put16(uint8_t *p, unsigned v) { p[0] = v, p[1] = v >> 8; }

/* ---- HCI ---- */
static void command(struct headset *h, unsigned opcode, const void *p, unsigned n)
{
    uint8_t b[260] = { 1, opcode, opcode >> 8, n };
    memcpy(b + 4, p, n);
    btc_send(h->c, h->now, b, 4 + n);
}

static void send(struct headset *h, unsigned cid, const uint8_t *p, unsigned n)
{
    uint8_t b[9 + 256] = { 2 };
    if (n > 256)
        return;
    put16(b + 1, h->handle | 2 << 12);
    put16(b + 3, n + 4);
    put16(b + 5, n);
    put16(b + 7, cid);
    memcpy(b + 9, p, n);
    btc_send(h->c, h->now, b, 9 + n);
}

/* ---- L2CAP ---- */
enum { REJECT = 1, CONNECT, CONNECTED, CONFIGURE, CONFIGURED, DISCONNECT, DISCONNECTED,
       ECHO, ECHOED, INFORMATION, INFORMED };

static void signal_out(struct headset *h, uint8_t code, uint8_t ident, const void *p, unsigned n)
{
    uint8_t b[64] = { code, ident, n };
    memcpy(b + 4, p, n);
    send(h, 1, b, 4 + n);
}

static struct channel *channel_of(struct headset *h, unsigned cid)
{
    for (struct channel *c = h->channel; c < h->channel + CHANNELS; c++)
        if (cid && c->here == cid)
            return c;
    return NULL;
}

static void stream_stops(struct headset *h)
{
    h->state.streaming = false;
    h->store_until = 0;
    h->sequenced = false;
}

static void channel_gone(struct headset *h, struct channel *c)
{
    if (c == h->signalling)
        h->signalling = NULL;
    if (c == h->control)
        h->control = NULL;
    if (c == h->media || (!h->signalling && h->media)) {
        h->media = NULL;
        h->configured = false;
        stream_stops(h);
    }
    c->here = 0;
}

static void connect_request(struct headset *h, uint8_t ident, const uint8_t *p)
{
    unsigned psm = get16(p);
    uint8_t answer[8] = { 0, 0, p[2], p[3], 0, 0, 0, 0 };
    struct channel *c = h->channel;
    while (c < h->channel + CHANNELS && c->here)
        c++;
    if (psm != PSM_SDP && psm != PSM_AVDTP && psm != PSM_AVCTP) {
        answer[4] = 2;                      /* no such service */
    } else if (c == h->channel + CHANNELS || (psm == PSM_AVCTP && h->control) ||
               (psm == PSM_AVDTP && h->signalling && (h->media || !h->configured))) {
        answer[4] = 4;                      /* no resources */
    } else {
        if (h->next_cid < 0x40)
            h->next_cid = 0x40;
        *c = (struct channel){ .psm = psm, .here = h->next_cid++, .there = get16(p + 2) };
        put16(answer, c->here);
        if (psm == PSM_AVCTP)
            h->control = c;
        else if (psm == PSM_AVDTP && !h->signalling)
            h->signalling = c;
        else if (psm == PSM_AVDTP)
            h->media = c;
    }
    signal_out(h, CONNECTED, ident, answer, sizeof answer);
    if (answer[4])
        return;
    uint8_t ask[8] = { 0, 0, 0, 0, 1, 2 };  /* our MTU */
    put16(ask, c->there);
    put16(ask + 6, MTU);
    signal_out(h, CONFIGURE, ++h->ident ? h->ident : ++h->ident, ask, sizeof ask);
}

static void information(struct headset *h, uint8_t ident, const uint8_t *p)
{
    uint8_t answer[12] = { p[0], p[1] };
    unsigned type = get16(p), n = 4;
    if (type == 2)
        n = 8;                              /* no extended features */
    else if (type == 3)
        answer[4] = 2, n = 12;              /* signalling is the only fixed channel */
    else
        answer[2] = 1;                      /* not supported */
    signal_out(h, INFORMED, ident, answer, n);
}

static void signal_in(struct headset *h, uint8_t code, uint8_t ident, const uint8_t *p, unsigned n)
{
    struct channel *c;
    if (code == CONNECT && n >= 4) {
        connect_request(h, ident, p);
    } else if (code == CONFIGURE && n >= 4 && (c = channel_of(h, get16(p)))) {
        uint8_t answer[6] = { c->there, c->there >> 8, p[2] & 1 };
        signal_out(h, CONFIGURED, ident, answer, sizeof answer);
        c->in_done = !(p[2] & 1);
    } else if (code == CONFIGURED && n >= 6 && (c = channel_of(h, get16(p)))) {
        c->out_done = !get16(p + 4);
    } else if (code == DISCONNECT && n >= 4) {
        signal_out(h, DISCONNECTED, ident, p, 4);
        if ((c = channel_of(h, get16(p))))
            channel_gone(h, c);
    } else if (code == ECHO) {
        signal_out(h, ECHOED, ident, p, n < 32 ? n : 32);
    } else if (code == INFORMATION && n >= 2) {
        information(h, ident, p);
    } else if (code == CONNECT || code == CONFIGURE || code == DISCONNECT ||
               code == INFORMATION || code > INFORMED) {
        signal_out(h, REJECT, ident, "\0", 2);
    }
}

/* ---- SDP: every search finds nothing ---- */
static void sdp(struct headset *h, const struct channel *c, const uint8_t *p, unsigned n)
{
    /* the answer's kind is the question's plus one */
    static const uint8_t none[8][8] = { [2] = { 5, 0, 0, 0, 0, 0 }, [4] = { 5, 0, 2, 0x35, 0, 0 },
                                        [6] = { 5, 0, 2, 0x35, 0, 0 } };
    if (n < 5)
        return;
    uint8_t kind = p[0], b[10] = { kind + 1, p[1], p[2], 0, 5 };
    if (kind != 2 && kind != 4 && kind != 6) {
        b[0] = 1, b[4] = 2, b[6] = 3;       /* an error: the syntax */
        send(h, c->there, b, 7);
        return;
    }
    memcpy(b + 5, none[kind] + 1, 5);
    send(h, c->there, b, sizeof b);
}

/* ---- AVDTP ---- */
enum { DISCOVER = 1, GET_CAPABILITIES, SET_CONFIGURATION, GET_CONFIGURATION, RECONFIGURE, OPEN,
       START, CLOSE, SUSPEND, ABORT, SECURITY, GET_ALL_CAPABILITIES };

static void avdtp(struct headset *h, const uint8_t *p, unsigned n)
{
    /* media transport; SBC of every kind, bitpool 2 to 53 */
    static const uint8_t able[] = { 1, 0, 7, 6, 0, 0, 0xff, 0xff, 2, 53 };
    if (n < 2 || p[0] & 0x0f)               /* only whole commands: we ask nothing */
        return;
    uint8_t what = p[1] & 0x3f, b[2 + sizeof h->config] = { (p[0] & 0xf0) | 2, what };
    uint8_t *out = b + 2, wrong = 0;
    unsigned more = 0;
    bool ours = n >= 3 && p[2] >> 2 == SEID;

    switch (what) {
    case DISCOVER:
        out[0] = SEID << 2 | (h->configured ? 2 : 0);
        out[1] = 8;                         /* audio, a sink */
        more = 2;
        break;
    case GET_CAPABILITIES:
    case GET_ALL_CAPABILITIES:
        if (!ours) {
            wrong = 0x12;
            break;
        }
        memcpy(out, able, more = sizeof able);
        break;
    case SET_CONFIGURATION:
        if (!ours || h->configured || n < 4 || n - 4 > sizeof h->config) {
            wrong = !ours ? 0x12 : h->configured ? 0x13 : 0x29;
            break;
        }
        h->configured = true;
        memcpy(h->config, p + 4, h->config_n = n - 4);
        break;
    case GET_CONFIGURATION:
        if (!ours || !h->configured)
            wrong = ours ? 0x31 : 0x12;
        else
            memcpy(out, h->config, more = h->config_n);
        break;
    case OPEN:
    case START:
    case CLOSE:
    case SUSPEND:
        if (!ours)
            wrong = 0x12;
        else if (what == OPEN ? !h->configured || h->media : !h->media ||
                 (what == START && h->state.streaming) || (what == SUSPEND && !h->state.streaming))
            wrong = 0x31;                   /* not in this state */
        break;
    case ABORT:
        break;
    case RECONFIGURE:
    case SECURITY:
        wrong = 0x19;                       /* not supported */
        break;
    default:
        b[0] = (p[0] & 0xf0) | 1;           /* unknown */
        send(h, h->signalling->there, b, 2);
        return;
    }
    if (wrong) {
        b[0] = (p[0] & 0xf0) | 3;
        if (what == SET_CONFIGURATION || what == RECONFIGURE)
            out[more++] = 0;                /* no category in particular */
        else if (what == START || what == SUSPEND)
            out[more++] = n >= 3 ? p[2] : 0;
        out[more++] = wrong;
    } else if (what == START) {
        double seconds = h->state.seconds;
        stream_stops(h);
        h->state.streaming = true;
        h->state.seconds = seconds;
        h->state.least_ms = STORE_NS / 1e6;
    } else if (what == SUSPEND) {
        stream_stops(h);
    } else if (what == CLOSE || what == ABORT) {
        stream_stops(h);
        h->configured = false;
    }
    send(h, h->signalling->there, b, 2 + more);
}

/* The bytes of the SBC frame whose header is at p, and its music in ns; 0: it is none */
static unsigned sbc_frame(struct headset *h, const uint8_t *p, unsigned n, uint64_t *ns)
{
    static const unsigned rates[] = { 16000, 32000, 44100, 48000 };
    if (n < 4 || p[0] != 0x9c)
        return 0;
    unsigned blocks = (p[1] >> 4 & 3) * 4 + 4, mode = p[1] >> 2 & 3, bands = p[1] & 1 ? 8 : 4;
    unsigned channels = mode ? 2 : 1, pool = p[2], bits;
    bits = mode < 2 ? blocks * channels * pool : (mode == 3 ? bands : 0) + blocks * pool;
    unsigned bytes = 4 + bands * channels / 2 + (bits + 7) / 8;
    if (bytes > n)
        return 0;
    h->state.rate = rates[p[1] >> 6];
    h->state.bitpool = pool;
    *ns = blocks * bands * 1000000000ull / h->state.rate;
    return bytes;
}

static void media(struct headset *h, const uint8_t *p, unsigned n)
{
    struct headset_state *s = &h->state;
    if (!s->streaming || n < 13 || p[0] >> 6 != 2)
        return;
    uint16_t sequence = p[2] << 8 | p[3];
    if (h->sequenced)
        s->missing += (uint16_t)(sequence - h->sequence - 1);
    h->sequence = sequence;
    h->sequenced = true;
    s->packets++;

    unsigned frames = p[12] & 15;
    uint64_t music = 0, one;
    for (unsigned at = 13; frames; frames--) {
        unsigned bytes = sbc_frame(h, p + at, n - at, &one);
        if (!bytes) {
            s->bad += frames;
            break;
        }
        if (h->frame)
            h->frame(h->ctx, p + at, bytes);
        at += bytes;
        music += one;
        s->frames++;
    }
    s->seconds += music / 1e9;
    if (!h->store_until) {                  /* the first */
        h->store_until = h->now + STORE_NS;
    } else if (h->store_until < h->now) {
        double ms = (h->now - h->store_until) / 1e6;
        s->gaps++;
        s->gap_ms += ms;
        if (ms > s->longest_ms)
            s->longest_ms = ms;
        s->least_ms = 0;
        h->store_until = h->now;
    } else if ((h->store_until - h->now) / 1e6 < s->least_ms) {
        s->least_ms = (h->store_until - h->now) / 1e6;
    }
    h->store_until += music;
}

/* ---- AVCTP: the buttons go out, and what the player asks is not there ---- */
static const struct { const char *name; uint8_t code; } buttons[] = {
    { "volup", 0x41 }, { "voldown", 0x42 }, { "play", 0x44 }, { "stop", 0x45 },
    { "pause", 0x46 }, { "next", 0x4b }, { "previous", 0x4c },
};

static void avctp(struct headset *h, const uint8_t *p, unsigned n)
{
    if (n < 6 || p[0] & 0x0e)               /* an answer, or in parts */
        return;
    uint8_t b[256];
    if (n > sizeof b)
        return;
    memcpy(b, p, n);
    b[0] |= 2;
    b[3] = 8;                               /* not implemented */
    send(h, h->control->there, b, n);
}

bool headset_press(struct headset *h, const char *button)
{
    if (!h->control || !h->control->in_done || !h->control->out_done)
        return false;
    for (unsigned i = 0; i < sizeof buttons / sizeof *buttons; i++)
        if (!strcmp(buttons[i].name, button)) {
            for (unsigned up = 0; up < 2; up++) {
                uint8_t b[] = { h->label++ << 4, 0x11, 0x0e, 0, 0x48, 0x7c,
                                buttons[i].code | up << 7, 0 };
                send(h, h->control->there, b, sizeof b);
            }
            return true;
        }
    return false;
}

/* ---- from the controller ---- */
static void pdu(struct headset *h, const uint8_t *p, unsigned n)
{
    struct channel *c = channel_of(h, get16(p + 2));
    unsigned cid = get16(p + 2);
    p += 4;
    n -= 4;
    if (cid == 1) {
        while (n >= 4 && 4 + get16(p + 2) <= n) {
            unsigned more = get16(p + 2);
            signal_in(h, p[0], p[1], p + 4, more);
            p += 4 + more;
            n -= 4 + more;
        }
    } else if (c && c->psm == PSM_SDP) {
        sdp(h, c, p, n);
    } else if (c && c == h->signalling) {
        avdtp(h, p, n);
    } else if (c && c == h->media) {
        media(h, p, n);
    } else if (c && c == h->control) {
        avctp(h, p, n);
    }
}

static void acl(struct headset *h, const uint8_t *p, unsigned n)
{
    if (n < 4 || (p[1] >> 4 & 3) == 2 || (p[1] >> 4 & 3) == 0)
        h->pdu_n = 0;                       /* a new one begins */
    if (n < 4 || h->pdu_n + n - 4 > sizeof h->pdu)
        return;
    memcpy(h->pdu + h->pdu_n, p + 4, n - 4);
    h->pdu_n += n - 4;
    if (h->pdu_n >= 4 && h->pdu_n >= 4 + get16(h->pdu)) {
        pdu(h, h->pdu, 4 + get16(h->pdu));
        h->pdu_n = 0;
    }
}

static void event(struct headset *h, uint8_t code, const uint8_t *p)
{
    uint8_t b[22];
    unsigned i;
    switch (code) {
    case 0x03:                              /* connected */
        if (!p[0]) {
            h->handle = get16(p + 1);
            h->state.linked = true;
        }
        break;
    case 0x04:                              /* somebody calls: as its peripheral, one at a time */
        memcpy(b, p, 6);
        b[6] = h->state.linked ? 0x0d : 1;
        command(h, h->state.linked ? 0x040a : 0x0409, b, 7);
        break;
    case 0x05:                              /* gone */
        for (i = 0; i < CHANNELS; i++)
            if (h->channel[i].here)
                channel_gone(h, &h->channel[i]);
        h->state.linked = h->configured = false;
        h->pdu_n = 0;
        stream_stops(h);
        break;
    case 0x17:                              /* the key for them? */
        memcpy(b, p, 6);
        for (i = 0; i < KEYS; i++)
            if (h->key[i].used && !memcmp(h->key[i].address, p, 6)) {
                memcpy(b + 6, h->key[i].key, 16);
                command(h, 0x040b, b, 22);
                return;
            }
        command(h, 0x040c, b, 6);
        break;
    case 0x18:                              /* a new key */
        for (i = 0; i < KEYS - 1 && h->key[i].used && memcmp(h->key[i].address, p, 6); i++)
            ;
        h->key[i].used = true;
        memcpy(h->key[i].address, p, 6);
        memcpy(h->key[i].key, p + 6, 16);
        break;
    case 0x31:                              /* no display, no keys; bonding */
        memcpy(b, p, 6);
        b[6] = 3, b[7] = 0, b[8] = 4;
        command(h, 0x042b, b, 9);
        break;
    case 0x33:
        command(h, 0x042c, p, 6);
        break;
    }
}

static bool receive(void *ctx, const uint8_t *h4, unsigned n)
{
    struct headset *h = ctx;
    if (h4[0] == 4)
        event(h, h4[1], h4 + 3);
    else if (h4[0] == 2)
        acl(h, h4 + 1, n - 1);
    return true;
}

static void wake(void *ctx) { (void)ctx; }

/* ---- */
struct headset *headset_new(struct air *air, uint64_t now,
                            void (*frame)(void *ctx, const uint8_t *sbc, unsigned n), void *ctx)
{
    static const uint8_t address[6] = { 0x01, 0x00, 0x45, 0x48, 0x53, 0x02 };
    static const uint8_t every[8] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f };
    static const uint8_t headphones[3] = { 0x18, 0x04, 0x24 };
    struct headset *h = calloc(1, sizeof *h);
    uint8_t name[248] = HEADSET_NAME, eir[241] = { 0, sizeof HEADSET_NAME, 9 };
    h->air = air;
    h->now = now;
    h->frame = frame;
    h->ctx = ctx;
    h->c = btc_new(&(struct btc_host){ .ctx = h, .receive = receive, .wake = wake }, address);
    if (!air_join(air, h->c)) {
        btc_free(h->c);
        free(h);
        return NULL;
    }
    memcpy(eir + 3, HEADSET_NAME, sizeof HEADSET_NAME - 1);
    btc_power(h->c, true, now);
    command(h, 0x0c03, "", 0);
    command(h, 0x0c01, every, 8);
    command(h, 0x0c13, name, sizeof name);
    command(h, 0x0c24, headphones, 3);
    command(h, 0x0c56, "\1", 1);            /* simple pairing */
    command(h, 0x0c52, eir, sizeof eir);
    command(h, 0x080f, "\5\0", 2);          /* role switches and sniffing are fine */
    command(h, 0x0c1a, "\3", 1);            /* found by all, and callable */
    return h;
}

void headset_free(struct headset *h)
{
    if (!h)
        return;
    air_leave(h->air, h->c);
    btc_free(h->c);
    free(h);
}

void headset_run(struct headset *h, uint64_t until)
{
    uint64_t at;
    while ((at = btc_next(h->c)) <= until) {
        h->now = at > h->now ? at : h->now;
        btc_turn(h->c, h->now);
    }
    h->now = until;
}

struct headset_state headset_state(const struct headset *h)
{
    struct headset_state s = h->state;
    s.open = h->media;
    s.remote = h->control && h->control->in_done && h->control->out_done;
    return s;
}

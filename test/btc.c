/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Bluetooth controllers and the headset without a player: what a host sees
 * where Rockbox doesn't go by itself, then nonsense from the host and from the air.
 *
 *     make build/test-btc && build/test-btc */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../emu/air.h"
#include "../emu/btc.h"
#include "../emu/headset.h"
#include "../emu/sbc.h"

#define MS 1000000ull
static struct air *air;
static struct btc *side[2];
static uint64_t now;
static int failed;
static struct { uint8_t p[300]; unsigned n; } got[2][256], data[2][8];
static unsigned count[2], datas[2];

static void check(const char *what, bool good)
{
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    failed += !good;
}

static bool receive(void *ctx, const uint8_t *h4, unsigned n)
{
    int i = ctx == &side[1];
    if (h4[0] == 4 && count[i] < 256 && n <= 300) {
        memcpy(got[i][count[i]].p, h4, n);
        got[i][count[i]++].n = n;
    } else if (h4[0] == 2 && datas[i] < 8 && n <= 300) {
        memcpy(data[i][datas[i]].p, h4, n);
        data[i][datas[i]++].n = n;
    }
    return true;
}
static void wake(void *ctx) { (void)ctx; }

static void pass(unsigned ms)
{
    for (uint64_t end = now + ms * MS; now < end;) {
        uint64_t to = now + AIR_SLICE;
        for (int i = 0; i < 2; i++)
            for (uint64_t at; (at = btc_next(side[i])) <= to;)
                btc_turn(side[i], at > now ? at : now);
        now = to;
    }
}

static void tell(int i, unsigned op, const void *p, unsigned n)
{
    uint8_t b[260] = { 1, op, op >> 8, n };
    memcpy(b + 4, p, n);
    btc_send(side[i], now, b, n + 4);
}
#define TELL(i, op, ...) tell(i, op, (uint8_t[]){ __VA_ARGS__ }, sizeof (uint8_t[]){ __VA_ARGS__ })

static void forget(void) { count[0] = count[1] = datas[0] = datas[1] = 0; }

/* The last event of that kind, its parameters; NULL: none since forget() */
static const uint8_t *event(int i, uint8_t code)
{
    for (unsigned k = count[i]; k--;)
        if (got[i][k].p[1] == code)
            return got[i][k].p + 3;
    return NULL;
}
static int status_of(int i, uint8_t code)
{
    const uint8_t *p = event(i, code);
    return p ? p[0] : -1;
}
/* The status in the answer to a command */
static int answer(int i, unsigned op)
{
    for (unsigned k = count[i]; k--;) {
        const uint8_t *p = got[i][k].p + 3;
        if (got[i][k].p[1] == 0x0e && (p[1] | p[2] << 8) == (int)op)
            return p[3];
        if (got[i][k].p[1] == 0x0f && (p[2] | p[3] << 8) == (int)op)
            return p[0];
    }
    return -1;
}

static void with_address(int i, unsigned op, const void *more, unsigned n)
{
    uint8_t p[32];
    memcpy(p, btc_address(side[!i]), 6);
    memcpy(p + 6, more, n);
    tell(i, op, p, 6 + n);
}

static void begin(void)
{
    forget();
    for (int i = 0; i < 2; i++) {
        tell(i, 0x0c03, "", 0);
        TELL(i, 0x0c01, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x3f);
        TELL(i, 0x0c1a, 3);
        TELL(i, 0x0c56, 1);
        TELL(i, 0x080f, 5, 0);
    }
    pass(20);
    forget();
}

static const uint8_t call[7] = { 0x18, 0xcc, 1, 0, 0, 0, 1 };
static bool connect(uint8_t role)
{
    with_address(0, 0x0405, call, 7);
    pass(1500);
    if (!event(1, 0x04))
        return false;
    with_address(1, 0x0409, &role, 1);
    pass(100);
    return status_of(0, 0x03) == 0 && status_of(1, 0x03) == 0;
}
#define HANDLE 0x0b, 0

static bool pair(uint8_t key[2][16])
{
    static const uint8_t able[3] = { 3, 0, 4 };
    TELL(0, 0x0411, HANDLE);
    pass(20);
    with_address(0, 0x040c, "", 0);
    pass(20);
    with_address(0, 0x042b, able, 3);
    pass(50);
    with_address(1, 0x042b, able, 3);
    pass(500);
    if (!event(0, 0x33) || !event(1, 0x33) || memcmp(event(0, 0x33) + 6, event(1, 0x33) + 6, 4))
        return false;
    with_address(0, 0x042c, "", 0);
    with_address(1, 0x042c, "", 0);
    pass(50);
    for (int i = 0; i < 2; i++)
        if (!event(i, 0x18))
            return false;
        else
            memcpy(key[i], event(i, 0x18) + 6, 16);
    return status_of(0, 0x06) == 0;
}

static void by_the_book(void)
{
    uint8_t key[2][16], wrong[16] = { 1 };
    begin();
    TELL(0, 0x2001, 0xff);
    pass(5);
    check("an unknown command", answer(0, 0x2001) == 0x01);
    TELL(0, 0x0406, 0x0b, 0, 0x13);
    pass(5);
    check("a link that isn't there", answer(0, 0x0406) == 0x02);

    TELL(1, 0x0c1a, 0);
    TELL(0, 0x0c18, 0x40, 0x06);            /* 1 s */
    with_address(0, 0x0405, call, 7);
    pass(1200);
    check("a page that nobody answers", status_of(0, 0x03) == 0x04);

    begin();
    with_address(0, 0x0405, call, 7);
    pass(1500);
    with_address(1, 0x040a, "\x0f", 1);
    pass(50);
    check("a call refused, with its reason", status_of(0, 0x03) == 0x0f);

    begin();
    check("a call taken", connect(1));
    check("no role change was told", !event(0, 0x12) && !event(1, 0x12));
    with_address(0, 0x0405, call, 7);
    pass(5);
    check("a second link to the same", answer(0, 0x0405) == 0x0b);
    TELL(0, 0x0413, HANDLE, 1);
    pass(20);
    check("no encryption without a key", answer(0, 0x0413) == 0x06);
    check("pairing: the same number and the same key", pair(key) && !memcmp(key[0], key[1], 16));
    TELL(0, 0x0413, HANDLE, 1);
    pass(20);
    check("encrypted on both sides", status_of(0, 0x08) == 0 && status_of(1, 0x08) == 0);

    btc_send(side[0], now, (uint8_t[]){ 2, 0x0b, 0x20, 3, 0, 'a', 'b', 'c' }, 8);
    pass(20);
    check("data arrives, and its buffer is free again", datas[1] == 1 && data[1][0].n == 8 &&
          !memcmp(data[1][0].p + 5, "abc", 3) && event(0, 0x13));

    forget();
    TELL(1, 0x0803, HANDLE, 0x20, 3, 0x20, 3, 4, 0, 1, 0);      /* 500 ms */
    pass(20);
    check("sniffing on both", event(0, 0x14) && event(0, 0x14)[3] == 2 && event(1, 0x14)[3] == 2);
    datas[1] = 0;
    pass(33);
    btc_send(side[0], now, (uint8_t[]){ 2, 0x0b, 0x20, 1, 0, 'x' }, 6);
    pass(5);
    bool early = datas[1];
    pass(500);
    check("data waits for the next meeting", !early && datas[1] == 1);
    TELL(0, 0x0804, HANDLE);
    pass(520);
    check("active again on both", event(0, 0x14)[3] == 0 && event(1, 0x14)[3] == 0);

    with_address(1, 0x080b, "\0", 1);
    pass(20);
    check("the roles change", event(0, 0x12) && event(0, 0x12)[7] == 1 && event(1, 0x12)[7] == 0);
    TELL(0, 0x080d, HANDLE, 0, 0);
    forget();
    with_address(1, 0x080b, "\1", 1);
    pass(20);
    check("or not, if the other side forbids it", status_of(1, 0x12) == 0x24 && !event(0, 0x12));

    TELL(1, 0x0406, HANDLE, 0x13);
    pass(20);
    check("hung up: each side has its reason", event(1, 0x05)[3] == 0x16 && event(0, 0x05)[3] == 0x13);

    begin();
    check("again, with a change of roles", connect(0) && event(0, 0x12)[7] == 1 && event(1, 0x12)[7] == 0);
    TELL(0, 0x0411, HANDLE);
    pass(20);
    with_address(0, 0x040b, key[0], 16);
    pass(20);
    with_address(1, 0x040b, key[1], 16);
    pass(20);
    check("the kept key is good", status_of(0, 0x06) == 0 && !event(0, 0x31));
    TELL(0, 0x0406, HANDLE, 0x13);
    pass(20);

    begin();
    connect(1);
    TELL(0, 0x0411, HANDLE);
    pass(20);
    with_address(0, 0x040b, key[0], 16);
    pass(20);
    with_address(1, 0x040b, wrong, 16);
    pass(20);
    check("a wrong key isn't", status_of(0, 0x06) == 0x05);
    forget();
    TELL(0, 0x0411, HANDLE);
    pass(20);
    with_address(0, 0x040b, key[0], 16);
    pass(20);
    with_address(1, 0x040c, "", 0);
    pass(20);
    check("a key the other side has lost", status_of(0, 0x06) == 0x06);

    forget();
    TELL(0, 0x0411, HANDLE);
    TELL(1, 0x0411, HANDLE);
    pass(20);
    with_address(0, 0x040b, key[0], 16);
    with_address(1, 0x040b, key[1], 16);
    pass(20);
    check("both begin at once: one gives way", (status_of(0, 0x06) == 0x23) + (status_of(1, 0x06) == 0x23) == 1);

    begin();
    connect(1);
    air->distance = 100;
    pass(19000);
    bool still = !event(0, 0x05) && !event(1, 0x05);
    pass(3000);
    check("out of range: both notice after 20 s", still && event(0, 0x05) && event(0, 0x05)[3] == 0x08 &&
          event(1, 0x05) && event(1, 0x05)[3] == 0x08);
    air->distance = 1;
}

/* ---- nonsense ---- */
static uint32_t seed = 1;
static uint32_t rnd(void)
{
    seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
    return seed >> 3;
}
static struct { uint8_t p[AIR_MESSAGE]; unsigned n; } heard[64];
static unsigned heard_n;
static void listen(void *ctx, const uint8_t *m, unsigned n, unsigned us)
{
    (void)ctx, (void)us;
    memcpy(heard[heard_n % 64].p, m, n);
    heard[heard_n++ % 64].n = n;
}
static void hears(void *ctx, const uint8_t *sbc, const struct sbc_frame *f, const int16_t *stereo)
{
    int *sum = ctx;
    *sum += sbc[f->bytes - 1] + stereo[f->samples * 2 - 1];
}

static void nonsense(unsigned rounds)
{
    static const uint16_t ops[] = { 0x0401, 0x0402, 0x0405, 0x0406, 0x0408, 0x0409, 0x040a, 0x040b,
        0x040c, 0x040f, 0x0411, 0x0413, 0x0419, 0x041b, 0x041d, 0x042b, 0x042c, 0x042d, 0x0434, 0x0803,
        0x0804, 0x0809, 0x080b, 0x080c, 0x080d, 0x080f, 0x0c01, 0x0c13, 0x0c14, 0x0c1a, 0x0c24, 0x0c36,
        0x0c37, 0x0c45, 0x0c52, 0x0c56, 0x1001, 0x1405, 0x0c03 };
    int sum = 0;
    air->elsewhere = listen;
    struct headset *h = headset_new(air, 9, now, hears, &sum);
    for (unsigned k = 0; k < rounds; k++) {
        uint8_t p[1200];
        int i = rnd() % 2;
        unsigned n = rnd() % 40 ? rnd() % 64 : rnd() % 1090;
        for (unsigned j = 0; j < sizeof p; j++)
            p[j] = rnd();
        if (k % 2000 == 0)
            begin();
        switch (rnd() % 5) {
        case 0:
        case 1:                             /* commands, mostly to somebody */
            if (rnd() % 8)
                memcpy(p, rnd() % 3 ? btc_address(side[!i]) : (uint8_t[]){ 9, 0, 0x45, 0x48, 0x53, 2 }, 6);
            else
                p[0] = 0x0b + rnd() % 3, p[1] = 0;
            tell(i, ops[rnd() % (sizeof ops / 2 - (rnd() % 50 != 0))], p, rnd() % 4 ? 250 : n % 250);
            break;
        case 2:                             /* data: signalling, or anything */
            p[0] = 2, p[1] = 0x0b + rnd() % 2, p[2] = 0x20 >> rnd() % 2;
            p[3] = n, p[4] = n >> 8;
            p[5] = n - 4, p[6] = (n - 4) >> 8;
            p[7] = rnd() % 3 ? 1 : 0x40 + rnd() % 4, p[8] = 0;
            if (p[7] == 1)
                p[9] = 1 + rnd() % 11, p[11] = rnd() % 12, p[12] = 0,
                p[13] = (uint8_t[]){ 1, 0x17, 0x19, 0x40 }[rnd() % 4], p[14] = 0;
            else
                p[9] = rnd() % 3 ? 0x10 * (rnd() % 16) : 0x80, p[10] = 1 + rnd() % 13, p[11] = 4;
            btc_send(side[i], now, p, 5 + n);
            break;
        case 3:                             /* heard before, bent */
            if (!heard_n)
                break;
            unsigned w = rnd() % (heard_n < 64 ? heard_n : 64);
            n = heard[w].n;
            memcpy(p, heard[w].p, n);
            for (unsigned j = rnd() % 4; j; j--)
                p[rnd() % (rnd() % 2 ? 30 < n ? 30 : n : n)] = rnd();
            air_receive(air, now + rnd() % 10 * MS, p, rnd() % 4 ? n : rnd() % (n + 1));
            break;
        case 4:
            air->loss = rnd() % 4 ? 0 : rnd() % 100;
            break;
        }
        headset_press(h, "play");
        headset_run(h, now);
        pass(rnd() % 100 ? 2 * (rnd() % 5) : 1000);
        headset_run(h, now);
        count[0] = count[1] = datas[0] = datas[1] = 0;
        heard_n %= 1u << 30;
    }
    struct headset_state s = headset_state(h);
    for (unsigned k = 0; k < 200000; k++) { /* the decoder alone */
        static struct sbc d;
        uint8_t p[600];
        int16_t out[SBC_SAMPLES * 2];
        struct sbc_frame f;
        for (unsigned j = 0; j < sizeof p; j++)
            p[j] = rnd();
        p[0] = 0x9c;
        if (sbc_header(p, sizeof p, &f))
            sbc_decode(&d, p, &f, out);
    }
    headset_free(h);
    printf("ok   %u rounds of nonsense; the headset: %u packets, linked %d\n", rounds, s.packets, s.linked);
}

/* The headset on a link that stays: channels opened, then anything on them */
static void to_headset(unsigned cid, const uint8_t *p, unsigned n)
{
    uint8_t b[1100] = { 2, 0x0b, 0x20, n + 4, (n + 4) >> 8, n, n >> 8, cid, cid >> 8 };
    memcpy(b + 9, p, n);
    btc_send(side[0], now, b, 9 + n);
}
#define SAY(cid, ...) to_headset(cid, (uint8_t[]){ __VA_ARGS__ }, sizeof (uint8_t[]){ __VA_ARGS__ })

static void headset_nonsense(unsigned rounds)
{
    int sum = 0;
    unsigned packets = 0, links = 0;
    air->elsewhere = NULL;
    air->loss = 0;
    for (unsigned k = 0; k < rounds; k++) {
        begin();
        struct headset *h = headset_new(air, 9, now, hears, &sum);
        uint8_t who[13] = { 9, 0, 0x45, 0x48, 0x53, 2, 0x18, 0xcc, 1, 0, 0, 0, 1 };
        tell(0, 0x0405, who, 13);
        for (unsigned t = 0; t < 800; t++)
            pass(2), headset_run(h, now);
        for (unsigned step = 0; step < 300; step++) {
            uint8_t p[1000], n = rnd() % 60;
            unsigned cid = 0x40 + (rnd() % 3 ? 0 : rnd() % 3), what = step < 8 ? step : 8 + rnd() % 8;
            for (unsigned j = 0; j < sizeof p; j++)
                p[j] = rnd();
            switch (what) {
            case 0: SAY(1, 2, 1, 4, 0, 0x19, 0, 0x50, 0); break;     /* the signalling channel */
            case 1: SAY(1, 4, 2, 4, 0, 0x40, 0, 0, 0); break;
            case 2: SAY(0x40, 0x10, 3, 4, 4, 1, 0, 7, 6, 0, 0, 0x21, 0x15, 2, 53); break;
            case 3: SAY(0x40, 0x20, 6, 4); break;
            case 4: SAY(1, 2, 3, 4, 0, 0x19, 0, 0x51, 0); break;     /* the media channel */
            case 5: SAY(0x40, 0x30, 7, 4); break;
            case 6: SAY(1, 2, 4, 4, 0, 0x17, 0, 0x52, 0); break;     /* the buttons' */
            case 7: SAY(1, 2, 5, 4, 0, 1, 0, 0x53, 0); break;
            case 8: case 9: case 10:        /* music, whole or not */
                p[0] = 0x80, p[12] = rnd() % 16;
                for (unsigned j = 13; j < 900; j += 119)
                    p[j] = 0x9c, p[j + 1] = rnd() % 4 ? 0xbd : rnd(), p[j + 2] = rnd() % 4 ? 53 : rnd();
                to_headset(0x41, p, rnd() % 900);
                break;
            case 11: case 12:               /* a signal */
                p[0] = rnd() % 8 ? rnd() % 16 << 4 : rnd(), p[1] = rnd() % 14, p[2] = rnd() % 8 ? 4 : rnd();
                to_headset(cid, p, n);
                break;
            case 13: to_headset(cid, p, n); break;
            case 14:                        /* the link's own */
                p[0] = 1 + rnd() % 11, p[2] = rnd() % 16, p[3] = 0;
                p[4] = 0x40 + rnd() % 5, p[5] = 0;
                if (rnd() % 8)
                    to_headset(1, p, n);
                break;
            case 15: headset_press(h, "next"); break;
            }
            pass(2 * (rnd() % 8)), headset_run(h, now);
            count[0] = datas[0] = 0;
        }
        packets += headset_state(h).packets;
        links += headset_state(h).linked;
        headset_free(h);
    }
    check("the headset takes nonsense on open channels", links && packets);
    printf("     %u packets of music, %u of %u links up at the end\n", packets, links, rounds);
}

int main(int argc, char **argv)
{
    air = air_new();
    for (int i = 0; i < 2; i++) {
        side[i] = btc_new(&(struct btc_host){ .ctx = &side[i], .receive = receive, .wake = wake },
                          (uint8_t[]){ i + 1, 0, 0, 0x48, 0x53, 2 });
        btc_power(side[i], true, 0);
        air_join(air, side[i]);
    }
    by_the_book();
    nonsense(argc > 1 ? atoi(argv[1]) : 200000);
    headset_nonsense(300);
    for (int i = 0; i < 2; i++) {
        air_leave(air, side[i]);
        btc_free(side[i]);
    }
    air_free(air);
    return failed != 0;
}

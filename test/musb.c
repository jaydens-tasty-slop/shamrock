/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The USB controller and the PC beyond it, with a driver of a few lines and no
 * player: the speed they settle on, and what goes through endpoint 1.
 *     make build/test-musb && build/test-musb */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "musb.h"
#include "usbhost.h"

enum { POWER = 0x01, INTRTX = 0x02, INTRRX = 0x04, INTRUSB = 0x0a, INDEX = 0x0e, TXMAXP = 0x10,
       CSR0 = 0x12, TXCSR = 0x12, RXMAXP = 0x14, RXCSR = 0x16, RXCOUNT = 0x18, FIFO = 0x20 };
enum { READY = 1, FULL = 2, AUTO_CLEAR = 0x8000, HSMODE = 0x10, HSENAB = 0x20, SOFTCONN = 0x40 };
enum { BYTES = 5000 };

static struct machine machine;
static struct musb *u;
static unsigned in_reset, bulk;         /* packet size it settled on */
static bool one;                        /* RXMAXP set for one packet at a time, as the SL6806's stock does */
static uint8_t address;
static bool came, done, ending;

void machine_log(struct machine *m, const char *format, ...) { (void)m, (void)format; }

static uint32_t rd(unsigned reg, unsigned size) { return musb_read(u, reg, size); }
static void wr(unsigned reg, uint32_t v, unsigned size) { musb_write(u, reg, v, size); }
static void wake(struct usb_port *p) { (void)p; }
static void on_came(void *ctx) { (void)ctx; came = true; }
static void on_gone(void *ctx) { (void)ctx; came = false; }
static void on_done(void *ctx, struct urb *urb) { (void)ctx; assert(!urb->status || ending); done = true; }

/* ---- the driver ---- */
static void answer(const uint8_t *d, unsigned n)
{
    for (unsigned i = 0; i < n; i++)
        wr(FIFO, d[i], 1);
    wr(CSR0, 0x02 | 0x08, 1);
}

static void control(void)
{
    uint8_t s[8], device[18] = { 18, 1, 0, 2, 0, 0, 0, 64 };
    uint8_t config[32] = { 9, 2, 32, 0, 1, 1, 0, 0x80, 50, 9, 4, 0, 0, 2, 8, 6, 80, 0,
                           7, 5, 0x01, 2, bulk, bulk >> 8, 0, 7, 5, 0x81, 2, bulk, bulk >> 8, 0 };
    wr(INDEX, 0, 1);
    if (!(rd(CSR0, 1) & READY)) {
        if (address)
            wr(0, address, 1);          /* after the status */
        return;
    }
    for (unsigned i = 0; i < 8; i++)
        s[i] = rd(FIFO, 1);
    unsigned n = s[6] | s[7] << 8;
    if (s[1] == 5) {
        address = s[2];
        wr(CSR0, 0x40 | 0x08, 1);
        return;
    }
    assert(s[1] == 6);
    wr(CSR0, 0x40, 1);
    if (s[3] == 1)
        answer(device, n < sizeof device ? n : sizeof device);
    else
        answer(config, n < sizeof config ? n : sizeof config);
}

static void driver(void)
{
    if (rd(INTRUSB, 1) & 4) {
        in_reset++;
        address = 0;
        bulk = rd(POWER, 1) & HSMODE ? 512 : 64;
        wr(INDEX, 1, 1);
        wr(TXMAXP, bulk, 2);
        wr(RXMAXP, one && bulk == 512 ? 0x401 : bulk, 2);
        wr(RXCSR + 1, AUTO_CLEAR >> 8, 1);
    }
    if (rd(INTRTX, 2) & 1)
        control();
}

static void run(uint64_t ms, bool with_driver)
{
    struct usb_port *p = musb_port(u);
    for (uint64_t end = machine.now + ms * 1000000; machine.now < end; machine.now += 1000) {
        if (with_driver)
            driver();
        if (machine.now >= p->busy)
            p->turn(p->host, machine.now);
    }
}

static void plug_in(bool sl6806, uint8_t power, bool full_port, bool high)
{
    machine.now = 0;
    came = false;
    u = musb_new(&machine, 41, 42, sl6806, wake);
    struct usbhost *h = usbhost_new(musb_port(u), full_port, on_came, on_gone, NULL);
    musb_clock(u, true);
    musb_reset(u);
    musb_cable(u, true);
    wr(POWER, power | HSMODE, 1);       /* which isn't the driver's to set */
    assert(!(rd(POWER, 1) & HSMODE));
    wr(POWER, power | SOFTCONN, 1);
    run(300, true);
    assert(came && musb_port(u)->high == high && bulk == (high ? 512 : 64));
    assert(!!(rd(POWER, 1) & HSMODE) == high);

    /* a transfer to the player: the FIFO fills up, and gives it back in order */
    static uint8_t sent[BYTES], got[BYTES];
    unsigned at = 0, room = sl6806 ? 2 : 1;
    for (unsigned i = 0; i < BYTES; i++)
        sent[i] = rand();
    struct urb out = { .ep = 1, .data = sent, .length = BYTES, .complete = on_done };
    done = false;
    usbhost_submit(h, &out);
    run(5, false);
    wr(INDEX, 1, 1);
    assert(rd(RXCOUNT, 2) == bulk && rd(RXCSR, 2) & READY);
    assert(!!(rd(RXCSR, 2) & FULL) == (room == 2));
    assert(rd(INTRRX, 2) == 2 && !rd(INTRRX, 2));
    while (at < BYTES) {
        unsigned n = BYTES - at < bulk ? BYTES - at : bulk;
        assert(rd(RXCSR, 2) & READY && rd(RXCOUNT, 2) >= n);
        for (unsigned i = 0; i < n; i += 4) {
            uint32_t v = rd(FIFO + 4, n - i < 4 ? 1 : 4);
            memcpy(got + at + i, &v, n - i < 4 ? 1 : 4);
            if (n - i < 4)
                i -= 3;                 /* the last bytes one by one */
        }
        at += n;
        if (n < bulk)
            wr(RXCSR, AUTO_CLEAR, 2);   /* a short one isn't handed back by itself */
        else if (room == 2 && at < BYTES)
            assert(rd(RXCSR, 2) & READY && rd(INTRRX, 2) == 2);     /* the second one */
        run(1, false);
    }
    assert(done && !memcmp(sent, got, BYTES));
    assert(!(rd(RXCSR, 2) & (READY | FULL)) && !rd(RXCOUNT, 2));

    /* flushed: one packet a time */
    done = false;
    out.length = 2 * bulk;
    usbhost_submit(h, &out);
    run(5, false);
    for (unsigned i = 0; i < 2; i++) {
        assert(rd(RXCSR, 2) & READY);
        wr(RXCSR, AUTO_CLEAR | 0x10, 2);
        run(1, false);
    }
    assert(done && !(rd(RXCSR, 2) & READY));

    /* a disk's command and its data at once: the count is the command's alone */
    struct urb command = { .ep = 1, .data = sent, .length = 31, .complete = on_done };
    out.length = bulk;
    usbhost_submit(h, &command);
    usbhost_submit(h, &out);
    run(5, false);
    assert(rd(RXCSR, 2) & READY && rd(RXCOUNT, 2) == 31);
    assert(!!(rd(RXCSR, 2) & FULL) == (room == 2));
    rd(FIFO + 4, 4);
    assert(rd(RXCOUNT, 2) == 27 || !sl6806);
    wr(RXCSR, AUTO_CLEAR, 2);
    run(1, false);
    assert(rd(RXCSR, 2) & READY && rd(RXCOUNT, 2) == bulk);
    for (unsigned i = 0; i < bulk; i += 4) {
        uint32_t v = rd(FIFO + 4, 4);
        assert(!memcmp(&v, sent + i, 4));
    }
    run(1, false);
    assert(!(rd(RXCSR, 2) & READY));

    /* how long 64 KB are on the bus, with a driver that takes no time */
    uint8_t *much = calloc(1, 65536);
    struct urb big = { .ep = 1, .data = much, .length = 65536, .complete = on_done };
    done = false;
    usbhost_submit(h, &big);
    uint64_t start = machine.now;
    struct usb_port *p = musb_port(u);
    for (; !done; machine.now += 100) {
        wr(INDEX, 1, 1);
        while (rd(RXCSR, 2) & READY)
            rd(FIFO + 4, 4);
        if (machine.now >= p->busy)
            p->turn(p->host, machine.now);
    }
    printf("%s, %s port, HSENAB %d: %s speed, %.1f MB/s\n", sl6806 ? "SL6806" : "SL6801",
           full_port ? "full-speed" : "high-speed", !!(power & HSENAB), high ? "high" : "full",
           65536e3 / (machine.now - start));

    musb_cable(u, false);
    run(1, false);
    assert(!came && !musb_port(u)->high && !(rd(POWER, 1) & HSMODE));
    free(much);
    usbhost_free(h);
}

/* 16 MB at high speed, every packet by its count: how many until the count is
 * wrong with the packet there, 0 for never */
static unsigned until_lost(bool one_packet)
{
    enum { MUCH = 16 << 20 };
    one = one_packet;
    machine.now = 0;
    came = false;
    u = musb_new(&machine, 41, 42, true, wake);
    struct usbhost *h = usbhost_new(musb_port(u), false, on_came, on_gone, NULL);
    musb_clock(u, true);
    musb_reset(u);
    musb_cable(u, true);
    wr(POWER, HSENAB | SOFTCONN, 1);
    run(300, true);
    assert(came && bulk == 512);
    uint8_t *sent = malloc(MUCH);
    for (unsigned i = 0; i < MUCH; i++)
        sent[i] = rand();
    struct urb out = { .ep = 1, .data = sent, .length = MUCH, .complete = on_done };
    done = false;
    usbhost_submit(h, &out);
    unsigned packets = 0, lost = 0;
    wr(INDEX, 1, 1);
    wr(RXCSR + 1, one ? 0 : AUTO_CLEAR >> 8, 1);
    while (!done && !lost) {
        run(1, false);
        for (; rd(RXCSR, 2) & READY; run(1, false)) {
            assert(!one || !(rd(RXCSR, 2) & FULL));
            if (rd(RXCOUNT, 2) != 512) {
                lost = packets + 1;
                assert(!rd(RXCOUNT, 2));
            }
            for (unsigned i = 0; i < 128; i++) {
                uint32_t v = rd(FIFO + 4, 4);
                assert(!memcmp(&v, sent + packets * 512 + i * 4, 4));
                if (lost && !i)
                    assert(rd(RXCOUNT, 2) == (rd(RXCSR, 2) & FULL ? 0 : 0xfffc));
            }
            if (lost)
                break;
            packets++;
            if (one) {
                wr(RXCSR, 0, 2);
                assert(!(rd(RXCSR, 2) & READY));
            }
        }
    }
    assert(lost || packets == MUCH / 512);
    one = false;
    ending = true;                      /* what was left of the transfer */
    usbhost_free(h);
    ending = false;
    free(sent);
    return lost;
}

int main(void)
{
    plug_in(true, HSENAB, false, true);
    plug_in(true, HSENAB, true, false);
    plug_in(true, 0, false, false);
    plug_in(false, HSENAB, false, false);
    unsigned lost = until_lost(false);
    printf("SL6806, two packets held: the count is wrong at packet %u\n", lost);
    assert(lost && !until_lost(true));
    puts("ok");
}

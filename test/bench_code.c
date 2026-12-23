/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The speed test's guest code: three endless loops for a Cortex-M4. `make
 * bench-code` turns it into emu/bench_code.h. */
typedef unsigned u;
static u buf[1024];

/* tight arithmetic: a CRC a bit at a time */
static void __attribute__((noreturn)) crc(void)
{
    for (u c = ~0u, i = 0;; i++) {
        c ^= ((unsigned char *)buf)[i & 4095];
        for (int k = 0; k < 8; k++)
            c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
        if (!(i & 4095))
            buf[i >> 12 & 1023] = c;
    }
}

/* loads and 64-bit multiplies: a filter, as the codecs do */
static void __attribute__((noreturn)) fir(void)
{
    int a = 0;
    for (u i = 0;; i++) {
        long long s = 0;
        for (int k = 0; k < 32; k++)
            s += (long long)(int)buf[(i + k) & 1023] * (int)buf[k];
        a ^= (int)(s >> 16);
        buf[i & 1023] = a;
    }
}

/* branches: small functions through a table, as in the menus */
#define F(n) static u __attribute__((noinline)) f##n(u x) \
    { if (x & (n + 1)) x = x * 33 + n; else x ^= x >> 3; \
      if ((x >> 5) & 1) x += buf[x & 1023]; return x; }
F(0) F(1) F(2) F(3) F(4) F(5) F(6) F(7) F(8) F(9) F(10) F(11) F(12) F(13) F(14) F(15)
static u (*const table[16])(u) = { f0, f1, f2, f3, f4, f5, f6, f7, f8, f9, f10, f11,
                                   f12, f13, f14, f15 };
static void __attribute__((noreturn)) branchy(void)
{
    for (u i = 0, x = 1;; i++)
        x = table[(x >> 7) & 15](x + i);
}

/* r0: which */
void __attribute__((noreturn, section(".text.first"))) first(u which)
{
    for (u i = 0; i < 1024; i++)
        buf[i] = i * 2654435761u;
    if (which == 0)
        crc();
    if (which == 1)
        fir();
    branchy();
}

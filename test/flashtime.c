/* SPDX-License-Identifier: GPL-2.0-or-later */
/* A Rockbox plugin that times functions of the core which run from flash, on
 * a player and in the emulator with one build: it shows whether the emulator
 * charges for flash as the SL6801 does. The log gets a line for each, the
 * shortest of 40 tries. Built inside a Rockbox tree, not part of it. */
#include "plugin.h"

#define COUNTER (*(volatile uint32_t *)0x40082104)      /* microseconds */
#define CPU_CLK (*(volatile uint32_t *)0x40080040)
#define NOR_CLK (*(volatile uint32_t *)0x400800a0)
#define FLASH   ((const volatile uint32_t *)0xc10000)

static char text[1024], other[1024], out[1024];
static uint32_t words[256];
static volatile uint32_t sink;

static int before(const void *a, const void *b)
{
    uint32_t x = *(const uint32_t *)a, y = *(const uint32_t *)b;
    return x < y ? -1 : x > y;
}

#define TIME(name, times, setup, what) do { \
        uint32_t best = ~0u; \
        for (int try = 0; try < 40; try++) { \
            setup; \
            uint32_t t = COUNTER; \
            for (int i = 0; i < (times); i++) { what; } \
            t = COUNTER - t; \
            if (t < best) best = t; \
            rb->yield(); \
        } \
        rb->splashf(0, "flashtime " name ": %lu ns", (unsigned long)(best * 1000 / (times))); \
    } while (0)

static void fill(void)
{
    uint32_t x = 1;
    for (int i = 0; i < 256; i++)
        words[i] = x = x * 1103515245 + 12345;
}

enum plugin_status plugin_start(const void *parameter)
{
    (void)parameter;
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    rb->cpu_boost(true);
#endif
    rb->memset(text, 'a', sizeof text - 1);
    rb->memset(other, 'a', sizeof other - 1);
    rb->splashf(0, "flashtime cpu %08lx nor %08lx", (unsigned long)CPU_CLK,
                (unsigned long)NOR_CLK);
    TIME("RAM loop, 1000 passes", 1, , for (int k = 0; k < 1000; k++) sink = k);
    TIME("256 words of flash data", 1, , uint32_t s = 0;
         for (int k = 0; k < 256; k++) s ^= FLASH[k]; sink = s);
    TIME("256 bytes of flash data", 1, , uint32_t s = 0;
         for (int k = 0; k < 256; k++) s ^= ((const volatile uint8_t *)FLASH)[k]; sink = s);
    TIME("crc_32 of 1 byte", 100, , sink = rb->crc_32(text, 1, -1));
    TIME("crc_32 of 65 bytes", 4, , sink = rb->crc_32(text, 65, -1));
    TIME("memchr over 256", 2, , sink = (uint32_t)rb->memchr(text, 'b', 256));
    TIME("memcmp of 256", 2, , sink = rb->memcmp(text, other, 256));
    TIME("strcmp of 1023", 1, , sink = rb->strcmp(text, other));
    TIME("strcasecmp of 1023", 1, , sink = rb->strcasecmp(text, other));
    TIME("strchr over 1023", 1, , sink = (uint32_t)rb->strchr(text, 'b'));
    TIME("strlcpy of 1023", 1, , sink = rb->strlcpy(out, text, sizeof out));
    TIME("rand", 100, , sink = rb->rand());
    TIME("atoi of 9 digits", 50, , sink = rb->atoi("123456789"));
    TIME("snprintf of 3 numbers", 5, , sink = rb->snprintf(out, 64, "%d %08x %s", i, i, "abc"));
    TIME("qsort of 256", 1, fill(), rb->qsort(words, 256, 4, before));
#ifdef HAVE_ADJUSTABLE_CPU_FREQ
    rb->cpu_boost(false);
#endif
    return PLUGIN_OK;
}

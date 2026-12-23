/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The CPU core's speed test: three loops run on a bare Cortex-M4. */
#ifndef SHAMROCK_BENCH_H
#define SHAMROCK_BENCH_H
#include <stdint.h>

enum { BENCH_ARITHMETIC, BENCH_FILTER, BENCH_BRANCHES, BENCH_LOOPS };
/* Runs a loop for about n million more instructions; returns how many it ran
 * in all since it was last chosen. */
uint64_t bench_run(unsigned which, unsigned millions);
#endif

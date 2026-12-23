/* SPDX-License-Identifier: GPL-2.0-or-later */
/* The Cortex-M4's FPU: single precision, sixteen doubles for loads and stores
 * (FPv4-SP-D16). Integer arithmetic, so that rounding, NaNs and the exception
 * flags are the ARM's on every host. */
#ifndef SHAMROCK_FPU_H
#define SHAMROCK_FPU_H
#include <stdint.h>

struct fpu {
    uint32_t s[32];
    uint32_t scr;
};
#define FPSCR_BITS 0xf7c0009fu

/* d, n, m: single registers. V_MOVI's m: the bits. The fixed-point ones work
 * on d, with m fraction bits, n: 1 unsigned, 2 32 bits. V_HALF_*'s n: the
 * half in the upper 16 bits. */
enum vfp { V_ADD, V_SUB, V_MUL, V_NMUL, V_MLA, V_MLS, V_NMLA, V_NMLS, V_FMA, V_FMS,
           V_FNMA, V_FNMS, V_DIV, V_MOV, V_MOVI, V_ABS, V_NEG, V_SQRT,
           V_CMP, V_CMPE, V_CMPZ, V_CMPEZ, V_FROM_S32, V_FROM_U32,
           V_TO_S32, V_TO_U32, V_TO_S32_Z, V_TO_U32_Z, V_FROM_FIXED, V_TO_FIXED,
           V_HALF_TO, V_TO_HALF };
void fpu_do(struct fpu *f, enum vfp what, unsigned d, unsigned n, uint32_t m);
#endif

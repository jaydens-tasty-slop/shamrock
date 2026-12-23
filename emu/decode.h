/* SPDX-License-Identifier: GPL-2.0-or-later */
/* ARMv7E-M (Thumb-2 with the DSP extension and the FPU) decoded once into ops
 * the interpreter in cpu.c switches on. */
#ifndef SHAMROCK_DECODE_H
#define SHAMROCK_DECODE_H
#include <stdbool.h>
#include <stdint.h>

/* Registers past r15 that only ops name: writes to DISCARD are dropped (TST is
 * ANDS into it), ZERO reads as 0 (MVN is ORN from it). */
enum { DISCARD = 16, ZERO = 17, REGS = 18 };

#define ALU_OPS(X) X(AND) X(BIC) X(ORR) X(ORN) X(EOR) X(ADD) X(ADC) X(SBC) X(SUB) X(RSB)
#define CONDS(X) X(EQ,0) X(NE,1) X(CS,2) X(CC,3) X(MI,4) X(PL,5) X(VS,6) X(VC,7) \
                 X(HI,8) X(LS,9) X(GE,10) X(LT,11) X(GT,12) X(LE,13)
#define MEM_OPS(X) X(L32) X(L16) X(L8) X(LS16) X(LS8) X(S32) X(S16) X(S8)

enum fn {
    OP_DECODE,                      /* not decoded yet */
    OP_COND,                        /* in an IT block: `real` if cond holds */
    /* _I n op imm; _R n op m; _T n op (m shifted: a type, imm amount).
     * With flags: name + S; _I's a: 0 leaves C, 1 clears it, 2 sets it. */
#define X(o) OP_##o##_I, OP_##o##_R, OP_##o##_T, OP_##o##S_I, OP_##o##S_R, OP_##o##S_T,
    ALU_OPS(X)
#undef X
    OP_MOV_I, OP_MOV_R, OP_MOVS_I, OP_MOVS_R,
    OP_LSLS_I, OP_LSRS_I, OP_ASRS_I,
    OP_SHIFT, OP_SHIFTS,            /* n shifted by m: a type */
    OP_MOVT, OP_ADD_PC,             /* pc = imm + m */
    /* _I at n + imm; _R at n + (m << imm); _W writes n back: a 1 before,
     * 0 after the access */
#define X(o) OP_##o##_I, OP_##o##_R, OP_##o##_W,
    MEM_OPS(X)
#undef X
    OP_L32_A,                       /* literal: at imm */
    OP_LPC_I, OP_LPC_R, OP_LPC_W,   /* LDR pc */
    OP_LDRD, OP_STRD,               /* d, m at n + imm; a: 1 index, 2 write back */
    OP_LDM, OP_STM,                 /* imm registers; a: 1 write back, 2 before */
    OP_LDREX, OP_STREX, OP_CLREX,   /* a: size */
    OP_B, OP_BL,                    /* imm: ops from here */
    OP_B_FAR, OP_BL_FAR,            /* imm: address, in other memory */
#define X(o, n) OP_B##o,
    CONDS(X)
#undef X
    OP_CBZ, OP_CBNZ, OP_BX, OP_BLX, OP_TBB, OP_TBH,
    OP_MLA, OP_MLS, OP_MULS, OP_SMULL, OP_UMULL, OP_SMLAL, OP_UMLAL, OP_UMAAL,
    OP_SDIV, OP_UDIV,
    OP_SMLAXY, OP_SMLAW, OP_SMLALXY, OP_SMLAD, OP_SMLALD, OP_SMMLA, OP_USADA8,
    OP_UBFX, OP_SBFX, OP_BFI,
    OP_SXTAB, OP_SXTAH, OP_UXTAB, OP_UXTAH, OP_SXTAB16, OP_UXTAB16,
    OP_CLZ, OP_RBIT, OP_REV, OP_REV16, OP_REVSH,
    OP_QADD, OP_QSUB, OP_QDADD, OP_QDSUB, OP_SEL, OP_PARALLEL,
    OP_SSAT, OP_USAT, OP_SSAT16, OP_USAT16, OP_PKHBT, OP_PKHTB,
    OP_V,                           /* a: an enum vfp, with d, n and imm as its m */
    OP_VLDR, OP_VSTR,               /* a singles from d on, at n + imm */
    OP_VLDM, OP_VSTM,               /* imm singles from d on; a as for LDM */
    OP_VPUT, OP_VGET,               /* single n = register d, and back */
    OP_VPUT2, OP_VGET2,             /* singles n, n + 1 and registers d, m */
    OP_VMSR, OP_VMRS,               /* d; 15: the flags */
    OP_NOCP,                        /* a coprocessor there isn't */
    OP_NOP, OP_WFI, OP_CPS, OP_MRS, OP_MSR, OP_SVC, OP_UNDEFINED,
    OP_BREAK,                       /* a debugger's; the real op is kept aside */
    OP_COUNT
};

struct op {
    uint8_t fn, real, len, cost;    /* len in halfwords, cost in cycles */
    uint8_t cond, d, n, m;
    uint8_t a, b;
    uint32_t imm;
};

/* Decodes the instruction at pc. in_it: 16-bit ones don't set flags. */
void decode_op(struct op *o, uint32_t pc, uint16_t first, uint16_t second, bool in_it);
static inline bool is_wide(uint16_t first) { return first >= 0xe800; }
#endif

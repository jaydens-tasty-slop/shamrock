/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <string.h>
#include "decode.h"
#include "fpu.h"

#define BITS(v, hi, lo) (((v) >> (lo)) & ((2u << ((hi) - (lo))) - 1))
#define FLAGS (OP_ANDS_I - OP_AND_I)        /* from an ALU op to its S form */
enum { I, R, T };

static int32_t sext(uint32_t v, unsigned bits)
{
    return (int32_t)(v << (32 - bits)) >> (32 - bits);
}

/* A branch: within `mem` ops from here, checked by the caller of decode_op. */
static void branch(struct op *o, unsigned fn, uint32_t pc, int32_t offset)
{
    o->fn = fn;
    o->imm = pc + 4 + offset;
}

/* Reading pc gives pc + 4: such operands become immediates. */
static void alu(struct op *o, unsigned base, bool flags, unsigned form)
{
    o->fn = base + form + (flags ? FLAGS : 0);
}

static void thumb16(struct op *o, uint32_t pc, uint16_t h, bool in_it)
{
    const bool s = !in_it;
    unsigned rd = h & 7, rn = h >> 3 & 7, rm = h >> 6 & 7, imm5 = h >> 6 & 31;

    o->d = rd; o->n = rn; o->m = rm;
    switch (h >> 11) {
    case 0: case 1: case 2: {               /* LSL LSR ASR #imm */
        unsigned type = h >> 11;
        if (!type && !imm5) {
            o->fn = s ? OP_MOVS_R : OP_MOV_R;
            o->m = rn;
        } else if (s) {
            o->fn = OP_LSLS_I + type;
            o->imm = imm5 ? imm5 : 32;
        } else {
            o->n = ZERO; o->m = rn;
            alu(o, OP_ORR_I, false, T);
            o->a = type;
            o->imm = imm5 ? imm5 : 32;
        }
        return;
    }
    case 3:
        alu(o, h & 0x200 ? OP_SUB_I : OP_ADD_I, s, h & 0x400 ? I : R);
        o->imm = rm;
        return;
    case 4: case 5: case 6: case 7: {
        unsigned r = h >> 8 & 7;
        o->d = o->n = r;
        o->imm = h & 255;
        switch (h >> 11 & 3) {
        case 0: o->fn = s ? OP_MOVS_I : OP_MOV_I; return;
        case 1: o->fn = OP_SUBS_I; o->d = DISCARD; return;
        case 2: alu(o, OP_ADD_I, s, I); return;
        case 3: alu(o, OP_SUB_I, s, I); return;
        }
        return;
    }
    case 8:
        if (!(h & 0x400)) {                 /* data processing, registers */
            o->n = rd;
            o->m = rn;
            switch (h >> 6 & 15) {
            case 0: alu(o, OP_AND_I, s, R); return;
            case 1: alu(o, OP_EOR_I, s, R); return;
            case 2: o->fn = s ? OP_SHIFTS : OP_SHIFT; o->a = 0; return;
            case 3: o->fn = s ? OP_SHIFTS : OP_SHIFT; o->a = 1; return;
            case 4: o->fn = s ? OP_SHIFTS : OP_SHIFT; o->a = 2; return;
            case 5: alu(o, OP_ADC_I, s, R); return;
            case 6: alu(o, OP_SBC_I, s, R); return;
            case 7: o->fn = s ? OP_SHIFTS : OP_SHIFT; o->a = 3; return;
            case 8: alu(o, OP_AND_I, true, R); o->d = DISCARD; return;
            case 9: alu(o, OP_RSB_I, s, I); o->n = rn; o->imm = 0; return;
            case 10: alu(o, OP_SUB_I, true, R); o->d = DISCARD; return;
            case 11: alu(o, OP_ADD_I, true, R); o->d = DISCARD; return;
            case 12: alu(o, OP_ORR_I, s, R); return;
            case 13: o->fn = s ? OP_MULS : OP_MLA; o->a = ZERO; return;
            case 14: alu(o, OP_BIC_I, s, R); return;
            case 15: alu(o, OP_ORN_I, s, R); o->n = ZERO; return;
            }
        }
        rd |= h >> 4 & 8;
        rm = h >> 3 & 15;
        o->d = o->n = rd;
        o->m = rm;
        switch (h >> 8 & 3) {
        case 0:
            if (rd == 15) {
                o->fn = OP_ADD_PC;
                o->imm = pc + 4;
            } else if (rm == 15) {
                alu(o, OP_ADD_I, false, I);
                o->imm = pc + 4;
            } else {
                alu(o, OP_ADD_I, false, R);
            }
            return;
        case 1: alu(o, OP_SUB_I, true, R); o->d = DISCARD; return;
        case 2:
            if (rd == 15) {
                o->fn = OP_ADD_PC;
                o->imm = 0;
            } else if (rm == 15) {
                o->fn = OP_MOV_I;
                o->imm = pc + 4;
            } else {
                o->fn = OP_MOV_R;
            }
            return;
        case 3: o->fn = h & 0x80 ? OP_BLX : OP_BX; return;
        }
        return;
    case 9:
        o->fn = OP_L32_A;
        o->d = h >> 8 & 7;
        o->imm = ((pc + 4) & ~3u) + (h & 255) * 4;
        return;
    case 10: case 11: {
        static const uint8_t fn[8] = { OP_S32_R, OP_S16_R, OP_S8_R, OP_LS8_R,
                                       OP_L32_R, OP_L16_R, OP_L8_R, OP_LS16_R };
        o->fn = fn[h >> 9 & 7];
        return;
    }
    case 12: o->fn = OP_S32_I; o->imm = imm5 * 4; return;
    case 13: o->fn = OP_L32_I; o->imm = imm5 * 4; return;
    case 14: o->fn = OP_S8_I; o->imm = imm5; return;
    case 15: o->fn = OP_L8_I; o->imm = imm5; return;
    case 16: o->fn = OP_S16_I; o->imm = imm5 * 2; return;
    case 17: o->fn = OP_L16_I; o->imm = imm5 * 2; return;
    case 18: case 19:
        o->fn = h & 0x800 ? OP_L32_I : OP_S32_I;
        o->d = h >> 8 & 7;
        o->n = 13;
        o->imm = (h & 255) * 4;
        return;
    case 20:
        o->fn = OP_MOV_I;
        o->d = h >> 8 & 7;
        o->imm = ((pc + 4) & ~3u) + (h & 255) * 4;
        return;
    case 21:
        alu(o, OP_ADD_I, false, I);
        o->d = h >> 8 & 7;
        o->n = 13;
        o->imm = (h & 255) * 4;
        return;
    case 22: case 23:
        switch (h >> 8 & 15) {
        case 0:
            alu(o, h & 0x80 ? OP_SUB_I : OP_ADD_I, false, I);
            o->d = o->n = 13;
            o->imm = (h & 127) * 4;
            return;
        case 1: case 3: case 9: case 11:
            branch(o, h & 0x800 ? OP_CBNZ : OP_CBZ, pc,
                   (h >> 3 & 31) * 2 + (h >> 9 & 1) * 64);
            o->n = rd;
            return;
        case 2: {
            static const uint8_t fn[4] = { OP_SXTAH, OP_SXTAB, OP_UXTAH, OP_UXTAB };
            o->fn = fn[h >> 6 & 3];
            o->n = ZERO;
            o->m = rn;
            return;
        }
        case 4: case 5: case 12: case 13: {
            bool pop = h & 0x800;
            o->fn = pop ? OP_LDM : OP_STM;
            o->n = 13;
            o->a = pop ? 1 : 3;
            o->imm = (h & 255) | (h & 0x100 ? pop ? 1u << 15 : 1u << 14 : 0);
            return;
        }
        case 6:
            if ((h & 0xffe8) == 0xb660) {
                o->fn = OP_CPS;
                o->imm = h & 3;             /* 1 FAULTMASK, 2 PRIMASK */
                o->a = h >> 4 & 1;          /* 1 disables */
                return;
            }
            break;
        case 10:
            o->m = rn;
            if (rm == 2)
                break;
            o->fn = rm == 0 ? OP_REV : rm == 1 ? OP_REV16 : OP_REVSH;
            return;
        case 15:                            /* hints; IT is the caller's */
            o->fn = (h & 0xff) == 0x30 || (h & 0xff) == 0x20 ? OP_WFI : OP_NOP;
            return;
        }
        o->fn = OP_UNDEFINED;
        return;
    case 24: case 25:
        o->n = h >> 8 & 7;
        o->imm = h & 255;
        o->fn = h & 0x800 ? OP_LDM : OP_STM;
        /* LDM with the base in the list doesn't write it back */
        o->a = !(h & 0x800) || !(o->imm >> o->n & 1);
        return;
    case 26: case 27: {
        unsigned cond = h >> 8 & 15;
        if (cond == 14)
            o->fn = OP_UNDEFINED;
        else if (cond == 15)
            o->fn = OP_SVC;
        else
            branch(o, OP_BEQ + cond, pc, sext(h & 255, 8) * 2);
        return;
    }
    case 28: branch(o, OP_B, pc, sext(h & 0x7ff, 11) * 2); return;
    }
    o->fn = OP_UNDEFINED;
}

static uint32_t expand_imm(uint32_t v12, uint8_t *carry)
{
    uint32_t b = v12 & 255;
    *carry = 0;
    if (!(v12 >> 10)) {
        switch (v12 >> 8 & 3) {
        case 0: return b;
        case 1: return b << 16 | b;
        case 2: return b << 24 | b << 8;
        default: return b * 0x01010101u;
        }
    }
    unsigned rot = v12 >> 7;
    b |= 0x80;
    b = b >> rot | b << (32 - rot);
    *carry = b >> 31 ? 2 : 1;
    return b;
}

/* The ALU op a 32-bit data-processing opcode names, given which operand
 * registers are 15. True if there is one. */
static bool data_op(struct op *o, unsigned opcode, bool flags, unsigned form)
{
    static const uint8_t base[16] = {
        [0] = OP_AND_I, [1] = OP_BIC_I, [2] = OP_ORR_I, [3] = OP_ORN_I, [4] = OP_EOR_I,
        [8] = OP_ADD_I, [10] = OP_ADC_I, [11] = OP_SBC_I, [13] = OP_SUB_I, [14] = OP_RSB_I };
    if (!base[opcode])
        return false;
    if (o->n == 15 && (opcode == 2 || opcode == 3))
        o->n = ZERO;
    if (o->d == 15 && flags)
        o->d = DISCARD;
    alu(o, base[opcode], flags, form);
    return true;
}

static void shifted(struct op *o, unsigned type, unsigned amount)
{
    if (type == 3 && !amount) {
        o->a = 4;                           /* RRX */
        o->imm = 1;
    } else {
        o->a = type;
        o->imm = type && !amount ? 32 : amount;
    }
}

static bool load_store(struct op *o, uint32_t pc, uint16_t h, uint16_t h2)
{
    static const uint8_t load[2][3] = { { OP_L8_I, OP_L16_I, OP_L32_I },
                                        { OP_LS8_I, OP_LS16_I, 0 } };
    static const uint8_t store[3] = { OP_S8_I, OP_S16_I, OP_S32_I };
    unsigned size = h >> 5 & 3, fn;
    bool is_load = h & 0x10, sign = h & 0x100;

    if (size == 3 || (sign && (size == 2 || !is_load)))
        return false;
    fn = is_load ? load[sign][size] : store[size];
    o->d = h2 >> 12;
    o->n = h & 15;
    o->m = h2 & 15;
    if (o->d == 15 && is_load) {
        if (size != 2) {
            o->fn = OP_NOP;                 /* PLD, PLI */
            return true;
        }
        fn = OP_LPC_I;
    }
    if (o->n == 15) {
        if (!is_load)
            return false;
        o->imm = ((pc + 4) & ~3u) + (h & 0x80 ? h2 & 0xfff : -(uint32_t)(h2 & 0xfff));
        o->fn = fn;
        o->n = ZERO;
        if (fn == OP_L32_I)
            o->fn = OP_L32_A;
    } else if (h & 0x80) {
        o->fn = fn;
        o->imm = h2 & 0xfff;
    } else if (!(h2 & 0x800)) {
        if (h2 & 0x7c0)
            return false;
        o->fn = fn + R;
        o->imm = h2 >> 4 & 3;
    } else {
        unsigned puw = h2 >> 8 & 7;
        uint32_t offset = puw & 2 ? h2 & 255 : -(uint32_t)(h2 & 255);
        if (!(puw & 5))
            return false;
        o->imm = offset;
        o->a = puw >> 2;
        o->fn = puw & 1 ? fn + 2 : fn;      /* LDRT and friends: PUW 110 */
    }
    return true;
}

static bool multiply(struct op *o, uint16_t h, uint16_t h2)
{
    unsigned op1 = h >> 4 & 15, op2 = h2 >> 4 & 15;
    o->n = h & 15;
    o->m = h2 & 15;
    if (!(h & 0x80)) {                      /* 32-bit results */
        o->d = h2 >> 8 & 15;
        o->a = h2 >> 12 == 15 ? ZERO : h2 >> 12;
        switch (op1) {
        case 0:
            if (op2 > 1)
                return false;
            o->fn = op2 ? OP_MLS : OP_MLA;
            return true;
        case 1: o->fn = OP_SMLAXY; o->b = op2; return op2 < 4;
        case 2: o->fn = OP_SMLAD; o->b = op2; return op2 < 2;
        case 3: o->fn = OP_SMLAW; o->b = op2; return op2 < 2;
        case 4: o->fn = OP_SMLAD; o->b = 2 | op2; return op2 < 2;
        case 5: o->fn = OP_SMMLA; o->b = op2; return op2 < 2;
        case 6: o->fn = OP_SMMLA; o->b = 2 | op2; return op2 < 2;
        case 7: o->fn = OP_USADA8; return !op2;
        }
        return false;
    }
    o->d = h2 >> 12;                        /* low */
    o->a = h2 >> 8 & 15;                    /* high */
    switch (op1 & 7) {
    case 0: o->fn = OP_SMULL; return !op2;
    case 1: o->fn = OP_SDIV; o->d = o->a; o->cost = 6; return op2 == 15;
    case 2: o->fn = OP_UMULL; return !op2;
    case 3: o->fn = OP_UDIV; o->d = o->a; o->cost = 6; return op2 == 15;
    case 4:
        o->fn = !op2 ? OP_SMLAL : op2 < 12 ? OP_SMLALXY : OP_SMLALD;
        o->b = op2 & 3;
        return !op2 || (op2 >= 8 && op2 < 14);
    case 5: o->fn = OP_SMLALD; o->b = 2 | (op2 & 1); return op2 == 12 || op2 == 13;
    case 6:
        o->fn = op2 ? OP_UMAAL : OP_UMLAL;
        return !op2 || op2 == 6;
    }
    return false;
}

static bool register_ops(struct op *o, uint16_t h, uint16_t h2)
{
    unsigned op1 = h >> 4 & 15, op2 = h2 >> 4 & 15;
    if (h2 >> 12 != 15)
        return false;
    o->d = h2 >> 8 & 15;
    o->n = h & 15;
    o->m = h2 & 15;
    if (!(op1 & 8) && !op2) {
        o->fn = op1 & 1 ? OP_SHIFTS : OP_SHIFT;
        o->a = op1 >> 1;
        return true;
    }
    if (!(op1 & 8) && (op2 & 8)) {
        static const uint8_t fn[6] = { OP_SXTAH, OP_UXTAH, OP_SXTAB16, OP_UXTAB16,
                                       OP_SXTAB, OP_UXTAB };
        if (op1 > 5)
            return false;
        o->fn = fn[op1];
        o->imm = (op2 & 3) * 8;
        if (o->n == 15)
            o->n = ZERO;
        return true;
    }
    if (!(op1 & 8))
        return false;
    if (!(op2 & 8)) {
        /* 1 ADD16 2 ASX 6 SAX 5 SUB16 0 ADD8 4 SUB8; S, Q, SH, -, U, UQ, UH */
        o->fn = OP_PARALLEL;
        o->a = op1 & 7;
        o->b = op2;
        return (op2 & 3) != 3 && (op1 & 7) != 3 && (op1 & 7) != 7;
    }
    if (op1 == 8) {
        static const uint8_t fn[4] = { OP_QADD, OP_QDADD, OP_QSUB, OP_QDSUB };
        o->fn = fn[op2 & 3];
        return op2 < 12;
    }
    if (op1 == 9) {
        static const uint8_t fn[4] = { OP_REV, OP_REV16, OP_RBIT, OP_REVSH };
        o->fn = fn[op2 & 3];
        return op2 < 12;
    }
    o->fn = op1 == 10 ? OP_SEL : OP_CLZ;
    return (op1 == 10 || op1 == 11) && op2 == 8;
}

static bool plain_immediate(struct op *o, uint32_t pc, uint16_t h, uint16_t h2)
{
    uint32_t imm12 = (h >> 10 & 1) << 11 | (h2 >> 12 & 7) << 8 | (h2 & 255);
    unsigned lsb = (h2 >> 12 & 7) << 2 | (h2 >> 6 & 3), low = h2 & 31;
    o->d = h2 >> 8 & 15;
    o->n = h & 15;
    switch (h >> 4 & 31) {
    case 0: case 10: {
        bool sub = h >> 4 & 8;
        if (o->n == 15) {
            o->fn = OP_MOV_I;
            o->imm = ((pc + 4) & ~3u) + (sub ? -imm12 : imm12);
        } else {
            alu(o, sub ? OP_SUB_I : OP_ADD_I, false, I);
            o->imm = imm12;
        }
        return true;
    }
    case 4: case 12:
        o->fn = h >> 4 & 8 ? OP_MOVT : OP_MOV_I;
        o->imm = (uint32_t)(h & 15) << 12 | imm12;
        return true;
    case 16: case 18: case 24: case 26: {
        bool is_unsigned = h >> 4 & 8, asr = h >> 4 & 2;
        o->m = o->n;
        o->b = low;                         /* SSAT: bits - 1; USAT: bits */
        if (asr && !lsb) {
            o->fn = is_unsigned ? OP_USAT16 : OP_SSAT16;
            return true;
        }
        o->fn = is_unsigned ? OP_USAT : OP_SSAT;
        o->a = asr ? 2 : 0;
        o->imm = lsb;
        return true;
    }
    case 20: case 28:
        o->fn = h >> 4 & 8 ? OP_UBFX : OP_SBFX;
        o->imm = lsb;
        o->b = low + 1;
        return true;
    case 22:
        if (o->n == 15)
            o->n = ZERO;                    /* BFC */
        o->fn = OP_BFI;
        o->imm = lsb;
        o->b = low - lsb + 1;
        return low >= lsb;
    }
    return false;
}

static bool branch_or_control(struct op *o, uint32_t pc, uint16_t h, uint16_t h2)
{
    uint32_t s = h >> 10 & 1, j1 = h2 >> 13 & 1, j2 = h2 >> 11 & 1;
    if ((h2 & 0x5000) == 0x5000 || (h2 & 0x5000) == 0x1000) {
        uint32_t v = s << 24 | (uint32_t)(!(j1 ^ s)) << 23 | (uint32_t)(!(j2 ^ s)) << 22 |
                     (uint32_t)(h & 0x3ff) << 12 | (uint32_t)(h2 & 0x7ff) << 1;
        branch(o, h2 & 0x4000 ? OP_BL : OP_B, pc, sext(v, 25));
        return true;
    }
    if (h2 & 0x4000)
        return false;
    if ((h >> 7 & 7) != 7) {
        uint32_t v = s << 20 | j2 << 19 | j1 << 18 | (uint32_t)(h & 63) << 12 |
                     (uint32_t)(h2 & 0x7ff) << 1;
        branch(o, OP_BEQ + (h >> 6 & 15), pc, sext(v, 21));
        return true;
    }
    switch (h >> 4 & 0x7f) {
    case 0x38: case 0x39:
        o->fn = OP_MSR;
        o->n = h & 15;
        o->imm = h2 & 255;
        o->a = h2 >> 10 & 3;
        return true;
    case 0x3a: o->fn = (h2 & 0xff) == 2 || (h2 & 0xff) == 3 ? OP_WFI : OP_NOP; return true;
    case 0x3b: o->fn = (h2 >> 4 & 15) == 2 ? OP_CLREX : OP_NOP; return true;
    case 0x3e: case 0x3f:
        o->fn = OP_MRS;
        o->d = h2 >> 8 & 15;
        o->imm = h2 & 255;
        return true;
    }
    return false;
}

/* A register number: single V:X; double as its first single */
static unsigned vreg(unsigned v, unsigned x, bool two) { return two ? x << 5 | v << 1 : v << 1 | x; }

static bool vfp_data(struct op *o, uint16_t h, uint16_t h2)
{
    static const uint8_t two[8][2] = {
        { V_MLA, V_MLS }, { V_NMLS, V_NMLA }, { V_MUL, V_NMUL }, { V_ADD, V_SUB },
        { V_DIV, V_DIV }, { V_FNMS, V_FNMA }, { V_FMA, V_FMS },
    };
    unsigned which = (h >> 5 & 4) | (h >> 4 & 3), op = h2 >> 6 & 1, top = h2 >> 7 & 1;
    o->fn = OP_V;
    o->d = vreg(h2 >> 12, h >> 6 & 1, false);
    o->n = vreg(h & 15, top, false);
    o->imm = vreg(h2 & 15, h2 >> 5 & 1, false);
    if (which != 7) {
        o->a = two[which][op];
        o->cost = o->a == V_DIV ? 14 : o->a >= V_MLA && o->a <= V_FNMS ? 3 : 1;
        return which != 4 || !op;
    }
    if (!op) {
        uint32_t v = (h & 15u) << 4 | (h2 & 15);
        o->a = V_MOVI;
        o->imm = (v & 0x80) << 24 | (v & 0x40 ? 0x3e000000 : 0x40000000) | (v & 0x3f) << 19;
        return !(h2 & 0xa0);
    }
    switch (h & 15) {
    case 0: o->a = top ? V_ABS : V_MOV; return true;
    case 1:
        o->a = top ? V_SQRT : V_NEG;
        o->cost = top ? 14 : 1;
        return true;
    case 2: o->a = V_HALF_TO; o->n = top; return true;
    case 3: o->a = V_TO_HALF; o->n = top; return true;
    case 4: o->a = top ? V_CMPE : V_CMP; return true;
    case 5: o->a = top ? V_CMPEZ : V_CMPZ; return true;
    case 8: o->a = top ? V_FROM_S32 : V_FROM_U32; return true;
    case 12: o->a = top ? V_TO_U32_Z : V_TO_U32; return true;
    case 13: o->a = top ? V_TO_S32_Z : V_TO_S32; return true;
    case 10: case 11: case 14: case 15: {
        unsigned bits = top ? 32 : 16, below = (h2 & 15) << 1 | (h2 >> 5 & 1);
        o->a = h & 4 ? V_TO_FIXED : V_FROM_FIXED;
        o->n = (h & 1) | top << 1;
        o->imm = bits - below;
        return below <= bits;
    }
    }
    return false;
}

static bool vfp(struct op *o, uint32_t pc, uint16_t h, uint16_t h2)
{
    bool two = h2 >> 8 & 1, load = h >> 4 & 1;
    unsigned rt = h2 >> 12, x = h >> 6 & 1;

    if ((h2 >> 9 & 7) != 5) {
        o->fn = OP_NOCP;
        return true;
    }
    if (h >> 12 == 15)
        return false;
    if (h & 0x200) {
        if (!(h2 & 0x10))
            return !two && vfp_data(o, h, h2);
        o->d = rt;
        if (two) {                          /* half a double */
            o->fn = load ? OP_VGET : OP_VPUT;
            o->n = vreg(h & 15, 0, true) + (h >> 5 & 1);
            return !(h & 0xc0) && !(h2 & 0xe0);
        }
        o->fn = load ? OP_VGET : OP_VPUT;
        o->n = vreg(h & 15, h2 >> 7 & 1, false);
        if (h >> 5 & 7) {
            o->fn = load ? OP_VMRS : OP_VMSR;
            return (h & 0xef) == 0xe1;
        }
        return true;
    }
    if (!(h & 0x1a0)) {                     /* two registers */
        o->fn = load ? OP_VGET2 : OP_VPUT2;
        o->d = rt;
        o->m = h & 15;
        o->n = vreg(h2 & 15, h2 >> 5 & 1, two);
        o->cost = 2;
        return x && (h2 & 0xd0) == 0x10 && o->n < 31;
    }
    unsigned words = h2 & 255;
    o->n = h & 15;
    o->d = vreg(rt, x, two);
    if ((h & 0x120) == 0x100) {
        o->fn = load ? OP_VLDR : OP_VSTR;
        o->a = two ? 2 : 1;
        o->imm = h & 0x80 ? words * 4 : -words * 4;
        o->cost = 1 + o->a;
        if (o->n == 15) {
            o->n = ZERO;
            o->imm += (pc + 4) & ~3u;
        }
        return o->d + o->a <= 32;
    }
    if (!(h & 0x100) == !(h & 0x80))        /* up from the base, or down to it */
        return false;
    o->fn = load ? OP_VLDM : OP_VSTM;
    o->a = (h >> 5 & 1) | (h & 0x100 ? 2 : 0);
    o->imm = words;
    o->cost = 1 + words;
    return words && !(two && words & 1) && o->d + words <= 32;
}

static bool thumb32(struct op *o, uint32_t pc, uint16_t h, uint16_t h2)
{
    unsigned rd = h2 >> 8 & 15, rn = h & 15;

    switch (h >> 9 & 15) {
    case 4:                                 /* e800: multiple, dual, exclusive */
        o->n = rn;
        if (!(h & 0x40)) {
            unsigned mode = h >> 7 & 3;
            bool load = h & 0x10, wb = h & 0x20;
            if (mode != 1 && mode != 2)
                return false;
            o->fn = load ? OP_LDM : OP_STM;
            o->imm = h2;
            o->a = (wb && !(load && h2 >> rn & 1) ? 1 : 0) | (mode == 2 ? 2 : 0);
            return true;
        }
        if (h & 0x120) {
            uint32_t offset = (h2 & 255) * 4;
            o->fn = h & 0x10 ? OP_LDRD : OP_STRD;
            o->d = h2 >> 12;
            o->m = h2 >> 8 & 15;
            o->imm = h & 0x80 ? offset : -offset;
            o->a = (h & 0x100 ? 1 : 0) | (h & 0x20 ? 2 : 0);
            if (rn == 15) {
                o->n = ZERO;
                o->imm += (pc + 4) & ~3u;
            }
            return true;
        }
        if (!(h & 0x80)) {
            o->fn = h & 0x10 ? OP_LDREX : OP_STREX;
            o->a = 4;
            o->imm = (h2 & 255) * 4;
            o->d = h & 0x10 ? h2 >> 12 : rd;
            o->m = h2 >> 12;
            return true;
        }
        switch (h2 >> 4 & 15) {
        case 0: case 1:
            if (!(h & 0x10))
                return false;
            o->fn = h2 & 0x10 ? OP_TBH : OP_TBB;
            o->m = h2 & 15;
            o->imm = pc + 4;
            return true;
        case 4: case 5:
            o->fn = h & 0x10 ? OP_LDREX : OP_STREX;
            o->a = h2 & 0x10 ? 2 : 1;
            o->d = h & 0x10 ? h2 >> 12 : h2 & 15;
            o->m = h2 >> 12;
            return true;
        }
        return false;
    case 5: {                               /* ea00: registers, shifted */
        unsigned amount = (h2 >> 12 & 7) << 2 | (h2 >> 6 & 3), type = h2 >> 4 & 3;
        unsigned opcode = h >> 5 & 15;
        bool flags = h & 0x10;
        o->d = rd; o->n = rn; o->m = h2 & 15;
        if (opcode == 6) {
            o->fn = type & 2 ? OP_PKHTB : OP_PKHBT;
            o->imm = type & 2 && !amount ? 32 : amount;
            return !flags && !(type & 1);
        }
        if (opcode == 2 && rn == 15 && !type && !amount) {
            o->fn = flags ? OP_MOVS_R : OP_MOV_R;
            return true;
        }
        shifted(o, type, amount);
        return data_op(o, opcode, flags, type || amount ? T : R);
    }
    case 6: case 7: case 14: case 15: return vfp(o, pc, h, h2);
    case 12: return load_store(o, pc, h, h2);
    case 13:
        if (h & 0x100)
            return multiply(o, h, h2);
        return register_ops(o, h, h2);
    default:                                /* f000-f7ff */
        if (h2 & 0x8000)
            return branch_or_control(o, pc, h, h2);
        if (h & 0x200)
            return plain_immediate(o, pc, h, h2);
        uint32_t v = (h >> 10 & 1) << 11 | (h2 >> 12 & 7) << 8 | (h2 & 255);
        unsigned opcode = h >> 5 & 15;
        bool flags = h & 0x10;
        o->d = rd; o->n = rn;
        o->imm = expand_imm(v, &o->a);
        if (opcode == 2 && rn == 15) {
            o->fn = flags ? OP_MOVS_I : OP_MOV_I;
            return true;
        }
        return data_op(o, opcode, flags, I);
    }
}

void decode_op(struct op *o, uint32_t pc, uint16_t h, uint16_t h2, bool in_it)
{
    memset(o, 0, sizeof *o);
    o->len = 1;
    o->cost = 1;
    if (is_wide(h)) {
        if (!thumb32(o, pc, h, h2))
            o->fn = OP_UNDEFINED;
        o->len = 2;
    } else {
        thumb16(o, pc, h, in_it);
    }
    /* a store's data goes out while the next instruction runs */
    if (o->fn >= OP_L32_I && o->fn <= OP_LPC_W &&
        !(o->fn >= OP_S32_I && o->fn <= OP_S8_W))
        o->cost = 2;
}

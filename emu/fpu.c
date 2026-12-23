/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <math.h>
#include <stdbool.h>
#include <string.h>
#include "fpu.h"

enum { IOC = 1, DZC = 2, OFC = 4, UFC = 8, IXC = 16, IDC = 128 };
enum { FZ = 1u << 24, DN = 1u << 25, AHP = 1u << 26 };
enum { NEAREST, UP, DOWN, TO_ZERO };
enum { ZERO, FINITE, INFINITE, QUIET, SIGNALLING };
#define SIGN 0x80000000u
#define INF  0x7f800000u
#define NAN_DEFAULT 0x7fc00000u

/* m * 2^(e - 23), m's bit 23 set when FINITE */
struct number {
    int kind, e;
    bool s;
    uint32_t m, bits;
};

static unsigned mode(const struct fpu *f) { return f->scr >> 22 & 3; }

static struct number unpack(struct fpu *f, uint32_t v)
{
    struct number x = { .s = v >> 31, .bits = v, .m = v & 0x7fffff };
    unsigned e = v >> 23 & 255;
    if (e == 255) {
        x.kind = !x.m ? INFINITE : x.m >> 22 ? QUIET : SIGNALLING;
    } else if (e) {
        x.kind = FINITE;
        x.m |= 1u << 23;
        x.e = (int)e - 127;
    } else if (x.m && f->scr & FZ) {
        f->scr |= IDC;
        x.m = 0;
        x.bits &= SIGN;
    } else if (x.m) {
        unsigned by = (unsigned)__builtin_clz(x.m) - 8;
        x.kind = FINITE;
        x.m <<= by;
        x.e = -126 - (int)by;
    }
    return x;
}

/* The NaN an operation with these gives, if one is: signalling ones first. */
static bool nan_of(struct fpu *f, const struct number *x, unsigned count, uint32_t *to)
{
    for (int kind = SIGNALLING; kind >= QUIET; kind--)
        for (unsigned i = 0; i < count; i++)
            if (x[i].kind == kind) {
                if (kind == SIGNALLING)
                    f->scr |= IOC;
                *to = f->scr & DN ? NAN_DEFAULT : x[i].bits | 1u << 22;
                return true;
            }
    return false;
}

static uint32_t invalid(struct fpu *f)
{
    f->scr |= IOC;
    return NAN_DEFAULT;
}

/* Shifts right; what falls out stays as the lowest bit. */
static uint64_t jam(uint64_t v, unsigned by)
{
    if (by > 63)
        return v != 0;
    return v >> by | (by && v << (64 - by) != 0);
}

static bool rounds_up(unsigned rounding, bool s, bool odd, uint64_t rest, uint64_t half)
{
    switch (rounding) {
    case NEAREST: return rest > half || (rest == half && odd);
    case UP:      return rest && !s;
    case DOWN:    return rest && s;
    default:      return false;
    }
}

/* m * 2^(e - 62), m's lowest bit standing for what is below it, as a number of
 * `digits` fraction bits and `width` exponent bits. */
static uint32_t pack(struct fpu *f, unsigned rounding, bool s, int e, uint64_t m,
                     unsigned digits, unsigned width)
{
    unsigned lead = (unsigned)__builtin_clzll(m), cut = 62 - digits;
    int top = (1 << width) - 1;
    uint32_t sign = (uint32_t)s << (digits + width);
    m = lead ? m << (lead - 1) : jam(m, 1);
    e += 1 - (int)lead + (top >> 1);
    bool tiny = e < 1;
    if (tiny) {
        if (f->scr & FZ && width == 8) {
            f->scr |= UFC;
            return sign;
        }
        m = jam(m, (unsigned)(1 - e));
        e = 0;
    }
    uint64_t rest = m & ((1ull << cut) - 1);
    uint32_t v = (uint32_t)(m >> cut);
    if (rounds_up(rounding, s, v & 1, rest, 1ull << (cut - 1)))
        v++;
    v += (uint32_t)(e ? e - 1 : 0) << digits;       /* the leading 1 adds one */
    if (width == 5 && f->scr & AHP) {
        if (v >> (digits + width)) {
            f->scr |= IOC;
            return sign | ((1u << (digits + width)) - 1);
        }
    } else if (v >> digits >= (uint32_t)top) {
        f->scr |= OFC | IXC;
        bool stays = rounding == TO_ZERO || rounding == (s ? UP : DOWN);
        return sign | (((uint32_t)top << digits) - stays);
    }
    if (rest)
        f->scr |= IXC | (tiny ? UFC : 0);
    return sign | v;
}

static uint32_t single(struct fpu *f, bool s, int e, uint64_t m)
{
    return pack(f, mode(f), s, e, m, 23, 8);
}

/* The host's own arithmetic gives the same when it rounds to nearest, the
 * inexact flag is up already and nothing is near the ends of the range. */
static bool plain(uint32_t v) { return (v >> 23 & 255) - 2 < 252; }
static bool host_will_do(const struct fpu *f, uint32_t a, uint32_t b)
{
    return (f->scr & (3u << 22 | IXC)) == IXC && plain(a) && plain(b);
}
static float as_float(uint32_t v) { float x; memcpy(&x, &v, 4); return x; }
static uint32_t as_bits(float x) { uint32_t v; memcpy(&v, &x, 4); return v; }

static uint32_t add(struct fpu *f, uint32_t a, uint32_t b)
{
    if (host_will_do(f, a, b)) {
        uint32_t v = as_bits(as_float(a) + as_float(b));
        if (plain(v))
            return v;
    }
    struct number x[2];
    uint32_t to;
    x[0] = unpack(f, a);
    x[1] = unpack(f, b);
    if (nan_of(f, x, 2, &to))
        return to;
    if (x[0].kind == INFINITE || x[1].kind == INFINITE) {
        if (x[0].kind == x[1].kind && x[0].s != x[1].s)
            return invalid(f);
        return x[x[0].kind != INFINITE].bits;
    }
    if (x[0].kind == ZERO && x[1].kind == ZERO)
        return x[0].s == x[1].s ? x[0].bits : mode(f) == DOWN ? SIGN : 0;
    if (x[0].kind == ZERO)
        return single(f, x[1].s, x[1].e, (uint64_t)x[1].m << 39);
    if (x[1].kind == ZERO)
        return single(f, x[0].s, x[0].e, (uint64_t)x[0].m << 39);
    if (x[0].e < x[1].e) {
        struct number t = x[0];
        x[0] = x[1];
        x[1] = t;
    }
    uint64_t big = (uint64_t)x[0].m << 38;
    uint64_t small = jam((uint64_t)x[1].m << 38, (unsigned)(x[0].e - x[1].e));
    if (x[0].s == x[1].s)
        return single(f, x[0].s, x[0].e + 1, big + small);
    if (big == small)
        return mode(f) == DOWN ? SIGN : 0;
    return big > small ? single(f, x[0].s, x[0].e + 1, big - small)
                       : single(f, x[1].s, x[0].e + 1, small - big);
}

static uint32_t multiply(struct fpu *f, uint32_t a, uint32_t b)
{
    if (host_will_do(f, a, b)) {
        uint32_t v = as_bits(as_float(a) * as_float(b));
        if (plain(v))
            return v;
    }
    struct number x[2];
    uint32_t to;
    x[0] = unpack(f, a);
    x[1] = unpack(f, b);
    bool s = x[0].s != x[1].s;
    if (nan_of(f, x, 2, &to))
        return to;
    if (x[0].kind == INFINITE || x[1].kind == INFINITE)
        return x[0].kind == ZERO || x[1].kind == ZERO ? invalid(f) : (uint32_t)s << 31 | INF;
    if (x[0].kind == ZERO || x[1].kind == ZERO)
        return (uint32_t)s << 31;
    return single(f, s, x[0].e + x[1].e + 16, (uint64_t)x[0].m * x[1].m);
}

/* a + b * c, rounded once */
static uint32_t fused(struct fpu *f, uint32_t a, uint32_t b, uint32_t c)
{
    struct number x[3];
    uint32_t to;
    x[0] = unpack(f, a);
    x[1] = unpack(f, b);
    x[2] = unpack(f, c);
    bool s = x[1].s != x[2].s, nan = nan_of(f, x, 3, &to);
    bool infinite = x[1].kind == INFINITE || x[2].kind == INFINITE;
    bool zero = x[1].kind == ZERO || x[2].kind == ZERO;
    if (infinite && zero && x[0].kind != SIGNALLING)
        return invalid(f);
    if (nan)
        return to;
    if (infinite)
        return x[0].kind == INFINITE && x[0].s != s ? invalid(f) : (uint32_t)s << 31 | INF;
    if (x[0].kind == INFINITE)
        return x[0].bits;
    if (zero && x[0].kind == ZERO)
        return x[0].s == s ? x[0].bits : mode(f) == DOWN ? SIGN : 0;
    if (zero)
        return single(f, x[0].s, x[0].e, (uint64_t)x[0].m << 39);

    /* both as m * 2^(e - 126), with 64 bits under the product's */
    unsigned __int128 p = (unsigned __int128)((uint64_t)x[1].m * x[2].m) << 78, q;
    int e = x[1].e + x[2].e + 2;
    if (x[0].kind == ZERO)
        return single(f, s, x[1].e + x[2].e + 16, (uint64_t)x[1].m * x[2].m);
    q = (unsigned __int128)x[0].m << 102;
    int by = e - (x[0].e + 1);
    unsigned __int128 *smaller = by >= 0 ? &q : &p;
    unsigned shift = (unsigned)(by >= 0 ? by : -by);
    if (by < 0)
        e = x[0].e + 1;
    if (shift > 127)
        *smaller = 1;
    else if (shift)
        *smaller = *smaller >> shift | (*smaller << (128 - shift) != 0);
    if (x[0].s == s) {
        p += q;
    } else if (p == q) {
        return mode(f) == DOWN ? SIGN : 0;
    } else if (p > q) {
        p -= q;
    } else {
        p = q - p;
        s = x[0].s;
    }
    if (!(p >> 64)) {
        p <<= 64;
        e -= 64;
    }
    unsigned lead = (unsigned)__builtin_clzll((uint64_t)(p >> 64));
    p <<= lead;
    e -= (int)lead;
    return single(f, s, e, (uint64_t)(p >> 64) | ((uint64_t)p != 0));
}

static uint32_t divide(struct fpu *f, uint32_t a, uint32_t b)
{
    struct number x[2];
    uint32_t to;
    x[0] = unpack(f, a);
    x[1] = unpack(f, b);
    uint32_t s = x[0].s != x[1].s ? SIGN : 0;
    if (nan_of(f, x, 2, &to))
        return to;
    if (x[0].kind == x[1].kind && x[0].kind != FINITE)
        return invalid(f);
    if (x[0].kind == INFINITE)
        return s | INF;
    if (x[1].kind == INFINITE || x[0].kind == ZERO)
        return s;
    if (x[1].kind == ZERO) {
        f->scr |= DZC;
        return s | INF;
    }
    uint64_t whole = (uint64_t)x[0].m << 39;
    return single(f, s, x[0].e - x[1].e + 23, whole / x[1].m | (whole % x[1].m != 0));
}

static uint32_t root(struct fpu *f, uint32_t a)
{
    struct number x = unpack(f, a);
    uint32_t to;
    if (nan_of(f, &x, 1, &to))
        return to;
    if (x.kind == ZERO)
        return x.bits;
    if (x.s)
        return invalid(f);
    if (x.kind == INFINITE)
        return x.bits;
    unsigned by = x.e & 1 ? 38 : 37;        /* leaves an even exponent */
    uint64_t v = (uint64_t)x.m << by, r = (uint64_t)sqrt((double)v);
    while (r * r > v)
        r--;
    while ((r + 1) * (r + 1) <= v)
        r++;
    return single(f, false, (x.e - 23 - (int)by) / 2 + 62, r | (r * r != v));
}

static void compare(struct fpu *f, uint32_t a, uint32_t b, bool quiet_too)
{
    struct number x = unpack(f, a), y = unpack(f, b);
    uint32_t flags;
    if (x.kind >= QUIET || y.kind >= QUIET) {
        if (quiet_too || x.kind == SIGNALLING || y.kind == SIGNALLING)
            f->scr |= IOC;
        flags = 3;
    } else if (x.bits == y.bits || (x.kind == ZERO && y.kind == ZERO)) {
        flags = 6;
    } else {
        bool less = x.s != y.s ? x.s : (x.bits < y.bits) != x.s;
        flags = less ? 8 : 2;
    }
    f->scr = (f->scr & 0x0fffffff) | flags << 28;
}

static uint32_t from_integer(struct fpu *f, unsigned rounding, int64_t v, unsigned fraction)
{
    if (!v)
        return 0;
    return pack(f, rounding, v < 0, 62 - (int)fraction, (uint64_t)(v < 0 ? -v : v), 23, 8);
}

static uint32_t to_integer(struct fpu *f, unsigned rounding, uint32_t a, unsigned fraction,
                           int64_t least, int64_t most)
{
    struct number x = unpack(f, a);
    if (x.kind == ZERO)
        return 0;
    if (x.kind >= QUIET) {
        f->scr |= IOC;
        return 0;
    }
    int by = x.e - 23 + (int)fraction;
    if (x.kind == INFINITE || by > 38) {
        f->scr |= IOC;
        return (uint32_t)(x.s ? least : most);
    }
    uint64_t whole = by >= 0 ? (uint64_t)x.m << by : by > -32 ? x.m >> -by : 0;
    uint64_t rest = by >= 0 ? 0 : jam((uint64_t)x.m << 32, (unsigned)-by) & 0xffffffff;
    if (rounds_up(rounding, x.s, whole & 1, rest, 1ull << 31))
        whole++;
    int64_t v = x.s ? -(int64_t)whole : (int64_t)whole;
    if (v < least || v > most) {
        f->scr |= IOC;
        return (uint32_t)(v < least ? least : most);
    }
    if (rest)
        f->scr |= IXC;
    return (uint32_t)v;
}

static uint32_t from_half(struct fpu *f, uint32_t h)
{
    uint32_t s = (h & 0x8000) << 16, e = h >> 10 & 31, m = h & 0x3ff;
    if (e == 31 && !(f->scr & AHP)) {
        if (!m)
            return s | INF;
        if (!(m >> 9))
            f->scr |= IOC;
        return f->scr & DN ? NAN_DEFAULT : s | NAN_DEFAULT | m << 13;
    }
    if (!e) {
        if (!m)
            return s;
        unsigned by = (unsigned)__builtin_clz(m) - 21;
        return s | (113 - by) << 23 | (m << by & 0x3ff) << 13;
    }
    return s | (e + 112) << 23 | m << 13;
}

static uint32_t to_half(struct fpu *f, uint32_t a)
{
    struct number x = unpack(f, a);
    uint32_t s = (uint32_t)x.s << 15;
    switch (x.kind) {
    case ZERO: return s;
    case FINITE: return pack(f, mode(f), x.s, x.e, (uint64_t)x.m << 39, 10, 5);
    case INFINITE:
        if (!(f->scr & AHP))
            return s | 0x7c00;
        f->scr |= IOC;
        return s | 0x7fff;
    }
    if (x.kind == SIGNALLING || f->scr & AHP)
        f->scr |= IOC;
    return f->scr & AHP ? s : f->scr & DN ? 0x7e00 : s | 0x7e00 | (x.bits >> 13 & 0x1ff);
}

void fpu_do(struct fpu *f, enum vfp what, unsigned d, unsigned n, uint32_t m)
{
    uint32_t *s = f->s, *to = &s[d], neg = SIGN;
#define M s[m]
    switch (what) {
    case V_ADD:  *to = add(f, s[n], M); break;
    case V_SUB:  /* a NaN keeps its sign */
        *to = add(f, s[n], (M & ~neg) > INF ? M : M ^ neg);
        break;
    case V_MUL:  *to = multiply(f, s[n], M); break;
    case V_NMUL: *to = multiply(f, s[n], M) ^ neg; break;
    case V_MLA:  *to = add(f, *to, multiply(f, s[n], M)); break;
    case V_MLS:  *to = add(f, *to, multiply(f, s[n], M) ^ neg); break;
    case V_NMLA: *to = add(f, *to ^ neg, multiply(f, s[n], M) ^ neg); break;
    case V_NMLS: *to = add(f, *to ^ neg, multiply(f, s[n], M)); break;
    case V_FMA:  *to = fused(f, *to, s[n], M); break;
    case V_FMS:  *to = fused(f, *to, s[n] ^ neg, M); break;
    case V_FNMA: *to = fused(f, *to ^ neg, s[n] ^ neg, M); break;
    case V_FNMS: *to = fused(f, *to ^ neg, s[n], M); break;
    case V_DIV:  *to = divide(f, s[n], M); break;
    case V_MOV:  *to = M; break;
    case V_MOVI: *to = m; break;
    case V_ABS:  *to = M & ~neg; break;
    case V_NEG:  *to = M ^ neg; break;
    case V_SQRT: *to = root(f, M); break;
    case V_CMP:  compare(f, *to, M, false); break;
    case V_CMPE: compare(f, *to, M, true); break;
    case V_CMPZ: compare(f, *to, 0, false); break;
    case V_CMPEZ: compare(f, *to, 0, true); break;
    case V_FROM_S32: *to = from_integer(f, mode(f), (int32_t)M, 0); break;
    case V_FROM_U32: *to = from_integer(f, mode(f), M, 0); break;
    case V_TO_S32: *to = to_integer(f, mode(f), M, 0, INT32_MIN, INT32_MAX); break;
    case V_TO_U32: *to = to_integer(f, mode(f), M, 0, 0, UINT32_MAX); break;
    case V_TO_S32_Z: *to = to_integer(f, TO_ZERO, M, 0, INT32_MIN, INT32_MAX); break;
    case V_TO_U32_Z: *to = to_integer(f, TO_ZERO, M, 0, 0, UINT32_MAX); break;
    case V_FROM_FIXED: {
        int64_t v = n & 2 ? (n & 1 ? (int64_t)*to : (int32_t)*to)
                          : (n & 1 ? (int64_t)(uint16_t)*to : (int16_t)*to);
        *to = from_integer(f, NEAREST, v, m);
        break;
    }
    case V_TO_FIXED: {
        int64_t range = n & 2 ? 1ll << 32 : 1 << 16;
        *to = n & 1 ? to_integer(f, TO_ZERO, *to, m, 0, range - 1)
                    : to_integer(f, TO_ZERO, *to, m, -range / 2, range / 2 - 1);
        break;
    }
    case V_HALF_TO: *to = from_half(f, n ? M >> 16 : M & 0xffff); break;
    case V_TO_HALF: {
        uint32_t h = to_half(f, M);
        *to = n ? (*to & 0xffff) | h << 16 : (*to & 0xffff0000u) | h;
        break;
    }
    }
#undef M
}

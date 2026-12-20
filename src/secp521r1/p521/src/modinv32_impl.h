/***********************************************************************
 * Copyright (c) 2020 Peter Dettman                                    *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 **********************************************************************/

#ifndef P521_MODINV32_IMPL_H
#define P521_MODINV32_IMPL_H

#include "modinv32.h"
#include "util.h"

/* Generalized Bernstein-Yang modular inversion for N=30 (30-bit signed limbs,
 * P521_MODINV32_LIMBS limbs), using only 32x32->64-bit multiplication. */

typedef struct {
    int32_t u, v, q, r;
} p521_modinv32_trans2x2;

#ifdef VERIFY
static int32_t p521_modinv32_abs(int32_t v) {
    VERIFY_CHECK(v > INT32_MIN);
    return v < 0 ? -v : v;
}

static const p521_modinv32_signed30 P521_SIGNED30_ONE = {{1}};

static void p521_modinv32_mul_30(p521_modinv32_signed30 *r, const p521_modinv32_signed30 *a, int alen, int32_t factor) {
    const int32_t M30 = (int32_t)(UINT32_MAX >> 2);
    int64_t c = 0;
    int i;
    for (i = 0; i < P521_MODINV32_LIMBS - 1; ++i) {
        if (i < alen) c += (int64_t)a->v[i] * factor;
        r->v[i] = (int32_t)c & M30;
        c >>= 30;
    }
    if (P521_MODINV32_LIMBS - 1 < alen) c += (int64_t)a->v[P521_MODINV32_LIMBS - 1] * factor;
    VERIFY_CHECK(c == (int32_t)c);
    r->v[P521_MODINV32_LIMBS - 1] = (int32_t)c;
}

static int p521_modinv32_mul_cmp_30(const p521_modinv32_signed30 *a, int alen, const p521_modinv32_signed30 *b, int32_t factor) {
    int i;
    p521_modinv32_signed30 am, bm;
    p521_modinv32_mul_30(&am, a, alen, 1);
    p521_modinv32_mul_30(&bm, b, P521_MODINV32_LIMBS, factor);
    for (i = 0; i < P521_MODINV32_LIMBS - 1; ++i) {
        VERIFY_CHECK(am.v[i] >> 30 == 0);
        VERIFY_CHECK(bm.v[i] >> 30 == 0);
    }
    for (i = P521_MODINV32_LIMBS - 1; i >= 0; --i) {
        if (am.v[i] < bm.v[i]) return -1;
        if (am.v[i] > bm.v[i]) return 1;
    }
    return 0;
}
#endif

static void p521_modinv32_normalize_30(p521_modinv32_signed30 *r, int32_t sign, const p521_modinv32_modinfo *modinfo) {
    const int32_t M30 = (int32_t)(UINT32_MAX >> 2);
    int32_t v[P521_MODINV32_LIMBS];
    int32_t cond_negate;
    volatile int32_t cond_add, vcond_negate;
    int i;

#ifdef VERIFY
    for (i = 0; i < P521_MODINV32_LIMBS; ++i) {
        VERIFY_CHECK(r->v[i] >= -M30);
        VERIFY_CHECK(r->v[i] <= M30);
    }
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(r, P521_MODINV32_LIMBS, &modinfo->modulus, -2) > 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(r, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
#endif

    for (i = 0; i < P521_MODINV32_LIMBS; ++i) v[i] = r->v[i];

    cond_add = v[P521_MODINV32_LIMBS - 1] >> 31;
    for (i = 0; i < P521_MODINV32_LIMBS; ++i) v[i] += modinfo->modulus.v[i] & cond_add;

    vcond_negate = sign >> 31;
    /* Unsequenced reads to volatile variables are UB, so copy to a non-volatile variable first. */
    cond_negate = vcond_negate;
    for (i = 0; i < P521_MODINV32_LIMBS; ++i) v[i] = (v[i] ^ cond_negate) - cond_negate;

    for (i = 0; i < P521_MODINV32_LIMBS - 1; ++i) {
        v[i + 1] += v[i] >> 30;
        v[i] &= M30;
    }

    cond_add = v[P521_MODINV32_LIMBS - 1] >> 31;
    for (i = 0; i < P521_MODINV32_LIMBS; ++i) v[i] += modinfo->modulus.v[i] & cond_add;

    for (i = 0; i < P521_MODINV32_LIMBS - 1; ++i) {
        v[i + 1] += v[i] >> 30;
        v[i] &= M30;
    }

    for (i = 0; i < P521_MODINV32_LIMBS; ++i) {
        r->v[i] = v[i];
        VERIFY_CHECK(v[i] >> 30 == 0);
    }
    secp256k1_memclear_explicit(v, sizeof(v));
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(r, P521_MODINV32_LIMBS, &modinfo->modulus, 0) >= 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(r, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
}

/* Compute the transition matrix and zeta for 30 divsteps (where zeta=-(delta+1/2)).
 *
 * Input:  zeta: initial zeta
 *         f0:   bottom limb of initial f
 *         g0:   bottom limb of initial g
 * Output: t: transition matrix
 * Return: final zeta
 *
 * Implements the divsteps_n_matrix function from doc/safegcd_implementation.md.
 */
static int32_t p521_modinv32_divsteps_30(int32_t zeta, uint32_t f0, uint32_t g0, p521_modinv32_trans2x2 *t) {
    /* u,v,q,r are the elements of the transformation matrix being built up,
     * starting with the identity matrix. Semantically they are signed integers
     * in range [-2^30,2^30], but here represented as unsigned mod 2^32. This
     * permits left shifting (which is UB for negative numbers). The range
     * being inside [-2^31,2^31) means that casting to signed works correctly.
     */
    uint32_t u = 1, v = 0, q = 0, r = 1;
    volatile uint32_t c1, c2;
    uint32_t mask1, mask2, f = f0, g = g0, x, y, z;
    int i;

    for (i = 0; i < 30; ++i) {
        VERIFY_CHECK((f & 1) == 1); /* f must always be odd */
        VERIFY_CHECK((u * f0 + v * g0) == f << i);
        VERIFY_CHECK((q * f0 + r * g0) == g << i);
        /* Compute conditional masks for (zeta < 0) and for (g & 1). */
        c1 = zeta >> 31;
        mask1 = c1;
        c2 = g & 1;
        mask2 = -c2;
        /* Compute x,y,z, conditionally negated versions of f,u,v. */
        x = (f ^ mask1) - mask1;
        y = (u ^ mask1) - mask1;
        z = (v ^ mask1) - mask1;
        /* Conditionally add x,y,z to g,q,r. */
        g += x & mask2;
        q += y & mask2;
        r += z & mask2;
        /* In what follows, mask1 is a condition mask for (zeta < 0) and (g & 1). */
        mask1 &= mask2;
        /* Conditionally change zeta into -zeta-2 or zeta-1. */
        zeta = (zeta ^ mask1) - 1;
        /* Conditionally add g,q,r to f,u,v. */
        f += g & mask1;
        u += q & mask1;
        v += r & mask1;
        /* Shifts */
        g >>= 1;
        u <<= 1;
        v <<= 1;
        /* Bounds on zeta that follow from the bounds on iteration count. */
        VERIFY_CHECK(zeta >= -(P521_MODINV32_CT_ITERS * 30 + 1) && zeta <= (P521_MODINV32_CT_ITERS * 30 + 1));
    }
    /* Return data in t and return value. */
    t->u = (int32_t)u;
    t->v = (int32_t)v;
    t->q = (int32_t)q;
    t->r = (int32_t)r;
    /* Determinant of 30 divsteps is 2^30. */
    VERIFY_CHECK((int64_t)t->u * t->r - (int64_t)t->v * t->q == ((int64_t)1) << 30);
    return zeta;
}

static const uint8_t p521_modinv32_inv256[128] = {
    0xFF, 0x55, 0x33, 0x49, 0xC7, 0x5D, 0x3B, 0x11, 0x0F, 0xE5, 0xC3, 0x59,
    0xD7, 0xED, 0xCB, 0x21, 0x1F, 0x75, 0x53, 0x69, 0xE7, 0x7D, 0x5B, 0x31,
    0x2F, 0x05, 0xE3, 0x79, 0xF7, 0x0D, 0xEB, 0x41, 0x3F, 0x95, 0x73, 0x89,
    0x07, 0x9D, 0x7B, 0x51, 0x4F, 0x25, 0x03, 0x99, 0x17, 0x2D, 0x0B, 0x61,
    0x5F, 0xB5, 0x93, 0xA9, 0x27, 0xBD, 0x9B, 0x71, 0x6F, 0x45, 0x23, 0xB9,
    0x37, 0x4D, 0x2B, 0x81, 0x7F, 0xD5, 0xB3, 0xC9, 0x47, 0xDD, 0xBB, 0x91,
    0x8F, 0x65, 0x43, 0xD9, 0x57, 0x6D, 0x4B, 0xA1, 0x9F, 0xF5, 0xD3, 0xE9,
    0x67, 0xFD, 0xDB, 0xB1, 0xAF, 0x85, 0x63, 0xF9, 0x77, 0x8D, 0x6B, 0xC1,
    0xBF, 0x15, 0xF3, 0x09, 0x87, 0x1D, 0xFB, 0xD1, 0xCF, 0xA5, 0x83, 0x19,
    0x97, 0xAD, 0x8B, 0xE1, 0xDF, 0x35, 0x13, 0x29, 0xA7, 0x3D, 0x1B, 0xF1,
    0xEF, 0xC5, 0xA3, 0x39, 0xB7, 0xCD, 0xAB, 0x01
};

static int32_t p521_modinv32_divsteps_30_var(int32_t eta, uint32_t f0, uint32_t g0, p521_modinv32_trans2x2 *t) {
    uint32_t u = 1, v = 0, q = 0, r = 1;
    uint32_t f = f0, g = g0, m;
    uint16_t w;
    int i = 30, limit, zeros;

    for (;;) {
        zeros = secp256k1_ctz32_var(g | (UINT32_MAX << i));
        g >>= zeros;
        u <<= zeros;
        v <<= zeros;
        eta -= zeros;
        i -= zeros;
        if (i == 0) break;
        VERIFY_CHECK((f & 1) == 1);
        VERIFY_CHECK((g & 1) == 1);
        VERIFY_CHECK((u * f0 + v * g0) == f << (30 - i));
        VERIFY_CHECK((q * f0 + r * g0) == g << (30 - i));
        VERIFY_CHECK(eta >= -(P521_MODINV32_MAX_ITERS * 30 + 1) && eta <= (P521_MODINV32_MAX_ITERS * 30 + 1));
        if (eta < 0) {
            uint32_t tmp;
            eta = -eta;
            tmp = f; f = g; g = -tmp;
            tmp = u; u = q; q = -tmp;
            tmp = v; v = r; r = -tmp;
        }
        limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
        VERIFY_CHECK(limit > 0 && limit <= 30);
        m = (UINT32_MAX >> (32 - limit)) & 255U;
        w = (uint16_t)((g * p521_modinv32_inv256[(f >> 1) & 127]) & m);
        g += f * w;
        q += u * w;
        r += v * w;
        VERIFY_CHECK((g & m) == 0);
    }
    t->u = (int32_t)u;
    t->v = (int32_t)v;
    t->q = (int32_t)q;
    t->r = (int32_t)r;
    VERIFY_CHECK((int64_t)t->u * t->r - (int64_t)t->v * t->q == ((int64_t)1) << 30);
    return eta;
}

/* Compute the transition matrix and eta for 30 posdivsteps (variable time, eta=-delta), and keep
 * track of the Jacobi symbol along the way. f0 and g0 must be f and g mod 2^32 rather than 2^30,
 * because Jacobi tracking requires knowing (f mod 8) rather than just (f mod 2). */
static int32_t p521_modinv32_posdivsteps_30_var(int32_t eta, uint32_t f0, uint32_t g0, p521_modinv32_trans2x2 *t, int *jacp) {
    uint32_t u = 1, v = 0, q = 0, r = 1;
    uint32_t f = f0, g = g0, m;
    uint16_t w;
    int i = 30, limit, zeros;
    int jac = *jacp;

    for (;;) {
        /* Use a sentinel bit to count zeros only up to i. */
        zeros = secp256k1_ctz32_var(g | (UINT32_MAX << i));
        /* Perform zeros divsteps at once; they all just divide g by two. */
        g >>= zeros;
        u <<= zeros;
        v <<= zeros;
        eta -= zeros;
        i -= zeros;
        /* Update the bottom bit of jac: when dividing g by an odd power of 2,
         * if (f mod 8) is 3 or 5, the Jacobi symbol changes sign. */
        jac ^= (int)((uint32_t)zeros & ((f >> 1) ^ (f >> 2)));
        /* We're done once we've done 30 posdivsteps. */
        if (i == 0) break;
        VERIFY_CHECK((f & 1) == 1);
        VERIFY_CHECK((g & 1) == 1);
        VERIFY_CHECK((u * f0 + v * g0) == f << (30 - i));
        VERIFY_CHECK((q * f0 + r * g0) == g << (30 - i));
        /* If eta is negative, negate it and replace f,g with g,f. */
        if (eta < 0) {
            uint32_t tmp;
            eta = -eta;
            /* Update bottom bit of jac: when swapping f and g, the Jacobi symbol changes sign
             * if both f and g are 3 mod 4. */
            jac ^= (int)((f & g) >> 1);
            tmp = f; f = g; g = tmp;
            tmp = u; u = q; q = tmp;
            tmp = v; v = r; r = tmp;
        }
        /* eta is now >= 0. Cancel up to min(limit, 8) bottom bits of g. */
        limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
        VERIFY_CHECK(limit > 0 && limit <= 30);
        m = (UINT32_MAX >> (32 - limit)) & 255U;
        w = (uint16_t)((g * p521_modinv32_inv256[(f >> 1) & 127]) & m);
        g += f * w;
        q += u * w;
        r += v * w;
        VERIFY_CHECK((g & m) == 0);
    }
    t->u = (int32_t)u;
    t->v = (int32_t)v;
    t->q = (int32_t)q;
    t->r = (int32_t)r;
    /* Determinant of 30 posdivsteps is +/- 2^30. */
    VERIFY_CHECK((int64_t)t->u * t->r - (int64_t)t->v * t->q == ((int64_t)1) << 30 ||
                 (int64_t)t->u * t->r - (int64_t)t->v * t->q == -(((int64_t)1) << 30));
    *jacp = jac;
    return eta;
}

static void p521_modinv32_update_de_30(p521_modinv32_signed30 *d, p521_modinv32_signed30 *e, const p521_modinv32_trans2x2 *t, const p521_modinv32_modinfo *modinfo) {
    const int32_t M30 = (int32_t)(UINT32_MAX >> 2);
    const int32_t u = t->u, v = t->v, q = t->q, r = t->r;
    int32_t md, me, sd, se, di, ei;
    int64_t cd, ce;
    int i;
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(d, P521_MODINV32_LIMBS, &modinfo->modulus, -2) > 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(d, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(e, P521_MODINV32_LIMBS, &modinfo->modulus, -2) > 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(e, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
    VERIFY_CHECK(p521_modinv32_abs(u) <= (((int32_t)1 << 30) - p521_modinv32_abs(v)));
    VERIFY_CHECK(p521_modinv32_abs(q) <= (((int32_t)1 << 30) - p521_modinv32_abs(r)));

    sd = d->v[P521_MODINV32_LIMBS - 1] >> 31;
    se = e->v[P521_MODINV32_LIMBS - 1] >> 31;
    md = (u & sd) + (v & se);
    me = (q & sd) + (r & se);

    di = d->v[0];
    ei = e->v[0];
    cd = (int64_t)u * di + (int64_t)v * ei;
    ce = (int64_t)q * di + (int64_t)r * ei;

    md -= (int32_t)((modinfo->modulus_inv30 * (uint32_t)cd + (uint32_t)md) & (uint32_t)M30);
    me -= (int32_t)((modinfo->modulus_inv30 * (uint32_t)ce + (uint32_t)me) & (uint32_t)M30);

    cd += (int64_t)modinfo->modulus.v[0] * md;
    ce += (int64_t)modinfo->modulus.v[0] * me;
    VERIFY_CHECK(((int32_t)cd & M30) == 0); cd >>= 30;
    VERIFY_CHECK(((int32_t)ce & M30) == 0); ce >>= 30;

    for (i = 1; i < P521_MODINV32_LIMBS; ++i) {
        di = d->v[i];
        ei = e->v[i];
        cd += (int64_t)u * di + (int64_t)v * ei + (int64_t)modinfo->modulus.v[i] * md;
        ce += (int64_t)q * di + (int64_t)r * ei + (int64_t)modinfo->modulus.v[i] * me;
        d->v[i - 1] = (int32_t)cd & M30; cd >>= 30;
        e->v[i - 1] = (int32_t)ce & M30; ce >>= 30;
    }
    VERIFY_CHECK(cd == (int32_t)cd);
    VERIFY_CHECK(ce == (int32_t)ce);
    d->v[P521_MODINV32_LIMBS - 1] = (int32_t)cd;
    e->v[P521_MODINV32_LIMBS - 1] = (int32_t)ce;

    VERIFY_CHECK(p521_modinv32_mul_cmp_30(d, P521_MODINV32_LIMBS, &modinfo->modulus, -2) > 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(d, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(e, P521_MODINV32_LIMBS, &modinfo->modulus, -2) > 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(e, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
}

static void p521_modinv32_update_fg_30_var(int len, p521_modinv32_signed30 *f, p521_modinv32_signed30 *g, const p521_modinv32_trans2x2 *t) {
    const int32_t M30 = (int32_t)(UINT32_MAX >> 2);
    const int32_t u = t->u, v = t->v, q = t->q, r = t->r;
    int32_t fi, gi;
    int64_t cf, cg;
    int i;
    VERIFY_CHECK(len > 0);

    fi = f->v[0];
    gi = g->v[0];
    cf = (int64_t)u * fi + (int64_t)v * gi;
    cg = (int64_t)q * fi + (int64_t)r * gi;
    VERIFY_CHECK(((int32_t)cf & M30) == 0); cf >>= 30;
    VERIFY_CHECK(((int32_t)cg & M30) == 0); cg >>= 30;

    for (i = 1; i < len; ++i) {
        fi = f->v[i];
        gi = g->v[i];
        cf += (int64_t)u * fi + (int64_t)v * gi;
        cg += (int64_t)q * fi + (int64_t)r * gi;
        f->v[i - 1] = (int32_t)cf & M30; cf >>= 30;
        g->v[i - 1] = (int32_t)cg & M30; cg >>= 30;
    }
    VERIFY_CHECK(cf == (int32_t)cf);
    VERIFY_CHECK(cg == (int32_t)cg);
    f->v[len - 1] = (int32_t)cf;
    g->v[len - 1] = (int32_t)cg;
}

/* Compute (t/2^30) * [f, g], fixed-length constant-time version over P521_MODINV32_LIMBS limbs. */
static void p521_modinv32_update_fg_30(p521_modinv32_signed30 *f, p521_modinv32_signed30 *g, const p521_modinv32_trans2x2 *t) {
    const int32_t M30 = (int32_t)(UINT32_MAX >> 2);
    const int32_t u = t->u, v = t->v, q = t->q, r = t->r;
    int32_t fi, gi;
    int64_t cf, cg;
    int i;

    fi = f->v[0];
    gi = g->v[0];
    cf = (int64_t)u * fi + (int64_t)v * gi;
    cg = (int64_t)q * fi + (int64_t)r * gi;
    VERIFY_CHECK(((int32_t)cf & M30) == 0); cf >>= 30;
    VERIFY_CHECK(((int32_t)cg & M30) == 0); cg >>= 30;

    for (i = 1; i < P521_MODINV32_LIMBS; ++i) {
        fi = f->v[i];
        gi = g->v[i];
        cf += (int64_t)u * fi + (int64_t)v * gi;
        cg += (int64_t)q * fi + (int64_t)r * gi;
        f->v[i - 1] = (int32_t)cf & M30; cf >>= 30;
        g->v[i - 1] = (int32_t)cg & M30; cg >>= 30;
    }
    VERIFY_CHECK(cf == (int32_t)cf);
    VERIFY_CHECK(cg == (int32_t)cg);
    f->v[P521_MODINV32_LIMBS - 1] = (int32_t)cf;
    g->v[P521_MODINV32_LIMBS - 1] = (int32_t)cg;
}

/* Compute the inverse of x modulo modinfo->modulus, and replace x with it (constant time in x). */
static void p521_modinv32(p521_modinv32_signed30 *x, const p521_modinv32_modinfo *modinfo) {
    p521_modinv32_signed30 d = {{0}};
    p521_modinv32_signed30 e = {{1}};
    p521_modinv32_signed30 f = modinfo->modulus;
    p521_modinv32_signed30 g = *x;
    p521_modinv32_trans2x2 t;
    int i;
    int32_t zeta = -1; /* zeta = -(delta+1/2); delta starts at 1/2. */

    /* Do P521_MODINV32_CT_ITERS iterations of 30 divsteps each. */
    for (i = 0; i < P521_MODINV32_CT_ITERS; ++i) {
        zeta = p521_modinv32_divsteps_30(zeta, (uint32_t)f.v[0], (uint32_t)g.v[0], &t);
        p521_modinv32_update_de_30(&d, &e, &t, modinfo);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, P521_MODINV32_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);

        p521_modinv32_update_fg_30(&f, &g, &t);

        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, P521_MODINV32_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, P521_MODINV32_LIMBS, &modinfo->modulus, 1) < 0);
    }

    VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 0) == 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, -1) == 0 ||
                 p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 1) == 0 ||
                 (p521_modinv32_mul_cmp_30(x, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 0) == 0 &&
                  p521_modinv32_mul_cmp_30(&d, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 0) == 0 &&
                  p521_modinv32_mul_cmp_30(&f, P521_MODINV32_LIMBS, &modinfo->modulus, 1) == 0));

    p521_modinv32_normalize_30(&d, f.v[P521_MODINV32_LIMBS - 1], modinfo);
    *x = d;
    secp256k1_memclear_explicit(&d, sizeof(d));
    secp256k1_memclear_explicit(&e, sizeof(e));
    secp256k1_memclear_explicit(&f, sizeof(f));
    secp256k1_memclear_explicit(&g, sizeof(g));
    secp256k1_memclear_explicit(&t, sizeof(t));
}

static void p521_modinv32_var(p521_modinv32_signed30 *x, const p521_modinv32_modinfo *modinfo) {
    p521_modinv32_signed30 d = {{0}};
    p521_modinv32_signed30 e = {{1}};
    p521_modinv32_signed30 f = modinfo->modulus;
    p521_modinv32_signed30 g = *x;
#ifdef VERIFY
    int i = 0;
#endif
    int j, len = P521_MODINV32_LIMBS;
    int32_t eta = -1;
    int32_t cond, fn, gn;

    while (1) {
        p521_modinv32_trans2x2 t;
        eta = p521_modinv32_divsteps_30_var(eta, (uint32_t)f.v[0], (uint32_t)g.v[0], &t);
        p521_modinv32_update_de_30(&d, &e, &t, modinfo);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 1) < 0);

        p521_modinv32_update_fg_30_var(len, &f, &g, &t);
        if (g.v[0] == 0) {
            cond = 0;
            for (j = 1; j < len; ++j) cond |= g.v[j];
            if (cond == 0) break;
        }

        fn = f.v[len - 1];
        gn = g.v[len - 1];
        cond = ((int32_t)len - 2) >> 31;
        cond |= fn ^ (fn >> 31);
        cond |= gn ^ (gn >> 31);
        if (cond == 0) {
            f.v[len - 2] |= (int32_t)((uint32_t)fn << 30);
            g.v[len - 2] |= (int32_t)((uint32_t)gn << 30);
            --len;
        }

        VERIFY_CHECK(++i < P521_MODINV32_MAX_ITERS);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 1) < 0);
    }

    VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &P521_SIGNED30_ONE, 0) == 0);
    VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &P521_SIGNED30_ONE, -1) == 0 ||
                 p521_modinv32_mul_cmp_30(&f, len, &P521_SIGNED30_ONE, 1) == 0 ||
                 (p521_modinv32_mul_cmp_30(x, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 0) == 0 &&
                  p521_modinv32_mul_cmp_30(&d, P521_MODINV32_LIMBS, &P521_SIGNED30_ONE, 0) == 0 &&
                  p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 1) == 0));

    p521_modinv32_normalize_30(&d, f.v[len - 1], modinfo);
    *x = d;
}

/* Do up to P521_JACOBI32_ITERATIONS of 30 posdivsteps each until f=1.
 * In VERIFY mode use a lower number of iterations near the median (~3*bits/30),
 * so the fallback path is regularly exercised during testing. */
#ifdef VERIFY
#define P521_JACOBI32_ITERATIONS ((3 * P521_FE_BITS) / 30)
#else
#define P521_JACOBI32_ITERATIONS (2 * P521_MODINV32_MAX_ITERS)
#endif

/* Compute the Jacobi symbol of x modulo modinfo->modulus (variable time). gcd(x,modulus) must be 1. */
static int p521_jacobi32_maybe_var(const p521_modinv32_signed30 *x, const p521_modinv32_modinfo *modinfo) {
    /* Start with f=modulus, g=x, eta=-1. */
    p521_modinv32_signed30 f = modinfo->modulus;
    p521_modinv32_signed30 g = *x;
    int j, len = P521_MODINV32_LIMBS;
    int32_t eta = -1; /* eta = -delta; delta is initially 1 */
    int32_t cond, fn, gn;
    int jac = 0;
    int count;

#ifdef VERIFY
    {
        int32_t nonzero = 0;
        /* The input limbs must all be non-negative, and x cannot be 0. */
        for (j = 0; j < P521_MODINV32_LIMBS; ++j) {
            VERIFY_CHECK(g.v[j] >= 0);
            nonzero |= g.v[j];
        }
        VERIFY_CHECK(nonzero != 0);
    }
#endif

    for (count = 0; count < P521_JACOBI32_ITERATIONS; ++count) {
        /* Compute transition matrix and new eta after 30 posdivsteps. */
        p521_modinv32_trans2x2 t;
        eta = p521_modinv32_posdivsteps_30_var(eta, (uint32_t)f.v[0] | ((uint32_t)f.v[1] << 30), (uint32_t)g.v[0] | ((uint32_t)g.v[1] << 30), &t, &jac);
        /* Update f,g using that transition matrix. */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 0) > 0); /* f > 0 */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 0) > 0); /* g > 0 */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 1) < 0);  /* g < modulus */

        p521_modinv32_update_fg_30_var(len, &f, &g, &t);
        /* If the bottom limb of f is 1, there is a chance that f=1. */
        if (f.v[0] == 1) {
            cond = 0;
            /* Check if the other limbs are also 0. */
            for (j = 1; j < len; ++j) {
                cond |= f.v[j];
            }
            /* If so, we're done. When f=1, the Jacobi symbol (g | f)=1. */
            if (cond == 0) return 1 - 2 * (jac & 1);
        }

        /* Determine if len>1 and limb (len-1) of both f and g is 0. */
        fn = f.v[len - 1];
        gn = g.v[len - 1];
        cond = ((int32_t)len - 2) >> 31;
        cond |= fn;
        cond |= gn;
        /* If so, reduce length. */
        if (cond == 0) --len;

        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 0) > 0); /* f > 0 */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 0) > 0); /* g > 0 */
        VERIFY_CHECK(p521_modinv32_mul_cmp_30(&g, len, &modinfo->modulus, 1) < 0);  /* g < modulus */
    }

    /* The loop failed to converge to f=g. Return 0, indicating unknown result. */
    return 0;
}

#endif /* P521_MODINV32_IMPL_H */

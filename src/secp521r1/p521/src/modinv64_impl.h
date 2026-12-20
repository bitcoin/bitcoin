/***********************************************************************
 * Copyright (c) 2020 Peter Dettman                                    *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 **********************************************************************/

#ifndef P521_MODINV64_IMPL_H
#define P521_MODINV64_IMPL_H

#include "int128.h"
#include "modinv64.h"

/* This file implements modular inversion based on the paper "Fast constant-time gcd computation and
 * modular inversion" by Daniel J. Bernstein and Bo-Yin Yang.
 *
 * For an explanation of the algorithm, see doc/safegcd_implementation.md. This file contains an
 * implementation for N=62, using 62-bit signed limbs represented as int64_t.
 */

/* Data type for transition matrices (see section 3 of explanation).
 *
 * t = [ u  v ]
 *     [ q  r ]
 */
typedef struct {
    int64_t u, v, q, r;
} p521_modinv64_trans2x2;

#ifdef VERIFY
/* Helper function to compute the absolute value of an int64_t.
 * (we don't use abs/labs/llabs as it depends on the int sizes). */
static int64_t p521_modinv64_abs(int64_t v) {
    VERIFY_CHECK(v > INT64_MIN);
    if (v < 0) return -v;
    return v;
}

static const p521_modinv64_signed62 P521_SIGNED62_ONE = {{1}};

/* Compute a*factor and put it in r. All but the top limb in r will be in range [0,2^62). */
static void p521_modinv64_mul_62(p521_modinv64_signed62 *r, const p521_modinv64_signed62 *a, int alen, int64_t factor) {
    const uint64_t M62 = UINT64_MAX >> 2;
    secp256k1_int128 c, d;
    int i;
    secp256k1_i128_from_i64(&c, 0);
    for (i = 0; i < P521_MODINV64_LIMBS - 1; ++i) {
        if (i < alen) secp256k1_i128_accum_mul(&c, a->v[i], factor);
        r->v[i] = secp256k1_i128_to_u64(&c) & M62; secp256k1_i128_rshift(&c, 62);
    }
    if (P521_MODINV64_LIMBS - 1 < alen) secp256k1_i128_accum_mul(&c, a->v[P521_MODINV64_LIMBS - 1], factor);
    secp256k1_i128_from_i64(&d, secp256k1_i128_to_i64(&c));
    VERIFY_CHECK(secp256k1_i128_eq_var(&c, &d));
    r->v[P521_MODINV64_LIMBS - 1] = secp256k1_i128_to_i64(&c);
}

/* Return -1 for a<b*factor, 0 for a==b*factor, 1 for a>b*factor. A has alen limbs; b has P521_MODINV64_LIMBS. */
static int p521_modinv64_mul_cmp_62(const p521_modinv64_signed62 *a, int alen, const p521_modinv64_signed62 *b, int64_t factor) {
    int i;
    p521_modinv64_signed62 am, bm;
    p521_modinv64_mul_62(&am, a, alen, 1); /* Normalize all but the top limb of a. */
    p521_modinv64_mul_62(&bm, b, P521_MODINV64_LIMBS, factor);
    for (i = 0; i < P521_MODINV64_LIMBS - 1; ++i) {
        /* Verify that all but the top limb of a and b are normalized. */
        VERIFY_CHECK(am.v[i] >> 62 == 0);
        VERIFY_CHECK(bm.v[i] >> 62 == 0);
    }
    for (i = P521_MODINV64_LIMBS - 1; i >= 0; --i) {
        if (am.v[i] < bm.v[i]) return -1;
        if (am.v[i] > bm.v[i]) return 1;
    }
    return 0;
}

/* Check if the determinant of t is equal to 1 << n. If abs, check if |det t| == 1 << n. */
static int p521_modinv64_det_check_pow2(const p521_modinv64_trans2x2 *t, unsigned int n, int abs) {
    secp256k1_int128 a;
    secp256k1_i128_det(&a, t->u, t->v, t->q, t->r);
    if (secp256k1_i128_check_pow2(&a, n, 1)) return 1;
    if (abs && secp256k1_i128_check_pow2(&a, n, -1)) return 1;
    return 0;
}
#endif

/* Take as input a signed62 number in range (-2*modulus,modulus), and add a multiple of the modulus
 * to it to bring it to range [0,modulus). If sign < 0, the input will also be negated in the
 * process. The input must have limbs in range (-2^62,2^62). The output will have limbs in range
 * [0,2^62). */
static void p521_modinv64_normalize_62(p521_modinv64_signed62 *r, int64_t sign, const p521_modinv64_modinfo *modinfo) {
    const int64_t M62 = (int64_t)(UINT64_MAX >> 2);
    int64_t t[P521_MODINV64_LIMBS];
    int64_t cond_negate;
    volatile int64_t cond_add, vcond_negate;
    int i;

#ifdef VERIFY
    /* Verify that all limbs are in range (-2^62,2^62). */
    for (i = 0; i < P521_MODINV64_LIMBS; ++i) {
        VERIFY_CHECK(r->v[i] >= -M62);
        VERIFY_CHECK(r->v[i] <= M62);
    }
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(r, P521_MODINV64_LIMBS, &modinfo->modulus, -2) > 0); /* r > -2*modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(r, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0); /* r < modulus */
#endif
    for (i = 0; i < P521_MODINV64_LIMBS; ++i) t[i] = r->v[i];

    /* In a first step, add the modulus if the input is negative, and then negate if requested.
     * This brings r from range (-2*modulus,modulus) to range (-modulus,modulus). As all input
     * limbs are in range (-2^62,2^62), this cannot overflow an int64_t. Note that the right
     * shifts below are signed sign-extending shifts (see assumptions.h for tests that that is
     * indeed the behavior of the right shift operator). */
    cond_add = t[P521_MODINV64_LIMBS - 1] >> 63;
    for (i = 0; i < P521_MODINV64_LIMBS; ++i) t[i] += modinfo->modulus.v[i] & cond_add;
    vcond_negate = sign >> 63;
    /* Unsequenced reads to volatile variables are UB, so copy to a non-volatile variable first. */
    cond_negate = vcond_negate;
    for (i = 0; i < P521_MODINV64_LIMBS; ++i) t[i] = (t[i] ^ cond_negate) - cond_negate;
    /* Propagate the top bits, to bring limbs back to range (-2^62,2^62). */
    for (i = 0; i < P521_MODINV64_LIMBS - 1; ++i) { t[i + 1] += t[i] >> 62; t[i] &= M62; }

    /* In a second step add the modulus again if the result is still negative, bringing
     * r to range [0,modulus). */
    cond_add = t[P521_MODINV64_LIMBS - 1] >> 63;
    for (i = 0; i < P521_MODINV64_LIMBS; ++i) t[i] += modinfo->modulus.v[i] & cond_add;
    /* And propagate again. */
    for (i = 0; i < P521_MODINV64_LIMBS - 1; ++i) { t[i + 1] += t[i] >> 62; t[i] &= M62; }

    for (i = 0; i < P521_MODINV64_LIMBS; ++i) {
        r->v[i] = t[i];
        VERIFY_CHECK(t[i] >> 62 == 0);
    }
    secp256k1_memclear_explicit(t, sizeof(t));
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(r, P521_MODINV64_LIMBS, &modinfo->modulus, 0) >= 0); /* r >= 0 */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(r, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0); /* r < modulus */
}

/* Compute the transition matrix and zeta for 59 divsteps (where zeta=-(delta+1/2)).
 * Note that the transformation matrix is scaled by 2^62 and not 2^59.
 *
 * Input:  zeta: initial zeta
 *         f0:   bottom limb of initial f
 *         g0:   bottom limb of initial g
 * Output: t: transition matrix
 * Return: final zeta
 *
 * Implements the divsteps_n_matrix function from the explanation.
 */
static int64_t p521_modinv64_divsteps_59(int64_t zeta, uint64_t f0, uint64_t g0, p521_modinv64_trans2x2 *t) {
    /* u,v,q,r are the elements of the transformation matrix being built up,
     * starting with the identity matrix times 8 (because the caller expects
     * a result scaled by 2^62). Semantically they are signed integers
     * in range [-2^62,2^62], but here represented as unsigned mod 2^64. This
     * permits left shifting (which is UB for negative numbers). The range
     * being inside [-2^63,2^63) means that casting to signed works correctly.
     */
    uint64_t u = 8, v = 0, q = 0, r = 8;
    volatile uint64_t c1, c2;
    uint64_t mask1, mask2, f = f0, g = g0, x, y, z;
    int i;

    for (i = 3; i < 62; ++i) {
        VERIFY_CHECK((f & 1) == 1); /* f must always be odd */
        VERIFY_CHECK((u * f0 + v * g0) == f << i);
        VERIFY_CHECK((q * f0 + r * g0) == g << i);
        /* Compute conditional masks for (zeta < 0) and for (g & 1). */
        c1 = zeta >> 63;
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
        VERIFY_CHECK(zeta >= -(P521_MODINV64_CT_ITERS * 59 + 1) && zeta <= (P521_MODINV64_CT_ITERS * 59 + 1));
    }
    /* Return data in t and return value. */
    t->u = (int64_t)u;
    t->v = (int64_t)v;
    t->q = (int64_t)q;
    t->r = (int64_t)r;

    /* Determinant of 59 divsteps times 8*I is 2^(59 + 6) = 2^65. */
    VERIFY_CHECK(p521_modinv64_det_check_pow2(t, 65, 0));

    return zeta;
}

/* Compute the transition matrix and eta for 62 divsteps (variable time, eta=-delta).
 *
 * Input:  eta: initial eta
 *         f0:  bottom limb of initial f
 *         g0:  bottom limb of initial g
 * Output: t: transition matrix
 * Return: final eta
 *
 * Implements the divsteps_n_matrix_var function from the explanation.
 */
static int64_t p521_modinv64_divsteps_62_var(int64_t eta, uint64_t f0, uint64_t g0, p521_modinv64_trans2x2 *t) {
    /* Transformation matrix; see comments in p521_modinv64_divsteps_62. */
    uint64_t u = 1, v = 0, q = 0, r = 1;
    uint64_t f = f0, g = g0, m;
    uint32_t w;
    int i = 62, limit, zeros;

    for (;;) {
        /* Use a sentinel bit to count zeros only up to i. */
        zeros = secp256k1_ctz64_var(g | (UINT64_MAX << i));
        /* Perform zeros divsteps at once; they all just divide g by two. */
        g >>= zeros;
        u <<= zeros;
        v <<= zeros;
        eta -= zeros;
        i -= zeros;
        /* We're done once we've done 62 divsteps. */
        if (i == 0) break;
        VERIFY_CHECK((f & 1) == 1);
        VERIFY_CHECK((g & 1) == 1);
        VERIFY_CHECK((u * f0 + v * g0) == f << (62 - i));
        VERIFY_CHECK((q * f0 + r * g0) == g << (62 - i));
        /* Bounds on eta that follow from the bounds on iteration count. */
        VERIFY_CHECK(eta >= -(P521_MODINV64_MAX_ITERS * 62 + 1) && eta <= P521_MODINV64_MAX_ITERS * 62 + 1);
        /* If eta is negative, negate it and replace f,g with g,-f. */
        if (eta < 0) {
            uint64_t tmp;
            eta = -eta;
            tmp = f; f = g; g = -tmp;
            tmp = u; u = q; q = -tmp;
            tmp = v; v = r; r = -tmp;
            /* Use a formula to cancel out up to 6 bits of g. Also, no more than i can be cancelled
             * out (as we'd be done before that point), and no more than eta+1 can be done as its
             * sign will flip again once that happens. */
            limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
            VERIFY_CHECK(limit > 0 && limit <= 62);
            /* m is a mask for the bottom min(limit, 6) bits. */
            m = (UINT64_MAX >> (64 - limit)) & 63U;
            /* Find what multiple of f must be added to g to cancel its bottom min(limit, 6)
             * bits. */
            w = (f * g * (f * f - 2)) & m;
        } else {
            /* In this branch, use a simpler formula that only lets us cancel up to 4 bits of g, as
             * eta tends to be smaller here. */
            limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
            VERIFY_CHECK(limit > 0 && limit <= 62);
            /* m is a mask for the bottom min(limit, 4) bits. */
            m = (UINT64_MAX >> (64 - limit)) & 15U;
            /* Find what multiple of f must be added to g to cancel its bottom min(limit, 4)
             * bits. */
            w = f + (((f + 1) & 4) << 1);
            w = (-w * g) & m;
        }
        g += f * w;
        q += u * w;
        r += v * w;
        VERIFY_CHECK((g & m) == 0);
    }
    /* Return data in t and return value. */
    t->u = (int64_t)u;
    t->v = (int64_t)v;
    t->q = (int64_t)q;
    t->r = (int64_t)r;

    /* The determinant of t must be a power of two. This guarantees that multiplication with t
     * does not change the gcd of f and g, apart from adding a power-of-2 factor to it (which
     * will be divided out again). As each divstep's individual matrix has determinant 2, the
     * aggregate of 62 of them will have determinant 2^62. */
    VERIFY_CHECK(p521_modinv64_det_check_pow2(t, 62, 0));

    return eta;
}

/* Compute the transition matrix and eta for 62 posdivsteps (variable time, eta=-delta), and keep
 * track of the Jacobi symbol along the way. f0 and g0 must be f and g mod 2^64 rather than 2^62,
 * because Jacobi tracking requires knowing (f mod 8) rather than just (f mod 2). */
static int64_t p521_modinv64_posdivsteps_62_var(int64_t eta, uint64_t f0, uint64_t g0, p521_modinv64_trans2x2 *t, int *jacp) {
    uint64_t u = 1, v = 0, q = 0, r = 1;
    uint64_t f = f0, g = g0, m;
    uint32_t w;
    int i = 62, limit, zeros;
    int jac = *jacp;

    for (;;) {
        /* Use a sentinel bit to count zeros only up to i. */
        zeros = secp256k1_ctz64_var(g | (UINT64_MAX << i));
        /* Perform zeros divsteps at once; they all just divide g by two. */
        g >>= zeros;
        u <<= zeros;
        v <<= zeros;
        eta -= zeros;
        i -= zeros;
        /* Update the bottom bit of jac: when dividing g by an odd power of 2,
         * if (f mod 8) is 3 or 5, the Jacobi symbol changes sign. */
        jac ^= (int)((uint64_t)zeros & ((f >> 1) ^ (f >> 2)));
        /* We're done once we've done 62 posdivsteps. */
        if (i == 0) break;
        VERIFY_CHECK((f & 1) == 1);
        VERIFY_CHECK((g & 1) == 1);
        VERIFY_CHECK((u * f0 + v * g0) == f << (62 - i));
        VERIFY_CHECK((q * f0 + r * g0) == g << (62 - i));
        /* If eta is negative, negate it and replace f,g with g,f. */
        if (eta < 0) {
            uint64_t tmp;
            eta = -eta;
            tmp = f; f = g; g = tmp;
            tmp = u; u = q; q = tmp;
            tmp = v; v = r; r = tmp;
            /* Update bottom bit of jac: when swapping f and g, the Jacobi symbol changes sign
             * if both f and g are 3 mod 4. */
            jac ^= (int)((f & g) >> 1);
            /* Cancel up to 6 bits of g. */
            limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
            VERIFY_CHECK(limit > 0 && limit <= 62);
            m = (UINT64_MAX >> (64 - limit)) & 63U;
            w = (uint32_t)((f * g * (f * f - 2)) & m);
        } else {
            /* Cancel up to 4 bits of g. */
            limit = ((int)eta + 1) > i ? i : ((int)eta + 1);
            VERIFY_CHECK(limit > 0 && limit <= 62);
            m = (UINT64_MAX >> (64 - limit)) & 15U;
            w = (uint32_t)(f + (((f + 1) & 4) << 1));
            w = (uint32_t)((-(uint64_t)w * g) & m);
        }
        g += f * w;
        q += u * w;
        r += v * w;
        VERIFY_CHECK((g & m) == 0);
    }
    /* Return data in t and return value. */
    t->u = (int64_t)u;
    t->v = (int64_t)v;
    t->q = (int64_t)q;
    t->r = (int64_t)r;

    /* Determinant of 62 posdivsteps is +/- 2^62. */
    VERIFY_CHECK(p521_modinv64_det_check_pow2(t, 62, 1));

    *jacp = jac;
    return eta;
}

/* Compute (t/2^62) * [d, e] mod modulus, where t is a transition matrix scaled by 2^62.
 *
 * On input and output, d and e are in range (-2*modulus,modulus). All output limbs will be in range
 * (-2^62,2^62).
 *
 * This implements the update_de function from the explanation.
 */
static void p521_modinv64_update_de_62(p521_modinv64_signed62 *d, p521_modinv64_signed62 *e, const p521_modinv64_trans2x2 *t, const p521_modinv64_modinfo* modinfo) {
    const uint64_t M62 = UINT64_MAX >> 2;
    const int64_t u = t->u, v = t->v, q = t->q, r = t->r;
    int64_t md, me, sd, se, di, ei;
    secp256k1_int128 cd, ce;
    int i;
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(d, P521_MODINV64_LIMBS, &modinfo->modulus, -2) > 0); /* d > -2*modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(d, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);  /* d <    modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(e, P521_MODINV64_LIMBS, &modinfo->modulus, -2) > 0); /* e > -2*modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(e, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);  /* e <    modulus */
    VERIFY_CHECK(p521_modinv64_abs(u) <= (((int64_t)1 << 62) - p521_modinv64_abs(v))); /* |u|+|v| <= 2^62 */
    VERIFY_CHECK(p521_modinv64_abs(q) <= (((int64_t)1 << 62) - p521_modinv64_abs(r))); /* |q|+|r| <= 2^62 */

    /* [md,me] start as zero; plus [u,q] if d is negative; plus [v,r] if e is negative. */
    sd = d->v[P521_MODINV64_LIMBS - 1] >> 63;
    se = e->v[P521_MODINV64_LIMBS - 1] >> 63;
    md = (u & sd) + (v & se);
    me = (q & sd) + (r & se);
    /* Begin computing t*[d,e]. */
    di = d->v[0];
    ei = e->v[0];
    secp256k1_i128_mul(&cd, u, di);
    secp256k1_i128_accum_mul(&cd, v, ei);
    secp256k1_i128_mul(&ce, q, di);
    secp256k1_i128_accum_mul(&ce, r, ei);
    /* Correct md,me so that t*[d,e]+modulus*[md,me] has 62 zero bottom bits. */
    md -= (modinfo->modulus_inv62 * secp256k1_i128_to_u64(&cd) + md) & M62;
    me -= (modinfo->modulus_inv62 * secp256k1_i128_to_u64(&ce) + me) & M62;
    /* Update the beginning of computation for t*[d,e]+modulus*[md,me] now md,me are known. */
    secp256k1_i128_accum_mul(&cd, modinfo->modulus.v[0], md);
    secp256k1_i128_accum_mul(&ce, modinfo->modulus.v[0], me);
    /* Verify that the low 62 bits of the computation are indeed zero, and then throw them away. */
    VERIFY_CHECK((secp256k1_i128_to_u64(&cd) & M62) == 0); secp256k1_i128_rshift(&cd, 62);
    VERIFY_CHECK((secp256k1_i128_to_u64(&ce) & M62) == 0); secp256k1_i128_rshift(&ce, 62);
    /* Compute limb i of t*[d,e]+modulus*[md,me], and store it as output limb i-1 (= down shift). */
    for (i = 1; i < P521_MODINV64_LIMBS; ++i) {
        di = d->v[i];
        ei = e->v[i];
        secp256k1_i128_accum_mul(&cd, u, di);
        secp256k1_i128_accum_mul(&cd, v, ei);
        secp256k1_i128_accum_mul(&ce, q, di);
        secp256k1_i128_accum_mul(&ce, r, ei);
        secp256k1_i128_accum_mul(&cd, modinfo->modulus.v[i], md);
        secp256k1_i128_accum_mul(&ce, modinfo->modulus.v[i], me);
        d->v[i - 1] = secp256k1_i128_to_u64(&cd) & M62; secp256k1_i128_rshift(&cd, 62);
        e->v[i - 1] = secp256k1_i128_to_u64(&ce) & M62; secp256k1_i128_rshift(&ce, 62);
    }
    /* What remains is the top limb of t*[d,e]+modulus*[md,me]. */
    d->v[P521_MODINV64_LIMBS - 1] = secp256k1_i128_to_i64(&cd);
    e->v[P521_MODINV64_LIMBS - 1] = secp256k1_i128_to_i64(&ce);

    VERIFY_CHECK(p521_modinv64_mul_cmp_62(d, P521_MODINV64_LIMBS, &modinfo->modulus, -2) > 0); /* d > -2*modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(d, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);  /* d <    modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(e, P521_MODINV64_LIMBS, &modinfo->modulus, -2) > 0); /* e > -2*modulus */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(e, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);  /* e <    modulus */
}

/* Compute (t/2^62) * [f, g], where t is a transition matrix for 62 divsteps.
 *
 * Version that operates on a variable number of limbs in f and g.
 *
 * This implements the update_fg function from the explanation.
 */
static void p521_modinv64_update_fg_62_var(int len, p521_modinv64_signed62 *f, p521_modinv64_signed62 *g, const p521_modinv64_trans2x2 *t) {
    const uint64_t M62 = UINT64_MAX >> 2;
    const int64_t u = t->u, v = t->v, q = t->q, r = t->r;
    int64_t fi, gi;
    secp256k1_int128 cf, cg;
    int i;
    VERIFY_CHECK(len > 0);
    /* Start computing t*[f,g]. */
    fi = f->v[0];
    gi = g->v[0];
    secp256k1_i128_mul(&cf, u, fi);
    secp256k1_i128_accum_mul(&cf, v, gi);
    secp256k1_i128_mul(&cg, q, fi);
    secp256k1_i128_accum_mul(&cg, r, gi);
    /* Verify that the bottom 62 bits of the result are zero, and then throw them away. */
    VERIFY_CHECK((secp256k1_i128_to_u64(&cf) & M62) == 0); secp256k1_i128_rshift(&cf, 62);
    VERIFY_CHECK((secp256k1_i128_to_u64(&cg) & M62) == 0); secp256k1_i128_rshift(&cg, 62);
    /* Now iteratively compute limb i=1..len of t*[f,g], and store them in output limb i-1 (shifting
     * down by 62 bits). */
    for (i = 1; i < len; ++i) {
        fi = f->v[i];
        gi = g->v[i];
        secp256k1_i128_accum_mul(&cf, u, fi);
        secp256k1_i128_accum_mul(&cf, v, gi);
        secp256k1_i128_accum_mul(&cg, q, fi);
        secp256k1_i128_accum_mul(&cg, r, gi);
        f->v[i - 1] = secp256k1_i128_to_u64(&cf) & M62; secp256k1_i128_rshift(&cf, 62);
        g->v[i - 1] = secp256k1_i128_to_u64(&cg) & M62; secp256k1_i128_rshift(&cg, 62);
    }
    /* What remains is limb (len) of t*[f,g]; store it as output limb (len-1). */
    f->v[len - 1] = secp256k1_i128_to_i64(&cf);
    g->v[len - 1] = secp256k1_i128_to_i64(&cg);
}

/* Compute (t/2^62) * [f, g], where t is a transition matrix scaled by 2^62.
 * Fixed-length constant-time version over P521_MODINV64_LIMBS limbs. */
static void p521_modinv64_update_fg_62(p521_modinv64_signed62 *f, p521_modinv64_signed62 *g, const p521_modinv64_trans2x2 *t) {
    const uint64_t M62 = UINT64_MAX >> 2;
    const int64_t u = t->u, v = t->v, q = t->q, r = t->r;
    int64_t fi, gi;
    secp256k1_int128 cf, cg;
    int i;
    fi = f->v[0];
    gi = g->v[0];
    secp256k1_i128_mul(&cf, u, fi);
    secp256k1_i128_accum_mul(&cf, v, gi);
    secp256k1_i128_mul(&cg, q, fi);
    secp256k1_i128_accum_mul(&cg, r, gi);
    VERIFY_CHECK((secp256k1_i128_to_u64(&cf) & M62) == 0); secp256k1_i128_rshift(&cf, 62);
    VERIFY_CHECK((secp256k1_i128_to_u64(&cg) & M62) == 0); secp256k1_i128_rshift(&cg, 62);
    for (i = 1; i < P521_MODINV64_LIMBS; ++i) {
        fi = f->v[i];
        gi = g->v[i];
        secp256k1_i128_accum_mul(&cf, u, fi);
        secp256k1_i128_accum_mul(&cf, v, gi);
        secp256k1_i128_accum_mul(&cg, q, fi);
        secp256k1_i128_accum_mul(&cg, r, gi);
        f->v[i - 1] = secp256k1_i128_to_u64(&cf) & M62; secp256k1_i128_rshift(&cf, 62);
        g->v[i - 1] = secp256k1_i128_to_u64(&cg) & M62; secp256k1_i128_rshift(&cg, 62);
    }
    f->v[P521_MODINV64_LIMBS - 1] = secp256k1_i128_to_i64(&cf);
    g->v[P521_MODINV64_LIMBS - 1] = secp256k1_i128_to_i64(&cg);
}

/* Compute the inverse of x modulo modinfo->modulus, and replace x with it (constant time in x). */
static void p521_modinv64(p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo) {
    /* Start with d=0, e=1, f=modulus, g=x, zeta=-1. */
    p521_modinv64_signed62 d = {{0}};
    p521_modinv64_signed62 e = {{1}};
    p521_modinv64_signed62 f = modinfo->modulus;
    p521_modinv64_signed62 g = *x;
    p521_modinv64_trans2x2 t;
    int i;
    int64_t zeta = -1; /* zeta = -(delta+1/2); delta starts at 1/2. */

    /* Do P521_MODINV64_CT_ITERS iterations of 59 divsteps each. */
    for (i = 0; i < P521_MODINV64_CT_ITERS; ++i) {
        zeta = p521_modinv64_divsteps_59(zeta, (uint64_t)f.v[0], (uint64_t)g.v[0], &t);
        p521_modinv64_update_de_62(&d, &e, &t, modinfo);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, P521_MODINV64_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);

        p521_modinv64_update_fg_62(&f, &g, &t);

        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &modinfo->modulus, 1) <= 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, P521_MODINV64_LIMBS, &modinfo->modulus, -1) > 0);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, P521_MODINV64_LIMBS, &modinfo->modulus, 1) < 0);
    }

    /* g == 0 */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 0) == 0);
    /* |f| == 1, or (x == 0 and d == 0 and f == modulus) */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, -1) == 0 ||
                 p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 1) == 0 ||
                 (p521_modinv64_mul_cmp_62(x, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 0) == 0 &&
                  p521_modinv64_mul_cmp_62(&d, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 0) == 0 &&
                  p521_modinv64_mul_cmp_62(&f, P521_MODINV64_LIMBS, &modinfo->modulus, 1) == 0));

    p521_modinv64_normalize_62(&d, f.v[P521_MODINV64_LIMBS - 1], modinfo);
    *x = d;
    secp256k1_memclear_explicit(&d, sizeof(d));
    secp256k1_memclear_explicit(&e, sizeof(e));
    secp256k1_memclear_explicit(&f, sizeof(f));
    secp256k1_memclear_explicit(&g, sizeof(g));
    secp256k1_memclear_explicit(&t, sizeof(t));
}

/* Compute the inverse of x modulo modinfo->modulus, and replace x with it (variable time). */
static void p521_modinv64_var(p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo) {
    /* Start with d=0, e=1, f=modulus, g=x, eta=-1. */
    p521_modinv64_signed62 d = {{0}};
    p521_modinv64_signed62 e = {{1}};
    p521_modinv64_signed62 f = modinfo->modulus;
    p521_modinv64_signed62 g = *x;
#ifdef VERIFY
    int i = 0;
#endif
    int j, len = P521_MODINV64_LIMBS;
    int64_t eta = -1; /* eta = -delta; delta is initially 1 */
    int64_t cond, fn, gn;

    /* Do iterations of 62 divsteps each until g=0. */
    while (1) {
        /* Compute transition matrix and new eta after 62 divsteps. */
        p521_modinv64_trans2x2 t;
        eta = p521_modinv64_divsteps_62_var(eta, f.v[0], g.v[0], &t);
        /* Update d,e using that transition matrix. */
        p521_modinv64_update_de_62(&d, &e, &t, modinfo);
        /* Update f,g using that transition matrix. */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, -1) > 0); /* f > -modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, -1) > 0); /* g > -modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 1) < 0);  /* g <  modulus */

        p521_modinv64_update_fg_62_var(len, &f, &g, &t);
        /* If the bottom limb of g is zero, there is a chance that g=0. */
        if (g.v[0] == 0) {
            cond = 0;
            /* Check if the other limbs are also 0. */
            for (j = 1; j < len; ++j) {
                cond |= g.v[j];
            }
            /* If so, we're done. */
            if (cond == 0) break;
        }

        /* Determine if len>1 and limb (len-1) of both f and g is 0 or -1. */
        fn = f.v[len - 1];
        gn = g.v[len - 1];
        cond = ((int64_t)len - 2) >> 63;
        cond |= fn ^ (fn >> 63);
        cond |= gn ^ (gn >> 63);
        /* If so, reduce length, propagating the sign of f and g's top limb into the one below. */
        if (cond == 0) {
            f.v[len - 2] |= (uint64_t)fn << 62;
            g.v[len - 2] |= (uint64_t)gn << 62;
            --len;
        }

        VERIFY_CHECK(++i < P521_MODINV64_MAX_ITERS);
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, -1) > 0); /* f > -modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, -1) > 0); /* g > -modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 1) < 0);  /* g <  modulus */
    }

    /* At this point g is 0 and (if g was not originally 0) f must now equal +/- GCD of
     * the initial f, g values i.e. +/- 1, and d now contains +/- the modular inverse. */

    /* g == 0 */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &P521_SIGNED62_ONE, 0) == 0);
    /* |f| == 1, or (x == 0 and d == 0 and f == modulus) */
    VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &P521_SIGNED62_ONE, -1) == 0 ||
                 p521_modinv64_mul_cmp_62(&f, len, &P521_SIGNED62_ONE, 1) == 0 ||
                 (p521_modinv64_mul_cmp_62(x, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 0) == 0 &&
                  p521_modinv64_mul_cmp_62(&d, P521_MODINV64_LIMBS, &P521_SIGNED62_ONE, 0) == 0 &&
                  p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 1) == 0));

    /* Optionally negate d, normalize to [0,modulus), and return it. */
    p521_modinv64_normalize_62(&d, f.v[len - 1], modinfo);
    *x = d;
}

/* Do up to P521_JACOBI64_ITERATIONS of 62 posdivsteps each until f=1.
 * In VERIFY mode use a lower number of iterations near the median (~3*bits/62),
 * so the fallback path is regularly exercised during testing. */
#ifdef VERIFY
#define P521_JACOBI64_ITERATIONS ((3 * P521_FE_BITS) / 62)
#else
#define P521_JACOBI64_ITERATIONS (2 * P521_MODINV64_MAX_ITERS + 1)
#endif

/* Compute the Jacobi symbol of x modulo modinfo->modulus (variable time). gcd(x,modulus) must be 1. */
static int p521_jacobi64_maybe_var(const p521_modinv64_signed62 *x, const p521_modinv64_modinfo *modinfo) {
    /* Start with f=modulus, g=x, eta=-1. */
    p521_modinv64_signed62 f = modinfo->modulus;
    p521_modinv64_signed62 g = *x;
    int j, len = P521_MODINV64_LIMBS;
    int64_t eta = -1; /* eta = -delta; delta is initially 1 */
    int64_t cond, fn, gn;
    int jac = 0;
    int count;

#ifdef VERIFY
    {
        int64_t nonzero = 0;
        /* The input limbs must all be non-negative, and x cannot be 0. */
        for (j = 0; j < P521_MODINV64_LIMBS; ++j) {
            VERIFY_CHECK(g.v[j] >= 0);
            nonzero |= g.v[j];
        }
        VERIFY_CHECK(nonzero != 0);
    }
#endif

    for (count = 0; count < P521_JACOBI64_ITERATIONS; ++count) {
        /* Compute transition matrix and new eta after 62 posdivsteps. */
        p521_modinv64_trans2x2 t;
        eta = p521_modinv64_posdivsteps_62_var(eta, (uint64_t)f.v[0] | ((uint64_t)f.v[1] << 62), (uint64_t)g.v[0] | ((uint64_t)g.v[1] << 62), &t, &jac);
        /* Update f,g using that transition matrix. */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 0) > 0); /* f > 0 */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 0) > 0); /* g > 0 */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 1) < 0);  /* g < modulus */

        p521_modinv64_update_fg_62_var(len, &f, &g, &t);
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
        cond = ((int64_t)len - 2) >> 63;
        cond |= fn;
        cond |= gn;
        /* If so, reduce length. */
        if (cond == 0) --len;

        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 0) > 0); /* f > 0 */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&f, len, &modinfo->modulus, 1) <= 0); /* f <= modulus */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 0) > 0); /* g > 0 */
        VERIFY_CHECK(p521_modinv64_mul_cmp_62(&g, len, &modinfo->modulus, 1) < 0);  /* g < modulus */
    }

    /* The loop failed to converge to f=g. Return 0, indicating unknown result. */
    return 0;
}

#endif /* P521_MODINV64_IMPL_H */

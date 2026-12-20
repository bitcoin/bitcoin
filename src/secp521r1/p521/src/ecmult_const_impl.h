/***********************************************************************
 * Copyright (c) 2015, 2022 Pieter Wuille, Andrew Poelstra             *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_CONST_IMPL_H
#define P521_ECMULT_CONST_IMPL_H

#include "scalar.h"
#include "group.h"
#include "ecmult_const.h"
#include "ecmult_impl.h"

/* Constant-time signed-digit fixed-window multiplication (Hamburg 2012):
 * For group size g, l = groups * g >= bitlen(n):
 *   s = (q + (2^l - 1)) / 2 (mod n)
 *   sum_{i=0}^{l-1} (2*s_i - 1) * 2^i = 2*s - (2^l - 1) == q (mod n).
 * Works for all q in [0, n-1] including q == 0, constant-time in q. */
#if defined(EXHAUSTIVE_TEST_ORDER)
#  if EXHAUSTIVE_TEST_ORDER == 61
#    define P521_CONST_GROUP_SIZE 4
#    define P521_CONST_GROUPS 2
#  elif EXHAUSTIVE_TEST_ORDER == 17
#    define P521_CONST_GROUP_SIZE 3
#    define P521_CONST_GROUPS 2
#  elif EXHAUSTIVE_TEST_ORDER == 7
#    define P521_CONST_GROUP_SIZE 2
#    define P521_CONST_GROUPS 2
#  else
#    error "Unknown EXHAUSTIVE_TEST_ORDER"
#  endif
#else
#  define P521_CONST_GROUP_SIZE 5
#  define P521_CONST_GROUPS 105 /* 105 * 5 = 525 >= 521 */
#endif

#define P521_CONST_BITS (P521_CONST_GROUPS * P521_CONST_GROUP_SIZE)
#define P521_CONST_TABLE_SIZE (1 << (P521_CONST_GROUP_SIZE - 1))

static void p521_ecmult_const_table_get(p521_ge *r, const p521_ge *pre, unsigned int bits) {
    unsigned int m;
    volatile unsigned int negative = (bits >> (P521_CONST_GROUP_SIZE - 1)) ^ 1U;
    unsigned int index = ((0U - negative) ^ bits) & (unsigned int)(P521_CONST_TABLE_SIZE - 1);
    p521_fe neg_y;

    VERIFY_CHECK(bits < (1U << P521_CONST_GROUP_SIZE));
    VERIFY_CHECK(index < (unsigned int)P521_CONST_TABLE_SIZE);

    p521_ge_set_xy(r, &pre[0].x, &pre[0].y);
    for (m = 1; m < (unsigned int)P521_CONST_TABLE_SIZE; m++) {
        p521_fe_cmov(&r->x, &pre[m].x, (int)(m == index));
        p521_fe_cmov(&r->y, &pre[m].y, (int)(m == index));
    }
    p521_fe_negate(&neg_y, &r->y, 1);
    p521_fe_cmov(&r->y, &neg_y, (int)negative);
    p521_fe_clear(&neg_y);
}

static void p521_ecmult_const(p521_gej *r, const p521_ge *a, const p521_scalar *q) {
    p521_scalar k_off, s;
    p521_ge pre[P521_CONST_TABLE_SIZE];
    p521_fe zr[P521_CONST_TABLE_SIZE];
    p521_fe globalz, zinv;
    p521_gej aj;
    p521_ge tmp;
    int group, i;

    P521_GE_VERIFY(a);
    P521_SCALAR_VERIFY(q);

    if (p521_ge_is_infinity(a)) {
        p521_gej_set_infinity(r);
        return;
    }

    /* Build true-affine odd multiples table [1*a, 3*a, ..., (2^g - 1)*a].
     * Variable time in public base point a; constant time in secret scalar q
     * (uses CT fe_inv and fixed-shape cmov scans so no q-dependent branches occur). */
    p521_gej_set_ge(&aj, a);
    p521_ecmult_odd_multiples_table(P521_CONST_TABLE_SIZE, pre, zr, &globalz, &aj);
    p521_ge_table_set_globalz(P521_CONST_TABLE_SIZE, pre, zr);
    p521_fe_inv(&zinv, &globalz);
    p521_ecmult_table_apply_zinv(P521_CONST_TABLE_SIZE, pre, &zinv);

    /* Compute k_off = 2^P521_CONST_BITS - 1 (mod n), s = (q + k_off) / 2 (mod n). */
    k_off = p521_scalar_one;
    for (i = 0; i < P521_CONST_BITS; i++) {
        p521_scalar_add(&k_off, &k_off, &k_off);
    }
    {
        p521_scalar neg_one;
        p521_scalar_negate(&neg_one, &p521_scalar_one);
        p521_scalar_add(&k_off, &k_off, &neg_one);
    }
    p521_scalar_add(&s, q, &k_off);
    p521_scalar_half(&s, &s);

    /* Process groups from MSB down to LSB. */
    group = P521_CONST_GROUPS - 1;
    {
        unsigned int bits = p521_scalar_get_bits_limb32(&s, (unsigned int)(group * P521_CONST_GROUP_SIZE), P521_CONST_GROUP_SIZE);
        p521_ecmult_const_table_get(&tmp, pre, bits);
        p521_gej_set_ge(r, &tmp);
    }
    while (group-- > 0) {
        unsigned int bits;
        for (i = 0; i < P521_CONST_GROUP_SIZE; i++) {
            p521_gej_double(r, r);
        }
        bits = p521_scalar_get_bits_limb32(&s, (unsigned int)(group * P521_CONST_GROUP_SIZE), P521_CONST_GROUP_SIZE);
        p521_ecmult_const_table_get(&tmp, pre, bits);
        p521_gej_add_ge(r, r, &tmp);
    }

    p521_scalar_clear(&s);
    p521_scalar_clear(&k_off);
    p521_ge_clear(&tmp);
    p521_gej_clear(&aj);
    p521_fe_clear(&globalz);
    p521_fe_clear(&zinv);
    secp256k1_memclear_explicit(pre, sizeof(pre));
    secp256k1_memclear_explicit(zr, sizeof(zr));
}

#endif /* P521_ECMULT_CONST_IMPL_H */

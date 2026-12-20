/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_FIELD_H
#define P521_FIELD_H

#include "util.h"
#include "curves/secp521r1.h"

/* Generic interface for p521_fe representing elements of F_p where
 * p = 2^521 - 1 (NIST P-521 / secp521r1).
 *
 * Properties tracked in VERIFY mode:
 * - magnitude: integer in [0, 32]
 * - normalized: 0 or 1; normalized == 1 implies magnitude <= 1 and value < p.
 */
#ifdef VERIFY
#  define P521_FE_VERIFY_FIELDS \
    int magnitude; \
    int normalized;
#else
#  define P521_FE_VERIFY_FIELDS
#endif

#if defined(SECP256K1_WIDEMUL_INT128)
#include "field_9x58.h"
#elif defined(SECP256K1_WIDEMUL_INT64)
#include "field_21x25.h"
#else
#error "Please select wide multiplication implementation"
#endif

#ifdef VERIFY
#define P521_FE_VERIFY_CONST , 1, 1
#define P521_FE_VERIFY_CONST_ZERO , 0, 1
#else
#define P521_FE_VERIFY_CONST
#define P521_FE_VERIFY_CONST_ZERO
#endif

#define P521_FE_CONST(limbs) {limbs P521_FE_VERIFY_CONST}
#define P521_FE_CONST_ZERO {{0} P521_FE_VERIFY_CONST_ZERO}

static const p521_fe p521_fe_one = P521_FE_CONST({1});

#ifndef VERIFY
#  define p521_fe_normalize p521_fe_impl_normalize
#  define p521_fe_normalize_weak p521_fe_impl_normalize_weak
#  define p521_fe_normalize_var p521_fe_impl_normalize_var
#  define p521_fe_normalizes_to_zero p521_fe_impl_normalizes_to_zero
#  define p521_fe_normalizes_to_zero_var p521_fe_impl_normalizes_to_zero_var
#  define p521_fe_set_int_unchecked p521_fe_impl_set_int
#  define p521_fe_is_zero p521_fe_impl_is_zero
#  define p521_fe_is_odd p521_fe_impl_is_odd
#  define p521_fe_cmp_var p521_fe_impl_cmp_var
#  define p521_fe_set_bytes_mod p521_fe_impl_set_bytes_mod
#  define p521_fe_set_bytes_limit p521_fe_impl_set_bytes_limit
#  define p521_fe_get_bytes p521_fe_impl_get_bytes
#  define p521_fe_negate_unchecked p521_fe_impl_negate_unchecked
#  define p521_fe_sub_unchecked p521_fe_impl_sub_unchecked
#  define p521_fe_sub2_unchecked p521_fe_impl_sub2_unchecked
#  define p521_fe_mul_int_unchecked p521_fe_impl_mul_int_unchecked
#  define p521_fe_add p521_fe_impl_add
#  define p521_fe_mul p521_fe_impl_mul
#  define p521_fe_sqr p521_fe_impl_sqr
#  define p521_fe_cmov p521_fe_impl_cmov
#  define p521_fe_to_storage p521_fe_impl_to_storage
#  define p521_fe_from_storage p521_fe_impl_from_storage
#  define p521_fe_inv p521_fe_impl_inv
#  define p521_fe_inv_var p521_fe_impl_inv_var
#  define p521_fe_get_bounds p521_fe_impl_get_bounds
#  define p521_fe_half p521_fe_impl_half
#  define p521_fe_add_int p521_fe_impl_add_int
#  define p521_fe_is_square_var p521_fe_impl_is_square_var
#endif

static void p521_fe_normalize(p521_fe *r);
static void p521_fe_normalize_weak(p521_fe *r);
static void p521_fe_normalize_var(p521_fe *r);
static int p521_fe_normalizes_to_zero(const p521_fe *r);
static int p521_fe_normalizes_to_zero_var(const p521_fe *r);

#define p521_fe_set_int(r, a) ASSERT_INT_CONST_AND_DO(a, p521_fe_set_int_unchecked(r, a))
static void p521_fe_set_int_unchecked(p521_fe *r, int a);
static void p521_fe_clear(p521_fe *a);
static int p521_fe_is_zero(const p521_fe *a);
static int p521_fe_is_odd(const p521_fe *a);
static int p521_fe_equal(const p521_fe *a, const p521_fe *b);
static int p521_fe_cmp_var(const p521_fe *a, const p521_fe *b);

static void p521_fe_set_bytes_mod(p521_fe *r, const unsigned char *a);
static int p521_fe_set_bytes_limit(p521_fe *r, const unsigned char *a);
static void p521_fe_get_bytes(unsigned char *r, const p521_fe *a);

#define p521_fe_negate(r, a, m) ASSERT_INT_CONST_AND_DO(m, p521_fe_negate_unchecked(r, a, m))
static void p521_fe_negate_unchecked(p521_fe *r, const p521_fe *a, int m);

#define p521_fe_sub(r, a, b, m) ASSERT_INT_CONST_AND_DO(m, p521_fe_sub_unchecked(r, a, b, m))
static void p521_fe_sub_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m);

#define p521_fe_sub2(r, a, b, m) ASSERT_INT_CONST_AND_DO(m, p521_fe_sub2_unchecked(r, a, b, m))
static void p521_fe_sub2_unchecked(p521_fe *r, const p521_fe *a, const p521_fe *b, int m);

#define p521_fe_mul_int(r, a) ASSERT_INT_CONST_AND_DO(a, p521_fe_mul_int_unchecked(r, a))
static void p521_fe_mul_int_unchecked(p521_fe *r, int a);

static void p521_fe_add(p521_fe *r, const p521_fe *a);
static void p521_fe_mul(p521_fe *r, const p521_fe *a, const p521_fe * SECP256K1_RESTRICT b);
static void p521_fe_sqr(p521_fe *r, const p521_fe *a);
static int p521_fe_sqrt(p521_fe * SECP256K1_RESTRICT r, const p521_fe * SECP256K1_RESTRICT a);
static void p521_fe_inv(p521_fe *r, const p521_fe *a);
static void p521_fe_inv_var(p521_fe *r, const p521_fe *a);
static int p521_fe_is_square_var(const p521_fe *x);
static void p521_fe_to_storage(p521_fe_storage *r, const p521_fe *a);
static void p521_fe_from_storage(p521_fe *r, const p521_fe_storage *a);
static void p521_fe_storage_cmov(p521_fe_storage *r, const p521_fe_storage *a, int flag);
static void p521_fe_cmov(p521_fe *r, const p521_fe *a, int flag);
static void p521_fe_half(p521_fe *r);
static void p521_fe_get_bounds(p521_fe *r, int m);
static void p521_fe_add_int(p521_fe *r, int a);

#define P521_FE_VERIFY(a) p521_fe_verify(a)
#define P521_FE_VERIFY_MAGNITUDE(a, m) p521_fe_verify_magnitude(a, m)
static void p521_fe_verify(const p521_fe *a);
static void p521_fe_verify_magnitude(const p521_fe *a, int m);

#endif /* P521_FIELD_H */

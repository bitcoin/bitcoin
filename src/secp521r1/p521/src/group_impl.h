/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_GROUP_IMPL_H
#define P521_GROUP_IMPL_H

#include <string.h>

#include "field.h"
#include "group.h"
#include "util.h"

#if defined(EXHAUSTIVE_TEST_ORDER)
#include "curves/p521_exhaustive_groups.h"
static const p521_fe p521_const_b = P521_FE_CONST(P521_EXHAUSTIVE_B_LIMBS);
static const p521_ge p521_ge_const_g = {
    P521_FE_CONST(P521_EXHAUSTIVE_GX_LIMBS),
    P521_FE_CONST(P521_EXHAUSTIVE_GY_LIMBS),
    0
};
#else
static const p521_fe p521_const_b = P521_FE_CONST(P521_B_LIMBS);
static const p521_ge p521_ge_const_g = {
    P521_FE_CONST(P521_GX_LIMBS),
    P521_FE_CONST(P521_GY_LIMBS),
    0
};
#endif

#ifdef VERIFY
static void p521_ge_verify(const p521_ge *a) {
    P521_FE_VERIFY(&a->x);
    P521_FE_VERIFY(&a->y);
    P521_FE_VERIFY_MAGNITUDE(&a->x, P521_GE_X_MAGNITUDE_MAX);
    P521_FE_VERIFY_MAGNITUDE(&a->y, P521_GE_Y_MAGNITUDE_MAX);
    VERIFY_CHECK(a->infinity == 0 || a->infinity == 1);
}

static void p521_gej_verify(const p521_gej *a) {
    P521_FE_VERIFY(&a->x);
    P521_FE_VERIFY(&a->y);
    P521_FE_VERIFY(&a->z);
    P521_FE_VERIFY_MAGNITUDE(&a->x, P521_GEJ_X_MAGNITUDE_MAX);
    P521_FE_VERIFY_MAGNITUDE(&a->y, P521_GEJ_Y_MAGNITUDE_MAX);
    P521_FE_VERIFY_MAGNITUDE(&a->z, P521_GEJ_Z_MAGNITUDE_MAX);
    VERIFY_CHECK(a->infinity == 0 || a->infinity == 1);
}
#endif

SECP256K1_INLINE static void p521_ge_impl_set_gej_zinv(p521_ge *r, const p521_gej *a, const p521_fe *zi) {
    p521_fe zi2, zi3;
    VERIFY_CHECK(!a->infinity);
    p521_fe_sqr(&zi2, zi);
    p521_fe_mul(&zi3, &zi2, zi);
    p521_fe_mul(&r->x, &a->x, &zi2);
    p521_fe_mul(&r->y, &a->y, &zi3);
    r->infinity = 0;
}
static void p521_ge_set_gej_zinv(p521_ge *r, const p521_gej *a, const p521_fe *zi) {
    P521_GEJ_VERIFY(a); P521_FE_VERIFY(zi);
    p521_ge_impl_set_gej_zinv(r, a, zi);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_impl_set_ge_zinv(p521_ge *r, const p521_ge *a, const p521_fe *zi) {
    p521_fe zi2, zi3;
    VERIFY_CHECK(!a->infinity);
    p521_fe_sqr(&zi2, zi);
    p521_fe_mul(&zi3, &zi2, zi);
    p521_fe_mul(&r->x, &a->x, &zi2);
    p521_fe_mul(&r->y, &a->y, &zi3);
    r->infinity = 0;
}
static void p521_ge_set_ge_zinv(p521_ge *r, const p521_ge *a, const p521_fe *zi) {
    P521_GE_VERIFY(a); P521_FE_VERIFY(zi);
    p521_ge_impl_set_ge_zinv(r, a, zi);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_impl_set_xy(p521_ge *r, const p521_fe *x, const p521_fe *y) {
    r->infinity = 0;
    r->x = *x;
    r->y = *y;
}
static void p521_ge_set_xy(p521_ge *r, const p521_fe *x, const p521_fe *y) {
    P521_FE_VERIFY(x); P521_FE_VERIFY(y);
    p521_ge_impl_set_xy(r, x, y);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static int p521_ge_impl_is_infinity(const p521_ge *a) {
    return a->infinity;
}
static int p521_ge_is_infinity(const p521_ge *a) {
    P521_GE_VERIFY(a);
    return p521_ge_impl_is_infinity(a);
}

SECP256K1_INLINE static void p521_ge_impl_neg(p521_ge *r, const p521_ge *a) {
    *r = *a;
    p521_fe_normalize_weak(&r->y);
    p521_fe_negate(&r->y, &r->y, 1);
}
static void p521_ge_neg(p521_ge *r, const p521_ge *a) {
    P521_GE_VERIFY(a);
    p521_ge_impl_neg(r, a);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_impl_set_gej(p521_ge *r, p521_gej *a) {
    p521_fe z2, z3;
    r->infinity = a->infinity;
    p521_fe_inv(&a->z, &a->z);
    p521_fe_sqr(&z2, &a->z);
    p521_fe_mul(&z3, &a->z, &z2);
    p521_fe_mul(&a->x, &a->x, &z2);
    p521_fe_mul(&a->y, &a->y, &z3);
    p521_fe_set_int(&a->z, 1);
    r->x = a->x;
    r->y = a->y;
}
static void p521_ge_set_gej(p521_ge *r, p521_gej *a) {
    P521_GEJ_VERIFY(a);
    p521_ge_impl_set_gej(r, a);
    P521_GEJ_VERIFY(a); P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_impl_set_gej_var(p521_ge *r, p521_gej *a) {
    p521_fe z2, z3;
    if (p521_gej_is_infinity(a)) {
        p521_ge_set_infinity(r);
        return;
    }
    r->infinity = 0;
    p521_fe_inv_var(&a->z, &a->z);
    p521_fe_sqr(&z2, &a->z);
    p521_fe_mul(&z3, &a->z, &z2);
    p521_fe_mul(&a->x, &a->x, &z2);
    p521_fe_mul(&a->y, &a->y, &z3);
    p521_fe_set_int(&a->z, 1);
    p521_ge_set_xy(r, &a->x, &a->y);
}
static void p521_ge_set_gej_var(p521_ge *r, p521_gej *a) {
    P521_GEJ_VERIFY(a);
    p521_ge_impl_set_gej_var(r, a);
    P521_GEJ_VERIFY(a); P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_impl_set_all_gej(p521_ge *r, const p521_gej *a, size_t len) {
    p521_fe u;
    size_t i;
    if (len == 0) return;

    r[0].x = a[0].z;
    for (i = 1; i < len; i++) {
        p521_fe_mul(&r[i].x, &r[i - 1].x, &a[i].z);
    }
    p521_fe_inv(&u, &r[len - 1].x);

    for (i = len - 1; i > 0; i--) {
        p521_fe_mul(&r[i].x, &r[i - 1].x, &u);
        p521_fe_mul(&u, &u, &a[i].z);
    }
    r[0].x = u;

    for (i = 0; i < len; i++) {
        p521_ge_set_gej_zinv(&r[i], &a[i], &r[i].x);
    }
    p521_fe_clear(&u);
}
static void p521_ge_set_all_gej(p521_ge *r, const p521_gej *a, size_t len) {
#ifdef VERIFY
    size_t i;
    for (i = 0; i < len; i++) {
        P521_GEJ_VERIFY(&a[i]);
        VERIFY_CHECK(!p521_gej_is_infinity(&a[i]));
    }
#endif
    p521_ge_impl_set_all_gej(r, a, len);
#ifdef VERIFY
    for (i = 0; i < len; i++) {
        P521_GE_VERIFY(&r[i]);
    }
#endif
}

SECP256K1_INLINE static void p521_ge_impl_set_all_gej_var(p521_ge *r, const p521_gej *a, size_t len) {
    p521_fe u;
    size_t i;
    size_t last_i = SIZE_MAX;

    for (i = 0; i < len; i++) {
        if (a[i].infinity) {
            p521_ge_set_infinity(&r[i]);
        } else {
            if (last_i == SIZE_MAX) {
                r[i].x = a[i].z;
            } else {
                p521_fe_mul(&r[i].x, &r[last_i].x, &a[i].z);
            }
            last_i = i;
        }
    }
    if (last_i == SIZE_MAX) return;
    p521_fe_inv_var(&u, &r[last_i].x);

    i = last_i;
    while (i > 0) {
        i--;
        if (!a[i].infinity) {
            p521_fe_mul(&r[last_i].x, &r[i].x, &u);
            p521_fe_mul(&u, &u, &a[last_i].z);
            last_i = i;
        }
    }
    VERIFY_CHECK(!a[last_i].infinity);
    r[last_i].x = u;

    for (i = 0; i < len; i++) {
        if (!a[i].infinity) {
            p521_ge_set_gej_zinv(&r[i], &a[i], &r[i].x);
        }
    }
}
static void p521_ge_set_all_gej_var(p521_ge *r, const p521_gej *a, size_t len) {
#ifdef VERIFY
    size_t i;
    for (i = 0; i < len; i++) {
        P521_GEJ_VERIFY(&a[i]);
    }
#endif
    p521_ge_impl_set_all_gej_var(r, a, len);
#ifdef VERIFY
    for (i = 0; i < len; i++) {
        P521_GE_VERIFY(&r[i]);
    }
#endif
}

SECP256K1_INLINE static void p521_ge_impl_table_set_globalz(size_t len, p521_ge *a, const p521_fe *zr) {
    size_t i;
    p521_fe zs;

    if (len > 0) {
        i = len - 1;
        /* Ensure all y values are in weak normal form for fast negation of points. */
        p521_fe_normalize_weak(&a[i].y);
        zs = zr[i];

        while (i > 0) {
            if (i != len - 1) {
                p521_fe_mul(&zs, &zs, &zr[i]);
            }
            i--;
            p521_ge_set_ge_zinv(&a[i], &a[i], &zs);
        }
    }
}
static void p521_ge_table_set_globalz(size_t len, p521_ge *a, const p521_fe *zr) {
#ifdef VERIFY
    size_t i;
    for (i = 0; i < len; i++) {
        P521_GE_VERIFY(&a[i]);
        if (i > 0) P521_FE_VERIFY(&zr[i]);
    }
#endif
    p521_ge_impl_table_set_globalz(len, a, zr);
#ifdef VERIFY
    for (i = 0; i < len; i++) {
        P521_GE_VERIFY(&a[i]);
    }
#endif
}

/* Compute rhs = x^3 - 3*x + b (magnitude <= 6). */
SECP256K1_INLINE static void p521_curve_rhs(p521_fe *rhs, const p521_fe *x) {
    p521_fe x2, x3, x3m;
    p521_fe_sqr(&x2, x);              /* x^2 (1) */
    p521_fe_mul(&x3, &x2, x);         /* x^3 (1) */
    x3m = *x;
    p521_fe_normalize_weak(&x3m);     /* x (1) */
    p521_fe_mul_int(&x3m, 3);         /* 3*x (3) */
    p521_fe_sub(rhs, &x3, &x3m, 3);   /* x^3 - 3*x (5) */
    p521_fe_add(rhs, &p521_const_b);  /* x^3 - 3*x + b (6) */
}

SECP256K1_INLINE static int p521_ge_impl_set_xo_var(p521_ge *r, const p521_fe *x, int odd) {
    p521_fe rhs;
    r->x = *x;
    p521_curve_rhs(&rhs, x);
    if (!p521_fe_sqrt(&r->y, &rhs)) {
        return 0;
    }
    r->infinity = 0;
    p521_fe_normalize_var(&r->y);
    if (p521_fe_is_odd(&r->y) != (odd != 0)) {
        p521_fe_negate(&r->y, &r->y, 1);
    }
    return 1;
}
static int p521_ge_set_xo_var(p521_ge *r, const p521_fe *x, int odd) {
    int ret;
    P521_FE_VERIFY(x);
    ret = p521_ge_impl_set_xo_var(r, x, odd);
    if (ret) P521_GE_VERIFY(r);
    return ret;
}

SECP256K1_INLINE static int p521_ge_impl_x_on_curve_var(const p521_fe *x) {
    p521_fe rhs;
    p521_curve_rhs(&rhs, x);
    return p521_fe_is_square_var(&rhs);
}
static int p521_ge_x_on_curve_var(const p521_fe *x) {
    P521_FE_VERIFY(x);
    return p521_ge_impl_x_on_curve_var(x);
}

SECP256K1_INLINE static int p521_ge_impl_x_frac_on_curve_var(const p521_fe *xn, const p521_fe *xd) {
    /* x = xn / xd is on y^2 = x^3 - 3x + b iff xd * (xn^3 - 3*xn*xd^2 + b*xd^3) is a square. */
    p521_fe xn2, xn3, xd2, xd3, t, rhs;
    VERIFY_CHECK(!p521_fe_normalizes_to_zero_var(xd));
    p521_fe_sqr(&xn2, xn);          /* xn^2 (1) */
    p521_fe_mul(&xn3, &xn2, xn);    /* xn^3 (1) */
    p521_fe_sqr(&xd2, xd);          /* xd^2 (1) */
    p521_fe_mul(&t, xn, &xd2);      /* xn*xd^2 (1) */
    p521_fe_mul_int(&t, 3);         /* 3*xn*xd^2 (3) */
    p521_fe_sub(&rhs, &xn3, &t, 3); /* xn^3 - 3*xn*xd^2 (5) */
    p521_fe_mul(&xd3, &xd2, xd);    /* xd^3 (1) */
    p521_fe_mul(&t, &xd3, &p521_const_b); /* b*xd^3 (1) */
    p521_fe_add(&rhs, &t);          /* (6) */
    p521_fe_mul(&rhs, &rhs, xd);    /* xd * (...) (1) */
    return p521_fe_is_square_var(&rhs);
}
static int p521_ge_x_frac_on_curve_var(const p521_fe *xn, const p521_fe *xd) {
    P521_FE_VERIFY(xn); P521_FE_VERIFY(xd);
    return p521_ge_impl_x_frac_on_curve_var(xn, xd);
}

SECP256K1_INLINE static int p521_ge_impl_is_valid_var(const p521_ge *a) {
    p521_fe y2, rhs;
    if (a->infinity) return 0;
    p521_fe_sqr(&y2, &a->y);
    p521_curve_rhs(&rhs, &a->x);
    return p521_fe_equal(&y2, &rhs);
}
static int p521_ge_is_valid_var(const p521_ge *a) {
    P521_GE_VERIFY(a);
    return p521_ge_impl_is_valid_var(a);
}

SECP256K1_INLINE static int p521_ge_impl_eq_var(const p521_ge *a, const p521_ge *b) {
    p521_fe tmp;
    if (a->infinity != b->infinity) return 0;
    if (a->infinity) return 1;
    tmp = a->x; p521_fe_normalize_weak(&tmp);
    if (!p521_fe_equal(&tmp, &b->x)) return 0;
    tmp = a->y; p521_fe_normalize_weak(&tmp);
    return p521_fe_equal(&tmp, &b->y);
}
static int p521_ge_eq_var(const p521_ge *a, const p521_ge *b) {
    P521_GE_VERIFY(a); P521_GE_VERIFY(b);
    return p521_ge_impl_eq_var(a, b);
}

SECP256K1_INLINE static void p521_ge_impl_set_infinity(p521_ge *r) {
    r->infinity = 1;
    p521_fe_set_int(&r->x, 0);
    p521_fe_set_int(&r->y, 0);
}
static void p521_ge_set_infinity(p521_ge *r) {
    p521_ge_impl_set_infinity(r);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_gej_impl_set_infinity(p521_gej *r) {
    r->infinity = 1;
    p521_fe_set_int(&r->x, 0);
    p521_fe_set_int(&r->y, 0);
    p521_fe_set_int(&r->z, 0);
}
static void p521_gej_set_infinity(p521_gej *r) {
    p521_gej_impl_set_infinity(r);
    P521_GEJ_VERIFY(r);
}

SECP256K1_INLINE static void p521_gej_impl_set_ge(p521_gej *r, const p521_ge *a) {
    r->infinity = a->infinity;
    r->x = a->x;
    r->y = a->y;
    p521_fe_set_int(&r->z, 1);
}
static void p521_gej_set_ge(p521_gej *r, const p521_ge *a) {
    P521_GE_VERIFY(a);
    p521_gej_impl_set_ge(r, a);
    P521_GEJ_VERIFY(r);
}

SECP256K1_INLINE static int p521_gej_impl_eq_var(const p521_gej *a, const p521_gej *b) {
    p521_fe az2, bz2, ax, bx, ay, by;
    if (a->infinity != b->infinity) return 0;
    if (a->infinity) return 1;
    p521_fe_sqr(&az2, &a->z);
    p521_fe_sqr(&bz2, &b->z);
    p521_fe_mul(&ax, &a->x, &bz2);
    p521_fe_mul(&bx, &b->x, &az2);
    if (!p521_fe_equal(&ax, &bx)) return 0;
    p521_fe_mul(&ay, &a->y, &bz2);
    p521_fe_mul(&ay, &ay, &b->z);
    p521_fe_mul(&by, &b->y, &az2);
    p521_fe_mul(&by, &by, &a->z);
    return p521_fe_equal(&ay, &by);
}
static int p521_gej_eq_var(const p521_gej *a, const p521_gej *b) {
    P521_GEJ_VERIFY(a); P521_GEJ_VERIFY(b);
    return p521_gej_impl_eq_var(a, b);
}

SECP256K1_INLINE static int p521_gej_impl_eq_x_var(const p521_fe *x, const p521_gej *a) {
    p521_fe r, r2;
    VERIFY_CHECK(!a->infinity);
    p521_fe_sqr(&r, &a->z);
    p521_fe_mul(&r, &r, x);
    r2 = a->x;
    p521_fe_normalize_weak(&r2);
    return p521_fe_equal(&r, &r2);
}
static int p521_gej_eq_x_var(const p521_fe *x, const p521_gej *a) {
    P521_FE_VERIFY(x); P521_GEJ_VERIFY(a);
    return p521_gej_impl_eq_x_var(x, a);
}

SECP256K1_INLINE static void p521_gej_impl_neg(p521_gej *r, const p521_gej *a) {
    r->infinity = a->infinity;
    r->x = a->x;
    r->y = a->y;
    r->z = a->z;
    p521_fe_normalize_weak(&r->y);
    p521_fe_negate(&r->y, &r->y, 1);
}
static void p521_gej_neg(p521_gej *r, const p521_gej *a) {
    P521_GEJ_VERIFY(a);
    p521_gej_impl_neg(r, a);
    P521_GEJ_VERIFY(r);
}

SECP256K1_INLINE static int p521_gej_impl_is_infinity(const p521_gej *a) {
    return a->infinity;
}
static int p521_gej_is_infinity(const p521_gej *a) {
    P521_GEJ_VERIFY(a);
    return p521_gej_impl_is_infinity(a);
}

/* Optimized a = -3 Jacobian doubling (3M + 5S), Z-factor = Y1 (1/2-scaled dbl-2001-b):
 *   delta = Z1^2
 *   gamma = Y1^2
 *   beta  = X1 * gamma
 *   L     = (3/2) * (X1 - delta) * (X1 + delta)   [= (3/2)*(X1^2 - Z1^4)]
 *   Z3    = ((Y1 + Z1)^2 - gamma - delta) / 2     [= Y1 * Z1]
 *   X3    = L^2 - 2*beta
 *   Y3    = L * (beta - X3) - gamma^2
 * Safe when r == a. */
SECP256K1_INLINE static void p521_gej_impl_double(p521_gej *r, const p521_gej *a) {
    p521_fe delta, gamma, beta, l, t1, t2;

    r->infinity = a->infinity;

    p521_fe_sqr(&delta, &a->z);                      /* delta = Z1^2 (1) */
    p521_fe_sqr(&gamma, &a->y);                      /* gamma = Y1^2 (1) */
    p521_fe_mul(&beta, &a->x, &gamma);               /* beta = X1*Y1^2 (1) */

    p521_fe_sub(&t1, &a->x, &delta, 1);              /* t1 = X1 - Z1^2 (6) */
    t2 = a->x;
    p521_fe_add(&t2, &delta);                        /* t2 = X1 + Z1^2 (5) */
    p521_fe_mul(&l, &t1, &t2);                       /* l = X1^2 - Z1^4 (1) */
    p521_fe_mul_int(&l, 3);                          /* l = 3*(X1^2 - Z1^4) (3) */
    p521_fe_half(&l);                                /* l = (3/2)*(X1^2 - Z1^4) (2) */

    t1 = a->y;
    p521_fe_add(&t1, &a->z);                         /* t1 = Y1 + Z1 (5) */
    p521_fe_sqr(&r->z, &t1);                         /* r->z = (Y1 + Z1)^2 (1) */
    t2 = gamma;
    p521_fe_add(&t2, &delta);                        /* t2 = Y1^2 + Z1^2 (2) */
    p521_fe_sub(&r->z, &r->z, &t2, 2);               /* r->z = 2*Y1*Z1 (4) */
    p521_fe_half(&r->z);                             /* r->z = Y1*Z1 (3) */
    p521_fe_normalize_weak(&r->z);                   /* r->z = Y1*Z1 (1) */

    p521_fe_sqr(&r->x, &l);                          /* r->x = L^2 (1) */
    p521_fe_sub2(&r->x, &r->x, &beta, 1);            /* r->x = L^2 - 2*beta (4) */

    p521_fe_sub(&t1, &beta, &r->x, 4);               /* t1 = beta - X3 (6) */
    p521_fe_mul(&r->y, &l, &t1);                     /* r->y = L*(beta - X3) (1) */
    p521_fe_sqr(&t2, &gamma);                        /* t2 = Y1^4 (1) */
    p521_fe_sub(&r->y, &r->y, &t2, 1);               /* r->y = L*(beta - X3) - Y1^4 (3) */
}
SECP256K1_INLINE static void p521_gej_double(p521_gej *r, const p521_gej *a) {
    P521_GEJ_VERIFY(a);
    p521_gej_impl_double(r, a);
    P521_GEJ_VERIFY(r);
}

SECP256K1_INLINE static void p521_gej_impl_double_var(p521_gej *r, const p521_gej *a, p521_fe *rzr) {
    /* On NIST P-521 (prime odd order n), no affine point has y == 0,
     * so 2*Q == O iff Q == O. */
    if (a->infinity) {
        p521_gej_set_infinity(r);
        if (rzr != NULL) {
            p521_fe_set_int(rzr, 1);
        }
        return;
    }
    if (rzr != NULL) {
        *rzr = a->y;
        p521_fe_normalize_weak(rzr);
    }
    p521_gej_double(r, a);
}
static void p521_gej_double_var(p521_gej *r, const p521_gej *a, p521_fe *rzr) {
    P521_GEJ_VERIFY(a);
    p521_gej_impl_double_var(r, a, rzr);
    P521_GEJ_VERIFY(r); if (rzr != NULL) P521_FE_VERIFY(rzr);
}

SECP256K1_INLINE static void p521_gej_impl_add_var(p521_gej *r, const p521_gej *a, const p521_gej *b, p521_fe *rzr) {
    p521_fe z22, z12, u1, u2, s1, s2, h, i, h2, h3, t;

    if (a->infinity) {
        VERIFY_CHECK(rzr == NULL);
        *r = *b;
        return;
    }
    if (b->infinity) {
        if (rzr != NULL) p521_fe_set_int(rzr, 1);
        *r = *a;
        return;
    }

    p521_fe_sqr(&z22, &b->z);
    p521_fe_sqr(&z12, &a->z);
    p521_fe_mul(&u1, &a->x, &z22);
    p521_fe_mul(&u2, &b->x, &z12);
    p521_fe_mul(&s1, &a->y, &z22); p521_fe_mul(&s1, &s1, &b->z);
    p521_fe_mul(&s2, &b->y, &z12); p521_fe_mul(&s2, &s2, &a->z);
    p521_fe_sub(&h, &u2, &u1, 1);
    p521_fe_sub(&i, &s1, &s2, 1);
    if (p521_fe_normalizes_to_zero_var(&h)) {
        if (p521_fe_normalizes_to_zero_var(&i)) {
            p521_gej_double_var(r, a, rzr);
        } else {
            if (rzr != NULL) p521_fe_set_int(rzr, 0);
            p521_gej_set_infinity(r);
        }
        return;
    }

    r->infinity = 0;
    p521_fe_mul(&t, &h, &b->z);
    if (rzr != NULL) *rzr = t;
    p521_fe_mul(&r->z, &a->z, &t);

    p521_fe_sqr(&h2, &h);
    p521_fe_negate(&h2, &h2, 1);
    p521_fe_mul(&h3, &h2, &h);
    p521_fe_mul(&t, &u1, &h2);

    p521_fe_sqr(&r->x, &i);
    p521_fe_add(&r->x, &h3);
    p521_fe_add(&r->x, &t);
    p521_fe_add(&r->x, &t);

    p521_fe_add(&t, &r->x);
    p521_fe_mul(&r->y, &t, &i);
    p521_fe_mul(&h3, &h3, &s1);
    p521_fe_add(&r->y, &h3);
}
static void p521_gej_add_var(p521_gej *r, const p521_gej *a, const p521_gej *b, p521_fe *rzr) {
    P521_GEJ_VERIFY(a); P521_GEJ_VERIFY(b);
    p521_gej_impl_add_var(r, a, b, rzr);
    P521_GEJ_VERIFY(r); if (rzr != NULL) P521_FE_VERIFY(rzr);
}

SECP256K1_INLINE static void p521_gej_impl_add_ge_var(p521_gej *r, const p521_gej *a, const p521_ge *b, p521_fe *rzr) {
    p521_fe z12, u1, u2, s1, s2, h, i, h2, h3, t;

    if (a->infinity) {
        VERIFY_CHECK(rzr == NULL);
        p521_gej_set_ge(r, b);
        return;
    }
    if (b->infinity) {
        if (rzr != NULL) p521_fe_set_int(rzr, 1);
        *r = *a;
        return;
    }

    if (rzr == NULL) {
        /* madd-2007-bl (7M + 4S): trades 1M for 1S (~28% cheaper on P-521).
         * Aliasing-safe for r == a. */
        p521_fe z12, u2, s2, h, hh, i_fe, j_fe, rr, v, t1, t2;
        p521_fe_sqr(&z12, &a->z);
        p521_fe_mul(&u2, &b->x, &z12);
        p521_fe_mul(&s2, &b->y, &z12);
        p521_fe_mul(&s2, &s2, &a->z);
        p521_fe_sub(&h, &u2, &a->x, P521_GEJ_X_MAGNITUDE_MAX);
        p521_fe_sub(&rr, &s2, &a->y, P521_GEJ_Y_MAGNITUDE_MAX);
        if (p521_fe_normalizes_to_zero_var(&h)) {
            if (p521_fe_normalizes_to_zero_var(&rr)) {
                p521_gej_double_var(r, a, NULL);
            } else {
                p521_gej_set_infinity(r);
            }
            return;
        }
        r->infinity = 0;
        p521_fe_normalize_weak(&h);
        p521_fe_normalize_weak(&rr);
        p521_fe_sqr(&hh, &h);
        i_fe = hh;
        p521_fe_mul_int(&i_fe, 4);
        p521_fe_mul(&j_fe, &h, &i_fe);
        p521_fe_mul_int(&rr, 2);
        p521_fe_mul(&v, &a->x, &i_fe);
        p521_fe_sqr(&r->x, &rr);
        t1 = v;
        p521_fe_mul_int(&t1, 2);
        p521_fe_add(&t1, &j_fe);
        p521_fe_sub(&r->x, &r->x, &t1, 3);
        p521_fe_normalize_weak(&r->x);
        p521_fe_sub(&t1, &v, &r->x, 1);
        p521_fe_mul(&t1, &t1, &rr);
        p521_fe_mul(&t2, &a->y, &j_fe);
        p521_fe_mul_int(&t2, 2);
        p521_fe_sub(&r->y, &t1, &t2, 2);
        t1 = a->z;
        p521_fe_add(&t1, &h);
        p521_fe_sqr(&r->z, &t1);
        t2 = z12;
        p521_fe_add(&t2, &hh);
        p521_fe_sub(&r->z, &r->z, &t2, 2);
        p521_fe_normalize_weak(&r->z);
        return;
    }

    p521_fe_sqr(&z12, &a->z);
    u1 = a->x;
    p521_fe_mul(&u2, &b->x, &z12);
    s1 = a->y;
    p521_fe_mul(&s2, &b->y, &z12); p521_fe_mul(&s2, &s2, &a->z);
    p521_fe_sub(&h, &u2, &u1, P521_GEJ_X_MAGNITUDE_MAX);
    p521_fe_sub(&i, &s1, &s2, 1);
    if (p521_fe_normalizes_to_zero_var(&h)) {
        if (p521_fe_normalizes_to_zero_var(&i)) {
            p521_gej_double_var(r, a, rzr);
        } else {
            if (rzr != NULL) p521_fe_set_int(rzr, 0);
            p521_gej_set_infinity(r);
        }
        return;
    }

    r->infinity = 0;
    *rzr = h;
    p521_fe_mul(&r->z, &a->z, &h);

    p521_fe_sqr(&h2, &h);
    p521_fe_negate(&h2, &h2, 1);
    p521_fe_mul(&h3, &h2, &h);
    p521_fe_mul(&t, &u1, &h2);

    p521_fe_sqr(&r->x, &i);
    p521_fe_add(&r->x, &h3);
    p521_fe_add(&r->x, &t);
    p521_fe_add(&r->x, &t);

    p521_fe_add(&t, &r->x);
    p521_fe_mul(&r->y, &t, &i);
    p521_fe_mul(&h3, &h3, &s1);
    p521_fe_add(&r->y, &h3);
}
static void p521_gej_add_ge_var(p521_gej *r, const p521_gej *a, const p521_ge *b, p521_fe *rzr) {
    P521_GEJ_VERIFY(a); P521_GE_VERIFY(b);
    p521_gej_impl_add_ge_var(r, a, b, rzr);
    P521_GEJ_VERIFY(r); if (rzr != NULL) P521_FE_VERIFY(rzr);
}

SECP256K1_INLINE static void p521_gej_impl_add_zinv_var(p521_gej *r, const p521_gej *a, const p521_ge *b, const p521_fe *bzinv) {
    p521_fe az, z12, u1, u2, s1, s2, h, i, h2, h3, t;

    if (a->infinity) {
        p521_fe bzinv2, bzinv3;
        r->infinity = b->infinity;
        p521_fe_sqr(&bzinv2, bzinv);
        p521_fe_mul(&bzinv3, &bzinv2, bzinv);
        p521_fe_mul(&r->x, &b->x, &bzinv2);
        p521_fe_mul(&r->y, &b->y, &bzinv3);
        p521_fe_set_int(&r->z, 1);
        return;
    }
    if (b->infinity) {
        *r = *a;
        return;
    }

    p521_fe_mul(&az, &a->z, bzinv);
    p521_fe_sqr(&z12, &az);
    u1 = a->x;
    p521_fe_mul(&u2, &b->x, &z12);
    s1 = a->y;
    p521_fe_mul(&s2, &b->y, &z12); p521_fe_mul(&s2, &s2, &az);
    p521_fe_sub(&h, &u2, &u1, P521_GEJ_X_MAGNITUDE_MAX);
    p521_fe_sub(&i, &s1, &s2, 1);
    if (p521_fe_normalizes_to_zero_var(&h)) {
        if (p521_fe_normalizes_to_zero_var(&i)) {
            p521_gej_double_var(r, a, NULL);
        } else {
            p521_gej_set_infinity(r);
        }
        return;
    }

    r->infinity = 0;
    p521_fe_mul(&r->z, &a->z, &h);

    p521_fe_sqr(&h2, &h);
    p521_fe_negate(&h2, &h2, 1);
    p521_fe_mul(&h3, &h2, &h);
    p521_fe_mul(&t, &u1, &h2);

    p521_fe_sqr(&r->x, &i);
    p521_fe_add(&r->x, &h3);
    p521_fe_add(&r->x, &t);
    p521_fe_add(&r->x, &t);

    p521_fe_add(&t, &r->x);
    p521_fe_mul(&r->y, &t, &i);
    p521_fe_mul(&h3, &h3, &s1);
    p521_fe_add(&r->y, &h3);
}
static void p521_gej_add_zinv_var(p521_gej *r, const p521_gej *a, const p521_ge *b, const p521_fe *bzinv) {
    P521_GEJ_VERIFY(a); P521_GE_VERIFY(b); P521_FE_VERIFY(bzinv);
    p521_gej_impl_add_zinv_var(r, a, b, bzinv);
    P521_GEJ_VERIFY(r);
}

/* Constant-time Brier-Joye unified addition/doubling for a = -3 (7M + 6S):
 *   lambda = ((x1 + x2)^2 - x1*x2 + a) / (y1 + y2), with a = -3.
 *   In Jacobian (Z2 = 1): R = T^2 - U1*U2 - 3*Z1^4, M = S1 + S2.
 *   Degenerate case (M == 0, i.e. y1 == -y2): switch to (2*S1) / (U1 - U2).
 *   Handles P+Q, P+P, P+(-P), O+Q, and distinct points with y1 == -y2 branchlessly. */
SECP256K1_INLINE static void p521_gej_impl_add_ge(p521_gej *r, const p521_gej *a, const p521_ge *b) {
    p521_fe zz, z4, u1, u2, s1, s2, t, tt, m, n, q, rr;
    p521_fe m_alt, rr_alt;
    int degenerate;
    VERIFY_CHECK(!b->infinity);

    p521_fe_sqr(&zz, &a->z);                       /* zz = Z1^2 (1) */
    u1 = a->x;                                          /* u1 = U1 (<= 4) */
    p521_fe_mul(&u2, &b->x, &zz);                  /* u2 = U2 = X2*Z1^2 (1) */
    s1 = a->y;                                          /* s1 = S1 (<= 4) */
    p521_fe_mul(&s2, &b->y, &zz);                  /* s2 = Y2*Z1^2 (1) */
    p521_fe_mul(&s2, &s2, &a->z);                  /* s2 = S2 = Y2*Z1^3 (1) */
    t = u1; p521_fe_add(&t, &u2);                  /* t = T = U1 + U2 (<= 5) */
    m = s1; p521_fe_add(&m, &s2);                  /* m = M = S1 + S2 (<= 5) */
    p521_fe_sqr(&rr, &t);                          /* rr = T^2 (1) */
    p521_fe_negate(&m_alt, &u2, 1);                /* m_alt = -U2 (2) */
    p521_fe_mul(&tt, &u1, &m_alt);                 /* tt = -U1*U2 (1) */
    p521_fe_add(&rr, &tt);                         /* rr = T^2 - U1*U2 (2) */
    p521_fe_sqr(&z4, &zz);                         /* z4 = Z1^4 (1) */
    p521_fe_mul_int(&z4, 3);                       /* z4 = 3*Z1^4 (3) */
    p521_fe_sub(&rr, &rr, &z4, 3);                 /* rr = T^2 - U1*U2 - 3*Z1^4 (6) */

    degenerate = p521_fe_normalizes_to_zero(&m);
    rr_alt = s1;
    p521_fe_mul_int(&rr_alt, 2);                   /* rr_alt = 2*S1 (<= 8) */
    p521_fe_add(&m_alt, &u1);                      /* m_alt = U1 - U2 (<= 6) */

    p521_fe_cmov(&rr_alt, &rr, !degenerate);       /* rr_alt (<= 8) */
    p521_fe_cmov(&m_alt, &m, !degenerate);         /* m_alt (<= 6) */

    p521_fe_sqr(&n, &m_alt);                       /* n = Malt^2 (1) */
    p521_fe_negate(&q, &t, P521_GEJ_X_MAGNITUDE_MAX + 1); /* q = -T (<= 6) */
    p521_fe_mul(&q, &q, &n);                       /* q = -T*Malt^2 (1) */
    p521_fe_sqr(&n, &n);                           /* n = Malt^4 (1) */
    p521_fe_cmov(&n, &m, degenerate);              /* n = M^3 * Malt (<= 5) */
    p521_fe_sqr(&t, &rr_alt);                      /* t = Ralt^2 (1) */
    p521_fe_mul(&r->z, &a->z, &m_alt);             /* r->z = Malt*Z (1) */
    p521_fe_add(&t, &q);                           /* t = Ralt^2 + Q (2) */
    r->x = t;                                           /* r->x = X3 (2) */
    p521_fe_mul_int(&t, 2);                        /* t = 2*X3 (4) */
    p521_fe_add(&t, &q);                           /* t = 2*X3 + Q (5) */
    p521_fe_mul(&t, &t, &rr_alt);                  /* t = Ralt*(2*X3 + Q) (1) */
    p521_fe_add(&t, &n);                           /* t = Ralt*(2*X3 + Q) + M^3*Malt (<= 6) */
    p521_fe_negate(&r->y, &t, P521_GEJ_Y_MAGNITUDE_MAX + 2); /* (<= 7) */
    p521_fe_half(&r->y);                           /* Y3 (<= 4) */

    p521_fe_cmov(&r->x, &b->x, a->infinity);
    p521_fe_cmov(&r->y, &b->y, a->infinity);
    p521_fe_cmov(&r->z, &p521_fe_one, a->infinity);

    r->infinity = p521_fe_normalizes_to_zero(&r->z);
}
static void p521_gej_add_ge(p521_gej *r, const p521_gej *a, const p521_ge *b) {
    P521_GEJ_VERIFY(a); P521_GE_VERIFY(b);
    p521_gej_impl_add_ge(r, a, b);
    P521_GEJ_VERIFY(r);
}

SECP256K1_INLINE static void p521_gej_impl_rescale(p521_gej *r, const p521_fe *s) {
    p521_fe zz;
    VERIFY_CHECK(!p521_fe_normalizes_to_zero_var(s));
    p521_fe_sqr(&zz, s);
    p521_fe_mul(&r->x, &r->x, &zz);
    p521_fe_mul(&r->y, &r->y, &zz);
    p521_fe_mul(&r->y, &r->y, s);
    p521_fe_mul(&r->z, &r->z, s);
}
static void p521_gej_rescale(p521_gej *r, const p521_fe *s) {
    P521_GEJ_VERIFY(r); P521_FE_VERIFY(s);
    p521_gej_impl_rescale(r, s);
    P521_GEJ_VERIFY(r);
}

static void p521_gej_clear(p521_gej *r) {
    secp256k1_memclear_explicit(r, sizeof(*r));
}

static void p521_ge_clear(p521_ge *r) {
    secp256k1_memclear_explicit(r, sizeof(*r));
}

SECP256K1_INLINE static void p521_ge_impl_to_storage(p521_ge_storage *r, const p521_ge *a) {
    p521_fe x, y;
    VERIFY_CHECK(!a->infinity);
    x = a->x; p521_fe_normalize(&x);
    y = a->y; p521_fe_normalize(&y);
    p521_fe_to_storage(&r->x, &x);
    p521_fe_to_storage(&r->y, &y);
}
static void p521_ge_to_storage(p521_ge_storage *r, const p521_ge *a) {
    P521_GE_VERIFY(a);
    p521_ge_impl_to_storage(r, a);
}

SECP256K1_INLINE static void p521_ge_impl_from_storage(p521_ge *r, const p521_ge_storage *a) {
    p521_fe_from_storage(&r->x, &a->x);
    p521_fe_from_storage(&r->y, &a->y);
    r->infinity = 0;
}
static void p521_ge_from_storage(p521_ge *r, const p521_ge_storage *a) {
    p521_ge_impl_from_storage(r, a);
    P521_GE_VERIFY(r);
}

SECP256K1_INLINE static void p521_ge_storage_cmov(p521_ge_storage *r, const p521_ge_storage *a, int flag) {
    p521_fe_storage_cmov(&r->x, &a->x, flag);
    p521_fe_storage_cmov(&r->y, &a->y, flag);
}

/* Internal 132-byte affine serialization: BE66(x) || BE66(y).
 * Valid non-infinity P-521 points always have y != 0 (and x[0] in {0x00, 0x01}). */
static void p521_ge_to_bytes(unsigned char *buf, const p521_ge *a) {
    p521_fe x = a->x, y = a->y;
    P521_GE_VERIFY(a);
    VERIFY_CHECK(!a->infinity);
    p521_fe_normalize(&x);
    p521_fe_normalize(&y);
    p521_fe_get_bytes(buf, &x);
    p521_fe_get_bytes(buf + P521_FE_BYTES, &y);
}

/* Deserialize canonical big-endian (x, y) coordinates. Returns 1 on valid
 * canonical field elements (< p) and 0 (setting *r to infinity) otherwise.
 * Does not check the curve equation; callers handling untrusted data must
 * also call p521_ge_is_valid_var(). */
static int p521_ge_from_bytes(p521_ge *r, const unsigned char *buf) {
    int ok_x = p521_fe_set_bytes_limit(&r->x, buf);
    int ok_y = p521_fe_set_bytes_limit(&r->y, buf + P521_FE_BYTES);
    if (!ok_x || !ok_y) {
        p521_ge_set_infinity(r);
        return 0;
    }
    r->infinity = 0;
    P521_GE_VERIFY(r);
    return 1;
}

/* Extended 132-byte serialization that also represents infinity.
 * Since valid field elements have byte 0 in {0x00, 0x01} (and x = 0 IS a valid
 * P-521 curve point!), infinity is encoded with sentinel byte 0 = 0x40 followed
 * by 131 zero bytes — 100% disjoint from all valid affine points. */
static void p521_ge_to_bytes_ext(unsigned char *data, const p521_ge *ge) {
    P521_GE_VERIFY(ge);
    if (ge->infinity) {
        memset(data, 0, 2 * P521_FE_BYTES);
        data[0] = 0x40;
    } else {
        p521_ge_to_bytes(data, ge);
    }
}

static int p521_ge_from_bytes_ext(p521_ge *ge, const unsigned char *data) {
    static const unsigned char inf_canon[2 * P521_FE_BYTES] = { 0x40 };
    if (memcmp(data, inf_canon, sizeof(inf_canon)) == 0) {
        p521_ge_set_infinity(ge);
        return 1;
    }
    return p521_ge_from_bytes(ge, data);
}

#endif /* P521_GROUP_IMPL_H */

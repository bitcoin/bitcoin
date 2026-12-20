/***********************************************************************
 * Copyright (c) 2013, 2014, 2017 Pieter Wuille, Andrew Poelstra       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_H
#define P521_ECMULT_H

#include "group.h"
#include "scalar.h"
#include "scratch.h"

/* Double multiply: r = na * a + ng * G (variable time). */
static void p521_ecmult(p521_gej *r, const p521_gej *a, const p521_scalar *na, const p521_scalar *ng);

/* Fast 2D Antipa Schnorr verification multiply (variable time, <= 261 doublings):
 * r = v * R + (u_neg ? -u : +u) * P + w * G, where 0 < v < 2^261, 0 <= u < 2^261. */
static void p521_ecmult_verify_antipa(p521_gej *r,
                                      const p521_ge *R, const p521_scalar *v,
                                      const p521_ge *P, const p521_scalar *u, int u_neg,
                                      const p521_scalar *w);

typedef int (p521_ecmult_multi_callback)(p521_scalar *sc, p521_ge *pt, size_t idx, void *data);

/* Multi-multiply: r = inp_g_sc * G + sum_{i=0}^{n-1} sc_i * pt_i (variable time). */
static int p521_ecmult_multi_var(const secp256k1_callback *error_callback, secp256k1_scratch *scratch, p521_gej *r, const p521_scalar *inp_g_sc, p521_ecmult_multi_callback cb, void *cbdata, size_t n);

#endif /* P521_ECMULT_H */

/***********************************************************************
 * Copyright (c) 2015 Pieter Wuille, Andrew Poelstra                   *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_CONST_H
#define P521_ECMULT_CONST_H

#include "scalar.h"
#include "group.h"

/* Constant-time scalar multiplication: r = q * a (constant time in q, not a). */
static void p521_ecmult_const(p521_gej *r, const p521_ge *a, const p521_scalar *q);

#endif /* P521_ECMULT_CONST_H */

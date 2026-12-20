/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECMULT_GEN_H
#define P521_ECMULT_GEN_H

#include "scalar.h"
#include "group.h"

typedef struct {
    p521_scalar scalar_offset;
    p521_ge ge_offset;
    p521_fe proj_blind;
    int built;
} p521_ecmult_gen_context;

static void p521_ecmult_gen_context_build(p521_ecmult_gen_context *ecmult_gen_ctx);
static void p521_ecmult_gen_context_clear(p521_ecmult_gen_context *ecmult_gen_ctx);
static int p521_ecmult_gen_context_is_built(const p521_ecmult_gen_context *ecmult_gen_ctx);
static void p521_ecmult_gen(const p521_ecmult_gen_context *ecmult_gen_ctx, p521_gej *r, const p521_scalar *gn);
static void p521_ecmult_gen_blind(p521_ecmult_gen_context *ecmult_gen_ctx, const unsigned char *seed32);

#endif /* P521_ECMULT_GEN_H */

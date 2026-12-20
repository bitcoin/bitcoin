/***********************************************************************
 * Copyright (c) 2021 Jonas Nick                                       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_MUSIG_KEYAGG_H
#define SECP521R1_MODULE_MUSIG_KEYAGG_H

#include "../../group.h"
#include "../../scalar.h"

typedef struct {
    p521_ge pk;
    p521_ge second_pk;
    unsigned char pks_hash[64]; /* L = D(64, "musig/list", [pk_0 || ... || pk_{n-1}]) */
    p521_scalar tweak;
} p521_musig_keyagg_cache_internal;

static int p521_musig_keyagg_cache_load(const secp521r1_context *ctx, p521_musig_keyagg_cache_internal *cache_i, const secp521r1_musig_keyagg_cache *cache);
static void p521_musig_keyaggcoef(p521_scalar *r, const p521_musig_keyagg_cache_internal *cache_i, p521_ge *pk);

#endif /* SECP521R1_MODULE_MUSIG_KEYAGG_H */

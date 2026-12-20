/***********************************************************************
 * Copyright (c) 2021 Jonas Nick                                       *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_MUSIG_SESSION_H
#define SECP521R1_MODULE_MUSIG_SESSION_H

#include "../../group.h"
#include "../../scalar.h"

typedef struct {
    p521_ge fin_nonce;
    p521_scalar noncecoef; /* b */
    p521_scalar challenge; /* e */
    p521_scalar tweak_term; /* e * tweak_acc (mod n) */
    unsigned char pre_ctx_hash[32];   /* H("musig/pre-ctx", [keyagg_cache->data]) */
    unsigned char bound_ctx_hash[32]; /* H("musig/bound-ctx", [keyagg_cache->data, msg]) */
} p521_musig_session_internal;

#endif /* SECP521R1_MODULE_MUSIG_SESSION_H */

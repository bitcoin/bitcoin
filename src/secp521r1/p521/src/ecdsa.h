/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECDSA_H
#define P521_ECDSA_H

#include <stddef.h>

#include "scalar.h"
#include "group.h"
#include "ecmult.h"
#include "ecmult_gen.h"

#define P521_ECDSA_MAX_DER_LEN 139

static int p521_ecdsa_sig_parse(p521_scalar *r, p521_scalar *s, const unsigned char *sig, size_t size);
static int p521_ecdsa_sig_serialize(unsigned char *sig, size_t *size, const p521_scalar *r, const p521_scalar *s);
static int p521_ecdsa_sig_verify(const p521_scalar *r, const p521_scalar *s, const p521_ge *pubkey, const p521_scalar *message);
static int p521_ecdsa_sig_sign(const p521_ecmult_gen_context *ctx, p521_scalar *r, p521_scalar *s, const p521_scalar *seckey, const p521_scalar *message, const p521_scalar *nonce, int *recid);

#endif /* P521_ECDSA_H */

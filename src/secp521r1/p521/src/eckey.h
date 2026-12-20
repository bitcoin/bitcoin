/***********************************************************************
 * Copyright (c) 2013, 2014 Pieter Wuille                              *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_ECKEY_H
#define P521_ECKEY_H

#include <stddef.h>

#include "group.h"
#include "scalar.h"
#include "ecmult.h"
#include "ecmult_gen.h"

/* Parse Roasbeef libp521/v4 66-byte packed (x, y-parity) pubkey.
 * Bit 7 of pub[0] is y parity; bits 6..1 MUST be 0; remaining 521 bits are x < p.
 * Accepts x = 0 (valid point (0, +-sqrt(b))). */
static int p521_eckey_pubkey_parse_packed(p521_ge *elem, const unsigned char *pub66);

/* Serialize point to Roasbeef libp521/v4 66-byte packed encoding. */
static int p521_eckey_pubkey_serialize_packed(p521_ge *elem, unsigned char *pub66);

/* Parse 66-byte packed, 67-byte SEC1 compressed, or 133-byte SEC1 uncompressed/hybrid pubkey. */
static int p521_eckey_pubkey_parse(p521_ge *elem, const unsigned char *pub, size_t size);

/* Serialize point to 66-byte packed (mode=0), 67-byte SEC1 compressed (mode=1),
 * or 133-byte SEC1 uncompressed (mode=2). */
static int p521_eckey_pubkey_serialize(p521_ge *elem, unsigned char *pub, size_t *size, unsigned int mode);

static int p521_eckey_privkey_tweak_add(p521_scalar *key, const p521_scalar *tweak);
static int p521_eckey_pubkey_tweak_add(p521_ge *key, const p521_scalar *tweak);
static int p521_eckey_privkey_tweak_mul(p521_scalar *key, const p521_scalar *tweak);
static int p521_eckey_pubkey_tweak_mul(p521_ge *key, const p521_scalar *tweak);

#endif /* P521_ECKEY_H */

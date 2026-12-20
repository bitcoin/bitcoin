/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_FIELD_REPR_H
#define P521_FIELD_REPR_H

#include <stdint.h>
#include "curves/secp521r1.h"

/* 21 x 25-bit limbs for p = 2^521 - 1 (top limb 21 bits: 20*25 + 21 = 521). */
#define P521_FE_M    0x01ffffffUL
#define P521_FE_TOPM 0x001fffffUL

typedef struct {
    uint32_t n[P521_FE_N];
    P521_FE_VERIFY_FIELDS
} p521_fe;

typedef struct {
    uint32_t n[P521_FE_WORDS];
} p521_fe_storage;

/* Portable 17 x uint32_t (little-endian words w0..w16) -> 17 x uint32_t storage initializer. */
#define P521_FE_STORAGE_CONST(w16,w15,w14,w13,w12,w11,w10,w9,w8,w7,w6,w5,w4,w3,w2,w1,w0) {{ \
    (uint32_t)(w0),  (uint32_t)(w1),  (uint32_t)(w2),  (uint32_t)(w3), \
    (uint32_t)(w4),  (uint32_t)(w5),  (uint32_t)(w6),  (uint32_t)(w7), \
    (uint32_t)(w8),  (uint32_t)(w9),  (uint32_t)(w10), (uint32_t)(w11), \
    (uint32_t)(w12), (uint32_t)(w13), (uint32_t)(w14), (uint32_t)(w15), \
    (uint32_t)(w16) \
}}

#endif /* P521_FIELD_REPR_H */

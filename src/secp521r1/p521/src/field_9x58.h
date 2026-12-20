/***********************************************************************
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef P521_FIELD_REPR_H
#define P521_FIELD_REPR_H

#include <stdint.h>
#include "curves/secp521r1.h"

/* 9 x 58-bit limbs for p = 2^521 - 1 (top limb 57 bits: 8*58 + 57 = 521). */
#define P521_FE_M    0x03ffffffffffffffULL
#define P521_FE_TOPM 0x01ffffffffffffffULL

typedef struct {
    uint64_t n[P521_FE_N];
    P521_FE_VERIFY_FIELDS
} p521_fe;

typedef struct {
    uint64_t n[P521_FE_WORDS];
} p521_fe_storage;

/* Portable 17 x uint32_t (little-endian words w0..w16) -> 9 x uint64_t storage initializer. */
#define P521_FE_STORAGE_CONST(w16,w15,w14,w13,w12,w11,w10,w9,w8,w7,w6,w5,w4,w3,w2,w1,w0) {{ \
    ((uint64_t)(w0)  | ((uint64_t)(w1)  << 32)), \
    ((uint64_t)(w2)  | ((uint64_t)(w3)  << 32)), \
    ((uint64_t)(w4)  | ((uint64_t)(w5)  << 32)), \
    ((uint64_t)(w6)  | ((uint64_t)(w7)  << 32)), \
    ((uint64_t)(w8)  | ((uint64_t)(w9)  << 32)), \
    ((uint64_t)(w10) | ((uint64_t)(w11) << 32)), \
    ((uint64_t)(w12) | ((uint64_t)(w13) << 32)), \
    ((uint64_t)(w14) | ((uint64_t)(w15) << 32)), \
    ((uint64_t)(w16)) \
}}

#endif /* P521_FIELD_REPR_H */

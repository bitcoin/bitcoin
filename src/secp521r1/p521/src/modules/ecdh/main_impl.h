/***********************************************************************
 * Copyright (c) 2015 Andrew Poelstra                                  *
 * Distributed under the MIT software license, see the accompanying    *
 * file COPYING or https://www.opensource.org/licenses/mit-license.php.*
 ***********************************************************************/

#ifndef SECP521R1_MODULE_ECDH_MAIN_H
#define SECP521R1_MODULE_ECDH_MAIN_H

#include "../../../include/secp521r1_ecdh.h"
#include "../../ecmult_const_impl.h"

static int p521_ecdh_hash_function_shake256(unsigned char *output, const unsigned char *x66, const unsigned char *y66, void *data) {
    unsigned char packed[66];
    p521_shake256 st;
    (void)data;

    memcpy(packed, x66, 66);
    packed[0] |= (unsigned char)((y66[65] & 1U) << 7);
    p521_shake256_v4_init(&st, "ecdh", 4, 32);
    p521_shake256_v4_write_frame(&st, packed, 66);
    p521_shake256_v4_finish(&st, output, 32);
    secp256k1_memclear_explicit(packed, sizeof(packed));
    return 1;
}

static int p521_ecdh_hash_function_sha512(unsigned char *output, const unsigned char *x66, const unsigned char *y66, void *data) {
    unsigned char packed[66];
    p521_sha512 st;
    (void)data;

    memcpy(packed, x66, 66);
    packed[0] |= (unsigned char)((y66[65] & 1U) << 7);
    p521_sha512_initialize(&st);
    p521_sha512_write(&st, packed, 66);
    p521_sha512_finalize(&st, output);
    p521_sha512_clear(&st);
    secp256k1_memclear_explicit(packed, sizeof(packed));
    return 1;
}

const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_shake256 = p521_ecdh_hash_function_shake256;
const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_sha512 = p521_ecdh_hash_function_sha512;
const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_default = p521_ecdh_hash_function_shake256;

int secp521r1_ecdh(const secp521r1_context *ctx, unsigned char *output, const secp521r1_pubkey *point, const unsigned char *scalar, secp521r1_ecdh_hash_function hashfp, void *data) {
    int ret = 0;
    int overflow = 0;
    p521_gej res;
    p521_ge pt;
    p521_scalar s;
    unsigned char x[66];
    unsigned char y[66];

    VERIFY_CHECK(ctx != NULL);
    ARG_CHECK(output != NULL);
    ARG_CHECK(point != NULL);
    ARG_CHECK(scalar != NULL);

    if (hashfp == NULL) {
        hashfp = secp521r1_ecdh_hash_function_default;
    }

    if (!secp521r1_pubkey_load(ctx, &pt, point)) {
        return 0;
    }
    p521_scalar_set_b66(&s, scalar, &overflow);
    overflow |= p521_scalar_is_zero(&s);
    p521_scalar_cmov(&s, &p521_scalar_one, overflow);

    p521_ecmult_const(&res, &pt, &s);
    p521_ge_set_gej(&pt, &res);

    p521_fe_normalize(&pt.x);
    p521_fe_normalize(&pt.y);
    p521_fe_get_bytes(x, &pt.x);
    p521_fe_get_bytes(y, &pt.y);

    ret = hashfp(output, x, y, data);
    ret &= !overflow;

    secp256k1_memclear_explicit(x, sizeof(x));
    secp256k1_memclear_explicit(y, sizeof(y));
    p521_gej_clear(&res);
    p521_ge_clear(&pt);
    p521_scalar_clear(&s);
    return ret;
}

#endif /* SECP521R1_MODULE_ECDH_MAIN_H */

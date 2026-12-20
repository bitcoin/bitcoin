#ifndef SECP521R1_ECDH_H
#define SECP521R1_ECDH_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Callback to hash an ECDH shared point (x66, y66) into output.
 * Return 1 on success, 0 on failure. */
typedef int (*secp521r1_ecdh_hash_function)(
    unsigned char *output,
    const unsigned char *x66,
    const unsigned char *y66,
    void *data
);

/* Default ECDH hash function: 32-byte Roasbeef libp521/v4 SHAKE256("ecdh", packed66(S)). */
SECP521R1_API extern const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_shake256;

/* SHA-512 ECDH hash function: 64-byte SHA-512(packed66(S)). */
SECP521R1_API extern const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_sha512;

/* Alias for the default ECDH hash function (secp521r1_ecdh_hash_function_shake256). */
SECP521R1_API extern const secp521r1_ecdh_hash_function secp521r1_ecdh_hash_function_default;

/* Compute an EC Diffie-Hellman secret in constant time.
 * If hashfp is NULL, secp521r1_ecdh_hash_function_default (32-byte SHAKE256) is used.
 * Returns 1 on success, 0 if seckey66 is invalid or hashfp returns 0. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ecdh(
    const secp521r1_context *ctx,
    unsigned char *output,
    const secp521r1_pubkey *pubkey,
    const unsigned char *seckey66,
    secp521r1_ecdh_hash_function hashfp,
    void *data
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_ECDH_H */

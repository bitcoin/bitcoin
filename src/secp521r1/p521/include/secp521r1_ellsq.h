#ifndef SECP521R1_ELLSQ_H
#define SECP521R1_ELLSQ_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

/** This module provides an implementation of ElligatorSquared (Tibouchi 2014,
 *  https://eprint.iacr.org/2014/043) for NIST P-521 (secp521r1), built on the
 *  RFC 9380 Section 8.4 / Section 6.6.2 Simplified SWU map (Z = -4), together
 *  with x-only ECDH using ElligatorSquared-encoded public keys.
 *
 *  Why ElligatorSquared instead of ElligatorSwift?
 *  ElligatorSwift / SwiftEC requires j-invariant 0 (Weierstrass a = 0).
 *  NIST P-521 has a = -3 != 0 and b != 0, for which RFC 9380 Section 8.4
 *  standardizes Simplified SWU with Z = -4. ElligatorSquared maps pairs of
 *  66-byte uniform unsigned integers (u_bytes, v_bytes) reduced modulo
 *  p = 2^521 - 1 to P = SSWU(u) + SSWU(v). Because p = 2^521 - 1 divides
 *  2^528 - 128 cleanly, uniformly lifting v in [0, p-1] to v + k*p for uniform
 *  k in [0, 127] produces 132-byte encodings of freshly generated (ephemeral)
 *  public keys that are computationally indistinguishable from uniformly random
 *  132-byte strings under a SHAKE256 PRF assumption when supplied with fresh
 *  uniform 32-byte randomness (in the idealized Tibouchi sampler with
 *  independent uniform random coins, the statistical distance is O(p^(-1/2))).
 *
 *  See p521/doc/ellsq.md for the full mathematical specification.
 */

/** Serialized byte length of a secp521r1 ElligatorSquared public key. */
#define SECP521R1_ELLSQ_BYTES 132

/** A pointer to a function used by secp521r1_ellsq_xdh to hash the shared X
 *  coordinate along with the encoded public keys to a uniform shared secret.
 *
 *  Returns: 1 on success, 0 on failure.
 *  Out:     output:    pointer to an array to be filled by the function.
 *  In:      x66:       pointer to the 66-byte big-endian X coordinate of the
 *                      resulting shared point.
 *           ell_a132:  pointer to the 132-byte encoded public key of party A.
 *           ell_b132:  pointer to the 132-byte encoded public key of party B.
 *           data:      arbitrary data pointer passed through.
 */
typedef int (*secp521r1_ellsq_xdh_hash_function)(
    unsigned char *output,
    const unsigned char *x66,
    const unsigned char *ell_a132,
    const unsigned char *ell_b132,
    void *data
);

/** An implementation of secp521r1_ellsq_xdh_hash_function which computes
 *  SHAKE256(prefix64 || ell_a132 || ell_b132 || x66) -> 32 bytes, where
 *  prefix64 is the 64-byte array pointed to by data (returns 0 if data is NULL).
 */
SECP521R1_API extern const secp521r1_ellsq_xdh_hash_function secp521r1_ellsq_xdh_hash_function_prefix;

/** An implementation of secp521r1_ellsq_xdh_hash_function for BIP324-style
 *  x-only ECDH on secp521r1. Returns 32 bytes computed via libp521/v4
 *  length-framed SHAKE256 D(32, "ellsq/bip324", [ell_a132, ell_b132, x66]).
 *  The data argument is ignored.
 */
SECP521R1_API extern const secp521r1_ellsq_xdh_hash_function secp521r1_ellsq_xdh_hash_function_bip324;

/** Construct a 132-byte ElligatorSquared encoding of a given pubkey.
 *
 *  Returns: 1 on success, 0 on invalid arguments.
 *  Args:    ctx:       pointer to a context object.
 *  Out:     ell132:    pointer to a 132-byte array to be filled.
 *  In:      pubkey:    pointer to an initialized secp521r1_pubkey.
 *           rnd32:     pointer to 32 bytes of randomness.
 *
 *  Runs in variable time.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ellsq_encode(
    const secp521r1_context *ctx,
    unsigned char *ell132,
    const secp521r1_pubkey *pubkey,
    const unsigned char *rnd32
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

/** Decode a 132-byte ElligatorSquared encoded public key.
 *
 *  Every 132-byte array decodes to a valid non-infinity curve point (if the sum
 *  of the two SSWU map points equals the point at infinity, deterministically
 *  falls back to the generator G).
 *
 *  Returns: 1 on success, 0 on invalid arguments.
 *  Args:    ctx:       pointer to a context object.
 *  Out:     pubkey:    pointer to a secp521r1_pubkey to be filled.
 *  In:      ell132:    pointer to a 132-byte array to decode.
 *
 *  Runs in variable time.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ellsq_decode(
    const secp521r1_context *ctx,
    secp521r1_pubkey *pubkey,
    const unsigned char *ell132
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/** Compute a 132-byte ElligatorSquared public key for a secret key.
 *
 *  Constant time in seckey66 and auxrnd32, but not in the resulting public key.
 *
 *  Returns: 1: secret was valid, encoded public key was stored.
 *           0: secret was invalid.
 *  Args:    ctx:       pointer to a context object
 *                      (not secp521r1_context_static).
 *  Out:     ell132:    pointer to a 132-byte array to receive the encoding.
 *  In:      seckey66:  pointer to a 66-byte secret key.
 *           auxrnd32:  (optional) pointer to 32 bytes of fresh randomness.
 *                      WARNING: passing NULL yields a deterministic encoding
 *                      for a given seckey66, which is linkable if the key is
 *                      reused across sessions. Callers relying on key-hiding /
 *                      censorship resistance MUST pass fresh 32-byte randomness.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ellsq_create(
    const secp521r1_context *ctx,
    unsigned char *ell132,
    const unsigned char *seckey66,
    const unsigned char *auxrnd32
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/** Given a private key and ElligatorSquared public keys sent in both
 *  directions, compute a shared secret using x-only ECDH.
 *
 *  Constant time in seckey66.
 *
 *  Returns: 1: shared secret was successfully computed.
 *           0: seckey66 was invalid or hashfp returned 0.
 *  Args:    ctx:       pointer to a context object.
 *  Out:     output:    pointer to an array to be filled by hashfp.
 *  In:      ell_a132:  pointer to the 132-byte encoded public key of party A.
 *           ell_b132:  pointer to the 132-byte encoded public key of party B.
 *           seckey66:  pointer to our 66-byte secret key.
 *           party:     0 if we are party A, non-zero if we are party B.
 *           hashfp:    pointer to a hash function (NULL selects
 *                      secp521r1_ellsq_xdh_hash_function_bip324).
 *           data:      arbitrary data pointer passed through to hashfp.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ellsq_xdh(
    const secp521r1_context *ctx,
    unsigned char *output,
    const unsigned char *ell_a132,
    const unsigned char *ell_b132,
    const unsigned char *seckey66,
    int party,
    secp521r1_ellsq_xdh_hash_function hashfp,
    void *data
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4) SECP521R1_ARG_NONNULL(5);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_ELLSQ_H */

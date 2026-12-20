#ifndef SECP521R1_SCHNORRSIG_H
#define SECP521R1_SCHNORRSIG_H

#include "secp521r1.h"
#include "secp521r1_extrakeys.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Roasbeef libp521/v4 packed66 Schnorr & Adaptor Signatures (132 bytes: packed66(R) || BE66(s)).
 * Uses full (x, y) points (zero x-only parity negation) and length-framed SHAKE256
 * domain separation with 528-bit wide scalar reduction (TVD ~ 2^-262.49). */
#define SECP521R1_SCHNORRSIG_BYTES 132

/* Create a 132-byte libp521/v4 Schnorr signature.
 * aux_rand32 may be NULL (treated as 32 zero bytes, matching libp521/v4 deterministic mode). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_schnorrsig_sign(
    const secp521r1_context *ctx,
    unsigned char *sig132,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_keypair *keypair,
    const unsigned char *aux_rand32
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(5);

/* Verify a 132-byte libp521/v4 Schnorr signature (accelerated by 2D Antipa Half-GCD). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_schnorrsig_verify(
    const secp521r1_context *ctx,
    const unsigned char *sig132,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_pubkey *pubkey
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(5);

/* Create a 132-byte libp521/v4 Schnorr adaptor pre-signature encrypted under adaptor_point T. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_adaptor_presign(
    const secp521r1_context *ctx,
    unsigned char *presig132,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_keypair *keypair,
    const secp521r1_pubkey *adaptor_point,
    const unsigned char *aux_rand32
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(5) SECP521R1_ARG_NONNULL(6);

/* Verify a 132-byte libp521/v4 Schnorr adaptor pre-signature against (pubkey, adaptor_point). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_adaptor_preverify(
    const secp521r1_context *ctx,
    const unsigned char *presig132,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_pubkey *pubkey,
    const secp521r1_pubkey *adaptor_point
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(5) SECP521R1_ARG_NONNULL(6);

/* Complete a pre-signature using the 66-byte adaptor secret t (s = z + t mod n). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_adaptor_adapt(
    const secp521r1_context *ctx,
    unsigned char *sig132,
    const unsigned char *presig132,
    const unsigned char *adaptor_secret66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

/* Extract the 66-byte adaptor secret t = (s - z) mod n from a completed signature and
 * pre-signature, verifying that t * G == adaptor_point (if adaptor_point != NULL). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_adaptor_extract(
    const secp521r1_context *ctx,
    unsigned char *adaptor_secret66,
    const unsigned char *sig132,
    const unsigned char *presig132,
    const secp521r1_pubkey *adaptor_point
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_SCHNORRSIG_H */

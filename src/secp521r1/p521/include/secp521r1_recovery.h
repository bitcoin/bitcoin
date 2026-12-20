#ifndef SECP521R1_RECOVERY_H
#define SECP521R1_RECOVERY_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque recoverable ECDSA signature (133 bytes: r[66] || s[66] || recid[1]). */
typedef struct {
    unsigned char data[133];
} secp521r1_ecdsa_recoverable_signature;

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ecdsa_recoverable_signature_parse_compact(
    const secp521r1_context *ctx,
    secp521r1_ecdsa_recoverable_signature *sig,
    const unsigned char *input132,
    int recid
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API int secp521r1_ecdsa_recoverable_signature_convert(
    const secp521r1_context *ctx,
    secp521r1_ecdsa_signature *sig,
    const secp521r1_ecdsa_recoverable_signature *sigin
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API int secp521r1_ecdsa_recoverable_signature_serialize_compact(
    const secp521r1_context *ctx,
    unsigned char *output132,
    int *recid,
    const secp521r1_ecdsa_recoverable_signature *sig
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ecdsa_sign_recoverable(
    const secp521r1_context *ctx,
    secp521r1_ecdsa_recoverable_signature *sig,
    const unsigned char *msghash64,
    const unsigned char *seckey66,
    secp521r1_nonce_function noncefp,
    const void *ndata
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_ecdsa_recover(
    const secp521r1_context *ctx,
    secp521r1_pubkey *pubkey,
    const secp521r1_ecdsa_recoverable_signature *sig,
    const unsigned char *msghash64
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_RECOVERY_H */

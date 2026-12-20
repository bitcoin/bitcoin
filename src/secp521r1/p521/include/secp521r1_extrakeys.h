#ifndef SECP521R1_EXTRAKEYS_H
#define SECP521R1_EXTRAKEYS_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Opaque full (x, y) keypair: secret scalar (66B) || public key (132B) = 198 bytes.
 * Unlike BIP 340 x-only keys, P-521 packed66 carries y-parity explicitly so no parity
 * normalization or silent secret negation ever occurs. */
typedef struct {
    unsigned char data[198];
} secp521r1_keypair;

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_keypair_create(
    const secp521r1_context *ctx,
    secp521r1_keypair *keypair,
    const unsigned char *seckey66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_keypair_sec(
    const secp521r1_context *ctx,
    unsigned char *seckey66,
    const secp521r1_keypair *keypair
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_keypair_pub(
    const secp521r1_context *ctx,
    secp521r1_pubkey *pubkey,
    const secp521r1_keypair *keypair
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Additive tweak of a full (x, y) keypair: (d, P) -> (d + tweak, P + tweak*G). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_keypair_tweak_add(
    const secp521r1_context *ctx,
    secp521r1_keypair *keypair,
    const unsigned char *tweak66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_EXTRAKEYS_H */

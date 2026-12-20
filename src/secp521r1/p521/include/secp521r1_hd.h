#ifndef SECP521R1_HD_H
#define SECP521R1_HD_H

#include "secp521r1.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Roasbeef libp521/v4 HD Key Derivation (64-byte chaincode, 146-byte extended key encoding). */
#define SECP521R1_HD_CHAINCODE_BYTES 64
#define SECP521R1_HD_KEY_ID_BYTES    32
#define SECP521R1_HD_EXTKEY_BYTES   146
#define SECP521R1_HD_HARDENED_BIT   0x80000000UL

/* Opaque extended private key (146 bytes serialized layout internally). */
typedef struct {
    unsigned char data[146];
} secp521r1_hd_xpriv;

/* Opaque extended public key (146 bytes serialized layout internally). */
typedef struct {
    unsigned char data[146];
} secp521r1_hd_xpub;

/* Derive a master extended private key from a 32..64-byte seed. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_master(
    const secp521r1_context *ctx,
    secp521r1_hd_xpriv *xpriv,
    const unsigned char *seed,
    size_t seedlen
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Neuter an extended private key to its corresponding extended public key. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpub_from_xpriv(
    const secp521r1_context *ctx,
    secp521r1_hd_xpub *xpub,
    const secp521r1_hd_xpriv *xpriv
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Derive a child extended private key (hardened if index >= 0x80000000, normal otherwise). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_derive_priv(
    const secp521r1_context *ctx,
    secp521r1_hd_xpriv *child,
    const secp521r1_hd_xpriv *parent,
    unsigned int index
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Derive a non-hardened child extended public key (index < 0x80000000). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_derive_pub(
    const secp521r1_context *ctx,
    secp521r1_hd_xpub *child,
    const secp521r1_hd_xpub *parent,
    unsigned int index
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Compute the 32-byte libp521/v4 key identifier D(32, "hd/id", packed66(pk)). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_key_id(
    const secp521r1_context *ctx,
    unsigned char *out32,
    const secp521r1_pubkey *pubkey
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Extract the 66-byte secret key and/or 64-byte chaincode from an xpriv. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpriv_seckey(
    const secp521r1_context *ctx,
    unsigned char *seckey66,
    const secp521r1_hd_xpriv *xpriv
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Extract the public key from an xpub. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpub_pubkey(
    const secp521r1_context *ctx,
    secp521r1_pubkey *pubkey,
    const secp521r1_hd_xpub *xpub
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Serialize / parse canonical 146-byte libp521/v4 extended keys. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpriv_serialize(
    const secp521r1_context *ctx,
    unsigned char *out146,
    const secp521r1_hd_xpriv *xpriv
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpriv_parse(
    const secp521r1_context *ctx,
    secp521r1_hd_xpriv *xpriv,
    const unsigned char *in146
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpub_serialize(
    const secp521r1_context *ctx,
    unsigned char *out146,
    const secp521r1_hd_xpub *xpub
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_hd_xpub_parse(
    const secp521r1_context *ctx,
    secp521r1_hd_xpub *xpub,
    const unsigned char *in146
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_HD_H */

#ifndef SECP521R1_MUSIG_H
#define SECP521R1_MUSIG_H

#include "secp521r1.h"
#include "secp521r1_extrakeys.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Roasbeef libp521/v4 packed66 MuSig2 (full (x, y) points, zero x-only parity negation,
 * SHAKE256 framed domain separation, supports bound / preprocessed / early-reserved nonces,
 * additive key tweaks, and optional adaptor point). */

#define SECP521R1_MUSIG_PUBNONCE_BYTES   132
#define SECP521R1_MUSIG_AGGNONCE_BYTES   132
#define SECP521R1_MUSIG_PARTIAL_SIG_BYTES 66

typedef struct {
    unsigned char data[398];
} secp521r1_musig_keyagg_cache;

/* Opaque MuSig2 secret nonce (contains secret scalars k1, k2, signer pubkey,
 * authenticated nonce-mode context binding, and integrity MAC).
 * Pre-release struct layout: 317 bytes (not binary-compatible with earlier
 * 268-byte drafts; internal magic versioned accordingly).
 *
 * SECURITY WARNING:
 *   Unlike other opaque structs in this library, secp521r1_musig_secnonce
 *   MUST NEVER be copied, serialized, or backed up (including by C struct
 *   assignment or memcpy). secp521r1_musig_partial_sign scrubs only the
 *   specific struct instance passed to it; signing across sessions with any
 *   retained copy of the same secnonce exposes the signer's long-term private
 *   key via linear-system key recovery! */
typedef struct {
    unsigned char data[317];
} secp521r1_musig_secnonce;

typedef struct {
    unsigned char data[268];
} secp521r1_musig_pubnonce;

typedef struct {
    unsigned char data[268];
} secp521r1_musig_aggnonce;

/* Opaque MuSig2 session state.
 * Pre-release struct layout: 398 bytes (not binary-compatible with earlier
 * 334-byte drafts; internal magic versioned accordingly). */
typedef struct {
    unsigned char data[398];
} secp521r1_musig_session;

typedef struct {
    unsigned char data[70];
} secp521r1_musig_partial_sig;

/* Parse and serialize 132-byte pubnonces (packed66(R1) || packed66(R2)). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_pubnonce_parse(
    const secp521r1_context *ctx,
    secp521r1_musig_pubnonce *nonce,
    const unsigned char *in132
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_pubnonce_serialize(
    const secp521r1_context *ctx,
    unsigned char *out132,
    const secp521r1_musig_pubnonce *nonce
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Parse and serialize 132-byte aggregate nonces (packed66(U) || packed66(V)). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_aggnonce_parse(
    const secp521r1_context *ctx,
    secp521r1_musig_aggnonce *nonce,
    const unsigned char *in132
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_aggnonce_serialize(
    const secp521r1_context *ctx,
    unsigned char *out132,
    const secp521r1_musig_aggnonce *nonce
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Parse and serialize 66-byte partial signatures (BE66(s_i)). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_partial_sig_parse(
    const secp521r1_context *ctx,
    secp521r1_musig_partial_sig *sig,
    const unsigned char *in66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_partial_sig_serialize(
    const secp521r1_context *ctx,
    unsigned char *out66,
    const secp521r1_musig_partial_sig *sig
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Aggregate >= 2 distinct public keys into an aggregate public key Q and keyagg_cache.
 * Rejects duplicate public keys per libp521/v4. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_pubkey_agg(
    const secp521r1_context *ctx,
    secp521r1_pubkey *agg_pk,
    secp521r1_musig_keyagg_cache *keyagg_cache,
    const secp521r1_pubkey *const *pubkeys,
    size_t n_pubkeys
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(4);

/* Retrieve the current (possibly tweaked) aggregate public key from keyagg_cache. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_pubkey_get(
    const secp521r1_context *ctx,
    secp521r1_pubkey *agg_pk,
    const secp521r1_musig_keyagg_cache *keyagg_cache
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Apply an additive scalar tweak to the aggregate public key in keyagg_cache:
 * Q' = Q + tweak*G, tweak_acc' = tweak_acc + tweak (mod n). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_pubkey_ec_tweak_add(
    const secp521r1_context *ctx,
    secp521r1_pubkey *output_pubkey,
    secp521r1_musig_keyagg_cache *keyagg_cache,
    const unsigned char *tweak66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

/* Generate a MuSig2 secret/public nonce pair in one of the three libp521/v4 modes:
 * - Bound (known roster + msg):       keyagg_cache != NULL && msg != NULL -> musig/nonce{1,2}
 *   (binds secnonce to the full keyagg_cache and msg; partial_sign rejects mismatches.
 *    Note: msg != NULL with msglen == 0 selects bound mode for the empty message;
 *    msg == NULL with msglen != 0 is rejected as an illegal argument.)
 * - Preprocessed (known roster only): keyagg_cache != NULL && msg == NULL -> musig/pre/nonce{1,2}
 *   (binds secnonce to the full keyagg_cache; partial_sign rejects a different roster/tweak)
 * - Early-reserved (before roster):   keyagg_cache == NULL && msg == NULL -> musig/early/nonce{1,2}
 *
 * NOTE: Adaptor points and aggregate nonces are not inputs to nonce_gen and are
 * NOT bound by these context hashes; reusing a copied secnonce across different
 * adaptor points or aggregate nonces still exposes the private key. NEVER copy,
 * serialize, or back up the output secnonce.
 *
 * session_secrand32 MUST be fresh uniform randomness (32 bytes, all-zero rejected).
 * On success, session_secrand32 is unconditionally zeroed to help prevent accidental reuse. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_nonce_gen(
    const secp521r1_context *ctx,
    secp521r1_musig_secnonce *secnonce,
    secp521r1_musig_pubnonce *pubnonce,
    unsigned char *session_secrand32,
    const unsigned char *seckey66,
    const secp521r1_pubkey *pubkey,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_musig_keyagg_cache *keyagg_cache
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4) SECP521R1_ARG_NONNULL(5) SECP521R1_ARG_NONNULL(6);

/* Deterministic counter-based MuSig2 nonce generation (for hardware wallets / RNG-free signers).
 * Derives a unique 32-byte session secret from (nonrepeating_cnt, keypair, extra_input32) via
 * libp521/v4 SHAKE256 ("musig/counter/rand") and invokes secp521r1_musig_nonce_gen.
 * CRITICAL: nonrepeating_cnt MUST NEVER repeat for the same keypair! */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_nonce_gen_counter(
    const secp521r1_context *ctx,
    secp521r1_musig_secnonce *secnonce,
    secp521r1_musig_pubnonce *pubnonce,
    uint64_t nonrepeating_cnt,
    const secp521r1_keypair *keypair,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_musig_keyagg_cache *keyagg_cache,
    const unsigned char *extra_input32
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(5);

/* Aggregate participant pubnonces into aggnonce (U = sum R_{i,1}, V = sum R_{i,2}).
 * Low-level upstream-compatible summation: does not perform stateful per-signer
 * deduplication (callers enforcing Roasbeef's one-pair-per-signer registration
 * rule must track signer slots at the session layer). */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_nonce_agg(
    const secp521r1_context *ctx,
    secp521r1_musig_aggnonce *aggnonce,
    const secp521r1_musig_pubnonce *const *pubnonces,
    size_t n_pubnonces
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/* Finalize signing session (computes binding coefficient b, effective nonce R = U + b*V [+ T],
 * and Schnorr challenge e). adaptor may be NULL. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_nonce_process(
    const secp521r1_context *ctx,
    secp521r1_musig_session *session,
    const secp521r1_musig_aggnonce *aggnonce,
    const unsigned char *msg,
    size_t msglen,
    const secp521r1_musig_keyagg_cache *keyagg_cache,
    const secp521r1_pubkey *adaptor
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(6);

/* Create a partial signature.
 *
 * Best-effort scrubbing unconditionally zeros the passed secnonce struct instance
 * before validating other arguments, AND enforces bound/preprocessed context
 * hashes (rejecting a mismatched message or keyagg_cache/tweak). However,
 * scrubbing CANNOT invalidate any copy made by the caller: NEVER copy, serialize,
 * or back up secnonce, as reusing a copied secnonce across sessions leaks the
 * signer's private key. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_partial_sign(
    const secp521r1_context *ctx,
    secp521r1_musig_partial_sig *partial_sig,
    secp521r1_musig_secnonce *secnonce,
    const secp521r1_keypair *keypair,
    const secp521r1_musig_keyagg_cache *keyagg_cache,
    const secp521r1_musig_session *session
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4) SECP521R1_ARG_NONNULL(5) SECP521R1_ARG_NONNULL(6);

/* Verify a participant's partial signature. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_partial_sig_verify(
    const secp521r1_context *ctx,
    const secp521r1_musig_partial_sig *partial_sig,
    const secp521r1_musig_pubnonce *pubnonce,
    const secp521r1_pubkey *pubkey,
    const secp521r1_musig_keyagg_cache *keyagg_cache,
    const secp521r1_musig_session *session
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4) SECP521R1_ARG_NONNULL(5) SECP521R1_ARG_NONNULL(6);

/* Aggregate partial signatures into a 132-byte libp521/v4 Schnorr (or adaptor pre-) signature.
 *
 * IMPORTANT: Returning 1 means ONLY that parsing and scalar addition succeeded;
 * it does NOT imply that the resulting signature is valid! Callers MUST verify
 * every partial signature with secp521r1_musig_partial_sig_verify, or (when
 * ENABLE_MODULE_SCHNORRSIG is enabled) verify the final signature with
 * secp521r1_schnorrsig_verify / secp521r1_adaptor_preverify. */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_musig_partial_sig_agg(
    const secp521r1_context *ctx,
    unsigned char *sig132,
    const secp521r1_musig_session *session,
    const secp521r1_musig_partial_sig *const *partial_sigs,
    size_t n_sigs
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_MUSIG_H */

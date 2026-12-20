#ifndef SECP521R1_SILENTPAYMENTS_H
#define SECP521R1_SILENTPAYMENTS_H

#include <stddef.h>
#include <stdint.h>
#include "secp521r1.h"
#include "secp521r1_extrakeys.h"

#ifdef __cplusplus
extern "C" {
#endif

/** This module provides an implementation of Silent Payments adapted from
 *  BIP 352 for NIST P-521 (secp521r1) with Roasbeef libp521/v4 full (x, y)
 *  packed66 public keys and length-framed SHAKE256 domain separation.
 *
 *  Unlike secp256k1 (which splits inputs into plain and x-only taproot keys
 *  and outputs x-only keys), secp521r1 uses full (x, y) public keys
 *  (secp521r1_pubkey, serialized in 66 bytes via SECP521R1_EC_PACKED:
 *  bit 7 of byte 0 = y-parity, bits 6..1 = 0, bit 0 = x[520]) everywhere:
 *    - No parity negation is applied to keypair inputs or generated outputs.
 *    - Generated outputs and scanned transaction outputs are full
 *      secp521r1_pubkey values (including the valid x = 0 curve points).
 *    - Prevouts summaries accept a single array of secp521r1_pubkey pointers.
 *    - Domain-separated scalar hashes use libp521/v4 length-framed SHAKE256
 *      D(66, tag, ...) with top 7 bits cleared (h[0] &= 0x01) and rejection
 *      if 0 or >= n (rejection probability (2^521 - n) / 2^521 < 2^-260),
 *      under tags:
 *        "sp/inputs"
 *        "sp/sharedsecret"
 *        "sp/label"
 *
 *  See p521/doc/silentpayments.md for the full specification.
 */

/** Maximum number of Silent Payments recipients per group (i.e. recipients
 *  sharing the same scan public key) as per BIP 352. */
#define SECP521R1_SILENTPAYMENTS_RECIPIENT_GROUP_LIMIT 2323

/** Serialized byte length of a secp521r1 Silent Payments label (packed66). */
#define SECP521R1_SILENTPAYMENTS_LABEL_SERIALIZED_BYTES 66

/** The data from a single recipient address.
 *
 *  `index` must be set to the position (starting with 0) of this recipient in
 *  the `recipients` array passed to
 *  `secp521r1_silentpayments_sender_create_outputs`.
 */
typedef struct secp521r1_silentpayments_recipient {
    secp521r1_pubkey scan_pubkey;
    secp521r1_pubkey spend_pubkey;
    size_t index;
} secp521r1_silentpayments_recipient;

/** Create Silent Payments outputs for recipient(s).
 *
 *  Returns: 1 if creation of outputs was successful.
 *           0 on failure (invalid secret key, group size > limit, zero sum,
 *             degenerate hash/output, or illegal argument).
 *
 *  Args:                ctx: pointer to a context object
 *                            (not secp521r1_context_static).
 *  Out:   generated_outputs: array of pointers to secp521r1_pubkey, one per
 *                            recipient (zeroed on error).
 *  In:           recipients: array of pointers to recipients (temporarily
 *                            reordered during execution and restored before
 *                            returning).
 *              n_recipients: size of recipients array (> 0).
 *       outpoint_smallest36: serialized 36-byte lexicographically smallest
 *                            outpoint from all transaction inputs.
 *                  keypairs: array of pointers to keypair inputs (may be NULL
 *                            if n_keypairs == 0).
 *                n_keypairs: size of keypairs array.
 *                   seckeys: array of pointers to 66-byte secret keys (may be
 *                            NULL if n_seckeys == 0).
 *                 n_seckeys: size of seckeys array (n_keypairs + n_seckeys > 0).
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_sender_create_outputs(
    const secp521r1_context *ctx,
    secp521r1_pubkey **generated_outputs,
    const secp521r1_silentpayments_recipient **recipients,
    size_t n_recipients,
    const unsigned char *outpoint_smallest36,
    const secp521r1_keypair * const *keypairs,
    size_t n_keypairs,
    const unsigned char * const *seckeys,
    size_t n_seckeys
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(5);

/** Opaque data structure that holds a Silent Payments label.
 *
 *  Guaranteed to be 136 bytes in size. Serialized and parsed with
 *  `secp521r1_silentpayments_recipient_label_serialize` and
 *  `secp521r1_silentpayments_recipient_label_parse`.
 */
typedef struct secp521r1_silentpayments_label {
    unsigned char data[136];
} secp521r1_silentpayments_label;

/** Parse a 66-byte packed Silent Payments label.
 *
 *  Returns: 1 when the label could be parsed, 0 otherwise.
 *  Args:    ctx: pointer to a context object.
 *  Out:   label: pointer to a label object.
 *  In:     in66: pointer to the 66-byte serialized packed label.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_recipient_label_parse(
    const secp521r1_context *ctx,
    secp521r1_silentpayments_label *label,
    const unsigned char *in66
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/** Serialize a Silent Payments label to 66-byte packed format.
 *
 *  Returns: 1 on success, 0 on invalid arguments.
 *  Args:    ctx: pointer to a context object.
 *  Out:   out66: pointer to a 66-byte array to store the serialized label.
 *  In:    label: pointer to the label.
 */
SECP521R1_API int secp521r1_silentpayments_recipient_label_serialize(
    const secp521r1_context *ctx,
    unsigned char *out66,
    const secp521r1_silentpayments_label *label
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/** Create Silent Payments label tweak and label.
 *
 *  Constant time in scan_key66 and label_tweak66.
 *
 *  Returns: 1 on success, 0 if scan_key66 is invalid or derived tweak is invalid.
 *  Args:                ctx: pointer to a context object
 *                            (not secp521r1_context_static).
 *  Out:               label: pointer to the resulting label.
 *             label_tweak66: pointer to the 66-byte label tweak.
 *  In:           scan_key66: pointer to the recipient's 66-byte scan secret key.
 *                         m: integer for the m-th label (0 is used for change).
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_recipient_label_create(
    const secp521r1_context *ctx,
    secp521r1_silentpayments_label *label,
    unsigned char *label_tweak66,
    const unsigned char *scan_key66,
    uint32_t m
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

/** Create Silent Payments labeled spend public key:
 *  labeled_spend_pubkey = unlabeled_spend_pubkey + label.
 *
 *  Returns: 1 on success, 0 if spend pubkey and label sum to infinity.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_recipient_create_labeled_spend_pubkey(
    const secp521r1_context *ctx,
    secp521r1_pubkey *labeled_spend_pubkey,
    const secp521r1_pubkey *unlabeled_spend_pubkey,
    const secp521r1_silentpayments_label *label
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(4);

/** Opaque data structure that holds Silent Payments prevouts summary data.
 *
 *  Guaranteed to be 203 bytes in size. Contains no secret data.
 */
typedef struct secp521r1_silentpayments_prevouts_summary {
    unsigned char data[203];
} secp521r1_silentpayments_prevouts_summary;

/** Compute Silent Payments prevouts summary from prevout public keys and
 *  smallest transaction outpoint.
 *
 *  Returns: 1 on success, 0 if n_pubkeys == 0, pubkeys sum to infinity, or
 *           the input hash is invalid.
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_recipient_prevouts_summary_create(
    const secp521r1_context *ctx,
    secp521r1_silentpayments_prevouts_summary *prevouts_summary,
    const unsigned char *outpoint_smallest36,
    const secp521r1_pubkey * const *pubkeys,
    size_t n_pubkeys
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(2) SECP521R1_ARG_NONNULL(3);

/** Type of callback function for label lookups.
 *
 *  Returns: pointer to the 66-byte label tweak if matched, or NULL otherwise.
 *  In:      label66: pointer to the 66-byte packed serialized label.
 *     label_context: pointer to the recipient's label cache.
 */
typedef const unsigned char* (*secp521r1_silentpayments_label_lookup)(
    const unsigned char *label66,
    const void *label_context
);

/** Found output struct holding a matched output and spending data. */
typedef struct secp521r1_silentpayments_found_output {
    secp521r1_pubkey output;
    unsigned char tweak[66];
    int found_with_label;
    secp521r1_silentpayments_label label;
} secp521r1_silentpayments_found_output;

/** Scan for Silent Payments transaction outputs.
 *
 *  All n_tx_outputs supplied in tx_outputs may be inspected; the derived tweak
 *  counter k and maximum number of matched outputs recorded are bounded by
 *  SECP521R1_SILENTPAYMENTS_RECIPIENT_GROUP_LIMIT (2323) per transaction (so
 *  at most 2323 outputs belonging to this recipient can be matched in a single
 *  transaction).
 *
 *  Returns: 1 if scanning succeeded, 0 on invalid arguments, invalid/corrupted
 *           prevouts_summary, invalid scan_key66, or invalid derived tweak.
 *  Args:    ctx:                    pointer to a context object.
 *  Out:     found_outputs:          array of pointers to allocated found_output
 *                                   structs to populate. MUST have the same
 *                                   length as tx_outputs (n_tx_outputs entries;
 *                                   may be NULL only if n_tx_outputs == 0).
 *                                   Zeroed on failure.
 *           n_found_outputs:        pointer to uint32_t receiving the number of
 *                                   matched outputs written into found_outputs
 *                                   (never exceeds min(n_tx_outputs,
 *                                   SECP521R1_SILENTPAYMENTS_RECIPIENT_GROUP_LIMIT)).
 *  In:      tx_outputs:             array of pointers to n_tx_outputs transaction
 *                                   output public keys (may be NULL if n_tx_outputs == 0).
 *           n_tx_outputs:           number of transaction outputs in tx_outputs.
 *           scan_key66:             66-byte recipient scan secret key.
 *           prevouts_summary:       untrusted prevouts summary from the sender/tx.
 *           unlabeled_spend_pubkey: recipient's unlabeled spend public key.
 *           label_lookup:           optional callback to look up labels (may be NULL).
 *           label_context:          opaque pointer passed to label_lookup (may be NULL).
 */
SECP521R1_API SECP521R1_WARN_UNUSED_RESULT int secp521r1_silentpayments_recipient_scan_outputs(
    const secp521r1_context *ctx,
    secp521r1_silentpayments_found_output **found_outputs,
    uint32_t *n_found_outputs,
    const secp521r1_pubkey * const *tx_outputs,
    size_t n_tx_outputs,
    const unsigned char *scan_key66,
    const secp521r1_silentpayments_prevouts_summary *prevouts_summary,
    const secp521r1_pubkey *unlabeled_spend_pubkey,
    secp521r1_silentpayments_label_lookup label_lookup,
    const void *label_context
) SECP521R1_ARG_NONNULL(1) SECP521R1_ARG_NONNULL(3) SECP521R1_ARG_NONNULL(6) SECP521R1_ARG_NONNULL(7) SECP521R1_ARG_NONNULL(8);

#ifdef __cplusplus
}
#endif

#endif /* SECP521R1_SILENTPAYMENTS_H */

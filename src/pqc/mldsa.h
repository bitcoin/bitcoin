// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_PQC_MLDSA_H
#define BITCOIN_PQC_MLDSA_H

#include <cstddef>
#include <span>

/** Post-quantum signature primitives used by the P2PQ prototype.
 *
 * This module is a thin wrapper over a vetted implementation (OpenSSL 3.5+
 * provides ML-DSA as specified by FIPS 204). It deliberately contains no
 * cryptography of its own: no key generation, no sampling, no arithmetic.
 *
 * The prototype only needs verification on the consensus path, so that is
 * all that is exposed here. Signing and key generation live outside the
 * node (see test/functional/feature_pqc_witness.py).
 */
namespace pqc {

/** FIPS 204 ML-DSA-65 sizes. */
inline constexpr size_t MLDSA65_PUBKEY_SIZE{1952};
inline constexpr size_t MLDSA65_SIG_SIZE{3309};

/** Verify a pure ML-DSA-65 signature over an arbitrary message.
 *
 * @param[in] pubkey  Encoded public key, exactly MLDSA65_PUBKEY_SIZE bytes.
 * @param[in] msg     Message that was signed.
 * @param[in] sig     Encoded signature, exactly MLDSA65_SIG_SIZE bytes.
 * @return true only if the signature is valid for the key and message.
 *
 * Any malformed input, unsupported provider or internal error returns false.
 * The function never throws and never terminates the process.
 */
bool VerifyMLDSA65(std::span<const unsigned char> pubkey,
                   std::span<const unsigned char> msg,
                   std::span<const unsigned char> sig);

} // namespace pqc

#endif // BITCOIN_PQC_MLDSA_H

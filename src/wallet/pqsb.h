// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_WALLET_PQSB_H
#define BITCOIN_WALLET_PQSB_H

#include <addresstype.h>
#include <primitives/transaction.h>
#include <script/pqsb.h>
#include <util/result.h>
#include <wallet/wallet.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

class CScript;
class PartiallySignedTransaction;
class SigningProvider;

namespace wallet {
//! The locks of table 1 of the PQSB paper by their forgery target in bits, and weaker ones for testing.
std::optional<pqsb::Params> PQSBLevel(int bits);

//! Number of locks of a level that the wallet has beyond those it handed out, for a restored backup to find their payments.
inline constexpr uint32_t PQSB_LOOKAHEAD{20};

/**
 * Hand out the next lock of a level. The keys of a lock derive from the HD key of the wallet at the hardened
 * path m/PURPOSE/coin_type/level/secret/index, in which secret is 0 for the key of the script and 1 for the
 * seed of the hash-based secrets, whose public key is never used. This fails if the wallet finds payments to
 * all locks that it knew, since it has not looked for payments to the next ones.
 */
util::Result<CTxDestination> CreatePQSBDestination(CWallet& wallet, int level, const std::string& label) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

std::optional<pqsb::Lock> GetPQSBLock(const SigningProvider& provider, const CScript& script_pubkey);

/**
 * Whether the wallet should not show the extended public key at this path of its HD keys. From it a quantum
 * computer gets the secrets of locks. That is so for the keys on the paths of locks, and for an HD key itself
 * if the wallet has a lock.
 */
bool HidesPQSBXpub(const CWallet& wallet, const std::vector<uint32_t>& path = {}) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
//! The extended public keys of the HD keys of the wallet in their text form, if it should not show them.
std::vector<std::string> HiddenPQSBXpubs(const CWallet& wallet) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

//! The one of these outputs that belongs to a lock of the wallet. One nonce has to solve a lock, so a transaction cannot spend two.
util::Result<std::optional<COutPoint>> FindPQSBInput(const CWallet& wallet, std::span<const COutPoint> prevouts) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

struct PQSBSignOptions {
    int threads{1};
    //! Sign although the key of the lock signed before.
    bool allow_key_reuse{false};
    //! Carry the nonce in the last output, which has to be the empty pqsb::NonceScript().
    bool output_nonce{false};
};

/**
 * Sign the input nIn of a transaction, which spends a lock of the wallet. The search for the signature sets
 * nLockTime and the nSequence of that input, or the data of the last output, so other inputs are signed after
 * it. The inputs stay locked during the search. Unless reuse is allowed, this fails if the key of the lock
 * signed another transaction. It also fails if the output is not confirmed or the transaction could not
 * confirm. The wallet records a signature before it returns it.
 *
 * @return The number of nonces tried.
 */
util::Result<uint64_t> SignPQSB(CWallet& wallet, CMutableTransaction& tx, unsigned int nIn, const PQSBSignOptions& options) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

/**
 * Sign the input of a PSBT that spends a lock of the wallet, if it has one that is not signed. No other input
 * may have a signature yet, and the wallet has to be able to sign them all.
 *
 * @return The number of nonces tried, if there was such an input.
 */
util::Result<std::optional<uint64_t>> SignPQSB(CWallet& wallet, PartiallySignedTransaction& psbtx, const PQSBSignOptions& options) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

struct PQSBSearch {
    COutPoint prevout;
    uint64_t nonces;
    std::chrono::seconds duration;
};

//! The searches for a signature that run in the wallet.
std::vector<PQSBSearch> GetPQSBSearches(const CWallet& wallet);
//! Stop them and return their number.
size_t AbortPQSBSearches(const CWallet& wallet);
//! The transactions that keys of locks have signed and that the wallet does not have.
std::vector<CTransactionRef> GetPQSBSignatures(const CWallet& wallet);

struct PQSBSpend {
    CTransactionRef tx;
    //! Number of nonces tried.
    uint64_t tries;
};

//! Sign a transaction whose only input spends a lock of the wallet, see SignPQSB(), and commit it.
util::Result<PQSBSpend> SpendPQSB(CWallet& wallet, CMutableTransaction tx, const PQSBSignOptions& options) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);
} // namespace wallet

#endif // BITCOIN_WALLET_PQSB_H

// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_WALLET_PQSB_H
#define BITCOIN_WALLET_PQSB_H

#include <addresstype.h>
#include <primitives/transaction.h>
#include <script/pqsb.h>
#include <script/script.h>
#include <util/result.h>
#include <wallet/coinselection.h>
#include <wallet/wallet.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

class PartiallySignedTransaction;

namespace wallet {
//! The locks of table 1 of the PQSB paper whose signatures have one arrangement, by their forgery target in bits,
//! and weaker ones on test chains.
std::optional<pqsb::Params> PQSBLevel(int bits);

//! Number of locks of a level that the wallet has beyond those it handed out, for a restored backup to find their payments.
inline constexpr uint32_t PQSB_LOOKAHEAD{20};

//! Confirmations that each transaction signed by the key of a lock needs before the key signs again, if reuse is allowed.
inline constexpr int PQSB_REUSE_CONFIRMATIONS{6};

/**
 * Hand out the next lock of a level. The key in its script derives from the HD key of the wallet at the
 * hardened path m/PURPOSE/coin_type/level/index. Its hash-based secrets derive from that key and a random
 * secret of the wallet that has no public key, which is created with the first lock and which an encrypted
 * wallet stores encrypted. A wallet that finds a payment to a lock
 * that it did not hand out, as after a backup was restored, adds the locks after it and rescans for payments
 * to them before it hands out the next one. The first lock of the wallet adds the first locks of all levels,
 * so that every copy of the wallet that can derive a lock watches it. A wallet whose HD key changed lacks
 * them for the new key, so it adds them and rescans from the time of the key before its first lock. A wallet
 * that has locks hands out none while the node is in initial block download, as it may not know of payments.
 */
util::Result<CTxDestination> CreatePQSBDestination(CWallet& wallet, int level, const std::string& label) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

//! Index of the one of these outputs that belongs to a lock of the wallet. One nonce has to solve a lock, so a transaction cannot spend two.
util::Result<std::optional<unsigned int>> FindPQSBInput(const CWallet& wallet, std::span<const COutPoint> prevouts) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

struct PQSBSignOptions {
    int threads{1};
    //! Sign for another output of a lock whose key signed before, if no transaction that it signed may still
    //! confirm. A payment to such a lock is lost otherwise.
    bool allow_key_reuse{false};
    //! Carry the nonce in the last output, which has to be the empty pqsb::NonceScript().
    bool output_nonce{false};
    //! Only tell whether the key of the lock would sign the transaction, without a search.
    bool check_only{false};
};

/**
 * Sign the input nIn of a transaction, which spends a lock of the wallet. The search for the signature sets
 * nLockTime and the nSequence of that input, or the data of the last output, so other inputs are signed after
 * it. The inputs are locked during the search and until the wallet has the transaction. Unless reuse is
 * allowed, this fails if the key of the lock signed another transaction. It also fails if a transaction
 * that a lock signed spends an input, if an output pays to the lock, if an input is spent or not confirmed,
 * if the transaction could not confirm, or if its fee is below the minimum relay fee or above the limits of
 * the wallet. The wallet records a signature before it returns it, and tx only changes then.
 *
 * @return The number of nonces tried.
 */
util::Result<uint64_t> SignPQSB(CWallet& wallet, CMutableTransaction& tx, unsigned int nIn, const PQSBSignOptions& options) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

/**
 * Sign the input of a PSBT that spends a lock of the wallet, if it has one that is not signed. No other input
 * may have a signature yet, and the wallet has to be able to sign them all, with the sighash type if one is
 * given. The locktime of the PSBT must not delay the transaction, as the search replaces it.
 *
 * @return The number of nonces tried, if there was such an input.
 */
util::Result<std::optional<uint64_t>> SignPQSB(CWallet& wallet, PartiallySignedTransaction& psbtx, const PQSBSignOptions& options, std::optional<int> sighash_type = std::nullopt) EXCLUSIVE_LOCKS_REQUIRED(!wallet.cs_wallet);

struct PQSBSearch {
    COutPoint prevout;
    //! The level of the lock, see PQSBLevel.
    int level;
    uint64_t nonces;
    std::chrono::seconds duration;
};

//! The searches for a signature that run in the wallet.
std::vector<PQSBSearch> GetPQSBSearches(const CWallet& wallet);
//! Stop them and return their number.
size_t AbortPQSBSearches(const CWallet& wallet);
//! The transactions that keys of locks have signed, that the wallet does not have and that can confirm.
std::vector<CTransactionRef> GetPQSBSignatures(const CWallet& wallet);
/**
 * The scripts of the locks of the wallet among these outputs, each with whether its key has signed: the wallet
 * has a transaction that spends an output of the lock, or the record of a signature of its key. SignPQSB signs
 * for no other output of such a lock unless reuse is allowed.
 */
util::Result<std::map<CScript, bool>> GetPQSBLocks(const CWallet& wallet, const std::vector<COutput>& outputs) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
} // namespace wallet

#endif // BITCOIN_WALLET_PQSB_H

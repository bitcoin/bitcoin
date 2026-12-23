// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_INDEX_TXOSPENDERINDEX_H
#define BITCOIN_INDEX_TXOSPENDERINDEX_H

#include <crypto/siphash.h>
#include <index/base.h>
#include <node/tx_lookup_result.h>
#include <primitives/transaction.h>
#include <uint256.h>
#include <util/expected.h>

#include <cstddef>
#include <memory>
#include <optional>
#include <string>

struct CDiskTxPos;
namespace txospenderindex_tests {
class TxoSpenderIndexTest;
} // namespace txospenderindex_tests
struct FlatFilePos;
namespace interfaces {
class Chain;
} // namespace interfaces

inline constexpr bool DEFAULT_TXOSPENDERINDEX{false};

/**
 * TxoSpenderIndex is used to look up which transaction spent a given output.
 * The index is written to a LevelDB database and, for each input of each transaction in a block,
 * records a hash prefix of the outpoint that is spent and the block sequence number and offset of the spending transaction.
 */
class TxoSpenderIndex final : public BaseIndex
{
private:
    friend class txospenderindex_tests::TxoSpenderIndexTest;
    /// Whether the database contains any legacy (disk position) entries.
    const bool m_has_legacy;
    std::unique_ptr<BaseIndex::DB> m_db;
    /// Used to hash the outpoint to compute the key prefix.
    const SipHasher13UJ m_hasher;
    /// Hasher of the legacy entries. Only set if the database contains any.
    std::optional<PresaltedSipHasher> m_legacy_hasher;
    util::Expected<CTransactionRef, std::string> ReadTransaction(const FlatFilePos& pos) const;
    util::Expected<TxFound, std::string> ReadLegacyTransaction(const CDiskTxPos& pos) const;
    /// Look up a spender among the legacy entries.
    util::Expected<TxLookupResult, std::string> FindLegacySpender(const COutPoint& txo) const;

protected:
    bool CustomAppend(const interfaces::BlockInfo& block) override;

    BaseIndex::DB& GetDB() const override;

public:
    explicit TxoSpenderIndex(std::unique_ptr<interfaces::Chain> chain, size_t n_cache_size, bool f_memory = false, bool f_wipe = false);

    /// Pruning is allowed unless the database still contains legacy entries.
    bool AllowPrune() const override { return !m_has_legacy; }

    /**
     * Search the index for a transaction that spends the given outpoint.
     *
     * @param[in] txo  The outpoint to search for.
     *
     * @return  TxFound                  if the output has been spent in the active chain. Contains the spending
     *                                   transaction and the block it was confirmed in.
     *          TxMiss                   if no spend was found in the active chain. Contains the hashes of active
     *                                   chain blocks that may contain the spend but were pruned, if any.
     *          util::Unexpected{error}  if something unexpected happened (e.g. disk or deserialization error).
     */
    util::Expected<TxLookupResult, std::string> FindSpender(const COutPoint& txo) const;
};

#endif // BITCOIN_INDEX_TXOSPENDERINDEX_H

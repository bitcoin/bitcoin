// Copyright (c) 2017-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <index/txindex.h>

#include <chain.h>
#include <common/args.h>
#include <crypto/siphash.h>
#include <dbwrapper.h>
#include <flatfile.h>
#include <index/base.h>
#include <index/disktxpos.h>
#include <index/txindex_key.h>
#include <interfaces/chain.h>
#include <node/blockstorage.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <serialize.h>
#include <streams.h>
#include <sync.h>
#include <tinyformat.h>
#include <uint256.h>
#include <util/check.h>
#include <util/fs.h>
#include <util/log.h>
#include <util/string.h>
#include <validation.h>

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

/** Access to the txindex database (indexes/txindex/) */
class TxIndex::DB : public BaseIndex::DB
{
public:
    explicit DB(size_t n_cache_size, bool f_memory = false, bool f_wipe = false);

    /// Write a block of transaction positions to the DB.
    void WriteTxs(const interfaces::BlockInfo& block);

    /// Used to hash the txid to compute the prefix. Populated by
    /// ReadOrCreateTxidHasher() during CustomInit, null before that.
    std::optional<SipHasher13UJ> m_hasher;

    /// Read the salt used to hash txids, creating a new one only if none is
    /// stored yet. Returns false if a stored salt exists but cannot be read,
    /// which indicates corruption: replacing it would make every hashed
    /// entry unreachable.
    bool ReadOrCreateTxidHasher();

    /// Whether the database contains any legacy ('t' + txid) entries.
    const bool m_has_legacy;

    CBlockLocator ReadBestBlock() const override;
    void WriteBestBlock(CDBBatch& batch, const CBlockLocator& locator) override;

private:
    DB(size_t n_cache_size, bool f_memory, bool f_wipe, bool has_legacy);
};

static fs::path TxIndexDBPath() { return gArgs.GetDataDirNet() / "indexes" / "txindex"; }

TxIndex::DB::DB(size_t n_cache_size, bool f_memory, bool f_wipe) :
    // Bloom filters are built for every key but only consulted by point reads,
    // which iterators bypass: the per-tx hashed ('x') lookups seek with an
    // iterator, and the 's'/'h' point reads are at most one per block against a
    // tiny keyspace. Only the legacy entries' per-tx point lookups benefit, so
    // enable the filters only for databases still containing them.
    DB(n_cache_size, f_memory, f_wipe,
       /*has_legacy=*/!f_memory && !f_wipe && CDBWrapper::HasKeyStartingWith(TxIndexDBPath(), txindex::DB_TXINDEX))
{}

TxIndex::DB::DB(size_t n_cache_size, bool f_memory, bool f_wipe, bool has_legacy) :
    BaseIndex::DB(TxIndexDBPath(), n_cache_size, f_memory, f_wipe, /*f_obfuscate=*/false, /*f_bloom=*/has_legacy),
    m_has_legacy{has_legacy}
{}

bool TxIndex::DB::ReadOrCreateTxidHasher()
{
    const auto salt{ReadOrCreateSalt(*this, txindex::DB_TXID_HASH_SALT)};
    if (!salt) {
        LogError("Cannot read salt in %s: %s; index may be corrupted",
                 fs::PathToString(TxIndexDBPath()), salt.error());
        return false;
    }
    m_hasher = SipHasher13UJ{salt.value().first, salt.value().second};
    return true;
}

CBlockLocator TxIndex::DB::ReadBestBlock() const
{
    CBlockLocator locator;
    if (Read(txindex::DB_BEST_BLOCK_V2, locator)) {
        return locator;
    }
    // If we don't have a locator yet, start from the legacy best block.
    return BaseIndex::DB::ReadBestBlock();
}

void TxIndex::DB::WriteBestBlock(CDBBatch& batch, const CBlockLocator& locator)
{
    batch.Write(txindex::DB_BEST_BLOCK_V2, locator);
}

void TxIndex::DB::WriteTxs(const interfaces::BlockInfo& block)
{
    // A block may be submitted again after it was already indexed, e.g. when it
    // reconnects after a reorg or is re-processed after an unclean shutdown. It
    // keeps its original sequence number, so skip it to avoid duplicate entries.
    if (Exists(txindex::BlockHashKey{block.hash})) return;

    const SipHasher13UJ& hasher{*Assert(m_hasher)};

    uint32_t block_seq{0};
    Read(txindex::DB_NEXT_BLOCK_SEQ, block_seq);

    CDBBatch batch(*this);
    batch.Write(txindex::BlockHashKey{block.hash}, block_seq);
    batch.Write(txindex::BlockSeqKey{block_seq}, block.hash);
    batch.Write(txindex::DB_NEXT_BLOCK_SEQ, block_seq + 1);
    uint32_t tx_offset_in_block{txindex::BLOCK_HEADER_SIZE + GetSizeOfCompactSize(block.data->vtx.size())};
    for (const auto& tx : block.data->vtx) {
        const txindex::DBKey key{txindex::CreateKeyPrefix(hasher, tx->GetHash()),
                                 txindex::BlockTxPosition{block_seq, tx_offset_in_block}};
        batch.Write(key, txindex::EMPTY_VALUE);
        tx_offset_in_block += tx->ComputeTotalSize();
    }
    WriteBatch(batch);
}

TxIndex::TxIndex(std::unique_ptr<interfaces::Chain> chain, size_t n_cache_size, bool f_memory, bool f_wipe)
    : BaseIndex(std::move(chain), "txindex", "txidx"), m_db(std::make_unique<TxIndex::DB>(n_cache_size, f_memory, f_wipe))
{
    if (m_db->m_has_legacy) {
        LogInfo("txindex contains entries in the legacy format, which uses excessive disk space. "
                "To reclaim disk space, stop the node, delete %s and restart to rebuild the index.",
                fs::PathToString(TxIndexDBPath()));
    }
}

TxIndex::~TxIndex() = default;

bool TxIndex::CustomInit(const std::optional<interfaces::BlockRef>& /*block*/)
{
    return m_db->ReadOrCreateTxidHasher();
}

bool TxIndex::CustomAppend(const interfaces::BlockInfo& block)
{
    // Exclude genesis block transaction because outputs are not spendable.
    if (block.height == 0) return true;

    assert(block.data);
    m_db->WriteTxs(block);
    return true;
}

BaseIndex::DB& TxIndex::GetDB() const { return *m_db; }

template <typename... Args>
[[noreturn]] static void WarnAndThrowErr(util::ConstevalFormatString<sizeof...(Args)> fmt, const Args&... args)
{
    const std::string err{tfm::format(fmt, args...)};
    LogWarning("%s", err);
    throw std::runtime_error{err};
}

std::optional<TxIndexResult> TxIndex::FindTx(const Txid& tx_hash) const
{
    struct Candidate {
        FlatFilePos tx_position;
        uint256 block_hash;
        uint32_t block_seq;
        //! Whether this candidate's block is currently in the active chain.
        //! Active chain candidates are attempted first, so duplicate entries
        //! in both active and stale blocks will always return the active block hash.
        bool in_active_chain;
    };
    std::vector<Candidate> candidates;
    {
        std::unique_ptr<CDBIterator> it{m_db->NewIterator()};
        const txindex::TxHashKeyPrefix prefix{txindex::CreateKeyPrefix(*Assert(m_db->m_hasher), tx_hash)};
        txindex::DBKey key{prefix, {}};
        for (it->Seek(key); it->Valid() && it->GetKey(key) && key.hash_prefix == prefix; it->Next()) {
            uint256 candidate_block_hash;
            if (!m_db->Read(txindex::BlockSeqKey{key.pos.block_seq}, candidate_block_hash)) {
                // Read may throw dbwrapper_error.
                // Read returns false for internal deserialize errors or a
                // missing key. A missing key can only happen after corruption.
                WarnAndThrowErr("%s: Corrupt index: block sequence %u not found for txid %s",
                                GetName(), key.pos.block_seq, tx_hash.ToString());
            }
            LOCK(cs_main);
            const CBlockIndex* block_index{m_chainstate->m_blockman.LookupBlockIndex(candidate_block_hash)};
            // Stale entries can remain after an unclean shutdown. Unknown blocks
            // cannot be in the active chain, so skip them.
            if (!block_index) continue;
            const bool in_active_chain{m_chainstate->m_chain.Contains(*block_index)};
            if (!(block_index->nStatus & BLOCK_HAVE_DATA)) {
                // A stale entry may also refer to a known block without data.
                // Skip it if it is not in the active chain.
                if (!in_active_chain) continue;
                WarnAndThrowErr("%s: Block data %s unexpectedly unavailable for txid %s. Caused by data corruption?",
                                GetName(), candidate_block_hash.ToString(), tx_hash.ToString());
            }
            const FlatFilePos tx_position{block_index->nFile, block_index->nDataPos + key.pos.tx_offset_in_block};
            candidates.emplace_back(tx_position, candidate_block_hash, key.pos.block_seq, in_active_chain);
        }
    }

    // Prefer active-chain matches, then later-connected blocks.
    std::ranges::sort(candidates, std::greater{}, [](const Candidate& c) { return std::pair{c.in_active_chain, c.block_seq}; });

    for (const auto& candidate : candidates) {
        AutoFile file{m_chainstate->m_blockman.OpenBlockFile(candidate.tx_position, /*fReadOnly=*/true)};
        if (file.IsNull()) {
            WarnAndThrowErr("%s: Failed to open block file for txid %s at %s in block %s",
                            GetName(), tx_hash.ToString(), candidate.tx_position.ToString(), candidate.block_hash.ToString());
        }
        CTransactionRef tx;
        try {
            file >> TX_WITH_WITNESS(tx);
        } catch (const std::exception& e) {
            WarnAndThrowErr("%s: Deserialize or I/O error (%s). txid %s at %s in block %s",
                            GetName(), e.what(), tx_hash.ToString(), candidate.tx_position.ToString(), candidate.block_hash.ToString());
        }
        if (tx->GetHash() == tx_hash) {
            return TxIndexResult{candidate.block_hash, std::move(tx)};
        }
    }
    // Fall back to legacy if no hashed entry matched. This makes misses pay an
    // extra lookup, but keeps existing full-txid entries readable after upgrade.
    return m_db->m_has_legacy ? FindLegacyTx(tx_hash) : std::nullopt;
}

std::optional<TxIndexResult> TxIndex::FindLegacyTx(const Txid& tx_hash) const
{
    CDiskTxPos postx;
    const auto read{m_db->TryRead(txindex::LegacyTxKey(tx_hash), postx)};
    if (!read) {
        WarnAndThrowErr("%s: Failed to read legacy entry for txid %s: %s",
                        GetName(), tx_hash.ToString(), read.error().err_msg);
    }
    if (!read.value()) {
        return std::nullopt;
    }

    AutoFile file{m_chainstate->m_blockman.OpenBlockFile(postx, /*fReadOnly=*/true)};
    if (file.IsNull()) {
        WarnAndThrowErr("%s: Failed to open block file for txid %s at %s",
                        GetName(), tx_hash.ToString(), postx.ToString());
    }
    CBlockHeader header;
    CTransactionRef tx;
    try {
        file >> header;
        file.seek(postx.nTxOffset, SEEK_CUR);
        file >> TX_WITH_WITNESS(tx);
    } catch (const std::exception& e) {
        WarnAndThrowErr("%s: Deserialize or I/O error (%s). txid %s at %s",
                        GetName(), e.what(), tx_hash.ToString(), postx.ToString());
    }
    if (tx->GetHash() != tx_hash) {
        WarnAndThrowErr("%s: txid mismatch in legacy index. txid %s at %s",
                        GetName(), tx_hash.ToString(), postx.ToString());
    }
    return TxIndexResult{header.GetHash(), std::move(tx)};
}

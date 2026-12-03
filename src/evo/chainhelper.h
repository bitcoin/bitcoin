// Copyright (c) 2024-2025 The Dash Core developers
// Distributed under the MIT/X11 software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_EVO_CHAINHELPER_H
#define BITCOIN_EVO_CHAINHELPER_H

#include <cstdint>
#include <map>
#include <memory>
#include <optional>

class CBlockIndex;
class CCreditPoolManager;
class CDeterministicMNManager;
class CEvoDB;
class ChainstateManager;
class CMasternodeSync;
class CMNHFManager;
class CMNPaymentsProcessor;
class CSpecialTxProcessor;
class CTransaction;
class uint256;
struct CCreditPool;
namespace chainlock {
class Chainlocks;
} // namespace chainlock
namespace governance {
class SuperblockManager;
} // namespace governance
namespace Consensus {
struct Params;
} // namespace Consensus
namespace llmq {
class CInstantSendManager;
class CQuorumBlockProcessor;
class CQuorumManager;
class CQuorumSnapshotManager;
class CSigningManager;
} // namespace llmq
namespace node {
class BlockManager;
} // namespace node
class CChainstateHelper
{
private:
    llmq::CInstantSendManager& isman;
    const llmq::CSigningManager& m_sigman;
    const Consensus::Params& m_consensus_params;
    const CMasternodeSync& mn_sync;
    CDeterministicMNManager& m_dmnman;

public:
    const std::unique_ptr<CCreditPoolManager> credit_pool_manager;
    const chainlock::Chainlocks& m_chainlocks;
    const std::unique_ptr<CMNHFManager> ehf_manager;
    const std::unique_ptr<governance::SuperblockManager> superblocks;
    const std::unique_ptr<CMNPaymentsProcessor> mn_payments;
    const std::unique_ptr<CSpecialTxProcessor> special_tx;

public:
    CChainstateHelper() = delete;
    CChainstateHelper(const CChainstateHelper&) = delete;
    CChainstateHelper& operator=(const CChainstateHelper&) = delete;
    explicit CChainstateHelper(CEvoDB& evodb, CDeterministicMNManager& dmnman, const CMasternodeSync& mn_sync,
                               llmq::CInstantSendManager& isman, llmq::CQuorumBlockProcessor& qblockman,
                               llmq::CQuorumSnapshotManager& qsnapman, const ChainstateManager& chainman,
                               const node::BlockManager& blockman, const Consensus::Params& consensus_params,
                               const chainlock::Chainlocks& chainlocks, const llmq::CQuorumManager& qman,
                               const llmq::CSigningManager& sigman);
    ~CChainstateHelper();

    bool IsSuperblockValidationRequired(const CBlockIndex* const pindex);

    /** Passthrough functions to chainlock::Chainlocks */
    bool HasConflictingChainLock(int nHeight, const uint256& blockHash) const;
    bool HasChainLock(int nHeight, const uint256& blockHash) const;
    int32_t GetBestChainLockHeight() const;

    /** Return a canonical hash of the deterministic MN list derived at a block. */
    uint256 GetDeterministicMNListHash(const CBlockIndex* pindex) const;

    /** Passthrough functions to CCreditPoolManager */
    CCreditPool GetCreditPool(const CBlockIndex* const pindex);

    /** Passthrough functions to CInstantSendManager */
    std::optional<std::pair</*islock_hash=*/uint256, /*txid=*/uint256>> ConflictingISLockIfAny(const CTransaction& tx) const;
    bool IsInstantSendEnabled() const;
    bool IsInstantSendLocked(const uint256& hash) const;
    bool IsInstantSendWaitingForTx(const uint256& hash) const;
    /** Whether this node has seen an InstantSend quorum commit to the transaction: a lock for it, or a
     *  recovered signature locking one of its inputs to it */
    bool HasInstantSendEvidence(const CTransaction& tx) const;
    bool RemoveConflictingISLockByTx(const CTransaction& tx);

    std::map<uint8_t, int> GetSignalsStage(const CBlockIndex* const pindexPrev);
};

#endif // BITCOIN_EVO_CHAINHELPER_H

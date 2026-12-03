// Copyright (c) 2019-2025 The Dash Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_INSTANTSEND_SIGNING_H
#define BITCOIN_INSTANTSEND_SIGNING_H

#include <consensus/amount.h>
#include <instantsend/lock.h>
#include <llmq/signing.h>
#include <policy/feerate.h>
#include <primitives/transaction.h>
#include <sync.h>
#include <threadsafety.h>

#include <atomic>
#include <optional>

class CMasternodeSync;
class ChainstateManager;
class CSporkManager;
class CTxMemPool;

namespace Consensus {
struct Params;
} // namespace Consensus
namespace chainlock {
class Chainlocks;
}
namespace llmq {
class CInstantSendManager;
class CSigningManager;
class CSigSharesManager;
class CQuorumManager;
} // namespace llmq

namespace instantsend {

class InstantSendSigner final : public llmq::CRecoveredSigsListener
{
private:
    const ChainstateManager& m_chainman;
    const chainlock::Chainlocks& m_chainlocks;
    llmq::CInstantSendManager& m_isman;
    llmq::CSigningManager& m_sigman;
    llmq::CSigSharesManager& m_shareman;
    llmq::CQuorumManager& m_qman;
    CSporkManager& m_sporkman;
    CTxMemPool& m_mempool;
    const CMasternodeSync& m_mn_sync;

private:
    mutable Mutex cs_input_requests;
    mutable Mutex cs_creating;

    /**
     * Request ids of inputs that we signed. Used to determine if a recovered signature belongs to an
     * in-progress input lock.
     */
    Uint256HashSet inputRequestIds GUARDED_BY(cs_input_requests);

    /**
     * These are the islocks that are currently in the middle of being created. Entries are created when we observed
     * recovered signatures for all inputs of a TX. At the same time, we initiate signing of our sigshare for the
     * islock. When the recovered sig for the islock later arrives, we can finish the islock and propagate it.
     */
    Uint256HashMap<InstantSendLock> creatingInstantSendLocks GUARDED_BY(cs_creating);
    // maps from txid to the in-progress islock
    Uint256HashMap<InstantSendLock*> txToCreatingInstantSendLocks GUARDED_BY(cs_creating);

    /** The highest feerate asked for a lock that left out a transaction since they were last offered
     *  again, MAX_MONEY if one was left out while no locks were signed, 0 if none was left out */
    std::atomic<CAmount> m_skipped_lock_fee{0};

public:
    InstantSendSigner() = delete;
    InstantSendSigner(const InstantSendSigner&) = delete;
    InstantSendSigner& operator=(const InstantSendSigner&) = delete;
    explicit InstantSendSigner(const ChainstateManager& chainman, const chainlock::Chainlocks& chainlocks,
                               llmq::CInstantSendManager& isman, llmq::CSigningManager& sigman,
                               llmq::CSigSharesManager& shareman, llmq::CQuorumManager& qman, CSporkManager& sporkman,
                               CTxMemPool& mempool, const CMasternodeSync& mn_sync);
    ~InstantSendSigner() override;

    void RegisterRecoveryInterface();
    void UnregisterRecoveryInterface();

    void ClearInputsFromQueue(const Uint256HashSet& ids) EXCLUSIVE_LOCKS_REQUIRED(!cs_input_requests);

    void ClearLockFromQueue(const InstantSendLockPtr& islock)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating);

    [[nodiscard]] llmq::RecoveredSigResult HandleNewRecoveredSig(const llmq::CRecoveredSig& recoveredSig) override
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating, !cs_input_requests);

    void ProcessPendingRetryLockTxs(const std::vector<CTransactionRef>& retryTxs)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating, !cs_input_requests);
    void ProcessTx(const CTransaction& tx, bool fRetroactive, const Consensus::Params& params)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating, !cs_input_requests);
    /** Whether the feerate asked for a lock fell below one that left out a transaction, or signing resumed
     *  after leaving one out */
    [[nodiscard]] bool LockFeeFloorFell();
    /** Try to lock those of the unconfirmed transactions that pay the feerate asked for a lock */
    void RetryTxsPayingLockFee(const std::vector<CTransactionRef>& txs)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating, !cs_input_requests);

private:
    [[nodiscard]] bool CheckCanLock(const CTransaction& tx, bool printDebug, const Consensus::Params& params) const;
    [[nodiscard]] bool CheckCanLock(const COutPoint& outpoint, bool printDebug, const uint256& txHash,
                                    const Consensus::Params& params) const;
    /** Whether an asset unlock may be locked: a version 2 instance that is minable in the next
     *  block (valid quorum signature, inside its height window) while every withdrawal pending
     *  in the mempool fits the credit pool limit, with no other instance of its withdrawal
     *  index in the mempool. */
    [[nodiscard]] bool CheckCanLockAssetUnlock(const CTransaction& tx, bool printDebug) const;

    void HandleNewInputLockRecoveredSig(const llmq::CRecoveredSig& recoveredSig, const uint256& txid)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating);
    void HandleNewInstantSendLockRecoveredSig(const llmq::CRecoveredSig& recoveredSig)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating);

    [[nodiscard]] bool IsInstantSendMempoolSigningEnabled() const;

    /** The feerate an unconfirmed transaction has to pay for a lock, or nullopt while no locks are signed */
    [[nodiscard]] std::optional<CFeeRate> GetLockFeeFloor() const;
    [[nodiscard]] bool PaysLockFee(const CTransaction& tx, const CFeeRate& lock_fee) const;
    void RecordSkippedLockFee(CAmount lock_fee);

    [[nodiscard]] bool TrySignInputLocks(const CTransaction& tx, bool allowResigning, Consensus::LLMQType llmqType,
                                         const Consensus::Params& params)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_input_requests);
    void TrySignInstantSendLock(const CTransaction& tx)
        EXCLUSIVE_LOCKS_REQUIRED(!cs_creating);
};
} // namespace instantsend

#endif // BITCOIN_INSTANTSEND_SIGNING_H

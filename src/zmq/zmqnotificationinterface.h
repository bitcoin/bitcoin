// Copyright (c) 2015-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_H
#define BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_H

#include <primitives/transaction.h>
#include <sync.h>
#include <validationinterface.h>

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <memory>
#include <string>
#include <vector>

class CBlockIndex;
class CZMQAbstractNotifier;

class CZMQNotificationInterface final : public CValidationInterface
{
public:
    struct NotifierInfo {
        std::string type;
        std::string address;
        int outbound_message_high_water_mark;
    };

    ~CZMQNotificationInterface();

    std::vector<NotifierInfo> GetActiveNotifiers() const EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);

    static std::unique_ptr<CZMQNotificationInterface> Create(std::function<bool(std::vector<std::byte>&, const CBlockIndex&)> get_block_by_index);

protected:
    bool Initialize() EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);
    void Shutdown() EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);

    // CValidationInterface
    void TransactionAddedToMempool(const NewMempoolTransactionInfo& tx, uint64_t mempool_sequence) override EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);
    void TransactionRemovedFromMempool(const CTransactionRef& tx, MemPoolRemovalReason reason, uint64_t mempool_sequence) override EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);
    void BlockConnected(const kernel::ChainstateRole& role, const std::shared_ptr<const CBlock>& pblock, const CBlockIndex* pindexConnected) override EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);
    void BlockDisconnected(const std::shared_ptr<const CBlock>& pblock, const CBlockIndex* pindexDisconnected) override EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);
    void UpdatedBlockTip(const CBlockIndex *pindexNew, const CBlockIndex *pindexFork, bool fInitialDownload) override EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);

private:
    CZMQNotificationInterface();

    template <typename Function>
    void TryForEachAndRemoveFailed(const Function& func) EXCLUSIVE_LOCKS_REQUIRED(!m_notifiers_mutex);

    mutable Mutex m_notifiers_mutex;
    void* pcontext GUARDED_BY(m_notifiers_mutex){nullptr};
    std::list<std::unique_ptr<CZMQAbstractNotifier>> notifiers GUARDED_BY(m_notifiers_mutex);
};

extern std::unique_ptr<CZMQNotificationInterface> g_zmq_notification_interface;

#endif // BITCOIN_ZMQ_ZMQNOTIFICATIONINTERFACE_H

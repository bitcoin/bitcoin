// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_NODE_HISTORICAL_VERIFY_H
#define BITCOIN_NODE_HISTORICAL_VERIFY_H

#include <kernel/cs_main.h>
#include <sync.h>
#include <util/result.h>
#include <util/threadinterrupt.h>
#include <util/time.h>

#include <functional>
#include <memory>
#include <thread>

class ChainstateManager;
class CoinsViews;
enum class SnapshotCompletionResult;

namespace node {
/**
 * Validates the assumeutxo snapshot the chainstate is based on by connecting
 * the blocks before it to a coins database of their own and comparing the
 * resulting UTXO set hash to the chainparams.
 *
 * The blocks leading up to the snapshot base are connected, in order, to a
 * coins database of their own. Once that database reaches the base,
 * ChainstateManager::MaybeValidateSnapshot() compares its hash to the
 * assumeutxo chainparams.
 *
 * This is not a chainstate: the path from the genesis block to the base is
 * fixed, so there is no chain selection, and BlockConnected is not signalled
 * for the blocks connected here.
 */
class HistoricalReplayVerifier
{
public:
    struct Options {
        //! Called on read errors of the coins database.
        std::function<void()> coins_error_cb{};
        //! Called once the snapshot was validated.
        std::function<void()> completed{};
    };

    enum class Step {
        //! A block was connected.
        PROGRESS,
        //! The next block is not on disk yet.
        WAITING,
        //! All blocks were connected.
        AT_TARGET,
        //! Nothing left to do, or a fatal error.
        DONE,
    };

    HistoricalReplayVerifier(ChainstateManager& chainman, Options options);
    ~HistoricalReplayVerifier();

    //! Get the coins database ready, once the chainstate is based on a snapshot.
    util::Result<void> Load() LOCKS_EXCLUDED(::cs_main);

    //! Start the background thread, unless it is running or Load() was not called.
    void Start() EXCLUSIVE_LOCKS_REQUIRED(!m_thread_mutex) LOCKS_EXCLUDED(::cs_main);
    void Interrupt();
    //! Wait for the background thread to exit and write the coins database.
    void Stop() EXCLUSIVE_LOCKS_REQUIRED(!m_thread_mutex) LOCKS_EXCLUDED(::cs_main);

    //! Connect the next block.
    Step Advance() LOCKS_EXCLUDED(::cs_main);
    //! Have the coins database compared to the snapshot.
    SnapshotCompletionResult Validate() LOCKS_EXCLUDED(::cs_main);

private:
    void Run() LOCKS_EXCLUDED(::cs_main);
    //! Write the coins to disk if needed. Returns false on a fatal error.
    bool Flush(bool force) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    //! Record that the coins on disk are at m_historical_tip, which lets
    //! indexes follow up to it and the blocks before it be pruned.
    void Written() EXCLUSIVE_LOCKS_REQUIRED(::cs_main);

    ChainstateManager& m_chainman;
    const Options m_options;
    //! Stays open until shutdown, since others may still read from it.
    std::unique_ptr<CoinsViews> m_coins GUARDED_BY(::cs_main);
    NodeClock::time_point m_next_write GUARDED_BY(::cs_main);

    CThreadInterrupt m_interrupt;
    Mutex m_thread_mutex;
    std::thread m_thread GUARDED_BY(m_thread_mutex);
};
} // namespace node

#endif // BITCOIN_NODE_HISTORICAL_VERIFY_H

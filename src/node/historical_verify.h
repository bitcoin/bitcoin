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

namespace node {
enum class SnapshotCompletionResult {
    SUCCESS,
    SKIPPED,

    // Expected assumeutxo configuration data is not found for the height of the
    // base block.
    MISSING_CHAINPARAMS,

    // Failed to generate UTXO statistics (to check UTXO set hash) for the
    // validated chainstate.
    STATS_FAILED,

    // The UTXO set hash of the validated chainstate does not match the one
    // expected by assumeutxo chainparams.
    HASH_MISMATCH,
};

/**
 * Validates the assumeutxo snapshot the chainstate is based on by connecting
 * the blocks before it to a coins database of their own and comparing the
 * resulting UTXO set hash to the chainparams.
 *
 * The blocks are fixed, so there is no chain selection, and BlockConnected is
 * not signalled for them.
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
    //! If all blocks before the snapshot are connected, compare the UTXO set
    //! hash with the chainparams and mark the chainstate as validated if it
    //! matches. A mismatch is a fatal error.
    SnapshotCompletionResult Validate() LOCKS_EXCLUDED(::cs_main);

private:
    void Run() LOCKS_EXCLUDED(::cs_main);
    //! Write the coins to disk if needed. Returns false on a fatal error.
    bool Flush(bool force) EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    //! Record that the coins on disk are at m_historical_tip, which lets
    //! indexes follow up to it and the blocks before it be pruned.
    void Written() EXCLUSIVE_LOCKS_REQUIRED(::cs_main);
    //! Fatal error. The next startup continues without the snapshot.
    void HandleInvalidSnapshot() EXCLUSIVE_LOCKS_REQUIRED(::cs_main);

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

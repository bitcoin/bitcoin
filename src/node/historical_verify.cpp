// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h>

#include <node/historical_verify.h>

#include <chain.h>
#include <coins.h>
#include <consensus/validation.h>
#include <dbwrapper.h>
#include <kernel/chainparams.h>
#include <kernel/coinstats.h>
#include <kernel/notifications_interface.h>
#include <logging.h>
#include <node/blockstorage.h>
#include <node/utxo_snapshot.h>
#include <primitives/block.h>
#include <streams.h>
#include <tinyformat.h>
#include <txdb.h>
#include <util/check.h>
#include <util/fs.h>
#include <util/fs_helpers.h>
#include <util/thread.h>
#include <util/translation.h>
#include <validation.h>
#include <validationinterface.h>

#include <algorithm>
#include <chrono>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

using kernel::CCoinsStats;
using kernel::CoinStatsHashType;
using kernel::ComputeUTXOStats;

namespace node {
static constexpr auto MISSING_BLOCK_POLL_INTERVAL{std::chrono::milliseconds{100}};
//! Longest time between writes of the coins database.
static constexpr auto WRITE_INTERVAL{std::chrono::hours{1}};
//! Number of blocks between log messages.
static constexpr int LOG_INTERVAL{2000};

struct HashingInterrupted : std::exception {};

static bool TouchFile(const fs::path& path)
{
    AutoFile file{fsbridge::fopen(path, "wb")};
    return !file.IsNull() && file.fclose() == 0;
}

HistoricalReplayVerifier::HistoricalReplayVerifier(ChainstateManager& chainman, Options options)
    : m_chainman{chainman}, m_options{std::move(options)} {}

HistoricalReplayVerifier::~HistoricalReplayVerifier()
{
    Interrupt();
    Stop();
}

util::Result<void> HistoricalReplayVerifier::Load()
{
    LOCK(::cs_main);
    const CBlockIndex* base{Assert(m_chainman.AssumedValidBase())};
    // Null after a restart, in which case they are opened here.
    auto coins{std::move(m_chainman.m_historical_coins)};
    const CBlockIndex* tip;
    try {
        if (!coins) {
            coins = std::make_unique<CoinsViews>(
                DBParams{
                    .path = m_chainman.m_options.datadir / "chainstate",
                    .cache_bytes = m_chainman.m_total_coinsdb_cache,
                    .obfuscate = true,
                    .options = m_chainman.m_options.coins_db},
                m_chainman.m_options.coins_view);
            if (m_options.coins_error_cb) coins->m_catcherview.AddReadErrCallback(m_options.coins_error_cb);
            if (!m_chainman.CurrentChainstate().ReplayBlocks(coins->m_dbview)) {
                return util::Error{_("Unable to replay blocks. You will need to rebuild the database using -reindex-chainstate.")};
            }
            coins->InitCache(m_chainman.m_options.prevoutfetch_threads_num);
        }
        tip = m_chainman.m_blockman.LookupBlockIndex(coins->m_cacheview->GetBestBlock());
    } catch (const dbwrapper_error& err) {
        LogError("%s", err.what());
        return util::Error{_("Error opening coins database")};
    }
    if (!tip || base->GetAncestor(tip->nHeight) != tip) {
        return util::Error{_("The coins database to validate the UTXO snapshot with is not on the chain of the snapshot")};
    }
    m_coins = std::move(coins);
    m_chainman.m_historical_tip = tip;
    m_next_write = NodeClock::now() + WRITE_INTERVAL;
    Written();
    m_chainman.MaybeRebalanceCaches();
    return {};
}

void HistoricalReplayVerifier::Start()
{
    LOCK(m_thread_mutex);
    if (m_thread.joinable() || !WITH_LOCK(::cs_main, return m_coins != nullptr)) return;
    m_thread = std::thread(&util::TraceThread, "histverify", [this] { Run(); });
}

void HistoricalReplayVerifier::Interrupt()
{
    m_interrupt();
}

void HistoricalReplayVerifier::Stop()
{
    {
        LOCK(m_thread_mutex);
        if (m_thread.joinable()) m_thread.join();
    }
    LOCK(::cs_main);
    if (m_coins && m_chainman.AssumedValidBase()) Flush(/*force=*/true);
    m_coins.reset();
}

void HistoricalReplayVerifier::Run()
{
    while (!m_interrupt) {
        switch (Advance()) {
        case Step::PROGRESS:
            break;
        case Step::WAITING:
            m_interrupt.sleep_for(MISSING_BLOCK_POLL_INTERVAL);
            break;
        case Step::AT_TARGET:
            Validate();
            return;
        case Step::DONE:
            return;
        } // no default case, so the compiler can warn about missing cases
    }
}

bool HistoricalReplayVerifier::Flush(bool force)
{
    AssertLockHeld(::cs_main);
    CCoinsViewCache& coins{*m_coins->m_cacheview};
    const auto now{NodeClock::now()};
    // What MaybeRebalanceCaches() leaves of the cache.
    const size_t cache_size{m_chainman.m_total_coinstip_cache - m_chainman.CurrentChainstate().m_coinstip_cache_size_bytes};
    const bool cache_full{coins.DynamicMemoryUsage() > cache_size};
    // Blocks can only be pruned once the coins were written.
    auto& blockman{m_chainman.m_blockman};
    const bool prune_due{blockman.IsPruneMode() && m_chainman.m_historical_tip->nHeight >= m_chainman.m_historical_flushed->nHeight + int{MIN_BLOCKS_TO_KEEP} &&
                         blockman.CalculateCurrentUsage() >= blockman.GetPruneTarget()};
    if (!force && !cache_full && !prune_due && now < m_next_write) return true;

    try {
        // The undo data has to be on disk before the coins, or a crash could lose it.
        if (!m_chainman.FlushHistoricalBlockData()) return false;
        if (!CheckDiskSpace(m_chainman.m_options.datadir, 48 * 2 * 2 * coins.GetDirtyCount())) {
            m_chainman.GetNotifications().fatalError(_("Disk space is too low!"));
            return false;
        }
        force || cache_full ? coins.Flush() : coins.Sync();
    } catch (const std::runtime_error& e) {
        m_chainman.GetNotifications().fatalError(strprintf(_("System error while flushing: %s"), e.what()));
        return false;
    }
    m_next_write = now + WRITE_INTERVAL;
    Written();
    if (blockman.IsPruneMode()) m_chainman.CurrentChainstate().PruneAndFlush();
    return true;
}

void HistoricalReplayVerifier::Written()
{
    AssertLockHeld(::cs_main);
    m_chainman.m_historical_flushed = m_chainman.m_historical_tip;
    // As below a chain tip, MIN_BLOCKS_TO_KEEP blocks are kept below the written one.
    m_chainman.m_blockman.UpdatePruneLock(SNAPSHOT_PRUNE_LOCK_NAME, {.height_first = std::max(0, m_chainman.m_historical_tip->nHeight - int{MIN_BLOCKS_TO_KEEP}),
                                                                     .height_last = Assert(m_chainman.AssumedValidBase())->nHeight});
}

HistoricalReplayVerifier::Step HistoricalReplayVerifier::Advance()
{
    AssertLockNotHeld(::cs_main);
    CBlockIndex* next;
    FlatFilePos next_pos;
    {
        LOCK(::cs_main);
        const CBlockIndex* base{m_chainman.AssumedValidBase()};
        if (!base || !m_coins) return Step::DONE;
        if (m_chainman.m_historical_tip == base) return Step::AT_TARGET;
        next = const_cast<CBlockIndex*>(base->GetAncestor(m_chainman.m_historical_tip->nHeight + 1));
        if (!(next->nStatus & BLOCK_HAVE_DATA)) return Step::WAITING;
        next_pos = next->GetBlockPos();
    }

    // The prune lock keeps the block on disk while cs_main is not held.
    auto block{std::make_shared<CBlock>()};
    if (!m_chainman.m_blockman.ReadBlock(*block, next_pos, next->GetBlockHash())) {
        m_chainman.GetNotifications().fatalError(_("Failed to read block."));
        return Step::DONE;
    }

    LOCK(::cs_main);
    {
        CoinsViewOverlay& view{*m_coins->m_connect_block_view};
        const auto reset_guard{view.StartFetching(*block)};
        BlockValidationState state;
        const bool connected{m_chainman.CurrentChainstate().ConnectBlock(*block, state, next, view)};
        if (m_chainman.m_options.signals) {
            m_chainman.m_options.signals->BlockChecked(block, state);
        }
        if (!connected) {
            // ConnectBlock() has reported any system error itself.
            if (state.IsInvalid()) {
                LogWarning("[snapshot] block %s before the snapshot failed validation: %s", next->GetBlockHash().ToString(), state.ToString());
                HandleInvalidSnapshot();
            }
            return Step::DONE;
        }
        view.Flush(/*reallocate_cache=*/false);
    }
    m_chainman.m_historical_tip = next;
    m_chainman.CheckBlockIndex();

    const bool at_target{next == m_chainman.AssumedValidBase()};
    if (next->nHeight % LOG_INTERVAL == 0 || at_target) {
        LogInfo("[background validation] height=%d best=%s progress=%f cache=%.1fMiB(%utxo)",
                next->nHeight, next->GetBlockHash().ToString(),
                m_chainman.GetBackgroundVerificationProgress(*next),
                m_coins->m_cacheview->DynamicMemoryUsage() * (1.0 / (1 << 20)),
                m_coins->m_cacheview->GetCacheSize());
    }
    if (!Flush(/*force=*/false)) return Step::DONE;
    return at_target ? Step::AT_TARGET : Step::PROGRESS;
}

void HistoricalReplayVerifier::HandleInvalidSnapshot()
{
    AssertLockHeld(::cs_main);
    Chainstate& unvalidated_cs{m_chainman.CurrentChainstate()};
    const CBlockIndex* validated_tip{m_chainman.m_historical_tip};
    bilingual_str user_error = strprintf(_(
        "%s failed to validate the -assumeutxo snapshot state. "
        "The node will shut down and resume syncing from height %d without the "
        "snapshot on the next start. The invalid snapshot chainstate is kept on disk. "
        "Please report this incident to %s, including how you obtained the snapshot."),
        CLIENT_NAME, validated_tip->nHeight, CLIENT_BUGREPORT);

    LogError("[snapshot] !!! %s\n", user_error.original);
    LogError("[snapshot] deleting snapshot, reverting to validated chain, and stopping node\n");

    // The coins of the snapshot are in use, so the next startup moves them away.
    if (!unvalidated_cs.CoinsDB().IsMemoryOnly() && !TouchFile(unvalidated_cs.StoragePath() / SNAPSHOT_INVALID_FILENAME)) {
        user_error += Untranslated(strprintf("\nRemove %s before restarting.", fs::PathToString(unvalidated_cs.StoragePath())));
    }

    m_chainman.GetNotifications().fatalError(user_error);
}

SnapshotCompletionResult HistoricalReplayVerifier::Validate()
{
    AssertLockNotHeld(::cs_main);
    Chainstate& unvalidated_cs{m_chainman.ActiveChainstate()};
    const CBlockIndex* validated_tip;
    const CCoinsViewDB* validated_coins_db;
    {
        LOCK(::cs_main);
        validated_tip = m_chainman.m_historical_tip;
        if (!m_coins || !validated_tip || validated_tip != m_chainman.AssumedValidBase() || !Flush(/*force=*/true)) {
            return SnapshotCompletionResult::SKIPPED;
        }
        validated_coins_db = &m_coins->m_dbview;
    }

    const auto& maybe_au_data = m_chainman.GetParams().AssumeutxoForHeight(validated_tip->nHeight);
    if (!maybe_au_data) {
        LogWarning("[snapshot] assumeutxo data not found for height "
            "(%d) - refusing to validate snapshot", validated_tip->nHeight);
        WITH_LOCK(::cs_main, HandleInvalidSnapshot());
        return SnapshotCompletionResult::MISSING_CHAINPARAMS;
    }

    const AssumeutxoData& au_data = *maybe_au_data;
    std::optional<CCoinsStats> validated_cs_stats;
    LogInfo("[snapshot] computing UTXO stats for background chainstate to validate "
        "snapshot - this could take a few minutes");
    try {
        // Nothing else writes to the coins, so they are hashed without holding cs_main.
        validated_cs_stats = ComputeUTXOStats(
            CoinStatsHashType::HASH_SERIALIZED,
            *validated_coins_db,
            m_chainman.m_blockman,
            [&] { if (m_interrupt) throw HashingInterrupted{}; });
    } catch (const HashingInterrupted&) {
        return SnapshotCompletionResult::STATS_FAILED;
    }

    {
        LOCK(::cs_main);
        if (!validated_cs_stats) {
            LogWarning("[snapshot] failed to generate stats for validation coins db");
            // While this isn't a problem with the snapshot per se, this condition
            // prevents us from validating the snapshot, so we should shut down and let the
            // user handle the issue manually.
            HandleInvalidSnapshot();
            return SnapshotCompletionResult::STATS_FAILED;
        }

        // Compare the validated chainstate's UTXO set hash against the hard-coded
        // assumeutxo hash we expect.
        if (AssumeutxoHash{validated_cs_stats->hashSerialized} != au_data.hash_serialized) {
            LogWarning("[snapshot] hash mismatch: actual=%s, expected=%s",
                validated_cs_stats->hashSerialized.ToString(),
                au_data.hash_serialized.ToString());
            HandleInvalidSnapshot();
            return SnapshotCompletionResult::HASH_MISMATCH;
        }

        LogInfo("[snapshot] snapshot beginning at %s has been fully validated",
            unvalidated_cs.m_from_snapshot_blockhash->ToString());

        unvalidated_cs.m_assumeutxo = Assumeutxo::VALIDATED;
        m_chainman.m_historical_tip = m_chainman.m_historical_flushed = nullptr;
        // Without the marker the next startup validates the snapshot again.
        if (!unvalidated_cs.CoinsDB().IsMemoryOnly() && !TouchFile(unvalidated_cs.StoragePath() / SNAPSHOT_VALIDATED_FILENAME)) {
            LogWarning("[snapshot] failed to record that the snapshot was validated");
        }
        m_chainman.MaybeRebalanceCaches();
        m_chainman.m_blockman.DeletePruneLock(SNAPSHOT_PRUNE_LOCK_NAME);
    }
    if (m_options.completed) m_options.completed();
    return SnapshotCompletionResult::SUCCESS;
}
} // namespace node

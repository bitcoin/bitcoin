// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <interfaces/chain.h>
#include <logging.h>
#include <primitives/block.h>
#include <sync.h>
#include <util/check.h>
#include <util/overflow.h>
#include <util/threadpool.h>
#include <wallet/scan.h>
#include <wallet/wallet.h>

#include <algorithm>
#include <deque>
#include <future>
#include <memory>
#include <system_error>

using interfaces::FoundBlock;

namespace wallet {

int64_t ChainScanner::ScanFromTime(int64_t startTime, const WalletRescanReserver& reserver)
{
    // Find starting block. May be null if nCreateTime is greater than the
    // highest blockchain timestamp, in which case there is nothing that needs
    // to be scanned.
    int start_height = 0;
    uint256 start_block;
    bool start = m_wallet.chain().findFirstBlockWithTimeAndHeight(startTime - TIMESTAMP_WINDOW, 0, FoundBlock().hash(start_block).height(start_height));
    m_wallet.WalletLogPrintf("%s: Rescanning last %i blocks", __func__, start ? WITH_LOCK(m_wallet.cs_wallet, return m_wallet.GetLastBlockHeight()) - start_height + 1 : 0);

    if (start) {
        // TODO: this should take into account failure by ScanResult::USER_ABORT
        ScanResult result = Scan(start_block, start_height, /*max_height=*/{}, reserver, /*save_progress=*/false);
        if (result.status == ScanResult::FAILURE) {
            int64_t time_max;
            CHECK_NONFATAL(m_wallet.chain().findBlock(result.last_failed_block, FoundBlock().maxTime(time_max)));
            return time_max + TIMESTAMP_WINDOW + 1;
        }
    }
    return startTime;
}

bool WalletRescanReserver::reserve(bool with_passphrase) {
    assert(!m_could_reserve);
    if (!m_wallet.Scanner().TryReserve(with_passphrase)) {
        return false;
    }
    m_could_reserve = true;
    return true;
}

bool WalletRescanReserver::isReserved() const {
    return (m_could_reserve && m_wallet.Scanner().IsScanning());
}

WalletRescanReserver::~WalletRescanReserver() {
    if (m_could_reserve) {
        m_wallet.Scanner().Release();
    }
}

bool ChainScanner::TryReserve(bool with_passphrase) {
    if (m_scanning.exchange(true)) return false;
    // Discard any abort request left over from previous reservation, so
    // that an abort requested while the reservation is held always applies
    // to abort this rescan, even if it arrives before the scan loop starts.
    m_abort = false;
    m_scanning_with_passphrase = with_passphrase;
    m_scanning_start = SteadyClock::now();
    m_scanning_progress = 0;
    return true;
}

void ChainScanner::Release() {
    m_scanning = false;
    m_scanning_with_passphrase = false;
}

namespace {
class FastWalletRescanFilter
{
public:
    FastWalletRescanFilter(const CWallet& wallet) : m_wallet(wallet)
    {
        // create initial filter with scripts from all ScriptPubKeyMans
        for (auto spkm : m_wallet.GetAllScriptPubKeyMans()) {
            auto desc_spkm{dynamic_cast<DescriptorScriptPubKeyMan*>(spkm)};
            assert(desc_spkm != nullptr);
            for (const auto& script_pub_key : desc_spkm->GetScriptPubKeys()) {
                m_filter_set.emplace(script_pub_key.begin(), script_pub_key.end());
            }
            // save each range descriptor's end for possible future filter updates
            if (desc_spkm->IsHDEnabled()) {
                m_last_range_ends.emplace(desc_spkm->GetID(), desc_spkm->GetEndRange());
            }
        }
    }

    const GCSFilter::ElementSet& GetElementSet() const {
        return m_filter_set;
    }

    //! Whether keypool top-ups derived new scripts since the last update.
    bool NeedsUpdate() const
    {
        for (const auto& [desc_spkm_id, last_range_end] : m_last_range_ends) {
            auto desc_spkm{dynamic_cast<DescriptorScriptPubKeyMan*>(m_wallet.GetScriptPubKeyMan(desc_spkm_id))};
            assert(desc_spkm != nullptr);
            if (desc_spkm->GetEndRange() > last_range_end) return true;
        }
        return false;
    }

    //! Add any scripts derived by keypool top-ups since the last update to the
    //! filter set. If `added` is not nullptr, also insert them there.
    void Update(GCSFilter::ElementSet* added = nullptr)
    {
        for (auto& [desc_spkm_id, last_range_end] : m_last_range_ends) {
            auto desc_spkm{dynamic_cast<DescriptorScriptPubKeyMan*>(m_wallet.GetScriptPubKeyMan(desc_spkm_id))};
            assert(desc_spkm != nullptr);
            const int32_t current_range_end{desc_spkm->GetEndRange()};
            if (current_range_end <= last_range_end) continue;
            for (const auto& script_pub_key : desc_spkm->GetScriptPubKeys(last_range_end)) {
                if (added) added->emplace(script_pub_key.begin(), script_pub_key.end());
                m_filter_set.emplace(script_pub_key.begin(), script_pub_key.end());
            }
            last_range_end = current_range_end;
        }
    }

    std::optional<bool> MatchesBlock(const uint256& block_hash) const
    {
        return m_wallet.chain().blockFilterMatchesAny(BlockFilterType::BASIC, block_hash, m_filter_set);
    }

private:
    const CWallet& m_wallet;
    /** Map for keeping track of each range descriptor's last seen end range.
      * This information is used to detect whether new addresses were derived
      * (that is, if the current end range is larger than the saved end range)
      * after processing a block and hence a filter set update is needed to
      * take possible keypool top-ups into account.
      */
    std::map<uint256, int32_t> m_last_range_ends;
    GCSFilter::ElementSet m_filter_set;
};

//! Blocks checked per thread-pool task, amortizing the per-task scheduling cost.
static constexpr size_t BLOCKS_PER_FILTER_TASK{2};
//! Minimum window size, in blocks.
static constexpr size_t MIN_WINDOW_SIZE{2 * BLOCKS_PER_FILTER_TASK};
//! Maximum window size, in tasks per thread.
static constexpr size_t WINDOW_MAX_TASKS_PER_THREAD{2};
//! Divisor applied to the window size on every keypool top-up.
static constexpr size_t WINDOW_SHRINK_DIVISOR{4};
//! Factor applied to the window size when it grows.
static constexpr size_t WINDOW_GROWTH_FACTOR{2};
//! Maximum windows' worth of blocks queued for delivery or being checked.
static constexpr size_t READ_AHEAD_WINDOWS{2};

enum class FilterRes {
    NoMatch,
    Match,
    NoFilter,
};

/**
 * Checks block filters in parallel, one thread-pool task per
 * BLOCKS_PER_FILTER_TASK blocks, delivering verdicts in block order.
 *
 * Checks are queued ahead of delivery to keep the workers busy. A keypool
 * top-up makes that read-ahead wasted work (it is drained and its NoMatch
 * verdicts re-checked), so the window size shrinks on every top-up and grows
 * while there are none.
 *
 * In-flight checks read the filter's set unsynchronized, so the filter must
 * outlive the checker and be updated only through UpdateFilter().
 */
class ParallelFilterChecker {
    using Future = std::future<std::vector<FilterRes>>;

    struct InFlightTask {
        std::vector<ChainScanner::QueuedBlock> blocks;
        Future future;
    };

    interfaces::Chain& m_chain;
    FastWalletRescanFilter& m_filter;
    //! Destroying the pool runs its queued checks and joins the workers, so
    //! in-flight checks finish while the filter is still alive.
    ThreadPool m_pool;
    const size_t m_max_window_size;
    //! Number of blocks read and submitted at once.
    size_t m_window_size;
    size_t m_delivered_since_resize{0};
    //! Checked blocks with their verdicts, oldest first.
    std::deque<std::pair<ChainScanner::QueuedBlock, FilterRes>> m_results;
    //! Submitted tasks, in block order.
    std::deque<InFlightTask> m_in_flight;
    size_t m_in_flight_blocks{0};

    //! Start checking the blocks against the scripts, which must outlive the checks.
    std::vector<Future> StartChecks(const std::vector<uint256>& hashes, const GCSFilter::ElementSet& scripts) {
        if (hashes.empty()) return {};
        std::vector<std::function<std::vector<FilterRes>()>> tasks;
        tasks.reserve((hashes.size() + BLOCKS_PER_FILTER_TASK - 1) / BLOCKS_PER_FILTER_TASK);
        for (size_t begin = 0; begin < hashes.size(); begin += BLOCKS_PER_FILTER_TASK) {
            const size_t end = std::min(begin + BLOCKS_PER_FILTER_TASK, hashes.size());
            std::vector<uint256> task_hashes(hashes.begin() + begin, hashes.begin() + end);
            tasks.emplace_back([&chain = m_chain, &scripts, task_hashes = std::move(task_hashes)] {
                std::vector<FilterRes> res;
                res.reserve(task_hashes.size());
                for (const auto& hash : task_hashes) {
                    const auto matches = chain.blockFilterMatchesAny(BlockFilterType::BASIC, hash, scripts);
                    if (!matches.has_value()) res.push_back(FilterRes::NoFilter);
                    else res.push_back(*matches ? FilterRes::Match : FilterRes::NoMatch);
                }
                return res;
            });
        }

        auto futures = m_pool.Submit(std::move(tasks));
        // The pool is private and never stopped while the checker exists.
        Assume(futures.has_value());
        if (!futures) return {};
        return std::move(*futures);
    }

    void ResizeWindow(size_t window_size) {
        m_window_size = std::clamp(window_size, MIN_WINDOW_SIZE, m_max_window_size);
        m_delivered_since_resize = 0;
    }

    //! Wait for the first in-flight task in block order and move its verdicts to the results.
    void CollectFront() {
        // Run queued tasks on this thread until the front one is done.
        const auto front_ready = [&] {
            return m_in_flight.front().future.wait_for(std::chrono::seconds::zero()) == std::future_status::ready;
        };
        while (!front_ready() && m_pool.ProcessTask()) {}
        InFlightTask task = std::move(m_in_flight.front());
        m_in_flight.pop_front();
        m_in_flight_blocks -= task.blocks.size();
        const auto verdicts = task.future.get();
        if (!Assume(verdicts.size() == task.blocks.size())) return;
        for (size_t i = 0; i < task.blocks.size(); ++i) m_results.emplace_back(task.blocks[i], verdicts[i]);
    }

public:
    //! num_threads includes the scan thread, which also runs checks.
    explicit ParallelFilterChecker(interfaces::Chain& chain, FastWalletRescanFilter& filter, const std::string& thread_name, int num_threads)
        : m_chain(chain), m_filter(filter), m_pool(thread_name),
          m_max_window_size(std::max(MIN_WINDOW_SIZE, num_threads * WINDOW_MAX_TASKS_PER_THREAD * BLOCKS_PER_FILTER_TASK)),
          // Most rescanned blocks have no wallet activity: start at the maximum.
          m_window_size(m_max_window_size) {
        m_pool.Start(num_threads - 1);
    }

    bool Empty() const { return m_results.empty() && m_in_flight.empty(); }
    bool HasVerdicts() const { return !m_results.empty(); }
    //! Number of blocks queued for delivery or being checked.
    size_t Queued() const { return m_results.size() + m_in_flight_blocks; }
    size_t WindowSize() const { return m_window_size; }

    //! Queue the provided blocks for filter checks.
    void Submit(const std::vector<ChainScanner::QueuedBlock>& blocks) {
        std::vector<uint256> hashes;
        hashes.reserve(blocks.size());
        for (const auto& block : blocks) hashes.push_back(block.hash);
        auto futures = StartChecks(hashes, m_filter.GetElementSet());
        for (size_t i = 0; i < futures.size(); ++i) {
            const size_t begin = i * BLOCKS_PER_FILTER_TASK;
            const size_t end = std::min(begin + BLOCKS_PER_FILTER_TASK, blocks.size());
            m_in_flight.push_back({{blocks.begin() + begin, blocks.begin() + end}, std::move(futures[i])});
            m_in_flight_blocks += end - begin;
        }
    }

    //! Block until results are available for processing.
    void Wait() {
        if (m_results.empty() && !m_in_flight.empty()) CollectFront();
    }

    //! Wait for all in-flight tasks and move their verdicts to the results.
    void Drain() {
        while (!m_in_flight.empty()) CollectFront();
    }

    //! After a keypool top-up, drain the in-flight checks, add the new scripts to the filter set,
    //! re-check undelivered NoMatch verdicts against them, and shrink the window.
    void UpdateFilter() {
        if (!m_filter.NeedsUpdate()) return;
        Drain();
        GCSFilter::ElementSet delta;
        m_filter.Update(&delta);
        ResizeWindow(m_window_size / WINDOW_SHRINK_DIVISOR);
        std::vector<uint256> hashes;
        for (const auto& [block, res] : m_results) {
            if (res == FilterRes::NoMatch) hashes.push_back(block.hash);
        }
        auto futures = StartChecks(hashes, delta);
        while (m_pool.ProcessTask()) {}
        // Wait for all checks before get() can rethrow, as they reference delta.
        for (const auto& future : futures) future.wait();
        // The verdicts are in the order of the NoMatch results they re-check.
        auto result{m_results.begin()};
        for (auto& future : futures) {
            for (const FilterRes res : future.get()) {
                while (result->second != FilterRes::NoMatch) ++result;
                if (res != FilterRes::NoMatch) result->second = res;
                ++result;
            }
        }
    }

    const std::pair<ChainScanner::QueuedBlock, FilterRes>& Front() const { return m_results.front(); }
    //! Pop the oldest block, growing the window after a window's worth of blocks without a top-up.
    void Pop() {
        m_results.pop_front();
        if (++m_delivered_since_resize >= m_window_size) {
            ResizeWindow(m_window_size * WINDOW_GROWTH_FACTOR);
        }
    }
};
} // namespace

struct ChainScanner::ScanContext {
    explicit ScanContext(std::optional<int> max_height_in) : max_height{max_height_in} {}

    ScanResult result;
    //! Optional height limit of the scan range.
    const std::optional<int> max_height;
    //! The next block to read, if any.
    std::optional<QueuedBlock> next_block;
    std::unique_ptr<FastWalletRescanFilter> filter;
    //! Checks block filters in parallel; not set when scanning serially.
    //! Declared after filter, which it references, so it is destroyed first.
    std::unique_ptr<ParallelFilterChecker> checker;
    //! Verification progress at the start and end of the scan range. Without
    //! max_height, the end follows the wallet's tip (see UpdateTipIfChanged()).
    double progress_begin{0};
    double progress_end{0};
    //! Verification progress of the last scanned or skipped block.
    double progress_current{0};
    //! The wallet's tip when progress_end was last computed.
    uint256 tip_hash;
    //! Hash and height of the last scanned, skipped or failed block.
    uint256 block_hash;
    int block_height{0};
    //! Height of the last progress shown in the GUI.
    int shown_progress_height{0};
    //! Set once the wallet's tip is reached or a block to scan left the active chain.
    bool done{false};
};

std::optional<ChainScanner::QueuedBlock> ChainScanner::ReadNextBlock(ScanContext& ctx) {
    if (!ctx.next_block) return std::nullopt;
    const QueuedBlock block{*ctx.next_block};
    // Blocks connected after this lookup are picked up by Scan() once the
    // wallet's tip moves past the last processed block.
    ctx.next_block = FindNextBlock(ctx, block.hash, block.height);
    return block;
}

std::optional<ChainScanner::QueuedBlock> ChainScanner::FindNextBlock(const ScanContext& ctx, const uint256& block_hash, int block_height) {
    bool has_next_block = false;
    uint256 next_block_hash;
    m_wallet.chain().findBlock(block_hash, FoundBlock().nextBlock(FoundBlock().inActiveChain(has_next_block).hash(next_block_hash)));
    if (!has_next_block || (ctx.max_height && block_height >= *ctx.max_height)) return std::nullopt;
    return QueuedBlock{next_block_hash, block_height + 1};
}

void ChainScanner::RecordSkipped(ScanContext& ctx, const QueuedBlock& block) {
    ctx.result.last_scanned_block = block.hash;
    ctx.result.last_scanned_height = block.height;
    ctx.block_hash = block.hash;
    ctx.block_height = block.height;
    ctx.progress_current = m_wallet.chain().guessVerificationProgress(block.hash);
    StopAtWalletTip(ctx, block.height);
}

void ChainScanner::StopAtWalletTip(ScanContext& ctx, int block_height) {
    // Re-read the wallet's tip height after the block was processed so a tip
    // extension that happened meanwhile is picked up. If scanning with
    // cs_wallet locked (AttachChain), blocks connected during rescan are
    // handled after scanning is complete via blockConnected notifications.
    // Without the lock, newly added blocks are re-processed here if the
    // notifications were handled and the last block height was updated.
    if (block_height >= WITH_LOCK(m_wallet.cs_wallet, return m_wallet.GetLastBlockHeight())) ctx.done = true;
}

std::vector<ChainScanner::QueuedBlock> ChainScanner::NextBlocksSerial(ScanContext& ctx) {
    const auto block = ReadNextBlock(ctx);
    if (!block) return {};

    if (!ctx.filter) {
        // Slow scan: no block filter index, inspect all blocks.
        return {*block};
    }

    // repopulate filter with new scripts if top-up has happened since last iteration
    ctx.filter->Update();

    const auto matches_block{ctx.filter->MatchesBlock(block->hash)};
    if (!matches_block) {
        LogDebug(BCLog::SCAN, "Fast rescan: inspect block %d [%s] (WARNING: block filter not found!)\n", block->height, block->hash.ToString());
        return {*block};
    }
    if (*matches_block) {
        LogDebug(BCLog::SCAN, "Fast rescan: inspect block %d [%s] (filter matched)\n", block->height, block->hash.ToString());
        return {*block};
    }

    // No match: this block needs no inspection and is skipped, even if it
    // left the active chain.
    RecordSkipped(ctx, *block);
    return {};
}

std::vector<ChainScanner::QueuedBlock> ChainScanner::NextBlocksParallel(ScanContext& ctx) {
    ParallelFilterChecker& checker = *ctx.checker;
    // Keep checks queued ahead, up to READ_AHEAD_WINDOWS windows.
    const auto fill_queue = [&] {
        if (!ctx.next_block || checker.Queued() > (READ_AHEAD_WINDOWS - 1) * checker.WindowSize()) return;
        std::vector<QueuedBlock> blocks;
        blocks.reserve(checker.WindowSize());
        while (blocks.size() < checker.WindowSize()) {
            const auto block = ReadNextBlock(ctx);
            if (!block) break;
            blocks.push_back(*block);
        }
        checker.Submit(blocks);
    };

    checker.UpdateFilter();
    fill_queue();
    checker.Wait();

    std::vector<QueuedBlock> to_scan;
    while (checker.HasVerdicts()) {
        const auto [block, filter_res] = checker.Front();
        // A top-up from the matches may turn a non-match into a match: stop so it is patched first.
        if (filter_res == FilterRes::NoMatch && !to_scan.empty()) break;
        switch (filter_res) {
        case FilterRes::NoMatch:
            RecordSkipped(ctx, block);
            break;
        case FilterRes::Match:
            LogDebug(BCLog::SCAN, "Fast rescan: inspect block %d [%s] (filter matched)\n", block.height, block.hash.ToString());
            to_scan.push_back(block);
            break;
        case FilterRes::NoFilter:
            LogDebug(BCLog::SCAN, "Fast rescan: inspect block %d [%s] (WARNING: block filter not found!)\n", block.height, block.hash.ToString());
            to_scan.push_back(block);
            break;
        } // no default case, so the compiler can warn about missing cases
        checker.Pop();
        if (ctx.done) return to_scan;
    }
    // Queue more checks to run while Scan() scans to_scan.
    fill_queue();
    return to_scan;
}

bool ChainScanner::HasPendingBlocks(const ScanContext& ctx) {
    return ctx.next_block || (ctx.checker && !ctx.checker->Empty());
}

void ChainScanner::UpdateProgress(ScanContext& ctx, int block_height) {
    m_scanning_progress = 0;
    double progress_diff = ctx.progress_end - ctx.progress_begin;

    // avoid divide-by-zero for single block scan range (i.e. start and stop hashes are equal)
    if (progress_diff <= 0.0) return;
    m_scanning_progress = (ctx.progress_current - ctx.progress_begin) / progress_diff;

    // Show progress every 100 blocks. Skipped blocks are reported in batches,
    // so check for crossing a multiple of 100.
    if (block_height / 100 != ctx.shown_progress_height / 100) {
        ctx.shown_progress_height = block_height;
        m_wallet.ShowProgress(strprintf("[%s] %s", m_wallet.DisplayName(), _("Rescanning…")),
                              std::max(1, std::min(99, (int)(m_scanning_progress.load() * 100))));
    }
}

void ChainScanner::UpdateTipIfChanged(ScanContext& ctx) {
    const uint256 new_tip = WITH_LOCK(m_wallet.cs_wallet, return m_wallet.GetLastBlockHash());
    if (new_tip != ctx.tip_hash) {
        ctx.tip_hash = new_tip;
        ctx.progress_end = m_wallet.chain().guessVerificationProgress(ctx.tip_hash);
    }
}

util::Expected<void, ChainScanner::ScanBlockError> ChainScanner::ScanBlock(const uint256& block_hash, int block_height, bool save_progress) {
    // Read block data and locator if needed (the locator is usually null unless we need to save progress)
    CBlock block;
    CBlockLocator loc;
    // Find block
    FoundBlock found_block{FoundBlock().data(block)};
    if (save_progress) found_block.locator(loc);
    m_wallet.chain().findBlock(block_hash, found_block);

    if (block.IsNull()) return util::Unexpected{ScanBlockError::ReadFailed};

    {
        // cs_wallet is a RecursiveMutex; ScanBlock may be called
        // with cs_wallet already held as in AttachChain or without it.
        LOCK(m_wallet.cs_wallet);
        // Check the block is still active with cs_wallet held, to prevent
        // marking transactions as coming from the wrong block. If it is
        // disconnected after this check, the blockDisconnected notification,
        // which needs cs_wallet, runs after the transactions are synced and
        // undoes their confirmation.
        bool active{false};
        m_wallet.chain().findBlock(block_hash, FoundBlock().inActiveChain(active));
        if (!active) return util::Unexpected{ScanBlockError::NotActive};
        for (size_t posInBlock = 0; posInBlock < block.vtx.size(); ++posInBlock) {
            m_wallet.SyncTransaction(
                block.vtx[posInBlock], TxStateConfirmed{block_hash, block_height,
                static_cast<int>(posInBlock)},
                /*rescanning_old_block=*/true);
        }

        if (!loc.IsNull()) {
            m_wallet.WalletLogPrintf("Saving scan progress %d.", block_height);
            WalletBatch batch(m_wallet.GetDatabase());
            batch.WriteBestBlock(loc);
        }
    }
    return {};
}

ScanResult ChainScanner::Scan(const uint256& start_block, int start_height, std::optional<int> max_height,
                              const WalletRescanReserver& reserver, bool save_progress) {
    constexpr auto INTERVAL_TIME{60s};
    auto current_time{reserver.now()};
    auto start_time{reserver.now()};

    assert(reserver.isReserved());
    auto& chain = m_wallet.chain();

    ScanContext ctx{max_height};
    int end_height;
    {
        LOCK(m_wallet.cs_wallet);
        ctx.tip_hash = m_wallet.GetLastBlockHash();
        end_height = m_wallet.GetLastBlockHeight();
    }
    uint256 end_hash = ctx.tip_hash;
    if (max_height) {
        chain.findAncestorByHeight(ctx.tip_hash, *max_height, FoundBlock().hash(end_hash));
        end_height = std::min(end_height, *max_height);
    }

    std::string log_message = "slow variant inspecting all blocks";
    if (chain.hasBlockFilterIndex(BlockFilterType::BASIC)) {
        ctx.filter = std::make_unique<FastWalletRescanFilter>(m_wallet);
        // Threads beyond one per filter task would be idle, so short scans use
        // fewer. The wallet's tip may still move, so this is only an estimate.
        const size_t num_blocks = std::max(0, end_height - start_height + 1);
        const int num_threads = std::min<size_t>(m_wallet.m_wallet_par, CeilDiv(num_blocks, BLOCKS_PER_FILTER_TASK));
        // During IBD, parallel checks would compete with block validation for cores.
        if (num_threads <= 1) {
            log_message = "fast variant using block filters";
        } else if (chain.isInitialBlockDownload()) {
            log_message = "fast variant using block filters, -walletpar ignored during IBD";
        } else {
            try {
                ctx.checker = std::make_unique<ParallelFilterChecker>(chain, *ctx.filter, "walletscan", num_threads);
                log_message = strprintf("fast variant using block filters (%d threads)", num_threads);
            } catch (const std::system_error& e) {
                m_wallet.WalletLogPrintf("Unable to start rescan worker threads (%s); falling back to serial scanning.", e.what());
                log_message = "fast variant using block filters";
            }
        }
    }
    const auto next_blocks{ctx.checker ? &ChainScanner::NextBlocksParallel : &ChainScanner::NextBlocksSerial};

    m_wallet.WalletLogPrintf("Rescan started from block %s... (%s)",
            start_block.ToString(), log_message);

    // show rescan progress in GUI as dialog or on splashscreen, if rescan required on startup (e.g. due to corruption)
    m_wallet.ShowProgress(strprintf("[%s] %s", m_wallet.DisplayName(), _("Rescanning…")), 0);

    auto& result = ctx.result;
    ctx.progress_begin = chain.guessVerificationProgress(start_block);
    ctx.progress_end = chain.guessVerificationProgress(end_hash);
    ctx.progress_current = ctx.progress_begin;
    ctx.next_block = QueuedBlock{start_block, start_height};
    ctx.block_hash = start_block;
    ctx.block_height = start_height;
    ctx.shown_progress_height = start_height;
    // Report progress for the given height, logging every INTERVAL_TIME.
    // Returns whether the interval elapsed.
    const auto update_progress = [&](int height) {
        UpdateProgress(ctx, height);
        const bool next_interval = reserver.now() >= current_time + INTERVAL_TIME;
        if (next_interval) {
            current_time = reserver.now();
            m_wallet.WalletLogPrintf("Still rescanning. At block %d. Progress=%f", height, ctx.progress_current);
        }
        return next_interval;
    };
    while (!ctx.done && HasPendingBlocks(ctx) && !m_abort && !chain.shutdownRequested()) {
        const std::vector<QueuedBlock> blocks_to_scan = (this->*next_blocks)(ctx);
        // Only skipped blocks were processed; report progress for the last one.
        if (blocks_to_scan.empty()) update_progress(ctx.block_height);
        for (const QueuedBlock& block : blocks_to_scan) {
            if (m_abort || chain.shutdownRequested()) break;
            ctx.block_hash = block.hash;
            ctx.block_height = block.height;

            ctx.progress_current = chain.guessVerificationProgress(block.hash);
            const bool next_interval = update_progress(block.height);

            const auto scan_result{ScanBlock(block.hash, block.height, save_progress && next_interval)};
            if (scan_result) {
                result.last_scanned_block = block.hash;
                result.last_scanned_height = block.height;
            } else if (scan_result.error() == ScanBlockError::NotActive) {
                // Abort scan if a block that needs to be inspected is no longer
                // active. A block skipped by the filter stays skipped: it has
                // no successor in the active chain, so the scan ends
                // successfully at the reorg point and the replacement blocks
                // are handled by blockConnected notifications.
                result.last_failed_block = block.hash;
                result.status = ScanResult::FAILURE;
                ctx.done = true;
                break;
            } else {
                // could not scan block, keep scanning but record this block as the most recent failure
                result.last_failed_block = block.hash;
                result.status = ScanResult::FAILURE;
            }

            StopAtWalletTip(ctx, block.height);
            if (ctx.done) break;
        }
        if (!ctx.done && !ctx.max_height) {
            UpdateTipIfChanged(ctx);
            // If nothing is pending, and the wallet's tip is past the last
            // processed block (or ctx.done would be set), blocks were connected
            // after the lookup of its successor found none. Look it up again.
            if (!HasPendingBlocks(ctx)) ctx.next_block = FindNextBlock(ctx, ctx.block_hash, ctx.block_height);
        }
    }
    if (!max_height) {
        m_wallet.WalletLogPrintf("Scanning current mempool transactions.");
        WITH_LOCK(m_wallet.cs_wallet, chain.requestMempoolTransactions(m_wallet));
    }
    m_wallet.ShowProgress(strprintf("[%s] %s", m_wallet.DisplayName(), _("Rescanning…")), 100); // hide progress dialog in GUI
    if (m_abort) {
        m_wallet.WalletLogPrintf("Rescan aborted at block %d. Progress=%f", ctx.block_height, ctx.progress_current);
        result.status = ScanResult::USER_ABORT;
    } else if (chain.shutdownRequested()) {
        m_wallet.WalletLogPrintf("Rescan interrupted by shutdown request at block %d. Progress=%f", ctx.block_height, ctx.progress_current);
        result.status = ScanResult::USER_ABORT;
    } else {
        m_wallet.WalletLogPrintf("Rescan completed in %15dms", Ticks<std::chrono::milliseconds>(reserver.now() - start_time));
    }
    return result;
}
}

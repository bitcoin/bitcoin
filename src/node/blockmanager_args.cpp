// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <node/blockmanager_args.h>

#include <common/args.h>
#include <node/blockstorage.h>
#include <node/database_args.h>
#include <tinyformat.h>
#include <util/byte_units.h>
#include <util/result.h>
#include <util/strencodings.h>
#include <util/translation.h>
#include <validation.h>

#include <algorithm>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace node {
static std::optional<std::pair<std::string, int>> ParsePruneLockArg(std::string_view arg)
{
    const auto sep{arg.find(':')};
    const std::string_view id{arg.substr(0, sep)};
    if (!IsValidPruneLockId(id)) return std::nullopt;
    if (sep == std::string_view::npos) return std::pair{std::string{id}, 0};
    const auto height{ToIntegral<int>(arg.substr(sep + 1))};
    if (!height || *height < 0) return std::nullopt;
    return std::pair{std::string{id}, *height};
}

util::Result<void> ApplyArgsManOptions(const ArgsManager& args, BlockManager::Options& opts)
{
    if (auto value{args.GetBoolArg("-blocksxor")}) opts.use_xor = *value;
    // block pruning; get the amount of disk space (in MiB) to allot for block & undo files
    int64_t nPruneArg{args.GetIntArg("-prune", opts.prune_target)};
    if (nPruneArg < 0) {
        return util::Error{_("Prune cannot be configured with a negative value.")};
    }
    uint64_t nPruneTarget{uint64_t(nPruneArg) * 1_MiB};
    if (nPruneArg == 1) { // manual pruning: -prune=1
        nPruneTarget = BlockManager::PRUNE_TARGET_MANUAL;
    } else if (nPruneTarget) {
        if (nPruneTarget < MIN_DISK_SPACE_FOR_BLOCK_FILES) {
            return util::Error{strprintf(_("Prune configured below the minimum of %d MiB.  Please use a higher number."), MIN_DISK_SPACE_FOR_BLOCK_FILES / 1_MiB)};
        }
    }
    opts.prune_target = nPruneTarget;

    if (!args.GetArgs("-prunelock").empty() && !opts.prune_target) {
        return util::Error{Untranslated("-prunelock is only possible in prune mode. Set -prune to enable.")};
    }

    for (const std::string& arg : args.GetArgs("-prunelock")) {
        const auto lock{ParsePruneLockArg(arg)};
        if (!lock) {
            return util::Error{Untranslated(strprintf("Invalid -prunelock value '%s'. Expected <id>[:<height>], where the id consists of alphanumeric characters, '.', '-' or '_' and the height is not negative.", arg))};
        }
        const auto& [id, height]{*lock};
        auto& lock_height{opts.user_prune_locks.try_emplace(id, height).first->second};
        lock_height = std::min(lock_height, height);
    }

    if (auto value{args.GetBoolArg("-fastprune")}) opts.fast_prune = *value;

    ReadDatabaseArgs(args, opts.block_tree_db_params.options);

    return {};
}

bool IsValidPruneLockId(std::string_view id)
{
    return !id.empty() && id == SanitizeString(id, SAFE_CHARS_FILENAME);
}
} // namespace node

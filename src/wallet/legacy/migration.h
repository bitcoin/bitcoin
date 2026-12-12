// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_WALLET_LEGACY_MIGRATION_H
#define BITCOIN_WALLET_LEGACY_MIGRATION_H

#include <wallet/wallet.h>

#include <wallet/legacy/bdbro.h>

namespace wallet {
namespace legacy_migration {

struct MigrationResult {
    std::string wallet_name;
    std::optional<std::string> watchonly_wallet_name;
    std::optional<std::string> solvables_wallet_name;
    std::shared_ptr<CWallet> wallet;
    std::shared_ptr<CWallet> watchonly_wallet;
    std::shared_ptr<CWallet> solvables_wallet;
    fs::path backup_path;
};

//! Do all steps to migrate a legacy wallet to a descriptor wallet
[[nodiscard]] util::Result<MigrationResult> MigrateLegacyToDescriptor(const std::string& wallet_name, const SecureString& passphrase, WalletContext& context, bool load_wallet = true);

} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_MIGRATION_H

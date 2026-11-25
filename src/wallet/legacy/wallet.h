// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_WALLET_LEGACY_WALLET_H
#define BITCOIN_WALLET_LEGACY_WALLET_H

#include <wallet/wallet.h>

#include <wallet/legacy/bdbro.h>
#include <wallet/legacy/spkm.h>

namespace wallet {
namespace legacy_migration {

class LegacyWallet : public CWallet
{
private:
    std::unique_ptr<BerkeleyRODatabase> m_bdbro_database;
public:
    LegacyWallet(const std::string& name, std::unique_ptr<BerkeleyRODatabase> database)
        : CWallet::CWallet(/*chain=*/nullptr, name, nullptr),
        m_bdbro_database(std::move(database))
    {}

    WalletDatabase& GetDatabase() const override;
    BerkeleyRODatabase& GetBDBRODatabase() const;

    //! Get the LegacyDataSPKM used for all legacy output types and both internal and external chains.
    LegacyDataSPKM* GetLegacyDataSPKM() const;
    LegacyDataSPKM* GetOrCreateLegacyDataSPKM();

    //! Create a LegacyDataSPKM and set it for all legacy output types and both internal and external chains.
    void SetupLegacyDataSPKM();

    /** Move all records from the BDB database to a new SQLite database for storage.
     * The new database is built in a temporary directory and then moved into place, replacing the original one.
     * A backup is not created.
     * Returns false, with the original database untouched, if the new one can't be built. Once the original
     * database may have been erased or replaced, failures throw instead, so the caller restores the backup.
     */
    bool MigrateToSQLite(bilingual_str& error, bool& had_legacy_records) EXCLUSIVE_LOCKS_REQUIRED(cs_wallet);

    //! Get all of the descriptors from a legacy wallet
    std::optional<MigrationData> GetDescriptorsForLegacy(bilingual_str& error) const EXCLUSIVE_LOCKS_REQUIRED(cs_wallet);

    //! Adds the ScriptPubKeyMans from MigrationData to this wallet, removes the LegacyDataSPKM,
    //! and moves transaction and address book entries to watchonly_wallet or solvable_wallet as needed.
    util::Result<void> ApplyMigrationData(WalletBatch& local_wallet_batch, MigrationData& data) EXCLUSIVE_LOCKS_REQUIRED(cs_wallet);

    DBErrors ReorderTransactions();
};

} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_WALLET_H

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

    //! Get all of the descriptors from a legacy wallet
    std::optional<MigrationData> GetDescriptorsForLegacy(bilingual_str& error) const EXCLUSIVE_LOCKS_REQUIRED(cs_wallet);

    //! Adds the ScriptPubKeyMans from MigrationData to this wallet, removes the LegacyDataSPKM,
    //! and moves transaction and address book entries to watchonly_wallet or solvable_wallet as needed.
    util::Result<void> ApplyMigrationData(MigrationData& data) EXCLUSIVE_LOCKS_REQUIRED(cs_wallet);

    DBErrors ReorderTransactions();
};

} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_WALLET_H

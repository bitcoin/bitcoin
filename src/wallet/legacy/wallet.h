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

class LegacyWallet : public WalletStorage
{
private:
    std::unique_ptr<BerkeleyRODatabase> m_bdbro_database;
    std::unique_ptr<LegacyDataSPKM> m_legacy_spkm;
    uint64_t m_wallet_flags{0};
    CKeyingMaterial m_encryption_key GUARDED_BY(cs_legacy_wallet);
public:
    LegacyWallet(const std::string& name, std::unique_ptr<BerkeleyRODatabase> database)
        : m_bdbro_database(std::move(database)),
        m_name(name)
    {}

    const std::string m_name;
    std::unordered_map<Txid, CWalletTx, SaltedTxidHasher> mapWallet GUARDED_BY(cs_legacy_wallet);
    std::multimap<int64_t, CWalletTx*> wtxOrdered;
    std::map<CTxDestination, CAddressBookData> m_address_book GUARDED_BY(cs_legacy_wallet);
    std::map<unsigned int, CMasterKey> mapMasterKeys;

    mutable RecursiveMutex cs_legacy_wallet;

    WalletDatabase& GetDatabase() const override;
    BerkeleyRODatabase& GetBDBRODatabase() const;

    //! Get the LegacyDataSPKM used for all legacy output types and both internal and external chains.
    LegacyDataSPKM* GetLegacyDataSPKM() const;
    LegacyDataSPKM* GetOrCreateLegacyDataSPKM();

    //! Get all of the descriptors from a legacy wallet
    std::optional<MigrationData> GetDescriptorsForLegacy(bilingual_str& error) const EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    //! Adds the ScriptPubKeyMans from MigrationData to this wallet, removes the LegacyDataSPKM,
    //! and moves transaction and address book entries to watchonly_wallet or solvable_wallet as needed.
    util::Result<void> ApplyMigrationData(MigrationData& data) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    DBErrors ReorderTransactions();

    bool IsWalletFlagSet(uint64_t flag) const override;
    bool LoadWalletFlags(uint64_t flags);

    void LoadAddressPreviouslySpent(const CTxDestination& dest) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);
    void LoadAddressReceiveRequest(const CTxDestination& dest, const std::string& id, const std::string& request) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    bool LoadToWallet(CWalletTx&& wtx) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    bool HasEncryptionKeys() const override;
    bool WithEncryptionKey(std::function<bool (const CKeyingMaterial&)> cb) const override;
    bool IsLocked() const override;
    util::Expected<void, WalletError> Unlock(const SecureString& strWalletPassphrase);

    /** Return wallet name for use in logs, will return "default wallet" if the wallet has no name. */
    std::string LogName() const override
    {
        return m_name.empty() ? "default wallet" : m_name;
    };

    /** Return wallet name for display, like LogName() but translates "default wallet" string. */
    std::string DisplayName() const
    {
        return m_name.empty() ? _("default wallet") : m_name;
    };

    /** Prepends the wallet name in logging output to ease debugging in multi-wallet use cases */
    template <typename... Params>
    void WalletLogPrintf(util::log::FormatString<sizeof...(Params)> wallet_fmt, const Params&... params) const
    {
        LogInfo("[%s] %s", LogName(), tfm::format(wallet_fmt, params...));
    };

    // Other WalletStorage overrides that should never be called
    void UnsetBlankWalletFlag(WalletBatch&) override { AssertUnreachable(); }
    void TopUpCallback(const std::set<CScript>&, ScriptPubKeyMan*) override { AssertUnreachable(); }
};

} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_WALLET_H

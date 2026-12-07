// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#ifndef BITCOIN_WALLET_LEGACY_WALLET_H
#define BITCOIN_WALLET_LEGACY_WALLET_H

#include <wallet/wallet.h>

#include <wallet/legacy/bdbro.h>

namespace wallet {
namespace legacy_migration {
/** struct containing information needed for migrating legacy wallets to descriptor wallets */
struct MigrationData
{
    CExtKey master_key;
    std::vector<WalletDescriptor> watch_descs;
    std::vector<WalletDescriptor> solvable_descs;
    std::vector<std::pair<WalletDescriptor, FlatSigningProvider>> descs;
    std::shared_ptr<CWallet> migrated_wallet{nullptr};
    std::shared_ptr<CWallet> watchonly_wallet{nullptr};
    std::shared_ptr<CWallet> solvable_wallet{nullptr};
};

/** Output types associated with LegacyDataSPKM. */
inline const std::unordered_set<OutputType> LEGACY_OUTPUT_TYPES {
    OutputType::LEGACY,
    OutputType::P2SH_SEGWIT,
    OutputType::BECH32,
};

/* simple HD chain data model */
class CHDChain
{
public:
    uint32_t nExternalChainCounter;
    uint32_t nInternalChainCounter;
    CKeyID seed_id; //!< seed hash160

    static constexpr int VERSION_HD_BASE{1};
    static constexpr int VERSION_HD_CHAIN_SPLIT{2};
    static constexpr int CURRENT_VERSION{VERSION_HD_CHAIN_SPLIT};
    int nVersion;

    CHDChain() { SetNull(); }

    SERIALIZE_METHODS(CHDChain, obj)
    {
        READWRITE(obj.nVersion, obj.nExternalChainCounter, obj.seed_id);
        if (obj.nVersion >= VERSION_HD_CHAIN_SPLIT) {
            READWRITE(obj.nInternalChainCounter);
        }
    }

    void SetNull()
    {
        nVersion = CHDChain::CURRENT_VERSION;
        nExternalChainCounter = 0;
        nInternalChainCounter = 0;
        seed_id.SetNull();
    }

    bool operator==(const CHDChain& chain) const
    {
        return seed_id == chain.seed_id;
    }
    bool operator<(const CHDChain& chain) const
    {
        return seed_id < chain.seed_id;
    }
};

// Manages the minimum data needed to load and migrate a legacy wallet.
class LegacyWallet : public SigningProvider
{
private:
    std::unique_ptr<BerkeleyRODatabase> m_bdbro_database;
    uint64_t m_wallet_flags{0};

    CKeyingMaterial m_encryption_key GUARDED_BY(cs_legacy_wallet);
    using WatchOnlySet = std::set<CScript>;
    using WatchKeyMap = std::map<CKeyID, CPubKey>;

    CryptedKeyMap mapCryptedKeys GUARDED_BY(cs_legacy_wallet);
    WatchOnlySet setWatchOnly GUARDED_BY(cs_legacy_wallet);
    WatchKeyMap mapWatchKeys GUARDED_BY(cs_legacy_wallet);
    std::map<CKeyID, CKey> m_keys GUARDED_BY(cs_legacy_wallet);
    /**
     * Map of script id to scripts known by the signing provider to be used for solving scripts.
     * Scripts in this map are only considered IsMine if they are a redeemScript or witnessScript.
     * There may be overlap with setWatchOnly, but setWatchOnly scripts are always considered
     * IsMine when present as an output script.
     */
    std::map<CScriptID, CScript> m_scripts GUARDED_BY(cs_legacy_wallet);

    /* the HD chain data model (external chain counters) */
    CHDChain m_hd_chain;
    std::unordered_map<CKeyID, CHDChain, SaltedSipHasher> m_inactive_hd_chains;

    //! keeps track of whether Unlock has run a thorough check before
    bool fDecryptionThoroughlyChecked = true;

    bool AddWatchOnlyInMem(const CScript &dest);
    virtual bool AddKeyPubKeyInner(const CKey& key, const CPubKey &pubkey);
    bool AddCryptedKeyInner(const CPubKey &vchPubKey, const std::vector<unsigned char> &vchCryptedSecret);

    // Helper function to retrieve a conservative superset of all output scripts that may be relevant to this LegacyDataSPKM.
    // It may include scripts that are invalid or not actually watched by this LegacyDataSPKM.
    // Used only in migration.
    std::unordered_set<CScript, SaltedSipHasher> GetCandidateScriptPubKeys() const;

    bool IsMine(const CScript& script) const;
    bool CanProvide(const CScript& script, SignatureData& sigdata) const;

    void ImplicitlyLearnRelatedKeyScripts(const CPubKey& pubkey) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);
public:
    LegacyWallet(const std::string& name, std::unique_ptr<BerkeleyRODatabase> database)
        : m_bdbro_database(std::move(database)),
        m_name(name)
    {}

    mutable RecursiveMutex cs_KeyStore;

    // Map from Key ID to key metadata.
    std::map<CKeyID, CKeyMetadata> mapKeyMetadata GUARDED_BY(cs_legacy_wallet);

    // Map from Script ID to key metadata (for watch-only keys).
    std::map<CScriptID, CKeyMetadata> m_script_metadata GUARDED_BY(cs_legacy_wallet);

    // ScriptPubKeyMan overrides
    bool CheckDecryptionKey(const CKeyingMaterial& master_key);
    std::unordered_set<CScript, SaltedSipHasher> GetScriptPubKeys() const;
    std::unique_ptr<SigningProvider> GetSolvingProvider(const CScript& script) const;
    uint256 GetID() const { return uint256::ONE; }

    // SigningProvider overrides
    bool HaveKey(const CKeyID &address) const override;
    bool GetKey(const CKeyID &address, CKey& keyOut) const override;
    bool GetPubKey(const CKeyID &address, CPubKey& vchPubKeyOut) const override;
    bool GetKeyOrigin(const CKeyID& keyid, KeyOriginInfo& info) const override;
    bool HaveCScript(const CScriptID& hash) const override;
    bool GetCScript(const CScriptID& hash, CScript& out) const override;

    //! Load metadata (used by LoadWallet)
    virtual void LoadKeyMetadata(const CKeyID& keyID, const CKeyMetadata &metadata);
    virtual void LoadScriptMetadata(const CScriptID& script_id, const CKeyMetadata &metadata);

    //! Adds a watch-only address to the store, without saving it to disk (used by LoadWallet)
    bool LoadWatchOnly(const CScript &dest);
    //! Returns whether the watch-only script is in the wallet
    bool HaveWatchOnly(const CScript &dest) const;
    //! Adds a key to the store, without saving it to disk (used by LoadWallet)
    bool LoadKey(const CKey& key, const CPubKey &pubkey);
    //! Adds an encrypted key to the store, without saving it to disk (used by LoadWallet)
    bool LoadCryptedKey(const CPubKey &vchPubKey, const std::vector<unsigned char> &vchCryptedSecret, bool checksum_valid);
    //! Adds a CScript to the store
    [[nodiscard]] bool LoadCScript(const CScript& redeemScript);
    //! Load a HD chain model (used by LoadWallet)
    void LoadHDChain(const CHDChain& chain);
    void AddInactiveHDChain(const CHDChain& chain);
    const CHDChain& GetHDChain() const { return m_hd_chain; }

    //! Fetches a pubkey from mapWatchKeys if it exists there
    bool GetWatchPubKey(const CKeyID &address, CPubKey &pubkey_out) const;

    /**
     * Retrieves scripts that were imported by bugs into the legacy spkm and are
     * simply invalid, such as a sh(sh(pkh())) script, or not watched.
     */
    std::unordered_set<CScript, SaltedSipHasher> GetNotMineScriptPubKeys() const;

    /** Get the descriptors and private keys that have the same scriptPubKeys as this LegacyDataSPKM.
     * Does not modify this LegacyDataSPKM. */
    std::optional<MigrationData> GetDescriptors() const;

    const std::string m_name;
    std::unordered_map<Txid, CWalletTx, SaltedTxidHasher> mapWallet GUARDED_BY(cs_legacy_wallet);
    std::multimap<int64_t, CWalletTx*> wtxOrdered;
    std::map<CTxDestination, CAddressBookData> m_address_book GUARDED_BY(cs_legacy_wallet);
    std::map<unsigned int, CMasterKey> mapMasterKeys;

    mutable RecursiveMutex cs_legacy_wallet;

    BerkeleyRODatabase& GetBDBRODatabase() const;

    //! Get all of the descriptors from a legacy wallet
    std::optional<MigrationData> GetDescriptorsForLegacy(bilingual_str& error) const EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    //! Adds the ScriptPubKeyMans from MigrationData to this wallet, removes the LegacyDataSPKM,
    //! and moves transaction and address book entries to watchonly_wallet or solvable_wallet as needed.
    util::Result<void> ApplyMigrationData(MigrationData& data) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    DBErrors ReorderTransactions();

    bool IsWalletFlagSet(uint64_t flag) const;
    bool LoadWalletFlags(uint64_t flags);

    void LoadAddressPreviouslySpent(const CTxDestination& dest) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);
    void LoadAddressReceiveRequest(const CTxDestination& dest, const std::string& id, const std::string& request) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    bool LoadToWallet(CWalletTx&& wtx) EXCLUSIVE_LOCKS_REQUIRED(cs_legacy_wallet);

    bool HasEncryptionKeys() const;
    bool WithEncryptionKey(std::function<bool (const CKeyingMaterial&)> cb) const;
    bool IsLocked() const;
    util::Expected<void, WalletError> Unlock(const SecureString& strWalletPassphrase);

    /** Return wallet name for use in logs, will return "default wallet" if the wallet has no name. */
    std::string LogName() const
    {
        return m_name.empty() ? "default wallet" : m_name;
    }

    /** Return wallet name for display, like LogName() but translates "default wallet" string. */
    std::string DisplayName() const
    {
        return m_name.empty() ? _("default wallet") : m_name;
    }

    /** Prepends the wallet name in logging output to ease debugging in multi-wallet use cases */
    template <typename... Params>
    void WalletLogPrintf(util::log::FormatString<sizeof...(Params)> wallet_fmt, const Params&... params) const
    {
        LogInfo("[%s] %s", LogName(), tfm::format(wallet_fmt, params...));
    }
};

} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_WALLET_H

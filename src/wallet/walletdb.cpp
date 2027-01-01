// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bitcoin-build-config.h>

#include <wallet/walletdb.h>

#include <common/system.h>
#include <key_io.h>
#include <primitives/block.h>
#include <primitives/transaction_identifier.h>
#include <protocol.h>
#include <script/script.h>
#include <serialize.h>
#include <sync.h>
#include <util/bip32.h>
#include <util/check.h>
#include <util/fs.h>
#include <util/time.h>
#include <util/translation.h>
#include <wallet/sqlite.h>
#include <wallet/wallet.h>

#include <atomic>
#include <optional>
#include <string>

namespace wallet {
namespace DBKeys {
const std::string ACENTRY{"acentry"};
const std::string ACTIVEEXTERNALSPK{"activeexternalspk"};
const std::string ACTIVEINTERNALSPK{"activeinternalspk"};
const std::string BESTBLOCK_NOMERKLE{"bestblock_nomerkle"};
const std::string BESTBLOCK{"bestblock"};
const std::string CRYPTED_KEY{"ckey"};
const std::string CSCRIPT{"cscript"};
const std::string DEFAULTKEY{"defaultkey"};
const std::string DESTDATA{"destdata"};
const std::string FLAGS{"flags"};
const std::string HDCHAIN{"hdchain"};
const std::string KEYMETA{"keymeta"};
const std::string KEY{"key"};
const std::string LAST_DECRYPTED_FEATURES{"lastdecryptedfeatures"};
const std::string LAST_OPENED_FEATURES{"lastopenedfeatures"};
const std::string LOCKED_UTXO{"lockedutxo"};
const std::string MASTER_KEY{"mkey"};
const std::string MINVERSION{"minversion"};
const std::string NAME{"name"};
const std::string OLD_KEY{"wkey"};
const std::string ORDERPOSNEXT{"orderposnext"};
const std::string POOL{"pool"};
const std::string PURPOSE{"purpose"};
const std::string SETTINGS{"settings"};
const std::string TX{"tx"};
const std::string WTX_VARIANT{"wtxvariant"};
const std::string VERSION{"version"};
const std::string WALLETDESCRIPTOR{"walletdescriptor"};
const std::string WALLETDESCRIPTORCACHE{"walletdescriptorcache"};
const std::string WALLETDESCRIPTORLHCACHE{"walletdescriptorlhcache"};
const std::string WALLETDESCRIPTORCKEY{"walletdescriptorckey"};
const std::string WALLETDESCRIPTORKEY{"walletdescriptorkey"};
const std::string WATCHMETA{"watchmeta"};
const std::string WATCHS{"watchs"};
const std::unordered_set<std::string> LEGACY_TYPES{CRYPTED_KEY, CSCRIPT, DEFAULTKEY, HDCHAIN, KEYMETA, KEY, OLD_KEY, POOL, WATCHMETA, WATCHS};
} // namespace DBKeys

void LogDBInfo()
{
    // Add useful DB information here. This will be printed during startup.
    LogInfo("Using SQLite Version %s", SQLiteDatabaseVersion());
}

//
// WalletDatastore
//
WalletDatastore::WalletDatastore(std::unique_ptr<WalletDatabase> database) :
    m_database(std::move(database))
{
    // Make the main table for key-value pairs if it does not exist
    if (!m_database->HasTable("main")) {
        std::unique_ptr<SQLStatement> make_table_stmt = m_database->MakeStatement("CREATE TABLE main(key BLOB PRIMARY KEY NOT NULL, value BLOB NOT NULL)");
        if (make_table_stmt->Step() != SQLStatement::Status::DONE) {
            throw std::runtime_error(strprintf("WalletDatabase: Failed to create new database: %s", make_table_stmt->GetLastErrorMessage()));
        }
    }
}

bool WalletDatastore::ReadKVRecord(DataStream&& key, DataStream& value)
{
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("SELECT value FROM main WHERE key = ?");

    if (!stmt->Bind(1, key, "key")) return false;
    SQLStatement::Status res = stmt->Step();
    if (res != SQLStatement::Status::MORE) {
        if (res != SQLStatement::Status::DONE) {
            // SQLITE_DONE means "not found", don't log an error in that case.
            LogWarning("Unable to execute read statement: %s", stmt->GetLastErrorMessage());
        }
        return false;
    }
    // Leftmost column in result is index 0
    value.clear();
    value.write(*stmt->Column<std::span<const std::byte>>(0));

    return true;
}

bool WalletDatastore::WriteKVRecord(DataStream&& key, DataStream&& value, bool overwrite)
{
    std::unique_ptr<SQLStatement> stmt;
    if (overwrite) {
        stmt = m_database->MakeStatement("INSERT or REPLACE into main values(?, ?)");
    } else {
        stmt = m_database->MakeStatement("INSERT INTO main VALUES(?, ?)");
    }

    // Bind: leftmost parameter in statement is index 1
    // Insert index 1 is key, 2 is value
    if (!stmt->Bind(1, key, "key")) return false;
    if (!stmt->Bind(2, value, "value")) return false;

    SQLStatement::Status res = stmt->Step();
    stmt->Reset();
    if (res != SQLStatement::Status::DONE) {
        LogError("Unable to execute statement: %s\n", stmt->GetLastErrorMessage());
    }

    return res == SQLStatement::Status::DONE;
}

bool WalletDatastore::EraseKVRecord(DataStream&& key)
{
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("DELETE FROM main WHERE key = ?");

    // Bind: leftmost parameter in statement is index 1
    if (!stmt->Bind(1, key, "key")) return false;
    SQLStatement::Status res = stmt->Step();
    stmt->Reset();
    if (res != SQLStatement::Status::DONE) {
        LogError("Unable to execute statement: %s\n", stmt->GetLastErrorMessage());
    }

    return res == SQLStatement::Status::DONE;
}

bool WalletDatastore::EraseKVPrefix(std::span<const std::byte> prefix)
{
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("DELETE FROM main WHERE instr(key, ?) = 1");

    // Bind: leftmost parameter in statement is index 1
    if (!stmt->Bind(1, prefix, "key")) return false;
    SQLStatement::Status res = stmt->Step();
    stmt->Reset();
    if (res != SQLStatement::Status::DONE) {
        LogError("Unable to execute statement: %s\n", stmt->GetLastErrorMessage());
    }

    return res == SQLStatement::Status::DONE;
}

bool WalletDatastore::HasKVRecord(DataStream&& key)
{
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("SELECT value FROM main WHERE key = ?");

    // Bind: leftmost parameter in statement is index 1
    if (!stmt->Bind(1, key, "key")) return false;
    SQLStatement::Status res = stmt->Step();
    return res == SQLStatement::Status::MORE;
}

bool WalletDatastore::WriteName(const std::string& strAddress, const std::string& strName)
{
    return WriteKV(std::make_pair(DBKeys::NAME, strAddress), strName);
}

bool WalletDatastore::EraseName(const std::string& strAddress)
{
    // This should only be used for sending addresses, never for receiving addresses,
    // receiving addresses must always have an address book entry if they're not change return.
    return EraseKV(std::make_pair(DBKeys::NAME, strAddress));
}

bool WalletDatastore::WritePurpose(const std::string& strAddress, const std::string& strPurpose)
{
    return WriteKV(std::make_pair(DBKeys::PURPOSE, strAddress), strPurpose);
}

bool WalletDatastore::ErasePurpose(const std::string& strAddress)
{
    return EraseKV(std::make_pair(DBKeys::PURPOSE, strAddress));
}

bool WalletDatastore::WriteFullTx(const CWalletTx& wtx)
{
    const Txid txid = wtx.GetHash();
    // Persist all witness variants. Including the canonical one
    for (const auto& [wtxid, tx] : wtx.GetTxs()) {
        if (!WriteWtxVariant(txid, tx)) return false;
    }
    return WriteKV(std::make_pair(DBKeys::TX, txid), wtx);
}

bool WalletDatastore::WriteWtxVariant(const Txid& txid, const CTransactionRef& tx)
{
    return WriteKV(std::make_pair(DBKeys::WTX_VARIANT, std::make_pair(txid, tx->GetWitnessHash())), TX_WITH_WITNESS(tx));
}

bool WalletDatastore::WriteTxMetadata(const CWalletTx& wtx)
{
    return WriteKV(std::make_pair(DBKeys::TX, wtx.GetHash()), wtx);
}

bool WalletDatastore::WriteKeyMetadata(const CKeyMetadata& meta, const CPubKey& pubkey, const bool overwrite)
{
    return WriteKV(std::make_pair(DBKeys::KEYMETA, pubkey), meta, overwrite);
}

bool WalletDatastore::WriteMasterKey(unsigned int nID, const CMasterKey& kMasterKey)
{
    return WriteKV(std::make_pair(DBKeys::MASTER_KEY, nID), kMasterKey, true);
}

bool WalletDatastore::EraseMasterKey(unsigned int id)
{
    return EraseKV(std::make_pair(DBKeys::MASTER_KEY, id));
}

bool WalletDatastore::WriteBestBlock(const CBlockLocator& locator)
{
    WriteKV(DBKeys::BESTBLOCK, CBlockLocator()); // Write empty block locator so versions that require a merkle branch automatically rescan
    return WriteKV(DBKeys::BESTBLOCK_NOMERKLE, locator);
}

bool WalletDatastore::ReadBestBlock(CBlockLocator& locator)
{
    if (ReadKV(DBKeys::BESTBLOCK, locator) && !locator.vHave.empty()) return true;
    return ReadKV(DBKeys::BESTBLOCK_NOMERKLE, locator);
}

bool WalletDatastore::WriteOrderPosNext(int64_t nOrderPosNext)
{
    return WriteKV(DBKeys::ORDERPOSNEXT, nOrderPosNext);
}

bool WalletDatastore::WriteActiveScriptPubKeyMan(uint8_t type, const uint256& id, bool internal)
{
    std::string key = internal ? DBKeys::ACTIVEINTERNALSPK : DBKeys::ACTIVEEXTERNALSPK;
    return WriteKV(make_pair(key, type), id);
}

bool WalletDatastore::EraseActiveScriptPubKeyMan(uint8_t type, bool internal)
{
    const std::string key{internal ? DBKeys::ACTIVEINTERNALSPK : DBKeys::ACTIVEEXTERNALSPK};
    return EraseKV(make_pair(key, type));
}

bool WalletDatastore::WriteDescriptorKey(const uint256& desc_id, const CPubKey& pubkey, const CPrivKey& privkey)
{
    // hash pubkey/privkey to accelerate wallet load
    const auto keypair_hash = Hash(pubkey, privkey);

    return WriteKV(std::make_pair(DBKeys::WALLETDESCRIPTORKEY, std::make_pair(desc_id, pubkey)), std::make_pair(privkey, keypair_hash), false);
}

bool WalletDatastore::WriteCryptedDescriptorKey(const uint256& desc_id, const CPubKey& pubkey, const std::vector<unsigned char>& secret)
{
    const auto descriptor_key{std::make_pair(desc_id, pubkey)};
    const auto plaintext_key{std::make_pair(DBKeys::WALLETDESCRIPTORKEY, descriptor_key)};
    const auto encrypted_key{std::make_pair(DBKeys::WALLETDESCRIPTORCKEY, descriptor_key)};

    // Keep the write and erase atomic even when the caller has not started a transaction
    const bool own_txn{!HasActiveTxn()};
    if (own_txn && !TxnBegin()) return false;
    if (!WriteKV(encrypted_key, secret, /*fOverwrite=*/false) || !EraseKV(plaintext_key) || (own_txn && !TxnCommit())) {
        // Transaction abort failure will be handled by destructors when the WalletDatastore goes out of scope
        if (own_txn) (void)TxnAbort();
        return false;
    }
    return true;
}

bool WalletDatastore::WriteDescriptor(const uint256& desc_id, const WalletDescriptor& descriptor)
{
    return WriteKV(make_pair(DBKeys::WALLETDESCRIPTOR, desc_id), descriptor);
}

bool WalletDatastore::WriteDescriptorDerivedCache(const CExtPubKey& xpub, const uint256& desc_id, uint32_t key_exp_index, uint32_t der_index)
{
    std::vector<unsigned char> ser_xpub;
    VectorWriter{ser_xpub, 0, xpub};
    return WriteKV(std::make_pair(std::make_pair(DBKeys::WALLETDESCRIPTORCACHE, desc_id), std::make_pair(key_exp_index, der_index)), ser_xpub);
}

bool WalletDatastore::WriteDescriptorParentCache(const CExtPubKey& xpub, const uint256& desc_id, uint32_t key_exp_index)
{
    std::vector<unsigned char> ser_xpub;
    VectorWriter{ser_xpub, 0, xpub};
    return WriteKV(std::make_pair(std::make_pair(DBKeys::WALLETDESCRIPTORCACHE, desc_id), key_exp_index), ser_xpub);
}

bool WalletDatastore::WriteDescriptorLastHardenedCache(const CExtPubKey& xpub, const uint256& desc_id, uint32_t key_exp_index)
{
    std::vector<unsigned char> ser_xpub;
    VectorWriter{ser_xpub, 0, xpub};
    return WriteKV(std::make_pair(std::make_pair(DBKeys::WALLETDESCRIPTORLHCACHE, desc_id), key_exp_index), ser_xpub);
}

bool WalletDatastore::WriteDescriptorCacheItems(const uint256& desc_id, const DescriptorCache& cache)
{
    for (const auto& parent_xpub_pair : cache.GetCachedParentExtPubKeys()) {
        if (!WriteDescriptorParentCache(parent_xpub_pair.second, desc_id, parent_xpub_pair.first)) {
            return false;
        }
    }
    for (const auto& derived_xpub_map_pair : cache.GetCachedDerivedExtPubKeys()) {
        for (const auto& derived_xpub_pair : derived_xpub_map_pair.second) {
            if (!WriteDescriptorDerivedCache(derived_xpub_pair.second, desc_id, derived_xpub_map_pair.first, derived_xpub_pair.first)) {
                return false;
            }
        }
    }
    for (const auto& lh_xpub_pair : cache.GetCachedLastHardenedExtPubKeys()) {
        if (!WriteDescriptorLastHardenedCache(lh_xpub_pair.second, desc_id, lh_xpub_pair.first)) {
            return false;
        }
    }
    return true;
}

bool WalletDatastore::WriteLockedUTXO(const COutPoint& output)
{
    return WriteKV(std::make_pair(DBKeys::LOCKED_UTXO, std::make_pair(output.hash, output.n)), uint8_t{'1'});
}

bool WalletDatastore::EraseLockedUTXO(const COutPoint& output)
{
    return EraseKV(std::make_pair(DBKeys::LOCKED_UTXO, std::make_pair(output.hash, output.n)));
}

static bool LoadEncryptionKey(CWallet* pwallet, DataStream& ssKey, DataStream& ssValue, std::string& strErr)
{
    LOCK(pwallet->cs_wallet);
    try {
        // Master encryption key is loaded into only the wallet and not any of the ScriptPubKeyMans.
        unsigned int nID;
        ssKey >> nID;
        CMasterKey kMasterKey;
        ssValue >> kMasterKey;
        if(pwallet->mapMasterKeys.contains(nID))
        {
            strErr = strprintf("Error reading wallet database: duplicate CMasterKey id %u", nID);
            return false;
        }
        pwallet->mapMasterKeys[nID] = kMasterKey;
        if (pwallet->nMasterKeyMaxID < nID)
            pwallet->nMasterKeyMaxID = nID;

    } catch (const std::exception& e) {
        if (strErr.empty()) {
            strErr = e.what();
        }
        return false;
    }
    return true;
}

static DBErrors LoadWalletFlags(CWallet* pwallet, WalletDatastore& datastore) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);
    std::optional<uint64_t> flags = datastore.ReadWalletFlags();
    if (flags) {
        if (!pwallet->LoadWalletFlags(*flags)) {
            pwallet->WalletLogPrintf("Error reading wallet database: Unknown non-tolerable wallet flags found");
            return DBErrors::TOO_NEW;
        }
        // All wallets must be descriptor walletsv
        if (!pwallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS)) {
            return DBErrors::LEGACY_WALLET;
        }
    }
    return DBErrors::LOAD_OK;
}

struct LoadResult
{
    DBErrors m_result{DBErrors::LOAD_OK};
    int m_records{0};
};

using LoadFunc = std::function<DBErrors(CWallet* pwallet, DataStream& key, DataStream& value, std::string& err)>;
static LoadResult LoadRecords(CWallet* pwallet, WalletDatabase& db, const std::string& key, DataStream& prefix, LoadFunc load_func)
{
    LoadResult result;
    DataStream ssKey;
    DataStream ssValue{};

    Assume(!prefix.empty());
    std::unique_ptr<SQLStatement> stmt = GetKVPrefixStatement(db, prefix);

    while (true) {
        ssKey.clear();
        ssValue.clear();

        SQLStatement::Status status = stmt->Step();
        if (status == SQLStatement::Status::DONE) {
            break;
        } else if (status == SQLStatement::Status::FAIL) {
            pwallet->WalletLogPrintf("Error reading next '%s' record for wallet database", key);
            result.m_result = DBErrors::CORRUPT;
            return result;
        }

        ssKey.write(*stmt->Column<std::span<const std::byte>>(0));
        ssValue.write(*stmt->Column<std::span<const std::byte>>(1));

        std::string type;
        ssKey >> type;
        assert(type == key);
        std::string error;
        if (load_func && pwallet) {
            DBErrors record_res = load_func(pwallet, ssKey, ssValue, error);
            if (record_res != DBErrors::LOAD_OK) {
                pwallet->WalletLogPrintf("%s", error);
            }
            result.m_result = std::max(result.m_result, record_res);
        }
        ++result.m_records;
    }
    return result;
}

static LoadResult LoadRecords(CWallet* pwallet, WalletDatabase& db, const std::string& key, LoadFunc load_func)
{
    DataStream prefix;
    prefix << key;
    return LoadRecords(pwallet, db, key, prefix, load_func);
}

bool WalletDatastore::IsEncrypted()
{
    DataStream prefix;
    auto res = LoadRecords(nullptr, GetDatabase(), DBKeys::MASTER_KEY, nullptr);
    return res.m_records > 0;
}

static bool HasLegacyRecords(WalletDatabase& db)
{
    for (const auto& type : DBKeys::LEGACY_TYPES) {
        auto res = LoadRecords(nullptr, db, type, nullptr);
        if (res.m_records > 0) {
            return true;
        }
    }
    return false;
}

template<typename... Args>
static DataStream PrefixStream(const Args&... args)
{
    DataStream prefix;
    SerializeMany(prefix, args...);
    return prefix;
}

static DBErrors LoadDescriptorWalletRecords(CWallet* pwallet, WalletDatabase& db, int last_client) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);

    // Load descriptor record
    int num_keys = 0;
    int num_ckeys= 0;
    LoadResult desc_res = LoadRecords(pwallet, db, DBKeys::WALLETDESCRIPTOR,
        [&db, &num_keys, &num_ckeys, &last_client] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& strErr) {
        DBErrors result = DBErrors::LOAD_OK;

        uint256 id;
        key >> id;
        std::optional<WalletDescriptor> desc;
        try {
            desc.emplace(WalletDescriptor::FromStream(deserialize, value));
        } catch (const std::ios_base::failure& e) {
            strErr = strprintf("Error: Unrecognized descriptor found in wallet %s. ", pwallet->GetName());
            strErr += (last_client > VERSION_LATEST) ? "The wallet might have been created on a newer version. " :
                    "The database might be corrupted or the software version is not compatible with one of your wallet descriptors. ";
            strErr += "Please try running the latest software version";
            // Also include error details
            strErr = strprintf("%s\nDetails: %s", strErr, e.what());
            return DBErrors::UNKNOWN_DESCRIPTOR;
        }

        DescriptorCache cache;

        // Get key cache for this descriptor
        DataStream prefix = PrefixStream(DBKeys::WALLETDESCRIPTORCACHE, id);
        LoadResult key_cache_res = LoadRecords(pwallet, db, DBKeys::WALLETDESCRIPTORCACHE, prefix,
            [&id, &cache] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) {
            bool parent = true;
            uint256 desc_id;
            uint32_t key_exp_index;
            uint32_t der_index;
            key >> desc_id;
            assert(desc_id == id);
            key >> key_exp_index;

            // if the der_index exists, it's a derived xpub
            try
            {
                key >> der_index;
                parent = false;
            }
            catch (...) {}

            // The xpub is stored as a length-prefixed byte vector
            if (ReadCompactSize(value) != BIP32_EXTKEY_SIZE) {
                err = "Error reading wallet database: descriptor cache xpub has invalid size";
                return DBErrors::CORRUPT;
            }
            CExtPubKey xpub;
            value >> xpub;
            if (parent) {
                cache.CacheParentExtPubKey(key_exp_index, xpub);
            } else {
                cache.CacheDerivedExtPubKey(key_exp_index, der_index, xpub);
            }
            return DBErrors::LOAD_OK;
        });
        result = std::max(result, key_cache_res.m_result);

        // Get last hardened cache for this descriptor
        prefix = PrefixStream(DBKeys::WALLETDESCRIPTORLHCACHE, id);
        LoadResult lh_cache_res = LoadRecords(pwallet, db, DBKeys::WALLETDESCRIPTORLHCACHE, prefix,
            [&id, &cache] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) {
            uint256 desc_id;
            uint32_t key_exp_index;
            key >> desc_id;
            assert(desc_id == id);
            key >> key_exp_index;

            // The xpub is stored as a length-prefixed byte vector
            if (ReadCompactSize(value) != BIP32_EXTKEY_SIZE) {
                err = "Error reading wallet database: descriptor last hardened cache xpub has invalid size";
                return DBErrors::CORRUPT;
            }
            CExtPubKey xpub;
            value >> xpub;
            cache.CacheLastHardenedExtPubKey(key_exp_index, xpub);
            return DBErrors::LOAD_OK;
        });
        result = std::max(result, lh_cache_res.m_result);

        // Set the cache to the WalletDescriptor
        desc->cache = cache;

        // Get unencrypted keys
        KeyMap keys;
        prefix = PrefixStream(DBKeys::WALLETDESCRIPTORKEY, id);
        LoadResult key_res = LoadRecords(pwallet, db, DBKeys::WALLETDESCRIPTORKEY, prefix,
            [&id, &keys] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& strErr) {
            uint256 desc_id;
            CPubKey pubkey;
            key >> desc_id;
            assert(desc_id == id);
            key >> pubkey;
            if (!pubkey.IsValid())
            {
                strErr = "Error reading wallet database: descriptor unencrypted key CPubKey corrupt";
                return DBErrors::CORRUPT;
            }
            CKey privkey;
            CPrivKey pkey;
            uint256 hash;

            value >> pkey;
            value >> hash;

            // hash pubkey/privkey to accelerate wallet load
            const auto keypair_hash = Hash(pubkey, pkey);

            if (keypair_hash != hash)
            {
                strErr = "Error reading wallet database: descriptor unencrypted key CPubKey/CPrivKey corrupt";
                return DBErrors::CORRUPT;
            }

            if (!privkey.Load(pkey, pubkey, true))
            {
                strErr = "Error reading wallet database: descriptor unencrypted key CPrivKey corrupt";
                return DBErrors::CORRUPT;
            }
            keys[pubkey.GetID()] = privkey;
            return DBErrors::LOAD_OK;
        });
        result = std::max(result, key_res.m_result);
        num_keys = key_res.m_records;

        // Get encrypted keys
        CryptedKeyMap ckeys;
        prefix = PrefixStream(DBKeys::WALLETDESCRIPTORCKEY, id);
        LoadResult ckey_res = LoadRecords(pwallet, db, DBKeys::WALLETDESCRIPTORCKEY, prefix,
            [&id, &ckeys] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) {
            uint256 desc_id;
            CPubKey pubkey;
            key >> desc_id;
            assert(desc_id == id);
            key >> pubkey;
            if (!pubkey.IsValid())
            {
                err = "Error reading wallet database: descriptor encrypted key CPubKey corrupt";
                return DBErrors::CORRUPT;
            }
            std::vector<unsigned char> privkey;
            value >> privkey;

            ckeys[pubkey.GetID()] = std::make_pair(pubkey, privkey);
            return DBErrors::LOAD_OK;
        });
        result = std::max(result, ckey_res.m_result);
        num_ckeys = ckey_res.m_records;

        try {
            pwallet->LoadDescriptorScriptPubKeyMan(id, *desc, keys, ckeys);
        } catch (std::runtime_error& e) {
            strErr = e.what();
            return DBErrors::CORRUPT;
        }

        return result;
    });

    if (desc_res.m_result <= DBErrors::NONCRITICAL_ERROR) {
        // Only log if there are no critical errors
        pwallet->WalletLogPrintf("Descriptors: %u, Descriptor Keys: %u plaintext, %u encrypted, %u total.",
               desc_res.m_records, num_keys, num_ckeys, num_keys + num_ckeys);
    }

    return desc_res.m_result;
}

static DBErrors LoadAddressBookRecords(CWallet* pwallet, WalletDatabase& db) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);
    DBErrors result = DBErrors::LOAD_OK;

    // Load name record
    LoadResult name_res = LoadRecords(pwallet, db, DBKeys::NAME,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        std::string strAddress;
        key >> strAddress;
        std::string label;
        value >> label;
        pwallet->m_address_book[DecodeDestination(strAddress)].SetLabel(label);
        return DBErrors::LOAD_OK;
    });
    result = std::max(result, name_res.m_result);

    // Load purpose record
    LoadResult purpose_res = LoadRecords(pwallet, db, DBKeys::PURPOSE,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        std::string strAddress;
        key >> strAddress;
        std::string purpose_str;
        value >> purpose_str;
        std::optional<AddressPurpose> purpose{PurposeFromString(purpose_str)};
        if (!purpose) {
            pwallet->WalletLogPrintf("Warning: nonstandard purpose string '%s' for address '%s'", purpose_str, strAddress);
        }
        pwallet->m_address_book[DecodeDestination(strAddress)].purpose = purpose;
        return DBErrors::LOAD_OK;
    });
    result = std::max(result, purpose_res.m_result);

    // Load destination data record
    LoadResult dest_res = LoadRecords(pwallet, db, DBKeys::DESTDATA,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        std::string strAddress, strKey, strValue;
        key >> strAddress;
        key >> strKey;
        value >> strValue;
        const CTxDestination& dest{DecodeDestination(strAddress)};
        if (strKey.compare("used") == 0) {
            // Load "used" key indicating if an IsMine address has
            // previously been spent from with avoid_reuse option enabled.
            // The strValue is not used for anything currently, but could
            // hold more information in the future. Current values are just
            // "1" or "p" for present (which was written prior to
            // f5ba424cd44619d9b9be88b8593d69a7ba96db26).
            pwallet->LoadAddressPreviouslySpent(dest);
        } else if (strKey.starts_with("rr")) {
            // Load "rr##" keys where ## is a decimal number, and strValue
            // is a serialized RecentRequestEntry object.
            pwallet->LoadAddressReceiveRequest(dest, strKey.substr(2), strValue);
        }
        return DBErrors::LOAD_OK;
    });
    result = std::max(result, dest_res.m_result);

    return result;
}

static std::map<Wtxid, CTransactionRef> ReadWtxVariants(CWallet* pwallet, WalletDatabase& db, const Txid& txid)
{
    std::map<Wtxid, CTransactionRef> variants;

    DataStream prefix;
    prefix << DBKeys::WTX_VARIANT << txid;
    (void)LoadRecords(pwallet, db, DBKeys::WTX_VARIANT, prefix,
        [&variants, &txid](CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) {
        CTransactionRef tx;
        value >> TX_WITH_WITNESS(tx);
        if (tx->GetHash() != txid) {
            throw std::runtime_error("Corrupted witness variant, tx hash differs");
        }
        if (!variants.emplace(tx->GetWitnessHash(), std::move(tx)).second) {
            throw std::runtime_error("Duplicate witness variant");
        }
        return DBErrors::LOAD_OK;
    });
    return variants;
}

static DBErrors LoadTxRecords(CWallet* pwallet, WalletDatabase& db) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);
    DBErrors result = DBErrors::LOAD_OK;

    // Load tx record
    LoadResult tx_res = LoadRecords(pwallet, db, DBKeys::TX,
        [&db] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        DBErrors result = DBErrors::LOAD_OK;
        Txid hash;
        key >> hash;
        try {
            CWalletTx wtx{deserialize, value, ReadWtxVariants(pwallet, db, hash)};
            if (wtx.GetHash() != hash) {
                result = std::max(result, DBErrors::NEED_RESCAN);
            }

            if (!Assume(wtx.nOrderPos >= 0)) {
                err = "Error: Transaction missing nOrderPos";
                return DBErrors::CORRUPT;
            }

            if (!pwallet->LoadToWallet(std::move(wtx))) {
                err = "Error: Corrupt transaction found. This can be fixed by removing transactions from wallet and rescanning.";
                return DBErrors::CORRUPT;
            }
        } catch (const std::exception& e) {
            err = strprintf("Error: Corrupt tx record found: %s" ,e.what());
            return DBErrors::CORRUPT;
        }
        return result;
    });
    result = std::max(result, tx_res.m_result);

    // Load locked utxo record
    LoadResult locked_utxo_res = LoadRecords(pwallet, db, DBKeys::LOCKED_UTXO,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        Txid hash;
        uint32_t n;
        key >> hash;
        key >> n;
        pwallet->LoadLockedCoin(COutPoint(hash, n), /*persistent=*/true);
        return DBErrors::LOAD_OK;
    });
    result = std::max(result, locked_utxo_res.m_result);

    // Load orderposnext record
    // Note: There should only be one ORDERPOSNEXT record with nothing trailing the type
    LoadResult order_pos_res = LoadRecords(pwallet, db, DBKeys::ORDERPOSNEXT,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
        try {
            value >> pwallet->nOrderPosNext;
        } catch (const std::exception& e) {
            err = e.what();
            return DBErrors::NONCRITICAL_ERROR;
        }
        return DBErrors::LOAD_OK;
    });
    result = std::max(result, order_pos_res.m_result);

    // After loading all tx records, abandon any coinbase that is no longer in the active chain.
    // This could happen during an external wallet load, or if the user replaced the chain data.
    for (auto& [id, wtx] : pwallet->mapWallet) {
        if (wtx.IsCoinBase() && wtx.isInactive()) {
            pwallet->AbandonTransaction(wtx);
        }
    }

    return result;
}

static DBErrors LoadActiveSPKMs(CWallet* pwallet, WalletDatabase& db) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);
    DBErrors result = DBErrors::LOAD_OK;

    // Load spk records
    std::set<std::pair<OutputType, bool>> seen_spks;
    for (const auto& spk_key : {DBKeys::ACTIVEEXTERNALSPK, DBKeys::ACTIVEINTERNALSPK}) {
        LoadResult spkm_res = LoadRecords(pwallet, db, spk_key,
            [&seen_spks, &spk_key] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& strErr) {
            uint8_t output_type;
            key >> output_type;
            uint256 id;
            value >> id;

            bool internal = spk_key == DBKeys::ACTIVEINTERNALSPK;
            auto [it, insert] = seen_spks.emplace(static_cast<OutputType>(output_type), internal);
            if (!insert) {
                strErr = "Multiple ScriptpubKeyMans specified for a single type";
                return DBErrors::CORRUPT;
            }
            pwallet->LoadActiveScriptPubKeyMan(id, static_cast<OutputType>(output_type), /*internal=*/internal);
            return DBErrors::LOAD_OK;
        });
        result = std::max(result, spkm_res.m_result);
    }
    return result;
}

static DBErrors LoadDecryptionKeys(CWallet* pwallet, WalletDatabase& db) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet)
{
    AssertLockHeld(pwallet->cs_wallet);

    // Load decryption key (mkey) records
    LoadResult mkey_res = LoadRecords(pwallet, db, DBKeys::MASTER_KEY,
        [] (CWallet* pwallet, DataStream& key, DataStream& value, std::string& err) {
        if (!LoadEncryptionKey(pwallet, key, value, err)) {
            return DBErrors::CORRUPT;
        }
        return DBErrors::LOAD_OK;
    });
    return mkey_res.m_result;
}

DBErrors WalletDatastore::LoadWallet(CWallet* pwallet)
{
    DBErrors result = DBErrors::LOAD_OK;

    LOCK(pwallet->cs_wallet);

    // Last client version to open this wallet
    int last_client = VERSION_LATEST;
    bool has_last_client = ReadKV(DBKeys::VERSION, last_client);
    if (has_last_client) pwallet->WalletLogPrintf("Last client version = %d", last_client);

    std::optional<uint64_t> last_client_features;
    if (last_client >= VERSION_LAST_CLIENT_FEATURES) {
        // Features of last client to open this wallet
        if (uint64_t features; ReadKV(DBKeys::LAST_OPENED_FEATURES, features)) {
            last_client_features = features;
        }

        // Features of last client to decrypt this wallet
        if (uint64_t last_decrypted; ReadKV(DBKeys::LAST_DECRYPTED_FEATURES, last_decrypted)) {
            pwallet->SetLastDecryptedFeatures(last_decrypted);
        }
    }

    try {
        // Load wallet flags, so they are known when processing other records.
        // The FLAGS key is absent during wallet creation.
        if ((result = LoadWalletFlags(pwallet, *this)) != DBErrors::LOAD_OK) return result;

#ifndef ENABLE_EXTERNAL_SIGNER
        if (pwallet->IsWalletFlagSet(WALLET_FLAG_EXTERNAL_SIGNER)) {
            pwallet->WalletLogPrintf("Error: External signer wallet being loaded without external signer support compiled");
            return DBErrors::EXTERNAL_SIGNER_SUPPORT_REQUIRED;
        }
#endif

        // Make sure there are no legacy records
        if (HasLegacyRecords(GetDatabase())) {
            pwallet->WalletLogPrintf("Error: Unexpected legacy entry found in descriptor wallet %s. The wallet might have been tampered with or created with malicious intent.", pwallet->GetName());
            return DBErrors::UNEXPECTED_LEGACY_ENTRY;
        }

        // Load descriptors
        result = std::max(LoadDescriptorWalletRecords(pwallet, GetDatabase(), last_client), result);
        // Early return if there are unknown descriptors. Later loading of ACTIVEINTERNALSPK and ACTIVEEXTERNALEXPK
        // may reference the unknown descriptor's ID which can result in a misleading corruption error
        // when in reality the wallet is simply too new.
        if (result == DBErrors::UNKNOWN_DESCRIPTOR) return result;

        // Load address book
        result = std::max(LoadAddressBookRecords(pwallet, GetDatabase()), result);

        // Load SPKMs
        result = std::max(LoadActiveSPKMs(pwallet, GetDatabase()), result);

        // Load decryption keys
        result = std::max(LoadDecryptionKeys(pwallet, GetDatabase()), result);

        // Load tx records
        result = std::max(LoadTxRecords(pwallet, GetDatabase()), result);
    } catch (std::runtime_error& e) {
        // Exceptions that can be ignored or treated as non-critical are handled by the individual loading functions.
        // Any uncaught exceptions will be caught here and treated as critical.
        // Catch std::runtime_error specifically as many functions throw these and they at least have some message that
        // we can log
        pwallet->WalletLogPrintf("%s", e.what());
        result = DBErrors::CORRUPT;
    } catch (...) {
        // All other exceptions are still problematic, but we can't log them
        result = DBErrors::CORRUPT;
    }

    // Any wallet corruption at all: skip any rewriting or
    // upgrading, we don't want to make it worse.
    if (result != DBErrors::LOAD_OK)
        return result;

    // Upgrade all of the descriptor caches to cache the last hardened xpub
    // This operation is not atomic, but if it fails, only new entries are added so it is backwards compatible
    try {
        pwallet->UpgradeDescriptorCache();
    } catch (...) {
        result = DBErrors::CORRUPT;
    }

    // Since it was accidentally possible to "encrypt" a wallet with private keys disabled, we should check if this is
    // such a wallet and remove the encryption key records to avoid any future issues.
    // Although wallets without private keys should not have *ckey records, we should double check that.
    // Removing the mkey records is only safe if there are no *ckey records.
    if (pwallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS) && pwallet->HasEncryptionKeys() && !pwallet->HaveCryptedKeys()) {
        pwallet->WalletLogPrintf("Detected extraneous encryption keys in this wallet without private keys. Removing extraneous encryption keys.");
        for (const auto& [id, _] : pwallet->mapMasterKeys) {
            if (!EraseMasterKey(id)) {
                pwallet->WalletLogPrintf("Error: Unable to remove extraneous encryption key '%u'. Wallet corrupt.", id);
                return DBErrors::CORRUPT;
            }
        }
        pwallet->mapMasterKeys.clear();
    }

    // Discard stale decryption features before updating the version, so that a locked
    // reload cannot restore the features recorded before a downgrade.
    if (last_client < VERSION_LAST_CLIENT_FEATURES && ExistsKV(DBKeys::LAST_DECRYPTED_FEATURES)) {
        if (!EraseKV(DBKeys::LAST_DECRYPTED_FEATURES)) {
            pwallet->WalletLogPrintf("Error: Unable to erase last decrypted client features.");
            return DBErrors::LOAD_FAIL;
        }
    }

    // Record the current client version as the last version to successfully open this wallet file
    // This must always be done after all automatic upgrades so that those upgrades can be performed
    // in an upgrade-downgrade-upgrade scenario.
    if (!has_last_client || last_client != VERSION_LATEST) {
        if (!WriteLastOpenedVersion()) {
            pwallet->WalletLogPrintf("Error: Unable to write the last opened version. Wallet corrupt.");
            return DBErrors::CORRUPT;
        }
    }
    // Record the current client features as the features of the last client to successfully open this wallet file.
    if (!last_client_features || *last_client_features != WALLET_CLIENT_FEATURES) {
        if (!WriteLastOpenedFeatures()) {
            pwallet->WalletLogPrintf("Error: Unable to write the last opened features. Wallet corrupt.");
            return DBErrors::CORRUPT;
        }
    }

    return result;
}

bool RunWithinTxn(WalletDatastore& datastore, std::string_view process_desc, const std::function<bool(WalletDatastore&)>& func)
{
    bool existing_txn = datastore.HasActiveTxn();
    if (!existing_txn && !datastore.TxnBegin()) {
        LogDebug(BCLog::WALLETDB, "Error: cannot create db txn for %s\n", process_desc);
        return false;
    }

    // Run procedure
    if (!func(datastore)) {
        LogDebug(BCLog::WALLETDB, "Error: %s failed\n", process_desc);
        // Transaction abort failure will be handled by destructors when the WalletDatastore goes out of scope
        (void)datastore.TxnAbort();
        return false;
    }

    if (!existing_txn && !datastore.TxnCommit()) {
        LogDebug(BCLog::WALLETDB, "Error: cannot commit db txn for %s\n", process_desc);
        (void)datastore.TxnAbort();
        return false;
    }

    // All good
    return true;
}

bool WalletDatastore::WriteAddressPreviouslySpent(const CTxDestination& dest, bool previously_spent)
{
    auto key{std::make_pair(DBKeys::DESTDATA, std::make_pair(EncodeDestination(dest), std::string("used")))};
    return previously_spent ? WriteKV(key, std::string("1")) : EraseKV(key);
}

bool WalletDatastore::WriteAddressReceiveRequest(const CTxDestination& dest, const std::string& id, const std::string& receive_request)
{
    return WriteKV(std::make_pair(DBKeys::DESTDATA, std::make_pair(EncodeDestination(dest), "rr" + id)), receive_request);
}

bool WalletDatastore::EraseAddressReceiveRequest(const CTxDestination& dest, const std::string& id)
{
    return EraseKV(std::make_pair(DBKeys::DESTDATA, std::make_pair(EncodeDestination(dest), "rr" + id)));
}

bool WalletDatastore::EraseAddressData(const CTxDestination& dest)
{
    DataStream prefix;
    prefix << DBKeys::DESTDATA << EncodeDestination(dest);
    return EraseKVPrefix(prefix);
}

std::optional<uint64_t> WalletDatastore::ReadWalletFlags()
{
    uint64_t flags;
    if (ReadKV(DBKeys::FLAGS, flags)) {
        return flags;
    }
    return std::nullopt;
}

bool WalletDatastore::WriteWalletFlags(const uint64_t flags)
{
    return WriteKV(DBKeys::FLAGS, flags);
}

bool WalletDatastore::WriteLastOpenedVersion()
{
    return WriteKV(DBKeys::VERSION, VERSION_LATEST);
}

bool WalletDatastore::WriteLastOpenedFeatures()
{
    return WriteKV(DBKeys::LAST_OPENED_FEATURES, WALLET_CLIENT_FEATURES);
}

bool WalletDatastore::WriteLastDecryptedFeatures()
{
    return WriteKV(DBKeys::LAST_DECRYPTED_FEATURES, WALLET_CLIENT_FEATURES);
}

bool WalletDatastore::TxnBegin()
{
    if (m_database->HasActiveTxn()) return false;
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("BEGIN TRANSACTION");
    if (stmt->Step() == SQLStatement::Status::FAIL) {
        LogWarning("SQLiteBatch: Failed to begin the transaction");
        return false;
    }
    return true;
}

bool WalletDatastore::TxnCommit()
{
    if (!m_database->HasActiveTxn()) return false;
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("COMMIT TRANSACTION");
    if (stmt->Step() == SQLStatement::Status::FAIL) {
        LogWarning("SQLiteBatch: Failed to commit the transaction");
        return false;
    }

    for (const auto& listener : m_txn_listeners) {
        listener.on_commit();
    }
    // txn finished, clear listeners
    m_txn_listeners.clear();
    return true;
}

bool WalletDatastore::TxnAbort()
{
    if (!m_database->HasActiveTxn()) return false;
    std::unique_ptr<SQLStatement> stmt = m_database->MakeStatement("ROLLBACK TRANSACTION");
    if (stmt->Step() == SQLStatement::Status::FAIL) {
        LogWarning("SQLiteBatch: Failed to abort the transaction");
        return false;
    }

    for (const auto& listener : m_txn_listeners) {
        listener.on_abort();
    }
    // txn finished, clear listeners
    m_txn_listeners.clear();
    return true;
}

void WalletDatastore::RegisterTxnListener(DbTxnListener l)
{
    assert(HasActiveTxn());
    m_txn_listeners.emplace_back(std::move(l));
}

bool WalletDatastore::HasActiveTxn()
{
    return GetDatabase().HasActiveTxn();
}

std::unique_ptr<WalletDatabase> MakeDatabase(const fs::path& path, const DatabaseOptions& options, DatabaseStatus& status, bilingual_str& error)
{
    bool exists;
    try {
        exists = fs::symlink_status(path).type() != fs::file_type::not_found;
    } catch (const fs::filesystem_error& e) {
        error = Untranslated(strprintf("Failed to access database path '%s': %s", fs::PathToString(path), e.code().message()));
        status = DatabaseStatus::FAILED_BAD_PATH;
        return nullptr;
    }

    std::optional<DatabaseFormat> format;
    if (exists) {
        if (IsBDBFile(BDBDataFile(path))) {
            format = DatabaseFormat::BERKELEY_RO;
        }
        if (IsSQLiteFile(SQLiteDataFile(path))) {
            if (format) {
                error = Untranslated(strprintf("Failed to load database path '%s'. Data is in ambiguous format.", fs::PathToString(path)));
                status = DatabaseStatus::FAILED_BAD_FORMAT;
                return nullptr;
            }
            format = DatabaseFormat::SQLITE;
        }
    } else if (options.require_existing) {
        error = Untranslated(strprintf("Failed to load database path '%s'. Path does not exist.", fs::PathToString(path)));
        status = DatabaseStatus::FAILED_NOT_FOUND;
        return nullptr;
    }

    if (!format && options.require_existing) {
        error = Untranslated(strprintf("Failed to load database path '%s'. Data is not in recognized format.", fs::PathToString(path)));
        status = DatabaseStatus::FAILED_BAD_FORMAT;
        return nullptr;
    }

    if (format && options.require_create) {
        error = Untranslated(strprintf("Failed to create database path '%s'. Database already exists.", fs::PathToString(path)));
        status = DatabaseStatus::FAILED_ALREADY_EXISTS;
        return nullptr;
    }

    // A db already exists so format is set, but options also specifies the format, so make sure they agree
    if (format && options.require_format && format != options.require_format) {
        error = Untranslated(strprintf("Failed to load database path '%s'. Data is not in required format.", fs::PathToString(path)));
        status = DatabaseStatus::FAILED_BAD_FORMAT;
        return nullptr;
    }

    // Format is not set when a db doesn't already exist, so use the format specified by the options if it is set.
    if (!format && options.require_format) format = options.require_format;

    if (!format) {
        format = DatabaseFormat::SQLITE;
    }

    if (format == DatabaseFormat::SQLITE) {
        return MakeSQLiteDatabase(path, options, status, error);
    }

    if (format == DatabaseFormat::BERKELEY_RO) {
        error = Untranslated(strprintf("Failed to open database path '%s'. The wallet appears to be a Legacy wallet, please use the wallet migration tool (migratewallet RPC or the GUI option).", fs::PathToString(path)));
        status = DatabaseStatus::FAILED_LEGACY_DISABLED;
        return nullptr;
    }

    error = Untranslated(STR_INTERNAL_BUG("Could not determine wallet format"));
    status = DatabaseStatus::FAILED_BAD_FORMAT;
    return nullptr;
}

std::unique_ptr<WalletDatastore> MakeInMemoryWalletDatastore()
{
    return std::make_unique<WalletDatastore>(MakeInMemoryWalletDatabase());
}
} // namespace wallet

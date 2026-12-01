// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit.

#include <wallet/legacy/migration.h>

#include <key_io.h>
#include <primitives/block.h>
#include <util/fs_helpers.h>
#include <wallet/context.h>
#include <wallet/db.h>
#include <wallet/legacy/load.h>
#include <wallet/legacy/spkm.h>
#include <wallet/legacy/wallet.h>
#include <wallet/sqlite.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>

namespace wallet {
namespace legacy_migration {

// Returns wallet prefix for migration.
// Used to name the backup file and newly created wallets.
// E.g. a watch-only wallet is named "<prefix>_watchonly".
static std::string MigrationPrefixName(CWallet& wallet)
{
    const std::string& name{wallet.GetName()};
    return name.empty() ? "default_wallet" : name;
}

// Returns prefix for files created in the wallets directory during migration:
// the backup file and the temporary database. Unlike MigrationPrefixName(),
// this is a single path component, because the wallet name can be a path.
static std::string MigrationFilePrefix(CWallet& wallet)
{
    const std::string& name{wallet.GetName()};
    if (name.empty()) return MigrationPrefixName(wallet);
    // fs::weakly_canonical resolves relative specifiers and removes trailing slashes.
    const fs::path legacy_wallet_path{fs::weakly_canonical(GetWalletDir() / fs::PathFromString(name))};
    return fs::PathToString(legacy_wallet_path.filename());
}

static bool CopyMigrationRecords(BerkeleyRODatabase& legacy_db, WalletDatabase& new_db, bool& had_legacy_records)
{
    had_legacy_records = false;

    std::unordered_set<std::string> SKIP_TYPES = DBKeys::LEGACY_TYPES;
    SKIP_TYPES.insert({
        // Descriptor wallet types that shouldn't be in the db
        DBKeys::ACTIVEEXTERNALSPK, DBKeys::ACTIVEINTERNALSPK, DBKeys::WALLETDESCRIPTOR, DBKeys::WALLETDESCRIPTORCACHE, DBKeys::WALLETDESCRIPTORLHCACHE, DBKeys::WALLETDESCRIPTORCKEY, DBKeys::WALLETDESCRIPTORKEY,
        // Transaction types that will be explicitly inserted
        DBKeys::TX, DBKeys::WTX_VARIANT,
        // Address book types that will be explicitly inserted
        DBKeys::DESTDATA, DBKeys::NAME, DBKeys::PURPOSE,
    });

    return RunWithinTxn(new_db, "migration: write records to new db", [&legacy_db, &had_legacy_records, &SKIP_TYPES](DatabaseBatch& in_batch) {
        for (const auto& [key, value] : legacy_db.m_records) {
            DataStream ss_key{key};
            std::string type;
            ss_key >> type;
            if (!had_legacy_records && DBKeys::LEGACY_TYPES.contains(type)) {
                had_legacy_records = true;
            }
            if (SKIP_TYPES.contains(type)) {
                continue;
            }

            if (!in_batch.Write(std::span{key}, std::span{value})) return false;
        }
        return true;
    });
}

bool LegacyWallet::MigrateToSQLite(bilingual_str& error, bool& had_legacy_records)
{
    AssertLockHeld(cs_wallet);

    WalletLogPrintf("Migrating wallet storage database from BerkeleyDB to SQLite.");

    // Create an in memory database that will be persisted later
    std::unique_ptr<WalletDatabase> new_db = MakeInMemoryWalletDatabase();
    if (!Assume(new_db)) {
        return false;
    }

    // Copy records into the new DB that descriptor wallets expect to be the same
    const bool written = CopyMigrationRecords(GetBDBRODatabase(), *new_db, had_legacy_records);
    if (!written) {
        error = strprintf(_("Error: Unable to write records into the new database for wallet '%s'"), GetName());
        return false;
    }

    m_database = std::move(new_db);
    return true;
}

std::optional<MigrationData> LegacyWallet::GetDescriptorsForLegacy(bilingual_str& error) const
{
    AssertLockHeld(cs_wallet);

    LegacyDataSPKM* legacy_spkm = GetLegacyDataSPKM();
    if (!Assume(legacy_spkm)) {
        // This shouldn't happen
        error = Untranslated(STR_INTERNAL_BUG("Error: Legacy wallet data missing"));
        return std::nullopt;
    }

    std::optional<MigrationData> res = legacy_spkm->MigrateToDescriptor();
    if (res == std::nullopt) {
        error = _("Error: Unable to produce descriptors for this legacy wallet. Make sure to provide the wallet's passphrase if it is encrypted.");
        return std::nullopt;
    }
    return res;
}

util::Result<void> LegacyWallet::ApplyMigrationData(WalletBatch& local_wallet_batch, MigrationData& data)
{
    AssertLockHeld(cs_wallet);

    LegacyDataSPKM* legacy_spkm = GetLegacyDataSPKM();
    if (!Assume(legacy_spkm)) {
        // This shouldn't happen
        return util::Error{Untranslated(STR_INTERNAL_BUG("Error: Legacy wallet data missing"))};
    }

    // Note: when the legacy wallet has no spendable scripts, it must be empty at the end of the process.
    bool has_spendable_material = !data.desc_spkms.empty() || data.master_key.key.IsValid();

    // Get all invalid or non-watched scripts that will not be migrated
    std::set<CTxDestination> not_migrated_dests;
    for (const auto& script : legacy_spkm->GetNotMineScriptPubKeys()) {
        CTxDestination dest;
        if (ExtractDestination(script, dest)) not_migrated_dests.emplace(dest);
    }

    // When the legacy wallet has no spendable scripts, the main wallet will be empty, leaving its script cache empty as well.
    // The watch-only and/or solvable wallet(s) will contain the scripts in their respective caches.
    if (!data.desc_spkms.empty()) Assume(GetCachedSPKsSize() != 0);
    if (!data.watch_descs.empty()) Assume(data.watchonly_wallet->GetCachedSPKsSize() != 0);
    if (!data.solvable_descs.empty()) Assume(data.solvable_wallet->GetCachedSPKsSize() != 0);

    for (auto& desc_spkm : data.desc_spkms) {
        if (m_spk_managers.contains(desc_spkm->GetID())) {
            return util::Error{_("Error: Duplicate descriptors created during migration. Your wallet may be corrupted.")};
        }
        uint256 id = desc_spkm->GetID();
        AddScriptPubKeyMan(id, std::move(desc_spkm));
    }

    // Remove the LegacyDataSPKM from memory
    m_spk_managers.erase(legacy_spkm->GetID());
    m_external_spk_managers.clear();
    m_internal_spk_managers.clear();

    // Setup new descriptors (only if we are migrating any key material)
    SetWalletFlagWithDB(local_wallet_batch, WALLET_FLAG_DESCRIPTORS | WALLET_FLAG_LAST_HARDENED_XPUB_CACHED);
    if (has_spendable_material && !IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
        // Use the existing master key if we have it
        if (data.master_key.key.IsValid()) {
            SetupDescriptorScriptPubKeyMans(local_wallet_batch, data.master_key);
        } else {
            // Setup with a new seed if we don't.
            SetupOwnDescriptorScriptPubKeyMans(local_wallet_batch);
        }
    }

    // Set the last opened version and features
    if (!local_wallet_batch.WriteLastOpenedVersion()) {
        return util::Error{_("Error: Unable to write last opened version")};
    }
    if (!local_wallet_batch.WriteLastOpenedFeatures()) {
        return util::Error{_("Error: Unable to write last opened features")};
    }
    if (HasEncryptionKeys()) {
        if (!local_wallet_batch.WriteLastDecryptedFeatures()) {
            return util::Error{_("Error: Unable to write last decrypted features")};
        }
    }

    // Get best block locator so that we can copy it to the watchonly and solvables
    // Note: The best block locator was introduced in #152 so ancient wallets do not have it
    CBlockLocator best_block_locator;
    (void)local_wallet_batch.ReadBestBlock(best_block_locator);

    // Update m_txos to match the descriptors remaining in this wallet
    m_txos.clear();
    RefreshAllTXOs();

    // Check if the transactions in the wallet are still ours. Either they belong here, or they belong in the watchonly wallet.
    // We need to go through these in the tx insertion order so that lookups to spends works.
    std::unique_ptr<WalletBatch> watchonly_batch;
    if (data.watchonly_wallet) {
        watchonly_batch = std::make_unique<WalletBatch>(data.watchonly_wallet->GetDatabase());
        if (!watchonly_batch->TxnBegin()) return util::Error{strprintf(_("Error: database transaction cannot be executed for wallet %s"), data.watchonly_wallet->GetName())};
        // Copy the next tx order pos to the watchonly wallet
        LOCK(data.watchonly_wallet->cs_wallet);
        data.watchonly_wallet->nOrderPosNext = nOrderPosNext;
        watchonly_batch->WriteOrderPosNext(data.watchonly_wallet->nOrderPosNext);
        // Write the locator record. An empty locator is valid and triggers rescan on load.
        if (!watchonly_batch->WriteBestBlock(best_block_locator)) {
            return util::Error{_("Error: Unable to write watchonly wallet best block locator record")};
        }
    }
    std::unique_ptr<WalletBatch> solvables_batch;
    if (data.solvable_wallet) {
        solvables_batch = std::make_unique<WalletBatch>(data.solvable_wallet->GetDatabase());
        if (!solvables_batch->TxnBegin()) return util::Error{strprintf(_("Error: database transaction cannot be executed for wallet %s"), data.solvable_wallet->GetName())};
        // Write the locator record. An empty locator is valid and triggers rescan on load.
        if (!solvables_batch->WriteBestBlock(best_block_locator)) {
            return util::Error{_("Error: Unable to write solvable wallet best block locator record")};
        }
    }
    for (const auto& [_pos, wtx] : wtxOrdered) {
        // Check it is the watchonly wallet's
        // solvable_wallet doesn't need to be checked because transactions for those scripts weren't being watched for
        bool is_mine = IsMine(*wtx->GetTx()) || IsFromMe(*wtx->GetTx());
        if (data.watchonly_wallet) {
            LOCK(data.watchonly_wallet->cs_wallet);
            if (data.watchonly_wallet->IsMine(*wtx->GetTx()) || data.watchonly_wallet->IsFromMe(*wtx->GetTx())) {
                // Add to watchonly wallet
                const Txid& hash = wtx->GetHash();
                DataStream wtx_ser;
                wtx_ser << *wtx;
                CWalletTx copy_wtx(deserialize, wtx_ser, wtx->GetTxs());
                if (!data.watchonly_wallet->LoadToWallet(std::move(copy_wtx))) {
                    return util::Error{strprintf(_("Error: Could not add watchonly tx %s to watchonly wallet"), wtx->GetHash().GetHex())};
                }
                watchonly_batch->WriteFullTx(data.watchonly_wallet->mapWallet.at(hash));
                if (!is_mine) {
                    continue;
                }
            }
        }
        if (!is_mine) {
            // Both not ours and not in the watchonly wallet
            return util::Error{strprintf(_("Error: Transaction %s in wallet cannot be identified to belong to migrated wallets"), wtx->GetHash().GetHex())};
        }
        // Write the transaction to the new db
        if (!local_wallet_batch.WriteFullTx(*wtx)) {
            return util::Error{strprintf(_("Error: Could not write tx %s to migrated wallet"), wtx->GetHash().GetHex())};
        }
    }

    // Pair external wallets with their corresponding db handler
    std::vector<std::pair<CWallet*, WalletBatch*>> wallets_vec;
    wallets_vec.emplace_back(this, &local_wallet_batch);
    if (data.watchonly_wallet) wallets_vec.emplace_back(data.watchonly_wallet.get(), watchonly_batch.get());
    if (data.solvable_wallet) wallets_vec.emplace_back(data.solvable_wallet.get(), solvables_batch.get());

    // Write address book entry to disk
    auto func_store_addr = [](WalletBatch& batch, const CTxDestination& dest, const CAddressBookData& entry) {
        auto address{EncodeDestination(dest)};
        if (entry.purpose) batch.WritePurpose(address, PurposeToString(*entry.purpose));
        if (entry.label) batch.WriteName(address, *entry.label);
        for (const auto& [id, request] : entry.receive_requests) {
            batch.WriteAddressReceiveRequest(dest, id, request);
        }
        if (entry.previously_spent) batch.WriteAddressPreviouslySpent(dest, true);
    };

    // Check the address book data in the same way we did for transactions
    std::map<CTxDestination, CAddressBookData> address_book = m_address_book;
    m_address_book.clear();
    for (const auto& [dest, record] : address_book) {
        // Ensure "receive" entries that are no longer part of the original wallet are transferred to another wallet
        // Entries for everything else ("send") will be cloned to all wallets.
        bool written = false;
        for (auto& [wallet, batch] : wallets_vec) {
            LOCK(wallet->cs_wallet);
            if (record.purpose == AddressPurpose::RECEIVE && !wallet->IsMine(dest)) continue;

            // Copy the entire address book entry
            wallet->m_address_book.emplace(dest, record);
            func_store_addr(*batch, dest, record);

            written = true;
        }

        // Fail immediately if we ever found an entry that could not be written into a wallet
        // Means that no inferred descriptor maps to the stored entry. Which mustn't happen.
        // However entires correspond to invalid or non-watched scripts that cannot be migrated
        if (!written && !not_migrated_dests.contains(dest)) {
            return util::Error{_("Error: Address book data in wallet cannot be identified to belong to migrated wallets")};
        }
    }

    // Persist external wallets address book entries
    for (auto& [wallet, batch] : wallets_vec) {
        if (batch == &local_wallet_batch) continue; // Committing local_wallet_batch is done by the caller
        if (!batch->TxnCommit()) {
            return util::Error{strprintf(_("Error: Unable to write data to disk for wallet %s"), wallet->GetName())};
        }
    }

    // If there was no key material in the main wallet, there should be no records on it anymore.
    // This wallet will be discarded at the end of the process. Only wallets that contain the
    // migrated records will be presented to the user.
    if (!has_spendable_material) {
        if (!m_address_book.empty()) return util::Error{_("Error: Not all address book records were migrated")};
        if (!mapWallet.empty()) return util::Error{_("Error: Not all transaction records were migrated")};
    }

    return {}; // all good
}

bool DoMigration(LegacyWallet& wallet, WalletContext& context, bilingual_str& error, MigrationResult& res, const bool load_on_startup = true) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet)
{
    AssertLockHeld(wallet.cs_wallet);

    // Get all of the descriptors from the legacy wallet
    std::optional<MigrationData> data = wallet.GetDescriptorsForLegacy(error);
    if (data == std::nullopt) return false;

    // Create the watchonly and solvable wallets if necessary
    if (data->watch_descs.size() > 0 || data->solvable_descs.size() > 0) {
        DatabaseOptions options;
        options.require_existing = false;
        options.require_create = true;
        options.require_format = DatabaseFormat::SQLITE;

        WalletContext empty_context;
        empty_context.args = context.args;

        // Make the wallets
        options.create_flags = WALLET_FLAG_DISABLE_PRIVATE_KEYS | WALLET_FLAG_BLANK_WALLET | WALLET_FLAG_DESCRIPTORS;
        if (wallet.IsWalletFlagSet(WALLET_FLAG_AVOID_REUSE)) {
            options.create_flags |= WALLET_FLAG_AVOID_REUSE;
        }
        if (wallet.IsWalletFlagSet(WALLET_FLAG_KEY_ORIGIN_METADATA)) {
            options.create_flags |= WALLET_FLAG_KEY_ORIGIN_METADATA;
        }

        const auto fn_create_wallet = [&context, &options, &empty_context, load_on_startup](const std::string& wallet_name,
                                                                           const std::vector<std::pair<std::string, int64_t>>& descs_to_import,
                                                                           std::shared_ptr<CWallet>& out_wallet, bilingual_str& error) {
            try {
                std::unique_ptr<WalletDatabase> database = MakeInMemoryWalletDatabase();
                std::vector<bilingual_str> warnings;
                out_wallet = CWallet::CreateNew(empty_context, wallet_name, std::move(database), options.create_flags, /*born_encrypted=*/false, error, warnings);
                if (!out_wallet) {
                    error = strprintf(_("Error: Failed to create new wallet '%s'"), wallet_name);
                    return false;
                }
                LOCK(out_wallet->cs_wallet);

                // Parse the descriptors and add them to the new wallet
                for (const auto& [desc_str, creation_time] : descs_to_import) {
                    // Parse the descriptor
                    FlatSigningProvider keys;
                    std::string parse_err;
                    std::vector<std::unique_ptr<Descriptor>> descs = Parse(desc_str, keys, parse_err, /*require_checksum=*/ true);
                    // LegacyDataSPKM should not produce invalid, multipath, or ranged watch-only descriptors.
                    assert(descs.size() == 1);
                    assert(!descs.at(0)->IsRange());

                    // Add to the wallet
                    WalletDescriptor w_desc(std::move(descs.at(0)), creation_time, 0, 0, 0);
                    if (auto spkm_res = out_wallet->AddWalletDescriptor(w_desc, keys, "", false); !spkm_res) {
                        throw std::runtime_error(util::ErrorString(spkm_res).original);
                    }
                }

                // Add the wallet to settings
                UpdateWalletSetting(*context.chain, wallet_name, load_on_startup, warnings);
                return true;
            } catch (std::exception& e) {
                error = strprintf(_("Failed to create new wallet '%s'. Error: %s"), wallet_name, e.what());
                return false;
            }
        };

        if (data->watch_descs.size() > 0) {
            wallet.WalletLogPrintf("Making a new watchonly wallet containing the watched scripts");
            bool ret = fn_create_wallet(/*wallet_name=*/MigrationPrefixName(wallet) + "_watchonly", data->watch_descs, /*out_wallet=*/data->watchonly_wallet, error);
            res.watchonly_wallet = data->watchonly_wallet; // always set just so it can be cleaned up later
            if (!ret) return false;
        }
        if (data->solvable_descs.size() > 0) {
            wallet.WalletLogPrintf("Making a new watchonly wallet containing the unwatched solvable scripts");
            bool ret = fn_create_wallet(/*wallet_name=*/MigrationPrefixName(wallet) + "_solvables", data->solvable_descs, /*out_wallet=*/data->solvable_wallet, error);
            res.solvables_wallet = data->solvable_wallet;  // always set just so it can be cleaned up later
            if (!ret) return false;
        }
    }

    // Add the descriptors to the wallet, remove the LegacyDataSPKM, and clean up transactions and address book data
    return RunWithinTxn(wallet.GetDatabase(), /*process_desc=*/"apply migration process", [&](WalletBatch& batch) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet){
        if (auto res_migration = wallet.ApplyMigrationData(batch, *data); !res_migration) {
            error = util::ErrorString(res_migration);
            return false;
        }
        wallet.WalletLogPrintf("Wallet migration complete.");
        return true;
    });
}

util::Result<MigrationResult> MigrateLegacyToDescriptor(const std::string& wallet_name, const SecureString& passphrase, WalletContext& context, bool load_wallet)
{
    bilingual_str error;
    MigrationResult res;
    std::vector<bilingual_str> warnings;

    // The only kind of wallets that could be loaded are descriptor ones, which don't need to be migrated.
    if (auto wallet = GetWallet(context, wallet_name)) {
        assert(wallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS));
        return util::Error{_("Error: This wallet is already a descriptor wallet")};
    } else {
        // Check if the wallet is BDB
        const auto& wallet_path = GetWalletPath(wallet_name);
        if (!wallet_path) {
            return util::Error{util::ErrorString(wallet_path)};
        }
        if (!fs::exists(*wallet_path)) {
            return util::Error{_("Error: Wallet does not exist")};
        }
        if (!IsBDBFile(BDBDataFile(*wallet_path))) {
            return util::Error{_("Error: This wallet is already a descriptor wallet")};
        }
    }

    // Make the local wallet
    std::shared_ptr<CWallet> local_wallet = LoadWalletForMigration(wallet_name, error);
    if (!local_wallet) {
        return util::Error{Untranslated("Wallet loading failed.") + Untranslated(" ") + error};
    }

    // Before anything else, check if there is something to migrate.
    if (local_wallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS)) {
        return util::Error{_("Error: This wallet is already a descriptor wallet")};
    }

    // Make a backup of the DB in the wallet's directory with a unique filename
    // using the wallet name and current timestamp. The backup filename is based
    // on the name of the parent directory containing the wallet data in most
    // cases, but in the case where the wallet name is a path to a data file,
    // the name of the data file is used, and in the case where the wallet name
    // is blank, "default_wallet" is used.
    const std::string backup_prefix = MigrationFilePrefix(*local_wallet);

    fs::path backup_filename = fs::PathFromString(strprintf("%s_%d.legacy.bak", backup_prefix, GetTime()));
    fs::path backup_path = fsbridge::AbsPathJoin(GetWalletDir(), backup_filename);
    if (!local_wallet->BackupWallet(fs::PathToString(backup_path))) {
        return util::Error{_("Error: Unable to make a backup of your wallet")};
    }
    res.backup_path = backup_path;

    bool success = false;

    // Unlock the wallet if needed
    if (local_wallet->IsLocked()) {
        if (auto unlocked{local_wallet->Unlock(passphrase)}; !unlocked) return util::Error{unlocked.error().message};
    }

    // Indicates whether the current wallet is empty after migration.
    // Notes:
    // When non-empty: the local wallet becomes the main spendable wallet.
    // When empty: The local wallet is excluded from the result, as the
    //             user does not expect an empty spendable wallet after
    //             migrating only watch-only scripts.
    bool empty_local_wallet = false;

    // Track the legacy wallet files to remove
    std::vector<fs::path> legacy_paths = local_wallet->GetDatabase().Files();
    legacy_paths.emplace_back(legacy_paths.front().parent_path());

    try {
        std::shared_ptr<LegacyWallet> legacy_local_wallet = static_pointer_cast<LegacyWallet>(local_wallet);
        LOCK(legacy_local_wallet->cs_wallet);
        // First change to using SQLite
        bool had_legacy_records = false;
        if (!legacy_local_wallet->MigrateToSQLite(error, had_legacy_records)) return util::Error{error};

        // Do the migration of keys and scripts for non-empty wallets, and cleanup if it fails
        if (had_legacy_records) {
            success = DoMigration(*legacy_local_wallet, context, error, res, load_wallet);
            // No scripts mean empty wallet after migration
            empty_local_wallet = legacy_local_wallet->GetAllScriptPubKeyMans().empty();
        } else {
            // Make sure that descriptors flag is actually set
            local_wallet->SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
            success = true;
        }
    } catch (const std::exception& e) {
        return util::Error{Untranslated(strprintf("Migration failed: %s", e.what()))};
    }

    // In case of loading or final move failure, we need to remember the wallet directories that
    // we have created to remove.
    // A `set` is used as it may be populated with the same wallet directory paths multiple times,
    // both before and after loading. This ensures the set is complete even if one of the wallets
    // fails to load.
    std::set<fs::path> wallet_files_to_remove;
    std::set<fs::path> wallet_empty_dirs_to_remove;

    // Helper to track wallet files and directories for cleanup on failure.
    // Only directories of wallets created during migration (not the main wallet) are tracked.
    auto track_files_for_cleanup =
        [&wallet_files_to_remove, &wallet_empty_dirs_to_remove, &wallet_name]
        (const std::vector<fs::path>& files, const fs::path& dir, const std::string& new_wallet_name)
        {
            wallet_files_to_remove.insert(files.begin(), files.end());
            if (new_wallet_name != wallet_name) {
                // If this isn’t the main wallet, mark its directory for removal.
                // This applies to the watch-only and solvable wallets.
                // Wallets stored directly as files in the top-level directory
                // (e.g. default unnamed wallets) don’t have a removable parent directory.
                wallet_empty_dirs_to_remove.insert(dir);
            }
        };
    auto track_for_cleanup = [&](const CWallet& wallet) {
        track_files_for_cleanup(wallet.GetDatabase().Files(), fs::PathFromString(wallet.GetDatabase().Filename()).parent_path(), wallet.GetName());
    };

    // Helper to write a wallet with in-memory db the final location
    auto persist_in_memory_wallet =
        [&context, &load_wallet, &track_files_for_cleanup, &track_for_cleanup, &error, &success, &warnings]
        (std::shared_ptr<CWallet>& wallet) noexcept ->
        std::optional<std::pair<std::shared_ptr<CWallet>, std::string>>
        {
            std::string migrated_name = wallet->GetName();
            success = false;

            // Backup in memory db to wallet.dat file in the correct wallet directory
            const auto& wallet_dir = GetWalletPath(migrated_name);
            if (!wallet_dir) {
                error = util::ErrorString(wallet_dir);
                return std::nullopt;
            }
            const auto& wallet_file = SQLiteDataFile(*wallet_dir);
            const std::string datafile_name = fs::PathToString(wallet_file.filename());

            // Other files of this db should never be present at the destination, but an interrupted earlier migration or an
            // outside process may leave them there. A leftover journal, for example, would be rolled back into the moved db
            // by SQLite, corrupting it. Return an error rather than guessing whether a file is safe to delete.
            // SQLite only makes files that begin with the name of the file of the main database, and does not make subdirectories.
            std::error_code ec;
            if (fs::exists(*wallet_dir)) {
                for (const auto& entry : fs::directory_iterator{*wallet_dir}) {
                    if (!entry.is_regular_file()) continue;
                    if (fs::PathToString(entry.path().filename()).starts_with(datafile_name)) {
                        error = strprintf(_("Error: Unable to make the wallet db, unexpected file %s found at the destination. Move it elsewhere and try again."), fs::PathToString(entry.path()));
                        return std::nullopt;
                    }
                }
            }

            fs::create_directories(*wallet_dir, ec);
            if (ec) {
                error = strprintf(_("Error: Unable to create wallet directory %s: %s."), fs::PathToString(*wallet_dir), ec.message());
                return std::nullopt;
            }
            if (!wallet->BackupWallet(fs::PathToString(wallet_file))) {
                error =_("Error: Unable to write database to disk");
                return std::nullopt;
            }
            assert(wallet.use_count() == 1);
            wallet.reset();

            track_files_for_cleanup({wallet_file}, *wallet_dir, migrated_name);

            // Load the final wallet
            std::shared_ptr<CWallet> final_wallet{nullptr};
            if (load_wallet) {
                bilingual_str load_error;
                DatabaseOptions options;
                options.require_existing = true;
                DatabaseStatus status;
                final_wallet = LoadWallet(context, migrated_name, /*load_on_start=*/std::nullopt, options, status, load_error, warnings);
                if (!final_wallet) {
                    error = strprintf(_("Failed to load wallet '%s' after migration. Rolling back migration to preserve consistency. "
                             "Error cause: %s\n"), migrated_name, load_error.original);
                    return std::nullopt;
                }
                track_for_cleanup(*final_wallet);
            }
            success = true;
            return std::make_pair(final_wallet, migrated_name);
        };

    bool removed_legacy_files = false;
    if (success) {
        // Remove the legacy wallet files, only remove wallet directories that are empty
        for (const auto& path : legacy_paths) {
            if (fs::is_regular_file(path) || (fs::is_directory(path) && fs::is_empty(path))) {
                std::error_code ec;
                fs::remove(path, ec);
                if (ec) {
                    error = strprintf(_("Error: Unable to remove legacy wallet file '%s': %s"), fs::PathToString(path), ec.message());
                    success = false;
                    break;
                }
                removed_legacy_files = true;
            }
        }
    }

    std::optional<std::pair<std::shared_ptr<CWallet>, std::string>> final_wallet_info;
    std::optional<std::pair<std::shared_ptr<CWallet>, std::string>> final_watchonly_wallet_info;
    std::optional<std::pair<std::shared_ptr<CWallet>, std::string>> final_solvables_wallet_info;
    if (success) {
        Assume(!res.wallet); // We will set it here.
        if (load_wallet) {
            LogInfo("Loading new wallets after migration...\n");
            /** We only override the load_on_startup setting in case the user explicitly said
             * that he does not want to load the wallet, otherwise keep the old wallet configuration */
        } else {
            UpdateWalletSetting(*context.chain, wallet_name, /*load_on_startup=*/false, warnings);
        }

        if (empty_local_wallet) {
            local_wallet.reset();
        } else {
            final_wallet_info = persist_in_memory_wallet(local_wallet);
        }
        if (success && res.watchonly_wallet) {
            final_watchonly_wallet_info = persist_in_memory_wallet(res.watchonly_wallet);
        }
        if (success && res.solvables_wallet) {
            final_solvables_wallet_info = persist_in_memory_wallet(res.solvables_wallet);
        }
    }

    if (success) {
        bool main_wallet_set = false;
        if (final_wallet_info.has_value()) {
            auto& [final_wallet, final_wallet_name] = final_wallet_info.value();
            res.wallet_name = final_wallet_name;
            res.wallet = std::move(final_wallet);
            main_wallet_set = true;
        }
        if (success && final_watchonly_wallet_info.has_value()) {
            auto& [final_wallet, final_wallet_name] = final_watchonly_wallet_info.value();
            res.watchonly_wallet_name = final_wallet_name;
            res.watchonly_wallet = std::move(final_wallet);
            if (!main_wallet_set) {
                res.wallet_name = final_wallet_name;
                res.wallet = res.watchonly_wallet;
                main_wallet_set = true;
            }
        }
        if (success && final_solvables_wallet_info.has_value()) {
            auto& [final_wallet, final_wallet_name] = final_solvables_wallet_info.value();
            res.solvables_wallet_name = final_wallet_name;
            res.solvables_wallet = std::move(final_wallet);
            if (!main_wallet_set) {
                res.wallet_name = final_wallet_name;
                res.wallet = res.solvables_wallet;
                main_wallet_set = true;
            }
        }
    } else {
        // Make list of wallets to cleanup
        std::vector<std::shared_ptr<CWallet>> created_wallets;
        if (final_wallet_info.has_value() && final_wallet_info.value().first) created_wallets.push_back(std::move(final_wallet_info.value().first));
        if (final_watchonly_wallet_info.has_value() && final_watchonly_wallet_info.value().first) created_wallets.push_back(std::move(final_watchonly_wallet_info.value().first));
        if (final_solvables_wallet_info.has_value() && final_solvables_wallet_info.value().first) created_wallets.push_back(std::move(final_solvables_wallet_info.value().first));

        // Unload the wallets
        for (std::shared_ptr<CWallet>& w : created_wallets) {
            Assert(w->HaveChain());
            // Unloading for wallets that were loaded for normal use
            if (!RemoveWallet(context, w, /*load_on_start=*/false)) {
                error += _("\nUnable to cleanup failed migration");
                return util::Error{error};
            }
            WaitForDeleteWallet(std::move(w));
        }

        // First, delete the db files we have created throughout this process and nothing else, if they still exist
        for (const fs::path& file : wallet_files_to_remove) {
            if (!fs::exists(file)) continue;
            fs::remove(file);
        }

        // Second, delete the created wallet directories and nothing else, if they still exist. They must be empty at this point.
        for (const fs::path& dir : wallet_empty_dirs_to_remove) {
            if (!fs::exists(dir)) continue;
            LogInfo("Removing %s", fs::PathToString(dir));
            Assume(fs::is_empty(dir));
            fs::remove(dir);
        }

        // Restore the backup
        // Convert the backup file to the wallet db file by renaming it and moving it into the wallet's directory.
        if (removed_legacy_files) {
            bilingual_str restore_error;
            DatabaseStatus status;
            const auto& ptr_wallet = RestoreWallet(context, backup_path, wallet_name, /*load_on_start=*/std::nullopt, status, restore_error, warnings, /*load_after_restore=*/false, /*allow_unnamed=*/true);
            if (!restore_error.empty()) {
                error += restore_error + _("\nUnable to restore backup of wallet.");
                return util::Error{error};
            }
            // Verify that the legacy wallet is not loaded after restoring from the backup.
            assert(!ptr_wallet);
        }

        return util::Error{error};
    }
    return res;
}
} // namespace legacy_migration
} // namespace wallet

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

static bool CopyMigrationRecords(BerkeleyRODatabase& legacy_db, WalletDatabase& new_db, const std::unordered_set<std::string>& additional_skip)
{
    std::unordered_set<std::string> SKIP_TYPES = DBKeys::LEGACY_TYPES;
    SKIP_TYPES.insert({
        // Descriptor wallet types that shouldn't be in the db
        DBKeys::ACTIVEEXTERNALSPK, DBKeys::ACTIVEINTERNALSPK, DBKeys::WALLETDESCRIPTOR, DBKeys::WALLETDESCRIPTORCACHE, DBKeys::WALLETDESCRIPTORLHCACHE, DBKeys::WALLETDESCRIPTORCKEY, DBKeys::WALLETDESCRIPTORKEY,
        // Transaction types that will be explicitly inserted
        DBKeys::TX, DBKeys::WTX_VARIANT,
        // Address book types that will be explicitly inserted
        DBKeys::DESTDATA, DBKeys::NAME, DBKeys::PURPOSE,
    });
    SKIP_TYPES.insert(additional_skip.begin(), additional_skip.end());

    std::unique_ptr<DatabaseBatch> db_batch = new_db.MakeBatch();
    for (const auto& [key, value] : legacy_db.m_records) {
        DataStream ss_key{key};
        std::string type;
        ss_key >> type;
        if (SKIP_TYPES.contains(type)) {
            continue;
        }

        if (!db_batch->Write(std::span{key}, std::span{value})) return false;
    }
    return true;
}

bool LegacyWallet::MigrateToSQLite(bilingual_str& error)
{
    AssertLockHeld(cs_wallet);

    WalletLogPrintf("Migrating wallet storage database from BerkeleyDB to SQLite.");

    // Create an in memory database that will be persisted later
    std::unique_ptr<WalletDatabase> new_db = MakeInMemoryWalletDatabase();
    if (!Assume(new_db)) {
        return false;
    }

    // Copy records into the new DB that descriptor wallets expect to be the same
    const bool written = CopyMigrationRecords(GetBDBRODatabase(), *new_db, {});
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
    if (!legacy_spkm) {
        // This wallet should be empty and there's nothing to do here.
        Assume(GetAllScriptPubKeyMans().empty());
        return MigrationData{};
    }

    std::optional<MigrationData> res = legacy_spkm->GetDescriptors();
    if (res == std::nullopt) {
        error = _("Error: Unable to produce descriptors for this legacy wallet. Make sure to provide the wallet's passphrase if it is encrypted.");
        return std::nullopt;
    }
    return res;
}

util::Result<void> ApplyMigrationData(const LegacyWallet& legacy_wallet, MigrationData& data) EXCLUSIVE_LOCKS_REQUIRED(legacy_wallet.cs_wallet)
{
    AssertLockHeld(legacy_wallet.cs_wallet);

    LegacyDataSPKM* legacy_spkm = legacy_wallet.GetLegacyDataSPKM();

    // Get all invalid or non-watched scripts that will not be migrated
    std::set<CTxDestination> not_migrated_dests;
    if (legacy_spkm) {
        for (const auto& script : legacy_spkm->GetNotMineScriptPubKeys()) {
            CTxDestination dest;
            if (ExtractDestination(script, dest)) not_migrated_dests.emplace(dest);
        }
    }

    std::unique_ptr<WalletBatch> migrated_batch;

    if (data.migrated_wallet && !data.descs.empty()) {
        migrated_batch = std::make_unique<WalletBatch>(data.migrated_wallet->GetDatabase());
        LOCK(data.migrated_wallet->cs_wallet);

        if (!data.migrated_wallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
            // Setup new descriptors (only if we are migrating any key material)
            // Use the existing master key if we have it
            if (data.master_key.key.IsValid()) {
                data.migrated_wallet->SetupDescriptorScriptPubKeyMans(*migrated_batch, data.master_key);
            } else {
                // Setup with a new seed if we don't.
                data.migrated_wallet->SetupOwnDescriptorScriptPubKeyMans(*migrated_batch);
            }
        }
    }

    std::unique_ptr<WalletBatch> watchonly_batch;
    if (data.watchonly_wallet) {
        watchonly_batch = std::make_unique<WalletBatch>(data.watchonly_wallet->GetDatabase());
    }

    std::unique_ptr<WalletBatch> solvables_batch;
    if (data.solvable_wallet) {
        solvables_batch = std::make_unique<WalletBatch>(data.solvable_wallet->GetDatabase());
    }

    // Pair migrated wallets with their corresponding db handler
    // Initially just the migrated wallet and the watchonly wallet if it exists, as we only add transactions to these wallets
    std::vector<std::pair<CWallet*, WalletBatch*>> wallets_vec;
    if (data.migrated_wallet) wallets_vec.emplace_back(data.migrated_wallet.get(), migrated_batch.get());
    if (data.watchonly_wallet) wallets_vec.emplace_back(data.watchonly_wallet.get(), watchonly_batch.get());

    // Determine which wallet each transaction belongs in. They must be in one of the migrated wallet or the watchonly wallet.
    // We need to go through these in the tx insertion order so that lookups to spends works.
    for (const auto& [_pos, wtx] : legacy_wallet.wtxOrdered) {
        bool written = false;
        for (auto& [wallet, batch] : wallets_vec) {
            LOCK(wallet->cs_wallet);
            if (wallet->IsMine(*wtx->GetTx()) || wallet->IsFromMe(*wtx->GetTx())) {
                const Txid& hash = wtx->GetHash();
                DataStream wtx_ser;
                wtx_ser << *wtx;
                CWalletTx copy_wtx(deserialize, wtx_ser, wtx->GetTxs());
                if (!wallet->LoadToWallet(std::move(copy_wtx))) {
                    return util::Error{strprintf(_("Error: Could not add tx %s to migrated wallet"), wtx->GetHash().GetHex())};
                }
                if (!batch->WriteFullTx(wallet->mapWallet.at(hash))) {
                    return util::Error{strprintf(_("Error: Could not write tx %s to migrated wallet"), wtx->GetHash().GetHex())};
                }
                written = true;
            }
        }
        if (!written) {
            // Both not ours and not in the watchonly wallet
            return util::Error{strprintf(_("Error: Transaction %s in wallet cannot be identified to belong to migrated wallets"), wtx->GetHash().GetHex())};
        }
    }

    // Solvables wallet also needs address book data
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
    for (const auto& [dest, record] : legacy_wallet.m_address_book) {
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

    return {}; // all good
}

util::Result<void> DoMigration(LegacyWallet& legacy_wallet, WalletContext& context, MigrationResult& res, const bool load_on_startup, const SecureString& passphrase) EXCLUSIVE_LOCKS_REQUIRED(legacy_wallet.cs_wallet)
{
    AssertLockHeld(legacy_wallet.cs_wallet);

    // Get all of the descriptors from the legacy wallet
    bilingual_str error;
    std::optional<MigrationData> data = legacy_wallet.GetDescriptorsForLegacy(error);
    if (data == std::nullopt) return util::Error{error};

    const auto fn_create_wallet = [&legacy_wallet, &context](const std::string& wallet_name,
                                                             uint64_t additional_flags,
                                                             const std::unordered_set<std::string>& additional_skip) -> util::Result<std::shared_ptr<CWallet>> {
        // Make an in memory database and populate it with migrated records
        std::unique_ptr<WalletDatabase> database = MakeInMemoryWalletDatabase();

        CopyMigrationRecords(legacy_wallet.GetBDBRODatabase(), *database, additional_skip);

        {
            // Update flags with descriptors and disable private keys before loading
            WalletBatch batch(*database);
            std::optional<uint64_t> flags = batch.ReadWalletFlags();
            if (!flags) {
                flags.emplace(0);
            }
            *flags |= WALLET_FLAG_DESCRIPTORS | additional_flags;
            if (!batch.WriteWalletFlags(*flags)) {
                return util::Error{strprintf(_("Error: Unable to write flags to new wallet database"))};
            }
        }

        WalletContext empty_context;
        empty_context.args = context.args;
        std::vector<bilingual_str> warnings;
        bilingual_str load_error;
        std::shared_ptr<CWallet> out_wallet = CWallet::LoadExisting(empty_context, wallet_name, std::move(database), load_error, warnings);
        if (!out_wallet) {
            return util::Error{strprintf(_("Error: Failed to create new wallet '%s': %s"), wallet_name, load_error)};
        }
        return out_wallet;
    };

    // Create the main migrated wallet only if there are private keys to migrate, or if the migrated wallet is supposed to be empty
    if (!data->descs.empty() || (data->descs.empty() && data->watch_descs.empty() && data->solvable_descs.empty())) {
        auto migrated_wallet = fn_create_wallet(legacy_wallet.GetName(), 0, {});
        if (!migrated_wallet.has_value()) return util::Error{util::ErrorString(migrated_wallet)};
        data->migrated_wallet = std::move(*migrated_wallet);
        res.wallet = data->migrated_wallet;
        LOCK(data->migrated_wallet->cs_wallet);
        if (data->migrated_wallet->IsLocked()) {
            auto res = data->migrated_wallet->Unlock(passphrase);
            Assume(res);
        }
        for (auto& [w_desc, provider] : data->descs) {
            if (data->migrated_wallet->GetDescriptorScriptPubKeyMan(w_desc)) {
                return util::Error{_("Error: Duplicate descriptors created during migration. Your wallet may be corrupted.")};
            }
            if (auto res = data->migrated_wallet->AddWalletDescriptor(w_desc, provider, /*label=*/std::nullopt, /*internal=*/false); !res) {
                return util::Error{util::ErrorString(res)};
            }
        }
    }

    const auto add_watch_descs = [](CWallet& wallet, std::vector<WalletDescriptor>& descs_to_import) -> util::Result<void> {
        LOCK(wallet.cs_wallet);
        for (WalletDescriptor& w_desc : descs_to_import) {
            // Add to the wallet
            if (auto spkm_res = wallet.AddWalletDescriptor(w_desc, FlatSigningProvider{}, "", false); !spkm_res) {
                return util::Error{util::ErrorString(spkm_res)};
            }
        }
        return {};
    };
    const auto create_noprivs_wallet = [&fn_create_wallet, &add_watch_descs, &context, load_on_startup](const std::string& wallet_name, std::vector<WalletDescriptor>& descs_to_import) -> util::Result<std::shared_ptr<CWallet>>{
        auto create_ret = fn_create_wallet(wallet_name, WALLET_FLAG_DISABLE_PRIVATE_KEYS, {DBKeys::MASTER_KEY});
        if (!create_ret) return util::Error{util::ErrorString(create_ret)};
        if (auto add_ret = add_watch_descs(**create_ret, descs_to_import); !add_ret) {
            return util::Error{util::ErrorString(add_ret)};
        }

        // Add the wallet to settings
        std::vector<bilingual_str> warnings;
        UpdateWalletSetting(*context.chain, wallet_name, load_on_startup, warnings);
        return *create_ret;
    };

    // Create the watchonly and solvable wallets if necessary
    if (data->watch_descs.size() > 0) {
        legacy_wallet.WalletLogPrintf("Making a new watchonly wallet containing the watched scripts");
        auto ret = create_noprivs_wallet(/*wallet_name=*/MigrationPrefixName(legacy_wallet) + "_watchonly", data->watch_descs);
        if (ret) {
            data->watchonly_wallet = std::move(*ret);
            res.watchonly_wallet = data->watchonly_wallet;
        } else {
            return util::Error{util::ErrorString(ret)};
        }
    }
    if (data->solvable_descs.size() > 0) {
        legacy_wallet.WalletLogPrintf("Making a new watchonly wallet containing the unwatched solvable scripts");
        auto ret = create_noprivs_wallet(/*wallet_name=*/MigrationPrefixName(legacy_wallet) + "_solvables", data->solvable_descs);
        if (ret) {
            data->solvable_wallet = std::move(*ret);
            res.solvables_wallet = data->solvable_wallet;  // always set just so it can be cleaned up later
        } else {
            return util::Error{util::ErrorString(ret)};
        }
    }

    // Add the descriptors to the wallet, remove the LegacyDataSPKM, and clean up transactions and address book data
    if (auto res_migration = ApplyMigrationData(legacy_wallet, *data); !res_migration) {
        return util::Error{util::ErrorString(res_migration)};
    }
    legacy_wallet.WalletLogPrintf("Wallet migration complete.");
    return {};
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
    std::shared_ptr<LegacyWallet> local_wallet = LoadWalletForMigration(wallet_name, error);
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

    // Track the legacy wallet files to remove
    std::vector<fs::path> legacy_paths = local_wallet->GetDatabase().Files();
    legacy_paths.emplace_back(legacy_paths.front().parent_path());

    try {
        LOCK(local_wallet->cs_wallet);
        auto migrate_res = DoMigration(*local_wallet, context, res, load_wallet, passphrase);
        if (!migrate_res) {
            error = util::ErrorString(migrate_res);
        }
        success = migrate_res.has_value();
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
        if (load_wallet) {
            LogInfo("Loading new wallets after migration...\n");
            /** We only override the load_on_startup setting in case the user explicitly said
             * that he does not want to load the wallet, otherwise keep the old wallet configuration */
        } else {
            UpdateWalletSetting(*context.chain, wallet_name, /*load_on_startup=*/false, warnings);
        }

        if (res.wallet) {
            final_wallet_info = persist_in_memory_wallet(res.wallet);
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

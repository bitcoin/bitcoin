// Copyright (c) 2020-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/dump.h>

#include <common/args.h>
#include <streams.h>
#include <util/fs.h>
#include <util/fs_helpers.h>
#include <util/translation.h>
#include <wallet/wallet.h>
#include <wallet/walletdb.h>

#include <algorithm>
#include <fstream>
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace wallet {
static const std::string DUMP_MAGIC = "BITCOIN_CORE_WALLET_DUMP";
uint32_t DUMP_VERSION = 1;

util::Result<void> DumpWallet(const ArgsManager& args, WalletDatabase& db)
{
    util::Result<void> result;
    // Get the dumpfile
    std::string dump_filename = args.GetArg("-dumpfile", "");
    if (dump_filename.empty()) {
        result.update(util::Error{_("No dump file provided. To use dump, -dumpfile=<filename> must be provided.")});
        return result;
    }

    fs::path path = fs::PathFromString(dump_filename);
    path = fs::absolute(path);
    if (fs::exists(path)) {
        result.update(util::Error{strprintf(_("File %s already exists. If you are sure this is what you want, move it out of the way first."), fs::PathToString(path))});
        return result;
    }
    AutoFile dump_file{fsbridge::fopen(path, "w")};
    if (dump_file.IsNull()) {
        result.update(util::Error{strprintf(_("Unable to open %s for writing"), fs::PathToString(path))});
        return result;
    }

    HashWriter hasher{};

    std::unique_ptr<DatabaseBatch> batch = db.MakeBatch();

    struct DumpWalletError {
        bilingual_str message;
    };
    auto throw_error = [] [[noreturn]] (bilingual_str message) {
        throw DumpWalletError{std::move(message)};
    };
    auto throw_write_error = [&] {
        throw_error(strprintf(_("Unable to write complete dump file %s."), fs::PathToString(path)));
    };
    auto write = [&](const std::string& line) {
        try {
            dump_file.write(MakeByteSpan(line));
        } catch (const std::ios_base::failure&) {
            throw_write_error();
        }
    };
    auto write_record = [&](const std::string& line) {
        write(line);
        hasher << std::span{line};
    };

    try {
        std::unique_ptr<DatabaseCursor> cursor = batch->GetNewCursor();
        if (!cursor) {
            throw_error(_("Error: Couldn't create cursor into database"));
        }

        // Write out a magic string with version
        std::string line = strprintf("%s,%u\n", DUMP_MAGIC, DUMP_VERSION);
        write_record(line);

        // Write out the file format
        std::string format = db.Format();
        // BDB files that are opened using BerkeleyRODatabase have its format as "bdb_ro"
        // We want to override that format back to "bdb"
        if (format == "bdb_ro") {
            format = "bdb";
        }
        line = strprintf("%s,%s\n", "format", format);
        write_record(line);

        // Read the records
        while (true) {
            DataStream ss_key{};
            DataStream ss_value{};
            DatabaseCursor::Status status = cursor->Next(ss_key, ss_value);
            if (status == DatabaseCursor::Status::DONE) {
                break;
            } else if (status == DatabaseCursor::Status::FAIL) {
                throw_error(_("Error reading next record from wallet database"));
            }
            std::string key_str = HexStr(ss_key);
            std::string value_str = HexStr(ss_value);
            line = strprintf("%s,%s\n", key_str, value_str);
            write_record(line);
        }

        // Write the hash
        line = strprintf("checksum,%s\n", HexStr(hasher.GetHash()));
        write(line);
        if (!dump_file.Commit()) throw_write_error();
        if (dump_file.fclose() != 0) throw_write_error();
        DirectoryCommit(path.parent_path());
    } catch (const DumpWalletError& e) {
        result.update(util::Error{e.message});
        // Remove the dumpfile on failure
        (void)dump_file.fclose();
        fs::remove(path);
        return result;
    }

    return result;
}

// The standard wallet deleter function blocks on the validation interface
// queue, which doesn't exist for the bitcoin-wallet. Define our own
// deleter here.
static void WalletToolReleaseWallet(CWallet* wallet)
{
    wallet->WalletLogPrintf("Releasing wallet");
    wallet->Close();
    delete wallet;
}

util::Result<void> CreateFromDump(const ArgsManager& args, const std::string& name, const fs::path& wallet_path)
{
    util::Result<void> result;

    if (name.empty()) {
        result.update(util::Error{_("Wallet name cannot be empty")});
        return result;
    }

    // Get the dumpfile
    std::string dump_filename = args.GetArg("-dumpfile", "");
    if (dump_filename.empty()) {
        result.update(util::Error{_("No dump file provided. To use createfromdump, -dumpfile=<filename> must be provided.")});
        return result;
    }

    fs::path dump_path = fs::PathFromString(dump_filename);
    dump_path = fs::absolute(dump_path);
    if (!fs::exists(dump_path)) {
        result.update(util::Error{strprintf(_("Dump file %s does not exist."), fs::PathToString(dump_path))});
        return result;
    }
    std::ifstream dump_file{dump_path.std_path()};

    // Compute the checksum
    HashWriter hasher{};
    uint256 checksum;

    // Check the magic and version
    std::string magic_key;
    std::getline(dump_file, magic_key, ',');
    std::string version_value;
    std::getline(dump_file, version_value, '\n');
    if (magic_key != DUMP_MAGIC) {
        dump_file.close();
        result.update(util::Error{strprintf(_("Error: Dumpfile identifier record is incorrect. Got \"%s\", expected \"%s\"."), magic_key, DUMP_MAGIC)});
        return result;
    }
    // Check the version number (value of first record)
    const auto ver{ToIntegral<uint32_t>(version_value)};
    if (!ver) {
        dump_file.close();
        result.update(util::Error{strprintf(_("Error: Unable to parse version %u as a uint32_t"), version_value)});
        return result;
    }
    if (*ver != DUMP_VERSION) {
        dump_file.close();
        result.update(util::Error{strprintf(_("Error: Dumpfile version is not supported. This version of bitcoin-wallet only supports version 1 dumpfiles. Got dumpfile with version %s"), version_value)});
        return result;
    }
    std::string magic_hasher_line = strprintf("%s,%s\n", magic_key, version_value);
    hasher << std::span{magic_hasher_line};

    // Get the stored file format
    std::string format_key;
    std::getline(dump_file, format_key, ',');
    std::string format_value;
    std::getline(dump_file, format_value, '\n');
    if (format_key != "format") {
        dump_file.close();
        result.update(util::Error{strprintf(_("Error: Dumpfile format record is incorrect. Got \"%s\", expected \"format\"."), format_key)});
        return result;
    }
    // Make sure that the dump was created from a sqlite database only as that is the only
    // type of database that we still support.
    // Other formats such as BDB should not be loaded into a sqlite database since they also
    // use a different type of wallet entirely which is no longer compatible with this software.
    if (format_value != "sqlite") {
        result.update(util::Error{strprintf(_("Error: Dumpfile specifies an unsupported database format (%s). Only sqlite database dumps are supported"), format_value)});
        return result;
    }
    std::string format_hasher_line = strprintf("%s,%s\n", format_key, format_value);
    hasher << std::span{format_hasher_line};

    DatabaseOptions options;
    ReadDatabaseArgs(args, options);
    options.require_create = true;
    options.require_format = DatabaseFormat::SQLITE;
    auto database{MakeDatabase(wallet_path, options) >> result};
    if (!database) {
        result.update(util::Error{});
        return result;
    }

    // dummy chain interface
    std::shared_ptr<CWallet> wallet(new CWallet(/*chain=*/nullptr, name, std::move(database.value())), WalletToolReleaseWallet);
    {
        // Get the database handle
        WalletDatabase& db = wallet->GetDatabase();
        std::unique_ptr<DatabaseBatch> batch = db.MakeBatch();
        batch->TxnBegin();

        // Read the records from the dump file and write them to the database
        while (dump_file.good()) {
            std::string key;
            std::getline(dump_file, key, ',');
            std::string value;
            std::getline(dump_file, value, '\n');

            if (key == "checksum") {
                std::vector<unsigned char> parsed_checksum = ParseHex(value);
                if (parsed_checksum.size() != checksum.size()) {
                    result.update(util::Error{Untranslated("Error: Checksum is not the correct size")});
                    break;
                }
                std::copy(parsed_checksum.begin(), parsed_checksum.end(), checksum.begin());
                break;
            }

            std::string line = strprintf("%s,%s\n", key, value);
            hasher << std::span{line};

            if (key.empty() || value.empty()) {
                continue;
            }

            if (!IsHex(key)) {
                result.update(util::Error{strprintf(_("Error: Got key that was not hex: %s"), key)});
                break;
            }
            if (!IsHex(value)) {
                result.update(util::Error{strprintf(_("Error: Got value that was not hex: %s"), value)});
                break;
            }

            std::vector<unsigned char> k = ParseHex(key);
            std::vector<unsigned char> v = ParseHex(value);
            if (!batch->Write(std::span{k}, std::span{v})) {
                result.update(util::Error{strprintf(_("Error: Unable to write record to new wallet"))});
                break;
            }
        }

        if (result) {
            uint256 comp_checksum = hasher.GetHash();
            if (checksum.IsNull()) {
                result.update(util::Error{_("Error: Missing checksum")});
            } else if (checksum != comp_checksum) {
                result.update(util::Error{strprintf(_("Error: Dumpfile checksum does not match. Computed %s, expected %s"), HexStr(comp_checksum), HexStr(checksum))});
            }
        }

        if (result) {
            batch->TxnCommit();
        } else {
            batch->TxnAbort();
        }

        batch.reset();

        dump_file.close();
    }
    // On failure, gather the paths to remove
    std::vector<fs::path> paths_to_remove = wallet->GetDatabase().Files();
    if (!name.empty()) paths_to_remove.push_back(wallet_path);

    wallet.reset(); // The pointer deleter will close the wallet for us.

    // Remove the wallet dir if we have a failure
    if (!result) {
        for (const auto& p : paths_to_remove) {
            fs::remove(p);
        }
    }

    return result;
}
} // namespace wallet

// Copyright (c) 2021-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_WALLET_LEGACY_BDBRO_H
#define BITCOIN_WALLET_LEGACY_BDBRO_H

#include <streams.h>
#include <util/fs.h>
#include <util/translation.h>

#include <map>

namespace wallet {
struct DatabaseOptions;
enum class DatabaseStatus;

namespace legacy_migration {

using BerkeleyROData = std::map<SerializeData, SerializeData, std::less<>>;
class BerkeleyROBatch;

/**
 * A class representing a BerkeleyDB file from which we can only read records.
 * This is used only for migration of legacy to descriptor wallets
 */
class BerkeleyRODatabase
{
private:
    const fs::path m_filepath;

public:
    /** Create DB handle */
    BerkeleyRODatabase(const fs::path& filepath, bool open = true) : m_filepath(filepath)
    {
        if (open) Open();
    }
    explicit BerkeleyRODatabase() = default;

    BerkeleyROData m_records;

    /** Open the database if it is not already opened. */
    void Open();

    /** Back up the entire database to a file.
     */
    bool Backup(const std::string& strDest) const;

    /** Return path to main database file for logs and error messages. */
    std::string Filename() { return fs::PathToString(m_filepath); }
    std::vector<fs::path> Files() { return {m_filepath}; }

    std::string Format() { return "bdb_ro"; }

    /** Make a DatabaseBatch connected to this database */
    std::unique_ptr<BerkeleyROBatch> MakeBatch();

    bool IsEncrypted() const;
};

class BerkeleyROCursor
{
private:
    const BerkeleyRODatabase& m_database;
    BerkeleyROData::const_iterator m_cursor;
    BerkeleyROData::const_iterator m_cursor_end;

public:
    explicit BerkeleyROCursor(const BerkeleyRODatabase& database, std::span<const std::byte> prefix = {});
    ~BerkeleyROCursor() = default;

    enum class Status
    {
        FAIL,
        MORE,
        DONE,
    };

    Status Next(DataStream& key, DataStream& value);
};

/** RAII class that provides access to a BerkeleyRODatabase */
class BerkeleyROBatch
{
private:
    const BerkeleyRODatabase& m_database;

    bool ReadKey(DataStream&& key, DataStream& value);
    bool HasKey(DataStream&& key);

public:
    explicit BerkeleyROBatch(const BerkeleyRODatabase& database) : m_database(database) {}
    ~BerkeleyROBatch() = default;

    BerkeleyROBatch(const BerkeleyROBatch&) = delete;
    BerkeleyROBatch& operator=(const BerkeleyROBatch&) = delete;

    template <typename K, typename T>
    bool Read(const K& key, T& value)
    {
        DataStream ssKey{};
        ssKey.reserve(1000);
        ssKey << key;

        DataStream ssValue{};
        if (!ReadKey(std::move(ssKey), ssValue)) return false;
        try {
            ssValue >> value;
            return true;
        } catch (const std::exception&) {
            return false;
        }
    }

    std::unique_ptr<BerkeleyROCursor> GetNewCursor() { return std::make_unique<BerkeleyROCursor>(m_database); }
    std::unique_ptr<BerkeleyROCursor> GetNewPrefixCursor(std::span<const std::byte> prefix);
};

//! Return object giving access to Berkeley Read Only database at specified path.
std::unique_ptr<BerkeleyRODatabase> MakeBerkeleyRODatabase(const fs::path& path, const DatabaseOptions& options, DatabaseStatus& status, bilingual_str& error);
} // namespace legacy_migration
} // namespace wallet

#endif // BITCOIN_WALLET_LEGACY_BDBRO_H

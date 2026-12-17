// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_WALLET_DB_H
#define BITCOIN_WALLET_DB_H

#include <clientversion.h>
#include <streams.h>
#include <support/allocators/secure.h>
#include <util/fs.h>
#include <util/result.h>
#include <util/types.h>

#include <memory>
#include <optional>
#include <string>

class ArgsManager;
struct bilingual_str;

namespace wallet {
// BytePrefix compares equality with other byte spans that begin with the same prefix.
struct BytePrefix {
    std::span<const std::byte> prefix;
};
bool operator<(BytePrefix a, std::span<const std::byte> b);
bool operator<(std::span<const std::byte> a, BytePrefix b);

template <typename T>
concept BindBlob = requires(T a)
{
    { a.data() } -> std::convertible_to<const void*>;
    { a.size() } -> std::convertible_to<size_t>;
};

template <typename T>
concept ColumnBlob = requires(T a, T::element_type* data, size_t size)
{
    T(data, size);
};

template <typename T>
concept ColumnSpanBlob = requires(T a, std::span<const std::byte> s)
{
    T(s);
};

class SQLStatement
{
private:
    virtual util::Result<void> BindInt(int index, int64_t data) = 0;
    virtual util::Result<void> BindString(int index, std::string_view data) = 0;
    virtual util::Result<void> BindByteSpan(int index, std::span<const std::byte> data) = 0;

    virtual bool ColumnIsNull(int col) = 0;
    virtual int64_t ColumnInt(int col) = 0;
    virtual std::string ColumnString(int col) = 0;
    virtual std::span<const std::byte> ColumnByteSpan(int col) = 0;

public:
    enum class Status
    {
        FAIL,
        MORE,
        DONE,
    };

    virtual ~SQLStatement() = default;

    virtual Status Step() = 0;
    virtual void Reset() = 0;

    template<typename T>
    [[nodiscard]] bool Bind(int index, const T& data, const std::string& description)
    {
        std::string error;
        bool ok = false;
        if constexpr (std::is_same_v<T, std::string>) { // Check for string first since strings also satisfy BindBlob
            auto ret = BindString(index, data);
            ok = ret.has_value();
            if (!ret) error = util::ErrorString(ret).original;
        } else if constexpr (BindBlob<T>) {
            auto ret = BindByteSpan(index, data);
            ok = ret.has_value();
            if (!ret) error = util::ErrorString(ret).original;
        } else if constexpr (std::integral<T> ) {
            auto ret = BindInt(index, data);
            ok = ret.has_value();
            if (!ret) error = util::ErrorString(ret).original;
        } else {
            static_assert(ALWAYS_FALSE<T>);
        }

        if (!ok) {
            LogWarning("Unable to bind %s to statement: %s", description, error);
            Reset();
            return false;
        }

        return true;
    }

    template<typename T>
    std::optional<T> Column(int col)
    {
        if (ColumnIsNull(col)) {
            return std::nullopt;
        }

        if constexpr (std::integral<T>) {
            return static_cast<T>(ColumnInt(col));
        } else if constexpr (std::is_same_v<T, std::string>) {
            return ColumnString(col);
        } else if constexpr (ColumnBlob<T>) {
            std::span<const std::byte> data = ColumnByteSpan(col);
            return T(
                reinterpret_cast<T::element_type*>(data.data()),
                static_cast<size_t>(data.size())
            );
        } else if constexpr (ColumnSpanBlob<T>) {
            std::span<const std::byte> data = ColumnByteSpan(col);
            return T({data.data(), data.size()});
        } else if constexpr (std::is_same_v<T, std::vector<unsigned char>>) {
            std::span<const std::byte> data = ColumnByteSpan(col);
            return T(reinterpret_cast<const unsigned char*>(data.data()), data.data() + data.size());
        } else {
            static_assert(ALWAYS_FALSE<T>);
        }
    }

    virtual std::string GetLastErrorMessage() const = 0;
};

class DatabaseCursor
{
public:
    explicit DatabaseCursor() = default;
    virtual ~DatabaseCursor() = default;

    DatabaseCursor(const DatabaseCursor&) = delete;
    DatabaseCursor& operator=(const DatabaseCursor&) = delete;

    enum class Status
    {
        FAIL,
        MORE,
        DONE,
    };

    virtual Status Next(DataStream& key, DataStream& value) { return Status::FAIL; }
};

/** RAII class that provides access to a WalletDatabase */
class DatabaseBatch
{
private:
    virtual bool ReadKey(DataStream&& key, DataStream& value) = 0;
    virtual bool WriteKey(DataStream&& key, DataStream&& value, bool overwrite = true) = 0;
    virtual bool EraseKey(DataStream&& key) = 0;
    virtual bool HasKey(DataStream&& key) = 0;

public:
    explicit DatabaseBatch() = default;
    virtual ~DatabaseBatch() = default;

    DatabaseBatch(const DatabaseBatch&) = delete;
    DatabaseBatch& operator=(const DatabaseBatch&) = delete;

    virtual void Close() = 0;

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

    template <typename K, typename T>
    bool Write(const K& key, const T& value, bool fOverwrite = true)
    {
        DataStream ssKey{};
        ssKey.reserve(1000);
        ssKey << key;

        DataStream ssValue{};
        ssValue.reserve(10000);
        ssValue << value;

        return WriteKey(std::move(ssKey), std::move(ssValue), fOverwrite);
    }

    template <typename K>
    bool Erase(const K& key)
    {
        DataStream ssKey{};
        ssKey.reserve(1000);
        ssKey << key;

        return EraseKey(std::move(ssKey));
    }

    template <typename K>
    bool Exists(const K& key)
    {
        DataStream ssKey{};
        ssKey.reserve(1000);
        ssKey << key;

        return HasKey(std::move(ssKey));
    }
    virtual bool ErasePrefix(std::span<const std::byte> prefix) = 0;

    virtual std::unique_ptr<DatabaseCursor> GetNewCursor() = 0;
    virtual std::unique_ptr<DatabaseCursor> GetNewPrefixCursor(std::span<const std::byte> prefix) = 0;
    virtual bool TxnBegin() = 0;
    virtual bool TxnCommit() = 0;
    virtual bool TxnAbort() = 0;
    virtual bool HasActiveTxn() = 0;
};

/** An instance of this class represents one database.
 **/
class WalletDatabase
{
public:
    /** Create dummy DB handle */
    WalletDatabase() = default;
    virtual ~WalletDatabase() = default;

    /** Rewrite the entire database on disk
     */
    virtual bool Rewrite() = 0;

    /** Back up the entire database to a file.
     */
    virtual bool Backup(const std::string& strDest) const = 0;

    /** Return path to main database file for logs and error messages. */
    virtual std::string Filename() = 0;

    /** Return paths to all database created files */
    virtual std::vector<fs::path> Files() = 0;

    virtual std::string Format() = 0;

    /** Make a DatabaseBatch connected to this database */
    virtual std::unique_ptr<DatabaseBatch> MakeBatch() = 0;

    /** Make a SQLStatement that will operate on this database */
    virtual std::unique_ptr<SQLStatement> MakeStatement(const std::string& text) = 0;
};

enum class DatabaseFormat {
    SQLITE,
    BERKELEY_RO,
};

struct DatabaseOptions {
    bool require_existing = false;
    bool require_create = false;
    std::optional<DatabaseFormat> require_format;
    uint64_t create_flags = 0;
    SecureString create_passphrase;

    // Specialized options. Not every option is supported by every backend.
    bool verify = true;             //!< Check data integrity on load.
    bool use_unsafe_sync = false;   //!< Disable file sync for faster performance.
};

enum class DatabaseStatus {
    SUCCESS,
    FAILED_BAD_PATH,
    FAILED_BAD_FORMAT,
    FAILED_LEGACY_DISABLED,
    FAILED_ALREADY_LOADED,
    FAILED_ALREADY_EXISTS,
    FAILED_NOT_FOUND,
    FAILED_CREATE,
    FAILED_LOAD,
    FAILED_VERIFY,
    FAILED_ENCRYPT,
    FAILED_INVALID_BACKUP_FILE,
    FAILED_NEW_UNNAMED,
};

/** Recursively list database paths in directory. */
std::vector<std::pair<fs::path, std::string>> ListDatabases(const fs::path& path);

void ReadDatabaseArgs(const ArgsManager& args, DatabaseOptions& options);
std::unique_ptr<WalletDatabase> MakeDatabase(const fs::path& path, const DatabaseOptions& options, DatabaseStatus& status, bilingual_str& error);

fs::path BDBDataFile(const fs::path& path);
fs::path SQLiteDataFile(const fs::path& path);
bool IsBDBFile(const fs::path& path);
bool IsSQLiteFile(const fs::path& path);

std::unique_ptr<SQLStatement> GetKVPrefixStatement(WalletDatabase& db, std::span<const std::byte> prefix);
} // namespace wallet

#endif // BITCOIN_WALLET_DB_H

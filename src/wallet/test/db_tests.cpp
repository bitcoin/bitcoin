// Copyright (c) 2018-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <boost/test/unit_test.hpp>

#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <util/check.h>
#include <util/fs.h>
#include <util/translation.h>
#include <wallet/legacy/bdbro.h>
#include <wallet/sqlite.h>
#include <wallet/test/util.h>
#include <wallet/walletutil.h>

#include <cstddef>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

inline std::ostream& operator<<(std::ostream& os, const std::pair<const SerializeData, SerializeData>& kv)
{
    std::span key{kv.first}, value{kv.second};
    os << "(\"" << std::string_view{reinterpret_cast<const char*>(key.data()), key.size()} << "\", \""
       << std::string_view{reinterpret_cast<const char*>(value.data()), value.size()} << "\")";
    return os;
}

namespace wallet {

inline std::span<const std::byte> StringBytes(std::string_view str)
{
    return std::as_bytes(std::span{str});
}

static SerializeData StringData(std::string_view str)
{
    auto bytes = StringBytes(str);
    return SerializeData{bytes.begin(), bytes.end()};
}

static void CheckPrefix(WalletDatabase& db, std::span<const std::byte> prefix, MockableData expected)
{
    std::unique_ptr<SQLStatement> stmt = GetKVPrefixStatement(db, prefix);
    MockableData actual;
    while (true) {
        DataStream key, value;
        SQLStatement::Status status = stmt->Step();
        if (status == SQLStatement::Status::DONE) break;
        BOOST_CHECK(status == SQLStatement::Status::MORE);
        key.write(*stmt->Column<std::span<const std::byte>>(0));
        value.write(*stmt->Column<std::span<const std::byte>>(1));
        BOOST_CHECK(
            actual.emplace(SerializeData(key.begin(), key.end()), SerializeData(value.begin(), value.end())).second);
    }
    BOOST_CHECK_EQUAL_COLLECTIONS(actual.begin(), actual.end(), expected.begin(), expected.end());
}

BOOST_FIXTURE_TEST_SUITE(db_tests, BasicTestingSetup)

static std::vector<std::unique_ptr<SQLiteDatabase>> TestDatabases(const fs::path& path_root)
{
    std::vector<std::unique_ptr<SQLiteDatabase>> dbs;
    DatabaseOptions options;
    DatabaseStatus status;
    bilingual_str error;
    // Unable to test BerkeleyRO since we cannot create a new BDB database to open
    dbs.emplace_back(MakeSQLiteDatabase(path_root / "sqlite", options, status, error));
    dbs.emplace_back(std::make_unique<MockableSQLiteDatabase>());
    return dbs;
}

BOOST_AUTO_TEST_CASE(db_cursor_prefix_range_test)
{
    // Test each supported db
    for (auto& database : TestDatabases(m_path_root)) {
        std::vector<std::string> prefixes = {"", "FIRST", "SECOND", "P\xfe\xff", "P\xff\x01", "\xff\xff"};

        std::unique_ptr<WalletDatastore> handler = std::make_unique<WalletDatastore>(std::move(database));
        // Write elements to it
        for (unsigned int i = 0; i < 10; i++) {
            for (const auto& prefix : prefixes) {
                BOOST_CHECK(handler->WriteKV(std::make_pair(prefix, i), i));
            }
        }

        // Now read all the items by prefix and verify that each element gets parsed correctly
        for (const auto& prefix : prefixes) {
            DataStream s_prefix;
            s_prefix << prefix;
            std::unique_ptr<SQLStatement> stmt = GetKVPrefixStatement(handler->GetDatabase(), s_prefix);
            for (int i = 0; i < 10; i++) {
                SQLStatement::Status status = stmt->Step();
                BOOST_CHECK_EQUAL(status, SQLStatement::Status::MORE);

                DataStream key, value;
                key.write(*stmt->Column<std::span<const std::byte>>(0));
                value.write(*stmt->Column<std::span<const std::byte>>(1));

                std::string key_back;
                unsigned int i_back;
                key >> key_back >> i_back;
                BOOST_CHECK_EQUAL(key_back, prefix);

                unsigned int value_back;
                value >> value_back;
                BOOST_CHECK_EQUAL(value_back, i_back);
            }

            // Let's now read it once more, it should return DONE
            BOOST_CHECK(stmt->Step() == SQLStatement::Status::DONE);
        }
        handler.reset();
    }
}

// Lower level GetKVPrefixStatement test, to cover cases that aren't
// covered in the higher level test above. The higher level test uses
// serialized strings which are prefixed with string length, so it doesn't test
// truly empty prefixes or prefixes that begin with \xff
BOOST_AUTO_TEST_CASE(db_cursor_prefix_byte_test)
{
    const MockableData::value_type
        e{StringData(""), StringData("e")},
        p{StringData("prefix"), StringData("p")},
        ps{StringData("prefixsuffix"), StringData("ps")},
        f{StringData("\xff"), StringData("f")},
        fs{StringData("\xffsuffix"), StringData("fs")},
        ff{StringData("\xff\xff"), StringData("ff")},
        ffs{StringData("\xff\xffsuffix"), StringData("ffs")};
    for (auto& database : TestDatabases(m_path_root)) {
        std::unique_ptr<WalletDatastore> datastore = std::make_unique<WalletDatastore>(std::move(database));

        // Write elements to it if not berkeleyro
        for (const auto& [k, v] : {e, p, ps, f, fs, ff, ffs}) {
            datastore->WriteKV(std::span{k}, std::span{v});
        }

        CheckPrefix(datastore->GetDatabase(), StringBytes(""), {e, p, ps, f, fs, ff, ffs});
        CheckPrefix(datastore->GetDatabase(), StringBytes("prefix"), {p, ps});
        CheckPrefix(datastore->GetDatabase(), StringBytes("\xff"), {f, fs, ff, ffs});
        CheckPrefix(datastore->GetDatabase(), StringBytes("\xff\xff"), {ff, ffs});
    }
}

BOOST_AUTO_TEST_CASE(db_availability_after_write_error)
{
    // Ensures the database remains accessible without deadlocking after a write error.
    // To simulate the behavior, record overwrites are disallowed, and the test verifies
    // that the database remains active after failing to store an existing record.
    for (auto& database : TestDatabases(m_path_root)) {
        // Write original record
        std::unique_ptr<WalletDatastore> datastore = std::make_unique<WalletDatastore>(std::move(database));
        std::string key = "key";
        std::string value = "value";
        std::string value2 = "value_2";
        BOOST_CHECK(datastore->WriteKV(key, value));
        // Attempt to overwrite the record (expect failure)
        BOOST_CHECK(!datastore->WriteKV(key, value2, /*fOverwrite=*/false));
        // Successfully overwrite the record
        BOOST_CHECK(datastore->WriteKV(key, value2, /*fOverwrite=*/true));
        // Sanity-check; read and verify the overwritten value
        std::string read_value;
        BOOST_CHECK(datastore->ReadKV(key, read_value));
        BOOST_CHECK_EQUAL(read_value, value2);
    }
}

// Verify 'EraseKVPrefix' functionality using db keys similar to the ones used by the wallet.
// Keys are in the form of std::pair<TYPE, ENTRY_ID>
BOOST_AUTO_TEST_CASE(erase_prefix)
{
    const std::string key = "key";
    const std::string key2 = "key2";
    const std::string value = "value";
    const std::string value2 = "value_2";
    auto make_key = [](std::string type, std::string id) { return std::make_pair(type, id); };

    for (auto& database : TestDatabases(m_path_root)) {
        if (dynamic_cast<legacy_migration::BerkeleyRODatabase*>(database.get())) {
            // Skip this test if BerkeleyRO
            continue;
        }
        std::unique_ptr<WalletDatastore> datastore = std::make_unique<WalletDatastore>(std::move(database));

        // Write two entries with the same key type prefix, a third one with a different prefix
        // and a fourth one with the type-id values inverted
        BOOST_CHECK(datastore->WriteKV(make_key(key, value), value));
        BOOST_CHECK(datastore->WriteKV(make_key(key, value2), value2));
        BOOST_CHECK(datastore->WriteKV(make_key(key2, value), value));
        BOOST_CHECK(datastore->WriteKV(make_key(value, key), value));

        // Erase the ones with the same prefix and verify result
        BOOST_CHECK(datastore->TxnBegin());
        BOOST_CHECK(datastore->EraseKVPrefix(DataStream() << key));
        BOOST_CHECK(datastore->TxnCommit());

        BOOST_CHECK(!datastore->ExistsKV(make_key(key, value)));
        BOOST_CHECK(!datastore->ExistsKV(make_key(key, value2)));
        // Also verify that entries with a different prefix were not erased
        BOOST_CHECK(datastore->ExistsKV(make_key(key2, value)));
        BOOST_CHECK(datastore->ExistsKV(make_key(value, key)));
    }
}

// Test-only statement execution error
constexpr int TEST_SQLITE_ERROR = -999;

class DbExecBlocker : public SQliteExecHandler
{
private:
    SQliteExecHandler m_base_exec;
    std::set<std::string> m_blocked_statements;
public:
    DbExecBlocker(std::set<std::string> blocked_statements) : m_blocked_statements(blocked_statements) {}
    int Exec(SQLiteDatabase& database, const std::string& statement) override {
        if (m_blocked_statements.contains(statement)) return TEST_SQLITE_ERROR;
        return m_base_exec.Exec(database, statement);
    }
};

BOOST_AUTO_TEST_CASE(in_memory_database_cannot_reopen)
{
    // Reopening an in-memory database would create a fresh empty connection,
    // silently losing all data. Open() must throw instead.
    InMemoryWalletDatabase database;
    database.Close();
    BOOST_CHECK_THROW(database.Open(), std::runtime_error);
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet

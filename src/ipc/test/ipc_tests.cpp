// Copyright (c) 2023-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <interfaces/init.h>
#include <ipc/capnp/mining.capnp.h>
#include <ipc/capnp/protocol.h>
#include <interfaces/ipc.h>
#include <ipc/process.h>
#include <ipc/protocol.h>
#include <ipc/test/ipc_test.capnp.h>
#include <ipc/test/ipc_test.capnp.proxy.h>
#include <ipc/test/ipc_test.h>
#include <mp/proxy-types.h>
#include <ipc/types.h>

#include <test/util/common.h>
#include <test/util/setup_common.h>
#include <tinyformat.h>
#include <util/log.h>
#include <validation.h>

#include <future>
#include <optional>
#include <thread>
#include <kj/common.h>
#include <kj/memory.h>
#include <kj/test.h>
#include <stdexcept>

#include <boost/test/unit_test.hpp>

static_assert(ipc::capnp::messages::MAX_MONEY == MAX_MONEY);
static_assert(ipc::capnp::messages::MAX_DOUBLE == std::numeric_limits<double>::max());
static_assert(ipc::capnp::messages::DEFAULT_BLOCK_RESERVED_WEIGHT == DEFAULT_BLOCK_RESERVED_WEIGHT);
static_assert(ipc::capnp::messages::DEFAULT_COINBASE_OUTPUT_MAX_ADDITIONAL_SIGOPS == DEFAULT_COINBASE_OUTPUT_MAX_ADDITIONAL_SIGOPS);

//! Remote init class.
class TestInit : public interfaces::Init
{
public:
    std::unique_ptr<interfaces::Echo> makeEcho() override { return interfaces::MakeEcho(); }
};

//! Generate a temporary path with temp_directory_path and mkstemp
static std::string TempPath(std::string_view pattern)
{
    std::string temp{fs::PathToString(fs::path{fs::temp_directory_path()} / fs::PathFromString(std::string{pattern}))};
    temp.push_back('\0');
    int fd{mkstemp(temp.data())};
    BOOST_CHECK_GE(fd, 0);
    BOOST_CHECK_EQUAL(close(fd), 0);
    temp.resize(temp.size() - 1);
    fs::remove(fs::PathFromString(temp));
    return temp;
}

//! Unit test that tests execution of IPC calls without actually creating a
//! separate process. This test is primarily intended to verify behavior of type
//! conversion code that converts C++ objects to Cap'n Proto messages and vice
//! versa.
//!
//! The test creates a thread which creates a FooImplementation object (defined
//! in ipc_test.h) and a two-way pipe accepting IPC requests which call methods
//! on the object through FooInterface (defined in ipc_test.capnp).
void IpcPipeTest()
{
    // Setup: create FooImplementation object and listen for FooInterface requests
    std::promise<std::unique_ptr<mp::ProxyClient<gen::FooInterface>>> foo_promise;
    std::thread thread([&]() {
        mp::EventLoop loop("IpcPipeTest", [](bool raise, const std::string& log) { LogInfo("LOG%i: %s", raise, log); });
        auto pipe = loop.m_io_context.provider->newTwoWayPipe();

        auto connection_client = std::make_unique<mp::Connection>(loop, kj::mv(pipe.ends[0]));
        auto foo_client = std::make_unique<mp::ProxyClient<gen::FooInterface>>(
            connection_client->m_rpc_system->bootstrap(mp::ServerVatId().vat_id).castAs<gen::FooInterface>(),
            connection_client.get(), /* destroy_connection= */ true);
        (void)connection_client.release();
        foo_promise.set_value(std::move(foo_client));

        auto connection_server = std::make_unique<mp::Connection>(loop, kj::mv(pipe.ends[1]), [&](mp::Connection& connection) {
            auto foo_server = kj::heap<mp::ProxyServer<gen::FooInterface>>(std::make_shared<FooImplementation>(), connection);
            return capnp::Capability::Client(kj::mv(foo_server));
        });
        connection_server->onDisconnect([&] { connection_server.reset(); });
        loop.loop();
    });
    std::unique_ptr<mp::ProxyClient<gen::FooInterface>> foo{foo_promise.get_future().get()};

    // Test: make sure arguments were sent and return value is received
    BOOST_CHECK_EQUAL(foo->add(1, 2), 3);

    COutPoint txout1{Txid::FromUint256(uint256{100}), 200};
    COutPoint txout2{foo->passOutPoint(txout1)};
    BOOST_CHECK(txout1 == txout2);

    UniValue uni1{UniValue::VOBJ};
    uni1.pushKV("i", 1);
    uni1.pushKV("s", "two");
    UniValue uni2{foo->passUniValue(uni1)};
    BOOST_CHECK_EQUAL(uni1.write(), uni2.write());

    CMutableTransaction mtx;
    mtx.version = 2;
    mtx.nLockTime = 3;
    mtx.vin.emplace_back(txout1);
    mtx.vout.emplace_back(COIN, CScript());
    CTransactionRef tx1{MakeTransactionRef(mtx)};
    CTransactionRef tx2{foo->passTransaction(tx1)};
    BOOST_CHECK(Assert(tx1)->Equals(*Assert(tx2)));

    std::vector<CTransactionRef> txs1;
    txs1.push_back(tx1);
    txs1.push_back(nullptr);
    std::vector<CTransactionRef> txs2(foo->passTransactions(txs1));
    BOOST_CHECK_EQUAL(txs2.size(), 2);
    BOOST_CHECK(Assert(txs1[0])->Equals(*Assert(txs2[0])));
    BOOST_CHECK(!txs2[1]);

    std::vector<char> vec1{'H', 'e', 'l', 'l', 'o'};
    std::vector<char> vec2{foo->passVectorChar(vec1)};
    BOOST_CHECK_EQUAL(std::string_view(vec1.begin(), vec1.end()), std::string_view(vec2.begin(), vec2.end()));

    auto script1{CScript() << OP_11};
    auto script2{foo->passScript(script1)};
    BOOST_CHECK_EQUAL(HexStr(script1), HexStr(script2));

    // Test cleanup: disconnect and join thread
    foo.reset();
    thread.join();
}

//! Test ipc::Protocol connect() and serve() methods connecting over a socketpair.
void IpcSocketPairTest()
{
    std::unique_ptr<interfaces::Init> init{std::make_unique<TestInit>()};
    std::unique_ptr<ipc::Protocol> protocol{ipc::capnp::MakeCapnpProtocol("IpcSocketPairTest")};
    mp::Stream client_stream;
    std::promise<void> promise;
    std::thread thread([&]() {
        protocol->serve(*init, [&] {
            auto pair{mp::SocketPair()};
            client_stream = protocol->makeStream(pair[0]);
            promise.set_value();
            return protocol->makeStream(pair[1]);
        });
    });
    promise.get_future().wait();
    std::unique_ptr<interfaces::Init> remote_init{protocol->connect(std::move(client_stream))};
    std::unique_ptr<interfaces::Echo> remote_echo{remote_init->makeEcho()};
    BOOST_CHECK_EQUAL(remote_echo->echo("echo test"), "echo test");
    remote_echo.reset();
    remote_init.reset();
    thread.join();
}

//! Test ipc::Process bind() and connect() methods connecting over a unix socket.
void IpcSocketTest(const fs::path& datadir)
{
    std::unique_ptr<interfaces::Init> init{std::make_unique<TestInit>()};
    std::unique_ptr<ipc::Protocol> protocol{ipc::capnp::MakeCapnpProtocol("IpcSocketTest")};
    std::unique_ptr<ipc::Process> process{ipc::MakeProcess()};

    std::string invalid_bind{"invalid:"};
    BOOST_CHECK_THROW(process->bind(datadir, "test_bitcoin", invalid_bind), std::invalid_argument);
    BOOST_CHECK_THROW(process->connect(datadir, "test_bitcoin", invalid_bind), std::invalid_argument);

    auto bind_and_listen{[&](const std::string& bind_address) {
        std::string address{bind_address};
        mp::SocketId serve_fd = process->bind(datadir, "test_bitcoin", address);
        BOOST_CHECK_NE(serve_fd, mp::SocketError);
        BOOST_CHECK_EQUAL(address, bind_address);
        protocol->listen(serve_fd, *init);
    }};

    auto connect_and_test{[&](const std::string& connect_address) {
        std::string address{connect_address};
        mp::SocketId connect_fd{process->connect(datadir, "test_bitcoin", address)};
        BOOST_CHECK_EQUAL(address, connect_address);
        std::unique_ptr<interfaces::Init> remote_init{protocol->connect(protocol->makeStream(connect_fd))};
        std::unique_ptr<interfaces::Echo> remote_echo{remote_init->makeEcho()};
        BOOST_CHECK_EQUAL(remote_echo->echo("echo test"), "echo test");
    }};

    // Need to specify explicit socket addresses outside the data directory, because the data
    // directory path is so long that the default socket address and any other
    // addresses in the data directory would fail with errors like:
    //   Address 'unix' path '"/tmp/test_common_Bitcoin Core/ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff/test_bitcoin.sock"' exceeded maximum socket path length
    std::vector<std::string> addresses{
        strprintf("unix:%s", TempPath("bitcoin_sock0_XXXXXX")),
        strprintf("unix:%s", TempPath("bitcoin_sock1_XXXXXX")),
    };

    // Bind and listen on multiple addresses
    for (const auto& address : addresses) {
        bind_and_listen(address);
    }

    // Connect and test each address multiple times.
    for (int i : {0, 1, 0, 0, 1}) {
        connect_and_test(addresses[i]);
    }

    // Keep one client connected, then verify disconnectIncoming() drops it and
    // stops all listeners so new connections are refused.
    std::string connect_addr{addresses[0]};
    mp::SocketId connect_fd{process->connect(datadir, "test_bitcoin", connect_addr)};
    std::unique_ptr<interfaces::Init> remote_init{protocol->connect(protocol->makeStream(connect_fd))};
    std::unique_ptr<interfaces::Echo> remote_echo{remote_init->makeEcho()};
    BOOST_CHECK_EQUAL(remote_echo->echo("echo test"), "echo test");

    protocol->disconnectIncoming();
    auto check_disconnected{[](const std::runtime_error& e) {
        std::string_view reason{e.what()};
        return reason == "IPC client method called after disconnect." ||
               reason == "IPC client method call interrupted by disconnect.";
    }};
    BOOST_CHECK_EXCEPTION(remote_echo->echo("echo test"), std::runtime_error, check_disconnected);

    auto check_refused{[](const std::system_error& e) { return e.code() == std::errc::connection_refused; }};
    for (const auto& bind_address : addresses) {
        std::string address{bind_address};
        BOOST_CHECK_EXCEPTION(process->connect(datadir, "test_bitcoin", address), std::system_error, check_refused);
    }
    protocol->disconnectIncoming();
}

//! Test ipc::Protocol listen() local connection limiting over a unix socket.
void IpcSocketMaxConnectionsTest(const fs::path& datadir)
{
    std::unique_ptr<interfaces::Init> init{std::make_unique<TestInit>()};
    std::unique_ptr<ipc::Protocol> protocol{ipc::capnp::MakeCapnpProtocol("IpcSocketMaxConnectionsTest")};
    std::unique_ptr<ipc::Process> process{ipc::MakeProcess()};

    std::string address{strprintf("unix:%s", TempPath("bitcoin_sock_limit_XXXXXX"))};
    mp::SocketId serve_fd = process->bind(datadir, "test_bitcoin", address);
    BOOST_CHECK_NE(serve_fd, mp::SocketError);
    protocol->listen(serve_fd, *init, /*max_connections=*/1);

    auto connect_fd{[&](const std::string& connect_address) {
        std::string addr{connect_address};
        mp::SocketId fd{process->connect(datadir, "test_bitcoin", addr)};
        return std::make_pair(fd, addr);
    }};

    auto [fd1, addr1] = connect_fd(address);
    BOOST_CHECK_EQUAL(addr1, address);
    std::unique_ptr<interfaces::Init> remote_init1{protocol->connect(protocol->makeStream(fd1))};
    std::unique_ptr<interfaces::Echo> remote_echo1{remote_init1->makeEcho()};
    BOOST_CHECK_EQUAL(remote_echo1->echo("echo test 1"), "echo test 1");

    auto second_call = std::async(std::launch::async, [&] {
        std::string addr{address};
        mp::SocketId fd{process->connect(datadir, "test_bitcoin", addr)};
        std::unique_ptr<interfaces::Init> remote_init{protocol->connect(protocol->makeStream(fd))};
        std::unique_ptr<interfaces::Echo> remote_echo{remote_init->makeEcho()};
        return std::make_pair(remote_echo->echo("echo test 2"), addr);
    });

    BOOST_CHECK(second_call.wait_for(std::chrono::milliseconds{100}) == std::future_status::timeout);

    remote_echo1.reset();
    remote_init1.reset();

    BOOST_REQUIRE(second_call.wait_for(std::chrono::seconds{5}) == std::future_status::ready);
    auto [echo2, addr2] = second_call.get();
    BOOST_CHECK_EQUAL(addr2, address);
    BOOST_CHECK_EQUAL(echo2, "echo test 2");
}

BOOST_FIXTURE_TEST_SUITE(ipc_tests, BasicTestingSetup)
BOOST_AUTO_TEST_CASE(ipc_tests)
{
    IpcPipeTest();
    IpcSocketPairTest();
    IpcSocketTest(m_args.GetDataDirNet());
    IpcSocketMaxConnectionsTest(m_args.GetDataDirNet());
}

// Test address parsing.
BOOST_AUTO_TEST_CASE(parse_address_test)
{
    std::unique_ptr<ipc::Process> process{ipc::MakeProcess()};
    fs::path datadir{"/var/empty/notexist"};
    auto check_notexist{[](const std::system_error& e) { return e.code() == std::errc::no_such_file_or_directory; }};
    auto check_address{[&](std::string address, std::string expect_address, std::string expect_error) {
        if (expect_error.empty()) {
            BOOST_CHECK_EXCEPTION(process->connect(datadir, "test_bitcoin", address), std::system_error, check_notexist);
        } else {
            BOOST_CHECK_EXCEPTION(process->connect(datadir, "test_bitcoin", address), std::invalid_argument, HasReason(expect_error));
        }
        BOOST_CHECK_EQUAL(address, expect_address);
    }};
    std::string prefix{fs::PathToString(datadir / "")};
    check_address("unix", "unix:" + prefix + "test_bitcoin.sock", "");
    check_address("unix:", "unix:" + prefix + "test_bitcoin.sock", "");
    check_address("unix:path.sock", "unix:" + prefix + "path.sock", "");
    check_address("unix:0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000.sock",
                  "unix:" + prefix + "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000.sock",
                  "Unix address path \"" + prefix + "0000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000000.sock\" exceeded maximum socket path length");
    check_address("invalid", "invalid", "Unrecognized address 'invalid'");

    auto check_listen_address{[](const std::string& configured_address, const std::string& expected_address, size_t expected_max_connections, const std::string& expected_error = "") {
        auto listen_address{interfaces::Ipc::parseListenAddress(configured_address)};
        if (!expected_error.empty()) {
            BOOST_CHECK(!listen_address);
            BOOST_CHECK_EQUAL(util::ErrorString(listen_address).original, expected_error);
            return;
        }
        BOOST_REQUIRE(listen_address);
        BOOST_CHECK_EQUAL(listen_address->address, expected_address);
        BOOST_CHECK_EQUAL(listen_address->max_connections, expected_max_connections);
    }};
    check_listen_address("unix", "unix", ipc::DEFAULT_MAX_CONNECTIONS);
    check_listen_address("unix:", "unix:", ipc::DEFAULT_MAX_CONNECTIONS);
    check_listen_address("unix:,max-connections=8", "unix:", 8);
    check_listen_address("unix:path.sock,max-connections=8", "unix:path.sock", 8);
    check_listen_address("unix:,max-connections=1", "unix:", 1);
    check_listen_address("unix:,max-connections=256", "unix:", ipc::MAX_CONNECTIONS);
    check_listen_address("unix:path.sock,max-connections=8,unknown=1", "", 0, "Unknown socket option 'unknown'");
    check_listen_address("unix:,max-connections=8,", "", 0, "Empty socket option");
    check_listen_address("unix:,,max-connections=8", "", 0, "Empty socket option");
    check_listen_address("unix:,max-connections=8,,max-connections=8", "", 0, "Empty socket option");
    check_listen_address("unix:,max-connections=0", "", 0, "max-connections must be at least 1");
    check_listen_address("unix:,max-connections=-1", "", 0, "max-connections must be at least 1");
    check_listen_address("unix:,max-connections=-9223372036854775808", "", 0, "max-connections must be at least 1");
    check_listen_address("unix:,max-connections=257", "", 0, "max-connections must be at most 256");
    check_listen_address("unix:,max-connections=9223372036854775808", "", 0, "Invalid max-connections value '9223372036854775808'");
    check_listen_address("unix:,max-connections=", "", 0, "Missing value for max-connections option");
    check_listen_address("unix:path,backup.sock=1", "", 0, "Unknown socket option 'backup.sock'");
    check_listen_address("unix:path%2Cbackup.sock=1", "unix:path,backup.sock=1", ipc::DEFAULT_MAX_CONNECTIONS);
    check_listen_address("unix:path%2Cbackup.sock=1,max-connections=8", "unix:path,backup.sock=1", 8);
    check_listen_address("unix:,max-connections", "", 0, "Missing value for max-connections option");
    check_listen_address("unix:,max-connections=2,max-connections=1", "unix:", 1);
}

// Test command line parsing in ipc::Process::checkSpawned().
BOOST_AUTO_TEST_CASE(check_spawned_test)
{
    std::unique_ptr<ipc::Process> process{ipc::MakeProcess()};
    char arg0[]{"bitcoin-node"};
    char arg_spawn[]{"-ipcchild"};
    char arg_invalid[]{"invalid"};
    char arg_other[]{"-ipcbind=unix"};

    // no -ipcchild arg.
    {
        char* argv[]{arg0};
        BOOST_CHECK(!process->checkSpawned(1, argv));
    }
    {
        char* argv[]{arg0, arg_other};
        BOOST_CHECK(!process->checkSpawned(2, argv));
    }
    {
        char* argv[]{arg0, arg_other, arg_invalid};
        BOOST_CHECK(!process->checkSpawned(3, argv));
    }
    // -ipcchild without a value.
    {
        char* argv[]{arg0, arg_spawn};
        BOOST_CHECK(!process->checkSpawned(2, argv));
    }
    // -ipcchild combined with other arguments.
    {
        char* argv[]{arg0, arg_spawn, arg_invalid, arg_other};
        BOOST_CHECK(!process->checkSpawned(4, argv));
    }
    // -ipcchild with a value that is not a valid way of connecting to the
    // parent process.
    {
        char* argv[]{arg0, arg_spawn, arg_invalid};
        BOOST_CHECK_THROW(process->checkSpawned(3, argv), std::runtime_error);
    }
}

BOOST_AUTO_TEST_SUITE_END()

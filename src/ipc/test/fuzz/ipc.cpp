// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <capnp/capability.h>
#include <capnp/rpc.h>
#include <consensus/consensus.h>
#include <ipc/test/fuzz/ipc_fuzz.capnp.h>
#include <ipc/test/fuzz/ipc_fuzz.capnp.proxy.h>
#include <ipc/test/fuzz/ipc_fuzz.h>
#include <kj/async.h>
#include <kj/memory.h>
#include <mp/proxy-io.h>
#include <mp/proxy.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <streams.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <test/util/setup_common.h>
#include <univalue.h>
#include <util/check.h>

#include <bit>
#include <algorithm>
#include <exception>
#include <future>
#include <ios>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace {
CBlock ConsumeBlock(FuzzedDataProvider& fuzzed_data_provider)
{
    CBlock block{ConsumeDeserializable<CBlockHeader>(fuzzed_data_provider).value_or(CBlockHeader{})};
    LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 4) {
        const CMutableTransaction tx{ConsumeTransaction(fuzzed_data_provider, std::nullopt)};
        if (!tx.vin.empty()) block.vtx.push_back(MakeTransactionRef(tx));
    }
    return block;
}

template <typename T>
bool Decodes(std::span<const uint8_t> data)
{
    try {
        SpanReader reader{data};
        ParamsStream stream{reader, TX_WITH_WITNESS};
        T value;
        stream >> value;
        return true;
    } catch (const std::ios_base::failure&) {
        return false;
    }
}

// Coinbase with raw bytes in the fields read from serialized data. The first
// payload is the witness and the rest are required outputs.
std::vector<std::vector<uint8_t>> ConsumeCoinbasePayloads(FuzzedDataProvider& fuzzed_data_provider)
{
    std::vector<std::vector<uint8_t>> payloads{ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 64)};
    LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 4) {
        payloads.push_back(ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 256));
    }
    return payloads;
}

bool DecodesCoinbaseTx(const std::vector<std::vector<uint8_t>>& payloads)
{
    return Decodes<uint256>(payloads[0]) && std::all_of(payloads.begin() + 1, payloads.end(), Decodes<CTxOut>);
}

template <typename Builder>
void BuildCoinbaseTx(Builder builder, const std::vector<std::vector<uint8_t>>& payloads)
{
    builder.setWitness(kj::arrayPtr(payloads[0].data(), payloads[0].size()));
    auto outputs{builder.initRequiredOutputs(payloads.size() - 1)};
    for (size_t i{1}; i < payloads.size(); ++i) {
        outputs.set(i - 1, kj::arrayPtr(payloads[i].data(), payloads[i].size()));
    }
}

// Read a response from the raw server. The client should only accept it if
// it decodes locally.
template <typename Call>
void ReceivePayload(bool expect_success, Call call)
{
    try {
        call();
    } catch (const std::ios_base::failure&) {
        if (expect_success) throw;
        return;
    } catch (const std::runtime_error& e) {
        if (expect_success || std::string_view{e.what()} != "invalid JSON received over IPC") throw;
        return;
    }
    if (!expect_success) throw std::runtime_error{"client accepted an invalid payload"};
}

class MalformedResponseServer final : public test::fuzz::messages::IpcFuzzInterface::Server
{
public:
    explicit MalformedResponseServer(std::shared_ptr<std::vector<std::vector<uint8_t>>> payloads) : m_payloads{std::move(payloads)} {}

    kj::Promise<void> passBlock(PassBlockContext context) override
    {
        const auto& payload{m_payloads->at(0)};
        context.getResults().setResult(kj::arrayPtr(payload.data(), payload.size()));
        return kj::READY_NOW;
    }

    kj::Promise<void> passTransaction(PassTransactionContext context) override
    {
        const auto& payload{m_payloads->at(0)};
        context.getResults().setResult(kj::arrayPtr(payload.data(), payload.size()));
        return kj::READY_NOW;
    }

    kj::Promise<void> passCoinbaseTx(PassCoinbaseTxContext context) override
    {
        BuildCoinbaseTx(context.getResults().initResult(), *m_payloads);
        return kj::READY_NOW;
    }

    kj::Promise<void> passUniValue(PassUniValueContext context) override
    {
        const auto& payload{m_payloads->at(0)};
        std::ranges::copy(payload, context.getResults().initResult(payload.size()).begin());
        return kj::READY_NOW;
    }

    kj::Promise<void> passBlockRef(PassBlockRefContext context) override
    {
        const auto& payload{m_payloads->at(0)};
        context.getResults().initResult().setHash(kj::arrayPtr(payload.data(), payload.size()));
        return kj::READY_NOW;
    }

private:
    std::shared_ptr<std::vector<std::vector<uint8_t>>> m_payloads;
};

class FuzzCallback final : public IpcFuzzCallback
{
public:
    explicit FuzzCallback(const CBlock& block) : m_block{block} {}

    void call(const CTransactionRef& tx, const CBlock& block) override
    {
        assert(tx->Equals(*m_block.vtx[0]));
        assert(Equal(block, m_block));
        ++m_calls;
    }

    int m_calls{0};

private:
    const CBlock& m_block;
};

class IpcFuzzSetup
{
public:
    IpcFuzzSetup()
    {
        std::promise<std::unique_ptr<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>>> client_promise;
        std::promise<std::unique_ptr<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>>> response_client_promise;
        auto client_future{client_promise.get_future()};
        auto response_client_future{response_client_promise.get_future()};
        m_loop_thread = std::thread([&client_promise, &response_client_promise, impl = m_impl, payloads = m_response_payloads] {
            mp::EventLoop loop("ipc-fuzz", [](mp::LogMessage message) {
                if (message.level == mp::Log::Raise) throw std::runtime_error(message.message);
            });
            auto pipe = loop.m_io_context.provider->newTwoWayPipe();

            auto server_connection = std::make_unique<mp::Connection>(
                loop,
                kj::mv(pipe.ends[0]),
                [&](mp::Connection& connection) {
                    auto server_proxy = kj::heap<mp::ProxyServer<test::fuzz::messages::IpcFuzzInterface>>(impl, connection);
                    return capnp::Capability::Client(kj::mv(server_proxy));
                });
            server_connection->onDisconnect([&] { server_connection.reset(); });

            auto client_connection = std::make_unique<mp::Connection>(loop, kj::mv(pipe.ends[1]));
            auto client_proxy = std::make_unique<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>>(
                client_connection->m_rpc_system->bootstrap(mp::ServerVatId().vat_id)
                    .castAs<test::fuzz::messages::IpcFuzzInterface>(),
                client_connection.get(),
                /* destroy_connection= */ true);
            (void)client_connection.release();

            client_promise.set_value(std::move(client_proxy));

            auto response_pipe = loop.m_io_context.provider->newTwoWayPipe();
            auto response_server_connection = std::make_unique<mp::Connection>(
                loop,
                kj::mv(response_pipe.ends[0]),
                [payloads](mp::Connection&) {
                    return capnp::Capability::Client(kj::heap<MalformedResponseServer>(payloads));
                });
            response_server_connection->onDisconnect([&] { response_server_connection.reset(); });

            auto response_client_connection = std::make_unique<mp::Connection>(loop, kj::mv(response_pipe.ends[1]));
            auto response_client = std::make_unique<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>>(
                response_client_connection->m_rpc_system->bootstrap(mp::ServerVatId().vat_id)
                    .castAs<test::fuzz::messages::IpcFuzzInterface>(),
                response_client_connection.get(),
                /* destroy_connection= */ true);
            (void)response_client_connection.release();

            response_client_promise.set_value(std::move(response_client));
            loop.loop();
        });
        m_client = client_future.get();
        m_response_client = response_client_future.get();
        m_client->initThreadMap();
    }

    // Send raw bytes, bypassing ProxyClient serialization. The server should
    // only accept them if they decode locally.
    template <typename MakeRequest>
    void sendRequest(bool expect_success, MakeRequest make_request, std::string_view error = {})
    {
        std::promise<void> done;
        auto future{done.get_future()};
        m_client->m_context.loop->sync([&] {
            auto request{make_request(m_client->m_client)};
            m_client->m_context.loop->m_task_set->add(request.send().then(
                [&](auto&&) {
                    if (expect_success) return done.set_value();
                    done.set_exception(std::make_exception_ptr(std::runtime_error{"server accepted an invalid payload"}));
                },
                [&](kj::Exception&& exception) {
                    if (!expect_success && exception.getType() == kj::Exception::Type::FAILED &&
                        std::string_view{exception.getDescription().cStr()}.ends_with(error)) return done.set_value();
                    done.set_exception(std::make_exception_ptr(std::runtime_error{exception.getDescription().cStr()}));
                }));
        });
        future.get();
    }

    ~IpcFuzzSetup()
    {
        m_client.reset();
        m_response_client.reset();
        if (m_loop_thread.joinable()) m_loop_thread.join();
    }

    std::shared_ptr<IpcFuzzImplementation> m_impl{std::make_shared<IpcFuzzImplementation>()};
    std::unique_ptr<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>> m_client;
    std::shared_ptr<std::vector<std::vector<uint8_t>>> m_response_payloads{std::make_shared<std::vector<std::vector<uint8_t>>>()};
    std::unique_ptr<mp::ProxyClient<test::fuzz::messages::IpcFuzzInterface>> m_response_client;

private:
    std::thread m_loop_thread;
};

static IpcFuzzSetup* g_ipc;

static void initialize_ipc()
{
    static const auto testing_setup = MakeNoLogFileContext<>();
    (void)testing_setup;

    // Ensure the thread's ThreadContext is created before the IPC setup, so
    // it is destroyed after it, since C++ destroys thread_local objects in
    // reverse construction order.
    mp::CurrentThread();

    thread_local static IpcFuzzSetup ipc; // NOLINT(bitcoin-nontrivial-threadlocal)
    g_ipc = &ipc;
}

FUZZ_TARGET(ipc, .init = initialize_ipc)
{
    auto& ipc = *g_ipc;
    FuzzedDataProvider fuzzed_data_provider(buffer.data(), buffer.size());
    bool good_data{true};
    LIMITED_WHILE (good_data && fuzzed_data_provider.ConsumeBool(), 64) {
        CallOneOf(
            fuzzed_data_provider,
            [&] {
                const interfaces::BlockRef ref{ConsumeUInt256(fuzzed_data_provider), fuzzed_data_provider.ConsumeIntegral<int>()};
                ipc.m_impl->m_expected_block_ref = ref;
                assert(Equal(ipc.m_client->passBlockRef(ref), ref));
            },
            [&] {
                const CBlock block{ConsumeBlock(fuzzed_data_provider)};
                if (GetSerializeSize(TX_WITH_WITNESS(block)) > MAX_BLOCK_SERIALIZED_SIZE) {
                    good_data = false;
                    return;
                }
                ipc.m_impl->m_expected_block = block;
                assert(Equal(ipc.m_client->passBlock(block), block));
            },
            [&] {
                const CMutableTransaction mutable_tx = ConsumeTransaction(fuzzed_data_provider, std::nullopt);
                if (mutable_tx.vin.empty()) return;
                const CTransactionRef tx = MakeTransactionRef(mutable_tx);
                if (tx->ComputeTotalSize() > MAX_BLOCK_SERIALIZED_SIZE) {
                    good_data = false;
                    return;
                }
                ipc.m_impl->m_expected_transaction = tx;
                assert(ipc.m_client->passTransaction(tx)->Equals(*tx));
            },
            [&] {
                const CBlock block{ConsumeBlock(fuzzed_data_provider)};
                if (GetSerializeSize(TX_WITH_WITNESS(block)) > MAX_BLOCK_SERIALIZED_SIZE) {
                    good_data = false;
                    return;
                }
                // Null entries are sent as empty data.
                std::vector<CTransactionRef> txs{block.vtx};
                for (auto& tx : txs) {
                    if (fuzzed_data_provider.ConsumeBool()) tx = nullptr;
                }
                ipc.m_impl->m_expected_transactions = txs;
                assert(Equal(ipc.m_client->passTransactions(txs), txs));
            },
            [&] {
                UniValue value;
                if (!value.read(fuzzed_data_provider.ConsumeRandomLengthString(512))) return;
                ipc.m_impl->m_expected_univalue = value.write();
                assert(ipc.m_client->passUniValue(value).write() == value.write());
            },
            [&] {
                node::BlockCreateOptions options;
                options.use_mempool = fuzzed_data_provider.ConsumeBool();
                options.block_reserved_weight = fuzzed_data_provider.ConsumeIntegral<uint64_t>();
                options.coinbase_output_max_additional_sigops = fuzzed_data_provider.ConsumeIntegral<size_t>();
                ipc.m_impl->m_expected_create_options = options;
                assert(Equal(ipc.m_client->passCreateOptions(options), options));
            },
            [&] {
                node::BlockWaitOptions options;
                // Use raw bits so NaN and negative timeouts are sent too.
                options.timeout = MillisecondsDouble{std::bit_cast<double>(fuzzed_data_provider.ConsumeIntegral<uint64_t>())};
                options.fee_threshold = fuzzed_data_provider.ConsumeIntegral<CAmount>();
                ipc.m_impl->m_expected_wait_options = options;
                assert(Equal(ipc.m_client->passWaitOptions(options), options));
            },
            [&] {
                node::CoinbaseTx coinbase{};
                coinbase.version = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
                coinbase.sequence = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
                const auto prefix{ConsumeRandomLengthByteVector(fuzzed_data_provider, 100)};
                coinbase.script_sig_prefix = CScript(prefix.begin(), prefix.end());
                if (fuzzed_data_provider.ConsumeBool()) coinbase.witness = ConsumeUInt256(fuzzed_data_provider);
                coinbase.block_reward_remaining = fuzzed_data_provider.ConsumeIntegral<CAmount>();
                LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 4) {
                    const auto script{ConsumeRandomLengthByteVector(fuzzed_data_provider, 100)};
                    coinbase.required_outputs.emplace_back(fuzzed_data_provider.ConsumeIntegral<CAmount>(), CScript(script.begin(), script.end()));
                }
                coinbase.lock_time = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
                ipc.m_impl->m_expected_coinbase_tx = coinbase;
                assert(Equal(ipc.m_client->passCoinbaseTx(coinbase), coinbase));
            },
            [&] {
                const CBlock block{ConsumeBlock(fuzzed_data_provider)};
                if (block.vtx.empty()) return;
                if (GetSerializeSize(TX_WITH_WITNESS(block)) > MAX_BLOCK_SERIALIZED_SIZE) {
                    good_data = false;
                    return;
                }
                ipc.m_impl->m_expected_transaction = block.vtx[0];
                ipc.m_impl->m_expected_block = block;
                FuzzCallback callback{block};
                ipc.m_client->callCallback(callback, block.vtx[0], block);
                assert(callback.m_calls == 1);
            },
            [&] {
                const auto payload{ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 4096)};
                ipc.sendRequest(Decodes<CBlock>(payload), [&](auto& client) {
                    auto request{client.consumeBlockRequest()};
                    request.setArg(kj::arrayPtr(payload.data(), payload.size()));
                    return request;
                });
            },
            [&] {
                // Empty data is read as a null transaction.
                const auto payload{ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 4096)};
                const bool valid{payload.empty() || Decodes<CMutableTransaction>(payload)};
                ipc.sendRequest(valid, [&](auto& client) {
                    auto request{client.consumeTransactionRequest()};
                    request.setArg(kj::arrayPtr(payload.data(), payload.size()));
                    return request;
                });
            },
            [&] {
                const auto payloads{ConsumeCoinbasePayloads(fuzzed_data_provider)};
                ipc.sendRequest(DecodesCoinbaseTx(payloads), [&](auto& client) {
                    auto request{client.consumeCoinbaseTxRequest()};
                    BuildCoinbaseTx(request.initArg(), payloads);
                    return request;
                });
            },
            [&] {
                const auto json{fuzzed_data_provider.ConsumeRandomLengthString(512)};
                UniValue value;
                ipc.sendRequest(value.read(json), [&](auto& client) {
                    auto request{client.consumeUniValueRequest()};
                    request.setArg(kj::StringPtr{json.c_str(), json.size()});
                    return request;
                }, "std::exception: invalid JSON received over IPC");
            },
            [&] {
                const auto hash{ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 64)};
                ipc.sendRequest(Decodes<uint256>(hash), [&](auto& client) {
                    auto request{client.consumeBlockRefRequest()};
                    request.initArg().setHash(kj::arrayPtr(hash.data(), hash.size()));
                    return request;
                });
            },
            [&] {
                auto& payloads{*ipc.m_response_payloads};
                payloads = {ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 4096)};
                ReceivePayload(Decodes<CBlock>(payloads[0]), [&] { (void)ipc.m_response_client->passBlock({}); });
            },
            [&] {
                auto& payloads{*ipc.m_response_payloads};
                payloads = {ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 4096)};
                const bool valid{payloads[0].empty() || Decodes<CMutableTransaction>(payloads[0])};
                ReceivePayload(valid, [&] { (void)ipc.m_response_client->passTransaction(nullptr); });
            },
            [&] {
                auto& payloads{*ipc.m_response_payloads};
                payloads = ConsumeCoinbasePayloads(fuzzed_data_provider);
                ReceivePayload(DecodesCoinbaseTx(payloads), [&] { (void)ipc.m_response_client->passCoinbaseTx({}); });
            },
            [&] {
                auto& payloads{*ipc.m_response_payloads};
                const auto json{fuzzed_data_provider.ConsumeRandomLengthString(512)};
                payloads = {std::vector<uint8_t>(json.begin(), json.end())};
                UniValue value;
                ReceivePayload(value.read(json), [&] { (void)ipc.m_response_client->passUniValue({}); });
            },
            [&] {
                auto& payloads{*ipc.m_response_payloads};
                payloads = {ConsumeRandomLengthByteVector<uint8_t>(fuzzed_data_provider, 64)};
                ReceivePayload(Decodes<uint256>(payloads[0]), [&] { (void)ipc.m_response_client->passBlockRef({}); });
            });
    }
}
} // namespace

// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_IPC_TEST_FUZZ_IPC_FUZZ_H
#define BITCOIN_IPC_TEST_FUZZ_IPC_FUZZ_H

#include <interfaces/types.h>
#include <node/mining_types.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <streams.h>
#include <univalue.h>

#include <cassert>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

inline bool Equal(const interfaces::BlockRef& a, const interfaces::BlockRef& b)
{
    return a.hash == b.hash && a.height == b.height;
}

inline bool Equal(const CBlock& a, const CBlock& b)
{
    DataStream stream_a, stream_b;
    stream_a << TX_WITH_WITNESS(a);
    stream_b << TX_WITH_WITNESS(b);
    return stream_a.str() == stream_b.str();
}

inline bool Equal(const std::vector<CTransactionRef>& a, const std::vector<CTransactionRef>& b)
{
    return std::ranges::equal(a, b, [](const auto& x, const auto& y) { return x && y ? x->Equals(*y) : x == y; });
}

inline bool Equal(const node::BlockCreateOptions& a, const node::BlockCreateOptions& b)
{
    return a.use_mempool == b.use_mempool &&
           a.block_reserved_weight == b.block_reserved_weight &&
           a.coinbase_output_max_additional_sigops == b.coinbase_output_max_additional_sigops;
}

inline bool Equal(const node::BlockWaitOptions& a, const node::BlockWaitOptions& b)
{
    const bool both_nan{std::isnan(a.timeout.count()) && std::isnan(b.timeout.count())};
    return (a.timeout == b.timeout || both_nan) && a.fee_threshold == b.fee_threshold;
}

inline bool Equal(const node::CoinbaseTx& a, const node::CoinbaseTx& b)
{
    return a.version == b.version &&
           a.sequence == b.sequence &&
           a.script_sig_prefix == b.script_sig_prefix &&
           a.witness == b.witness &&
           a.block_reward_remaining == b.block_reward_remaining &&
           a.required_outputs == b.required_outputs &&
           a.lock_time == b.lock_time;
}

class IpcFuzzCallback
{
public:
    virtual ~IpcFuzzCallback() = default;
    virtual void call(const CTransactionRef& tx, const CBlock& block) = 0;
};

class IpcFuzzImplementation
{
public:
    interfaces::BlockRef passBlockRef(interfaces::BlockRef ref)
    {
        assert(Equal(ref, m_expected_block_ref));
        return ref;
    }

    CBlock passBlock(CBlock block)
    {
        assert(Equal(block, m_expected_block));
        return block;
    }

    CTransactionRef passTransaction(CTransactionRef tx)
    {
        assert(tx->Equals(*m_expected_transaction));
        return tx;
    }

    std::vector<CTransactionRef> passTransactions(std::vector<CTransactionRef> txs)
    {
        assert(Equal(txs, m_expected_transactions));
        return txs;
    }

    node::BlockCreateOptions passCreateOptions(node::BlockCreateOptions options)
    {
        assert(Equal(options, m_expected_create_options));
        return options;
    }

    node::BlockWaitOptions passWaitOptions(node::BlockWaitOptions options)
    {
        assert(Equal(options, m_expected_wait_options));
        return options;
    }

    node::CoinbaseTx passCoinbaseTx(node::CoinbaseTx coinbase)
    {
        assert(Equal(coinbase, m_expected_coinbase_tx));
        return coinbase;
    }

    UniValue passUniValue(UniValue value)
    {
        assert(value.write() == m_expected_univalue);
        return value;
    }

    void consumeBlock(CBlock) {}
    void consumeTransaction(CTransactionRef) {}
    void consumeCoinbaseTx(node::CoinbaseTx) {}
    void consumeUniValue(UniValue) {}
    void consumeBlockRef(interfaces::BlockRef) {}
    void initThreadMap() {}

    void callCallback(IpcFuzzCallback& callback, const CTransactionRef& tx, const CBlock& block)
    {
        assert(tx->Equals(*m_expected_transaction));
        assert(Equal(block, m_expected_block));
        callback.call(tx, block);
    }

    interfaces::BlockRef m_expected_block_ref;
    CBlock m_expected_block;
    CTransactionRef m_expected_transaction;
    std::vector<CTransactionRef> m_expected_transactions;
    node::BlockCreateOptions m_expected_create_options;
    node::BlockWaitOptions m_expected_wait_options;
    node::CoinbaseTx m_expected_coinbase_tx{};
    std::string m_expected_univalue;
};

#endif // BITCOIN_IPC_TEST_FUZZ_IPC_FUZZ_H

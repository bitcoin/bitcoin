// Copyright (c) 2024-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/spend.h>

#include <addresstype.h>
#include <policy/policy.h>
#include <test/fuzz/FuzzedDataProvider.h>
#include <test/fuzz/fuzz.h>
#include <test/fuzz/util.h>
#include <test/fuzz/util/wallet.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <test/util/time.h>
#include <util/check.h>
#include <util/result.h>
#include <util/time.h>
#include <validation.h>
#include <wallet/coincontrol.h>
#include <wallet/context.h>
#include <wallet/test/util.h>
#include <wallet/wallet.h>

#include <map>
#include <set>

using util::ToString;

namespace wallet {
namespace {
const TestingSetup* g_setup;
FuzzedWallet* g_wallet;

void initialize_setup()
{
    static const auto testing_setup = MakeNoLogFileContext<const TestingSetup>();
    g_setup = testing_setup.get();
    static FuzzedWallet fuzzed_wallet{
        *g_setup->m_node.chain,
        "fuzzed_wallet_a",
        "tprv8ZgxMBicQKsPd1QwsGgzfu2pcPYbBosZhJknqreRHgsWx32nNEhMjGQX2cgFL8n6wz9xdDYwLcs78N4nsCo32cxEX8RBtwGsEGgybLiQJfk",
    };
    g_wallet = &fuzzed_wallet;
}

FUZZ_TARGET(wallet_create_transaction, .init = initialize_setup)
{
    SeedRandomStateForTest(SeedRand::ZEROS);
    FuzzedDataProvider fuzzed_data_provider{buffer.data(), buffer.size()};
    FakeNodeClock clock{ConsumeTime(fuzzed_data_provider)};
    const auto& node = g_setup->m_node;
    Chainstate& chainstate{node.chainman->ActiveChainstate()};
    ArgsManager& args = *node.args;
    args.ForceSetArg("-dustrelayfee", ToString(fuzzed_data_provider.ConsumeIntegralInRange<CAmount>(0, MAX_MONEY)));
    FuzzedWallet& fuzzed_wallet{*g_wallet};
    struct ResetGuard {
        FuzzedWallet& w;
        int64_t before;
        ~ResetGuard()
        {
            assert(w.RangeTotal() == before);
            w.Reset();
        }
    } reset_guard{fuzzed_wallet, fuzzed_wallet.RangeTotal()};

    CCoinControl coin_control;
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_version = fuzzed_data_provider.ConsumeIntegral<unsigned int>();
    coin_control.m_avoid_partial_spends = fuzzed_data_provider.ConsumeBool();
    coin_control.m_include_unsafe_inputs = fuzzed_data_provider.ConsumeBool();
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_confirm_target = fuzzed_data_provider.ConsumeIntegralInRange<unsigned int>(0, 999'000);
    coin_control.destChange = fuzzed_data_provider.ConsumeBool() ? fuzzed_wallet.GetDestination(fuzzed_data_provider) : ConsumeTxDestination(fuzzed_data_provider);
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_change_type = fuzzed_data_provider.PickValueInArray(OUTPUT_TYPES);
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_feerate = CFeeRate(ConsumeMoney(fuzzed_data_provider, /*max=*/COIN));
    coin_control.m_allow_other_inputs = fuzzed_data_provider.ConsumeBool();
    coin_control.m_locktime = fuzzed_data_provider.ConsumeIntegral<unsigned int>();
    coin_control.fOverrideFeeRate = fuzzed_data_provider.ConsumeBool();

    int next_locktime{0};
    CAmount all_values{0};
    std::vector<COutPoint> wallet_outpoints;
    LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 10000) {
        CMutableTransaction tx;
        tx.nLockTime = next_locktime++;
        tx.vout.resize(1);
        CAmount n_value{ConsumeMoney(fuzzed_data_provider)};
        all_values += n_value;
        if (all_values > MAX_MONEY) return;
        tx.vout[0].nValue = n_value;
        tx.vout[0].scriptPubKey = GetScriptForDestination(fuzzed_wallet.GetDestination(fuzzed_data_provider));
        LOCK(fuzzed_wallet.wallet->cs_wallet);
        auto txid{tx.GetHash()};
        auto ret{fuzzed_wallet.wallet->mapWallet.emplace(std::piecewise_construct, std::forward_as_tuple(txid), std::forward_as_tuple(MakeTransactionRef(std::move(tx)), TxStateConfirmed{chainstate.m_chain.Tip()->GetBlockHash(), chainstate.m_chain.Height(), /*index=*/0}))};
        assert(ret.second);
        fuzzed_wallet.wallet->RefreshTXOsFromTx(ret.first->second);
        wallet_outpoints.emplace_back(txid, 0);
    }

    std::vector<CRecipient> recipients;
    LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 100) {
        CTxDestination destination;
        CallOneOf(
            fuzzed_data_provider,
            [&] {
                destination = fuzzed_wallet.GetDestination(fuzzed_data_provider);
            },
            [&] {
                CScript script;
                script << OP_RETURN;
                destination = CNoDestination{script};
            },
            [&] {
                destination = ConsumeTxDestination(fuzzed_data_provider);
            }
        );
        recipients.push_back({destination,
                              /*nAmount=*/ConsumeMoney(fuzzed_data_provider),
                              /*fSubtractFeeFromAmount=*/fuzzed_data_provider.ConsumeBool()});
    }

    std::optional<unsigned int> change_pos;
    if (fuzzed_data_provider.ConsumeBool()) change_pos = fuzzed_data_provider.ConsumeIntegral<unsigned int>();
    // Sometimes leave the locktime unset, so that anti-fee-sniping is reached.
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_locktime.reset();
    if (fuzzed_data_provider.ConsumeBool()) coin_control.m_minimum_locktime = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
    {
        LOCK(fuzzed_wallet.wallet->cs_wallet);
        // Each setup transaction pays one wallet output.
        assert(fuzzed_wallet.wallet->GetTXOs().size() == wallet_outpoints.size());
    }
    // Sometimes preselect inputs, as a user would with coin control.
    LIMITED_WHILE (!wallet_outpoints.empty() && fuzzed_data_provider.ConsumeBool(), 10) {
        const COutPoint& outpoint{PickValue(fuzzed_data_provider, wallet_outpoints)};
        if (fuzzed_data_provider.ConsumeBool()) {
            coin_control.Select(outpoint);
        } else {
            coin_control.UnSelect(outpoint);
        }
    }
    // Checks on a created transaction. `selected` holds the preselected inputs.
    const auto check_created{[&](const util::Result<CreatedTransactionResult>& res, const CCoinControl& selected) {
        if (!res) {
            // A failure is fine, but not one the wallet reports as its own bug.
            assert(!util::ErrorString(res).original.starts_with("Internal bug detected"));
            return;
        }
        const CTransaction& created{*res->tx};
        const size_t num_selected{selected.ListSelected().size()};
        assert(created.vin.size() >= num_selected);
        if (!selected.m_allow_other_inputs) assert(created.vin.size() == num_selected);
        std::set<COutPoint> seen;
        std::optional<unsigned int> last_pos;
        CAmount in_value{0};
        LOCK(fuzzed_wallet.wallet->cs_wallet);
        for (size_t i{0}; i < created.vin.size(); ++i) {
            const COutPoint& prevout{created.vin[i].prevout};
            // No input appears twice.
            assert(seen.insert(prevout).second);
            // Preselected inputs come first, in the order they were selected.
            const auto pos{selected.GetSelectionPos(prevout)};
            assert(pos.has_value() == (i < num_selected));
            if (pos) {
                assert(!last_pos || *last_pos < *pos);
                last_pos = pos;
            }
            const CWalletTx* wtx{fuzzed_wallet.wallet->GetWalletTx(prevout.hash)};
            assert(wtx && prevout.n < wtx->GetTx()->vout.size());
            in_value += wtx->GetTx()->vout[prevout.n].nValue;
        }
        // The inputs pay for the outputs and the reported fee.
        assert(in_value == created.GetValueOut() + res->fee);
        if (res->change_pos) {
            assert(*res->change_pos < created.vout.size());
            if (change_pos) assert(*res->change_pos == *change_pos);
        }
        // The recipients are paid in order, around the change output.
        assert(created.vout.size() == recipients.size() + (res->change_pos ? 1 : 0));
        for (size_t i{0}, r{0}; i < created.vout.size(); ++i) {
            if (res->change_pos && i == *res->change_pos) continue;
            const CRecipient& recipient{recipients.at(r++)};
            assert(created.vout[i].scriptPubKey == GetScriptForDestination(recipient.dest));
            if (!recipient.fSubtractFeeFromAmount) assert(created.vout[i].nValue == recipient.nAmount);
        }
    }};
    CallOneOf(
        fuzzed_data_provider,
        [&] {
            check_created(CreateTransaction(*fuzzed_wallet.wallet, recipients, change_pos, coin_control), coin_control);
        },
        [&] {
            // Inputs given in the transaction, as fundrawtransaction does. They
            // may repeat, and may not belong to the wallet.
            CMutableTransaction tx;
            tx.version = fuzzed_data_provider.ConsumeIntegralInRange<uint32_t>(TX_MIN_STANDARD_VERSION, TX_MAX_STANDARD_VERSION);
            tx.nLockTime = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
            LIMITED_WHILE (fuzzed_data_provider.ConsumeBool(), 10) {
                COutPoint outpoint;
                if (wallet_outpoints.empty() || fuzzed_data_provider.ConsumeBool()) {
                    outpoint = COutPoint{Txid::FromUint256(ConsumeUInt256(fuzzed_data_provider)), fuzzed_data_provider.ConsumeIntegral<uint32_t>()};
                } else {
                    outpoint = PickValue(fuzzed_data_provider, wallet_outpoints);
                }
                tx.vin.emplace_back(outpoint);
                tx.vin.back().nSequence = fuzzed_data_provider.ConsumeIntegral<uint32_t>();
            }
            const bool lock_unspents{fuzzed_data_provider.ConsumeBool()};
            // FundTransaction() selects the given inputs after any already selected.
            CCoinControl selected{coin_control};
            for (const CTxIn& txin : tx.vin) selected.Select(txin.prevout).SetSequence(txin.nSequence);
            const auto res{FundTransaction(*fuzzed_wallet.wallet, tx, recipients, change_pos, lock_unspents, coin_control)};
            check_created(res, selected);
            if (res) {
                // FundTransaction() keeps the version, the locktime and the sequence of each given input.
                assert(res->tx->version == tx.version && res->tx->nLockTime == tx.nLockTime);
                for (const CTxIn& txin : res->tx->vin) {
                    if (const auto sequence{selected.GetSequence(txin.prevout)}) assert(txin.nSequence == *sequence);
                }
            }
            {
                LOCK(fuzzed_wallet.wallet->cs_wallet);
                // Only lockUnspents locks coins, and only the inputs it spent.
                std::vector<COutPoint> locked;
                fuzzed_wallet.wallet->ListLockedCoins(locked);
                const bool locks{res && lock_unspents};
                assert(locked.size() == (locks ? res->tx->vin.size() : 0));
                if (locks) {
                    // ListCoins() does not skip locked coins, so each locked input with a value is listed, with that value.
                    std::map<COutPoint, CAmount> listed;
                    for (const auto& entry : ListCoins(*fuzzed_wallet.wallet)) {
                        for (const COutput& coin : entry.second) listed.emplace(coin.outpoint, coin.txout.nValue);
                    }
                    for (const CTxIn& txin : res->tx->vin) {
                        assert(fuzzed_wallet.wallet->IsLockedCoin(txin.prevout));
                        const CAmount value{fuzzed_wallet.wallet->GetWalletTx(txin.prevout.hash)->GetTx()->vout[txin.prevout.n].nValue};
                        const auto it{listed.find(txin.prevout)};
                        if (value > 0) assert(it != listed.end() && it->second == value);
                    }
                }
            }
        });
}
} // namespace
} // namespace wallet

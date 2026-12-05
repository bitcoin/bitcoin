// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/data/pqsb_mainnet.json.h>

#include <addresstype.h>
#include <arith_uint256.h>
#include <core_io.h>
#include <hash.h>
#include <key.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/pqsb.h>
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <test/util/json.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <ranges>
#include <set>
#include <utility>
#include <vector>

namespace {
pqsb::Lock RandomLock(FastRandomContext& rng, const pqsb::Params& params)
{
    pqsb::Lock lock{.params = params, .commitments = {}, .pubkey = GenerateRandomKey().GetPubKey()};
    for (uint32_t i{0}; i < params.commitments; ++i) lock.commitments.emplace_back(rng.randbytes<unsigned char>(uint160::size()));
    return lock;
}

int CountOps(const CScript& script)
{
    int ops{0};
    opcodetype opcode;
    for (auto it{script.begin()}; it != script.end();) {
        BOOST_REQUIRE(script.GetOp(it, opcode));
        if (opcode > OP_16) ++ops;
    }
    return ops;
}

bool Verify(const CMutableTransaction& mtx, const CTxOut& spent)
{
    const CTransaction tx{mtx};
    PrecomputedTransactionData txdata;
    txdata.Init(tx, std::vector<CTxOut>(tx.vin.size(), spent));
    return VerifyScript(tx.vin[0].scriptSig, spent.scriptPubKey, &tx.vin[0].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS,
                        TransactionSignatureChecker(&tx, 0, spent.nValue, txdata, MissingDataBehavior::ASSERT_FAIL));
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(pqsb_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(script_template)
{
    // The two layouts of table 1 of the paper use all of the operation limit.
    for (const auto& [params, size] : {std::pair{pqsb::Params{9, 4, 79, 56}, 1985U}, std::pair{pqsb::Params{8, 4, 110, 54}, 2629U}}) {
        BOOST_CHECK(params.IsValid());
        const pqsb::Lock lock{RandomLock(m_rng, params)};
        const CScript script{pqsb::BuildScript(lock)};
        BOOST_CHECK_EQUAL(script.size(), size);
        BOOST_CHECK_EQUAL(params.ScriptSize(), size);
        BOOST_CHECK_EQUAL(CountOps(script), MAX_OPS_PER_SCRIPT);
        BOOST_CHECK(pqsb::ParseScript(script) == lock);

        auto next{params};
        ++next.commitments;
        BOOST_CHECK(!next.IsValid());
    }

    // Without pins and with an odd number of unused commitments
    const pqsb::Params no_pins{10, 0, 89, 59};
    BOOST_CHECK(no_pins.IsValid());
    const pqsb::Lock lock{RandomLock(m_rng, no_pins)};
    const CScript script{pqsb::BuildScript(lock)};
    BOOST_CHECK_EQUAL(CountOps(script), MAX_OPS_PER_SCRIPT);
    BOOST_CHECK(pqsb::ParseScript(script) == lock);

    BOOST_CHECK(!(pqsb::Params{0, 0, 79, 59}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{9, 10, 79, 59}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{9, 4, 12, 59}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{9, 4, 79, 60}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{9, 4, 79, 28}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{13, 0, 79, 59}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{1, 0, 127, 59}.IsValid()));

    // Anything but the template is rejected.
    BOOST_CHECK(!pqsb::ParseScript(CScript{}));
    BOOST_CHECK(!pqsb::ParseScript(CScript{script.begin(), script.end() - 1}));
    BOOST_CHECK(!pqsb::ParseScript(CScript{script} << OP_CHECKSIG));
    CScript hybrid_key{script};
    hybrid_key[script.size() - 1 - CPubKey::COMPRESSED_SIZE] = 0x06;
    BOOST_CHECK(!pqsb::ParseScript(hybrid_key));
    const size_t pool_size{21 * no_pins.commitments};
    CScript extra_op{script};
    extra_op.insert(extra_op.begin() + pool_size, OP_NOP);
    BOOST_CHECK(!pqsb::ParseScript(extra_op));
    for (const auto& [from, to] : {std::pair{OP_PICK, OP_ROLL}, std::pair{OP_HASH160, OP_RIPEMD160}, std::pair{OP_CODESEPARATOR, OP_NOP}, std::pair{OP_2DROP, OP_DROP}}) {
        CScript mutated{script};
        *std::find(mutated.begin() + pool_size, mutated.end(), from) = to;
        BOOST_CHECK(!pqsb::ParseScript(mutated));
    }
}

BOOST_AUTO_TEST_CASE(mainnet_spend)
{
    const UniValue vector{read_json(json_tests::pqsb_mainnet)[1]};
    const auto script_pubkey{ParseHex(vector[0].get_str())};
    const CTxOut spent{vector[1].getInt<CAmount>(), CScript{script_pubkey.begin(), script_pubkey.end()}};
    CMutableTransaction mtx;
    BOOST_REQUIRE(DecodeHexTx(mtx, vector[2].get_str()));
    const CScriptWitness& witness{mtx.vin[0].scriptWitness};
    const CScript script{witness.back().begin(), witness.back().end()};
    BOOST_CHECK(spent.scriptPubKey == GetScriptForDestination(WitnessV0ScriptHash{script}));

    const auto lock{pqsb::ParseScript(script)};
    BOOST_REQUIRE(lock);
    BOOST_CHECK(lock->params == (pqsb::Params{9, 4, 79, 55}));
    BOOST_CHECK(pqsb::BuildScript(*lock) == script);
    BOOST_CHECK_EQUAL(witness.size(), lock->params.WitnessItems() + 1);
    BOOST_CHECK_LE(static_cast<int64_t>(GetSerializeSize(witness) - GetSerializeSize(script) - 1), lock->params.MaxWitnessSize());

    BOOST_CHECK(Verify(mtx, spent));
    --mtx.vout[0].nValue;
    BOOST_CHECK(!Verify(mtx, spent));
}

BOOST_AUTO_TEST_CASE(secret_key)
{
    const CKey seed{GenerateRandomKey()};
    const pqsb::Params params{9, 4, 79, 56};
    const pqsb::SecretKey key{params, seed};
    BOOST_CHECK(pqsb::SecretKey(params, seed).Commitments() == key.Commitments());
    BOOST_CHECK(pqsb::SecretKey(params, GenerateRandomKey()).Commitments() != key.Commitments());
    BOOST_CHECK_EQUAL(std::set(key.Commitments().begin(), key.Commitments().end()).size(), params.commitments);
    for (uint32_t i{0}; i < params.commitments; ++i) {
        const auto opening{key.Opening(i)};
        BOOST_CHECK(Hash160(opening) == key.Commitments()[i]);
        BOOST_CHECK(CheckSignatureEncoding({opening.begin(), opening.end()}, STANDARD_SCRIPT_VERIFY_FLAGS, nullptr));
    }

    // A short signature of the largest size must not fit two scalars, also with the most commitments.
    const arith_uint256 order{UintToArith256(uint256{"fffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141"})};
    const arith_uint256 reach{(arith_uint256{1} << 247) - arith_uint256{1}};
    for (const uint32_t commitments : {params.commitments, pqsb::MAX_COMMITMENTS}) {
        const pqsb::SecretKey spaced{{1, 0, commitments, pqsb::MAX_SIG_LEN}, seed};
        std::vector<arith_uint256> points;
        for (const arith_uint256& scalar : spaced.Scalars()) {
            points.push_back(scalar);
            points.emplace_back(order - scalar);
        }
        std::ranges::sort(points);
        for (size_t i{0}; i < points.size(); ++i) {
            const arith_uint256 gap{i == 0 ? points[0] + (order - points.back()) : points[i] - points[i - 1]};
            BOOST_CHECK(gap > reach + reach);
        }
    }
}

BOOST_AUTO_TEST_CASE(arrangements)
{
    // For every signature on small locks, compare the arrangement count with the number of orders of its
    // openings for which the interpreter accepts some choice of witness indexes and some order of its tags.
    for (const pqsb::Params& params : {pqsb::Params{3, 2, 6, 59}, pqsb::Params{3, 2, 8, 59}, pqsb::Params{3, 3, 8, 59}, pqsb::Params{3, 1, 6, 59}, pqsb::Params{3, 0, 4, 59}}) {
        pqsb::Lock lock{.params = params, .commitments = {}, .pubkey = GenerateRandomKey().GetPubKey()};
        std::vector<std::vector<unsigned char>> openings, tags;
        for (uint32_t i{0}; i < params.commitments; ++i) {
            openings.push_back(m_rng.randbytes<unsigned char>(60));
            tags.push_back(ToByteVector((HashWriter{} << std::span{openings.back()}).GetSHA256()));
            lock.commitments.push_back(Hash160(openings.back()));
        }
        // The script up to the signature checks, which take 15 bytes per position.
        const CScript script{pqsb::BuildScript(lock)};
        const CScript selection_script{script.begin(), script.end() - 15 * params.positions - 35};
        uint64_t choices{1};
        for (uint32_t i{0}; i < params.positions; ++i) choices *= params.commitments;

        const auto accepts{[&](const std::vector<uint32_t>& order, std::vector<uint32_t> pins) {
            std::ranges::sort(pins);
            do {
                for (uint64_t choice{0}; choice < choices; ++choice) {
                    // The groups of all positions from the top of the stack, each with a place for a tag.
                    std::vector<std::vector<unsigned char>> groups;
                    uint64_t indexes{choice};
                    for (uint32_t i{0}; i < params.positions; ++i) {
                        const unsigned char id{static_cast<unsigned char>(i)};
                        groups.push_back(CScriptNum::serialize(indexes % params.commitments));
                        groups.push_back({'B', id});
                        groups.push_back(openings[order[i]]);
                        groups.push_back({'A', id});
                        groups.push_back({'T', id});
                        groups.push_back(i < params.pins ? tags[pins[i]] : std::vector<unsigned char>{});
                        indexes /= params.commitments;
                    }
                    std::vector<std::vector<unsigned char>> stack{{0}}, expected{{0}};
                    for (const size_t i : std::views::iota(size_t{0}, groups.size()) | std::views::reverse) {
                        const bool tag{i % 6 == 5}, index{i % 6 == 0};
                        if (!tag || i / 6 < params.pins) stack.push_back(groups[i]);
                        if (!tag && !index) expected.push_back(groups[i]);
                    }
                    if (EvalScript(stack, selection_script, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker{}, SigVersion::WITNESS_V0) && stack == expected) return true;
                }
            } while (std::ranges::next_permutation(pins).found);
            return false;
        }};

        uint64_t signatures{0}, with_extra_arrangements{0};
        for (uint64_t choice{0}; choice < choices; ++choice) {
            std::vector<uint32_t> opened;
            for (uint64_t rest{choice}; opened.size() < params.positions; rest /= params.commitments) opened.push_back(rest % params.commitments);
            const auto selection{pqsb::Select(params, opened)};
            if (!selection) continue;
            ++signatures;
            uint64_t accepted{0};
            std::vector<uint32_t> order{opened};
            std::ranges::sort(order);
            do {
                accepted += accepts(order, selection->pins);
            } while (std::ranges::next_permutation(order).found);
            BOOST_CHECK_EQUAL(pqsb::CountArrangements(params, opened, selection->pins), accepted);
            with_extra_arrangements += accepted > params.MaxArrangements();
        }
        BOOST_CHECK_GT(signatures, 0U);
        BOOST_CHECK_EQUAL(with_extra_arrangements > 0, params.pins > 1);
    }
}

BOOST_AUTO_TEST_CASE(sign)
{
    const CKey cosigner{GenerateRandomKey()}, seed{GenerateRandomKey()};
    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 1});
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 0}, CScript{}, CTxIn::MAX_SEQUENCE_NONFINAL);
    mtx.vout.emplace_back(COIN - 1000, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
    const CMutableTransaction unsigned_tx{mtx};
    const auto spent_by{[&](const pqsb::SecretKey& key) {
        return CTxOut{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({key.GetParams(), key.Commitments(), cosigner.GetPubKey()})})};
    }};

    for (const pqsb::Params& params : {pqsb::Params{9, 4, 79, 59}, pqsb::Params{9, 4, 79, 58}, pqsb::Params{8, 4, 110, 59}, pqsb::Params{10, 0, 89, 59}}) {
        const pqsb::SecretKey key{params, seed};
        const CTxOut spent{spent_by(key)};
        const bool output_nonce{m_rng.randbool()};
        mtx = unsigned_tx;
        if (output_nonce) mtx.vout.emplace_back(0, pqsb::NonceScript());
        BOOST_REQUIRE(pqsb::Sign(key, cosigner, mtx, 0, spent, {.threads = 2, .output_nonce = output_nonce}));
        if (output_nonce) {
            BOOST_CHECK(mtx.vout.back().scriptPubKey != pqsb::NonceScript());
            BOOST_CHECK(mtx.nLockTime == 0 && mtx.vin[0].nSequence == CTxIn::SEQUENCE_FINAL);
        } else {
            BOOST_CHECK(mtx.nLockTime >= LOCKTIME_THRESHOLD && mtx.nLockTime < LOCKTIME_THRESHOLD + (1U << pqsb::NONCE_LOCKTIME_BITS));
            BOOST_CHECK(mtx.vin[0].nSequence >= CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG && mtx.vin[0].nSequence < CTxIn::SEQUENCE_FINAL);
            BOOST_CHECK(mtx.vout == unsigned_tx.vout);
        }
        BOOST_CHECK(mtx.vin[1].nSequence == CTxIn::MAX_SEQUENCE_NONFINAL);
        BOOST_CHECK(Verify(mtx, spent));

        const CScriptWitness& witness{mtx.vin[0].scriptWitness};
        BOOST_CHECK_EQUAL(witness.size(), params.WitnessItems() + 1);
        BOOST_CHECK_LE(static_cast<int64_t>(GetSerializeSize(witness) - GetSerializeSize(CScript{witness.back().begin(), witness.back().end()}) - 1), params.MaxWitnessSize());
        BOOST_CHECK(std::ranges::all_of(witness.ToVectors() | std::views::take(params.WitnessItems()), [](const auto& item) { return item.size() <= MAX_STANDARD_P2WSH_STACK_ITEM_SIZE; }));

        // The signature is for one transaction only.
        --mtx.vout[0].nValue;
        BOOST_CHECK(!Verify(mtx, spent));
    }

    const pqsb::SecretKey hard{{9, 4, 79, pqsb::MIN_SIG_LEN}, seed};
    mtx = unsigned_tx;
    BOOST_CHECK(!pqsb::Sign(hard, cosigner, mtx, 0, spent_by(hard), {.threads = 2, .interrupted = [](uint64_t) { return true; }}));
    BOOST_CHECK(mtx.vin[0].scriptWitness.empty() && mtx.nLockTime == 0 && mtx.vin[0].nSequence == CTxIn::SEQUENCE_FINAL);
}

BOOST_AUTO_TEST_SUITE_END()

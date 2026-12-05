// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/data/pqsb_mainnet.json.h>

#include <addresstype.h>
#include <core_io.h>
#include <key.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/pqsb.h>
#include <script/script.h>
#include <test/util/json.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <span>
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
    // The lock of the paper uses all of the operation limit.
    const pqsb::Params params{pqsb::MAX_COMMITMENTS, 56};
    BOOST_CHECK(params.IsValid());
    const pqsb::Lock lock{RandomLock(m_rng, params)};
    const CScript script{pqsb::BuildScript(lock)};
    BOOST_CHECK_EQUAL(script.size(), 2686U);
    BOOST_CHECK_EQUAL(params.ScriptSize(), 2686U);
    BOOST_CHECK_EQUAL(CountOps(script), MAX_OPS_PER_SCRIPT);
    BOOST_CHECK(pqsb::ParseScript(script) == lock);

    // What follows the commitments, as appendix D of the paper lists it: a pin before its positions.
    const size_t pool_size{21 * params.commitments};
    CScript selection;
    selection << 143 << OP_ROLL << 119 << OP_ROLL << 115 << OP_ROLL << OP_3DUP << OP_SUB << OP_SUB << OP_ROLL << 155 << OP_ROLL << OP_RIPEMD160 << OP_EQUALVERIFY
              << OP_ROLL << 115 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << OP_ROLL << 117 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << 134 << OP_ROLL << 120 << OP_ROLL << OP_2DUP << OP_SUB << OP_ABS << OP_ROLL << 149 << OP_ROLL << OP_RIPEMD160 << OP_EQUALVERIFY
              << OP_ROLL << 120 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << 127 << OP_ROLL << 123 << OP_ROLL << OP_2DUP << OP_SUB << OP_ABS << OP_ROLL << 145 << OP_ROLL << OP_RIPEMD160 << OP_EQUALVERIFY
              << OP_ROLL << 123 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << OP_ROLL << 125 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << OP_ROLL << 127 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << OP_ROLL << 129 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY
              << 131 << OP_ROLL << OP_ROLL << 132 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY;
    BOOST_CHECK(std::ranges::equal(selection, std::span{script}.subspan(pool_size, selection.size())));

    // A small pool with an odd number of unused commitments
    const pqsb::Lock small{RandomLock(m_rng, {14, 59})};
    BOOST_CHECK(pqsb::ParseScript(pqsb::BuildScript(small)) == small);

    BOOST_CHECK(!(pqsb::Params{pqsb::MAX_COMMITMENTS + 1, 56}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{pqsb::POSITIONS + pqsb::PINS - 1, 59}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{pqsb::MAX_COMMITMENTS, 60}.IsValid()));
    BOOST_CHECK(!(pqsb::Params{pqsb::MAX_COMMITMENTS, 28}.IsValid()));

    // Anything but the template is rejected.
    BOOST_CHECK(!pqsb::ParseScript(CScript{}));
    BOOST_CHECK(!pqsb::ParseScript(CScript{script.begin(), script.end() - 1}));
    BOOST_CHECK(!pqsb::ParseScript(CScript{script} << OP_CHECKSIG));
    CScript hybrid_key{script};
    hybrid_key[script.size() - 1 - CPubKey::COMPRESSED_SIZE] = 0x06;
    BOOST_CHECK(!pqsb::ParseScript(hybrid_key));
    CScript extra_op{script};
    extra_op.insert(extra_op.begin() + pool_size, OP_NOP);
    BOOST_CHECK(!pqsb::ParseScript(extra_op));
    for (const auto& [from, to] : {std::pair{OP_PICK, OP_ROLL}, std::pair{OP_HASH160, OP_RIPEMD160}, std::pair{OP_CODESEPARATOR, OP_NOP}, std::pair{OP_2DROP, OP_DROP},
                                   std::pair{OP_3DUP, OP_2DUP}, std::pair{OP_SUB, OP_ADD}, std::pair{OP_ABS, OP_NEGATE}}) {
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
    BOOST_CHECK(lock->params == (pqsb::Params{pqsb::MAX_COMMITMENTS, 55}));
    BOOST_CHECK(pqsb::BuildScript(*lock) == script);
    BOOST_CHECK_EQUAL(witness.size(), pqsb::WITNESS_ITEMS + 1);
    BOOST_CHECK_LE(static_cast<int64_t>(GetSerializeSize(witness) - GetSerializeSize(script) - 1), lock->params.MaxWitnessSize());

    BOOST_CHECK(Verify(mtx, spent));
    --mtx.vout[0].nValue;
    BOOST_CHECK(!Verify(mtx, spent));
}

BOOST_AUTO_TEST_SUITE_END()

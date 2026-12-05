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

BOOST_AUTO_TEST_SUITE_END()

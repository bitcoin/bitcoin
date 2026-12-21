// Copyright (c) 2026 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying file COPYING.
//
// ANCHOA anchors: recognition, relay budget and the shipped vectors.
// See doc/anchoa.md and doc/anchoa-security.md.

#include <test/data/anchor_vectors.json.h>

#include <policy/policy.h>
#include <script/script.h>
#include <script/solver.h>
#include <test/util/json.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>

#include <univalue.h>
#include <boost/test/unit_test.hpp>

namespace {

constexpr uint32_t ANCHOA_M{35'791'291};          // 1 + 2*3^2*5*17*149*157
constexpr uint32_t ANCHOA_DELTA{11'958'875};      // n_secp256k1 mod m
constexpr uint32_t ANCHOA_TARGET{1'085'697'605};  // DELTA + 30*m

CScript AnchorMeta()
{
    std::vector<unsigned char> meta;
    const char beacon[7]{ 'A', 'N', 'C', 'H', 'O', 'A', '1' };
    meta.insert(meta.end(), beacon, beacon + 7);
    for (const uint32_t v : { ANCHOA_M, ANCHOA_DELTA, ANCHOA_TARGET }) {
        meta.push_back(v & 0xff);
        meta.push_back((v >> 8) & 0xff);
        meta.push_back((v >> 16) & 0xff);
        meta.push_back((v >> 24) & 0xff);
    }
    return CScript(meta.begin(), meta.end());
}

CScript AnchorTail() { return CScript() << OP_CHECKSEQUENCEVERIFY << OP_1; }

int AnchorOpCount(const CScript& script)
{
    int n = 0;
    CScript::const_iterator pc = script.begin();
    opcodetype opcode;
    std::vector<unsigned char> data;
    while (pc != script.end()) {
        if (!script.GetOp(pc, opcode, data)) break;
        if (opcode > OP_16) ++n;
    }
    return n;
}

UniValue Vectors()
{
    static const UniValue v = read_json(json_tests::anchor_vectors);
    return v;
}

BOOST_FIXTURE_TEST_SUITE(anchoa_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(anchoa_recognition)
{
    std::vector<unsigned char> solutions;

    const CScript good = AnchorMeta() << OP_1 << OP_IF << OP_ADD << OP_ENDIF << AnchorTail();
    BOOST_CHECK_EQUAL(Solver(good, solutions), TxoutType::ANCHOA_ANCHOR);
    BOOST_CHECK(solutions.empty());                       // nothing to solve for
    BOOST_CHECK_EQUAL(GetTxnOutputType(TxoutType::ANCHOA_ANCHOR), "anchoa_anchor");

    // beacon missing
    BOOST_CHECK_EQUAL(Solver(CScript() << std::vector<unsigned char>(12, 7) << AnchorTail(), solutions),
                      TxoutType::NONSTANDARD);
    // constant push wrong width
    BOOST_CHECK_EQUAL(Solver(AnchorMeta() << std::vector<unsigned char>(11, 1) << AnchorTail(), solutions),
                      TxoutType::NONSTANDARD);
    // wrong constants
    BOOST_CHECK_EQUAL(Solver(AnchorMeta() << std::vector<unsigned char>(12, 9) << AnchorTail(), solutions),
                      TxoutType::NONSTANDARD);
    // tail variants
    BOOST_CHECK_EQUAL(Solver(AnchorMeta() << OP_0, solutions), TxoutType::NONSTANDARD);
    BOOST_CHECK_EQUAL(Solver(AnchorMeta() << OP_CHECKSEQUENCEVERIFY, solutions), TxoutType::NONSTANDARD);

    // controls keep their classification
    BOOST_CHECK_EQUAL(Solver(GetScriptForPubKeyHash(PKHash()), solutions), TxoutType::PUBKEYHASH);
}

BOOST_AUTO_TEST_CASE(anchoa_budget_constants)
{
    BOOST_CHECK_EQUAL(MAX_ANCHOA_ANCHOR_SCRIPT_SIZE, 4096u);
    BOOST_CHECK_EQUAL(MAX_ANCHOA_ANCHORS_PER_TX, 8u);
    BOOST_CHECK_LE(MAX_ANCHOA_ANCHOR_SCRIPT_SIZE, MAX_SCRIPT_SIZE);
    BOOST_CHECK_EQUAL(MAX_OPS_PER_SCRIPT, 201);
}

BOOST_AUTO_TEST_CASE(anchoa_shipped_scripts)
{
    const UniValue v = Vectors();
    const UniValue anchors = v["anchors"].get_array();
    BOOST_CHECK_EQUAL(anchors.size(), 4u);
    for (const UniValue& a : anchors.getValues()) {
        const CScript spk(ParseHex(a["script_hex"].get_str()));
        BOOST_CHECK_EQUAL(spk.size(), (unsigned int)a["bytes"].get_int());
        BOOST_CHECK_EQUAL(AnchorOpCount(spk), a["opcodes"].get_int());
        BOOST_CHECK_LE(spk.size(), MAX_ANCHOA_ANCHOR_SCRIPT_SIZE);
        BOOST_CHECK_LE(a["opcodes"].get_int(), MAX_OPS_PER_SCRIPT);
        std::vector<unsigned char> solutions;
        BOOST_CHECK_EQUAL(Solver(spk, solutions), TxoutType::ANCHOA_ANCHOR);
        // r + s + z == DELTA + 30*m, the seal
        BOOST_CHECK_EQUAL((uint32_t)a["r"].get_int() + (uint32_t)a["s"].get_int() + (uint32_t)a["z"].get_int(),
                          ANCHOA_TARGET);
    }
}

BOOST_AUTO_TEST_CASE(anchoa_scriptsig_is_signature_free)
{
    const UniValue v = Vectors();
    for (const UniValue& a : v["anchors"].get_array().getValues()) {
        const CScript ssig(ParseHex(a["scriptsig_hex"].get_str()));
        BOOST_CHECK(ssig.IsPushOnly());                   // four pushes, no signature
        BOOST_CHECK_EQUAL(ssig.size(), 16u);
    }
}

BOOST_AUTO_TEST_CASE(anchoa_transactions)
{
    const UniValue v = Vectors();
    const UniValue f = v["transactions"]["funding_synthetic"];
    BOOST_CHECK_EQUAL(f["anchors"].get_int(), 4);
    BOOST_CHECK_EQUAL(f["sigops"].get_int(), 0);
    BOOST_CHECK_LE(f["size"].get_int(), MAX_STANDARD_TX_WEIGHT / WITNESS_SCALE_FACTOR);
    const UniValue s = v["transactions"]["spending"];
    BOOST_CHECK_EQUAL(s["inputs"].get_int(), 4);
    BOOST_CHECK_EQUAL(s["sigops"].get_int(), 0);
    BOOST_CHECK(s["signature_free"].get_bool());
    // Core 27.1 mined both (regtest, -acceptnonstdtxn standing in for the policy)
    BOOST_CHECK(v["core_validated"]["testmempool_accept"].get_bool());
}

BOOST_AUTO_TEST_SUITE_END()

} // namespace

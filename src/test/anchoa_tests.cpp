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

using solutions_t = std::vector<std::vector<unsigned char>>;

CScript FromBytes(const std::vector<unsigned char>& b) { return CScript(b.begin(), b.end()); }

CScript FromHex(const std::string& hex)
{
    const std::vector<unsigned char> b(ParseHex(hex));
    return FromBytes(b);
}

CScript Concat(const CScript& a, const CScript& b)
{
    std::vector<unsigned char> out(a.begin(), a.end());
    out.insert(out.end(), b.begin(), b.end());
    return FromBytes(out);
}

/** beacon || m || DELTA || TARGET, each 32-bit word little-endian */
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
    meta.insert(meta.begin(), static_cast<unsigned char>(meta.size()));   // direct push
    return FromBytes(meta);
}

/** <8> OP_CHECKSEQUENCEVERIFY OP_1 */
CScript AnchorTail()
{
    const std::vector<unsigned char> tail{ OP_8, OP_CHECKSEQUENCEVERIFY, OP_1 };
    return FromBytes(tail);
}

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
    static UniValue v;
    static bool loaded = false;
    if (!loaded) { assert(v.read(json_tests::anchor_vectors)); loaded = true; }
    return v;
}

BOOST_FIXTURE_TEST_SUITE(anchoa_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(anchoa_recognition)
{
    solutions_t solutions;

    // meta + a ladder-ish middle + tail
    const std::vector<unsigned char> middle{ OP_1, OP_IF, OP_ADD, OP_ENDIF };
    const CScript good = Concat(Concat(AnchorMeta(), FromBytes(middle)), AnchorTail());
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(good, solutions)),
                      static_cast<int>(TxoutType::ANCHOA_ANCHOR));
    BOOST_CHECK(solutions.empty());                        // nothing to solve for
    BOOST_CHECK_EQUAL(GetTxnOutputType(TxoutType::ANCHOA_ANCHOR), "anchoa_anchor");

    // beacon missing
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(Concat(FromBytes(std::vector<unsigned char>(12, 7)), AnchorTail()), solutions)),
                      static_cast<int>(TxoutType::NONSTANDARD));
    // constant push wrong width
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(Concat(AnchorMeta(), FromBytes(std::vector<unsigned char>(11, 1))), solutions)),
                      static_cast<int>(TxoutType::NONSTANDARD));
    // wrong constants
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(Concat(AnchorMeta(), FromBytes(std::vector<unsigned char>(12, 9))), solutions)),
                      static_cast<int>(TxoutType::NONSTANDARD));
    // tail variants
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(Concat(AnchorMeta(), FromBytes(std::vector<unsigned char>{ OP_0 })), solutions)),
                      static_cast<int>(TxoutType::NONSTANDARD));
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(Concat(AnchorMeta(), FromBytes(std::vector<unsigned char>{ OP_CHECKSEQUENCEVERIFY })), solutions)),
                      static_cast<int>(TxoutType::NONSTANDARD));

    // control: P2PKH keeps its classification
    std::vector<unsigned char> pkh{ OP_DUP, OP_HASH160, 20 };
    pkh.insert(pkh.end(), 20, 0xab);
    pkh.insert(pkh.end(), { OP_EQUALVERIFY, OP_CHECKSIG });
    BOOST_CHECK_EQUAL(static_cast<int>(Solver(FromBytes(pkh), solutions)),
                      static_cast<int>(TxoutType::PUBKEYHASH));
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
        const CScript spk = FromHex(a["script_hex"].get_str());
        BOOST_CHECK_EQUAL(spk.size(), (size_t)a["bytes"].getInt<int64_t>());
        BOOST_CHECK_EQUAL(AnchorOpCount(spk), (int)a["opcodes"].getInt<int64_t>());
        BOOST_CHECK_LE(spk.size(), MAX_ANCHOA_ANCHOR_SCRIPT_SIZE);
        BOOST_CHECK_LE(a["opcodes"].getInt<int64_t>(), MAX_OPS_PER_SCRIPT);
        solutions_t solutions;
        BOOST_CHECK_EQUAL(static_cast<int>(Solver(spk, solutions)),
                      static_cast<int>(TxoutType::ANCHOA_ANCHOR));
        // the seal: r + s + z == DELTA + 30*m
        BOOST_CHECK_EQUAL((uint32_t)a["r"].getInt<int64_t>() + (uint32_t)a["s"].getInt<int64_t>() + (uint32_t)a["z"].getInt<int64_t>(),
                          ANCHOA_TARGET);
    }
}

BOOST_AUTO_TEST_CASE(anchoa_scriptsig_is_signature_free)
{
    const UniValue v = Vectors();
    for (const UniValue& a : v["anchors"].get_array().getValues()) {
        const CScript ssig = FromHex(a["scriptsig_hex"].get_str());
        BOOST_CHECK(ssig.IsPushOnly());                    // four pushes, no signature
        BOOST_CHECK_EQUAL(ssig.size(), 16u);
    }
}

BOOST_AUTO_TEST_CASE(anchoa_transactions)
{
    const UniValue v = Vectors();
    const UniValue& f = v["transactions"]["funding_synthetic"];
    BOOST_CHECK_EQUAL(f["anchors"].getInt<int64_t>(), 4);
    BOOST_CHECK_EQUAL(f["sigops"].getInt<int64_t>(), 0);
    const UniValue& s = v["transactions"]["spending"];
    BOOST_CHECK_EQUAL(s["inputs"].getInt<int64_t>(), 4);
    BOOST_CHECK_EQUAL(s["sigops"].getInt<int64_t>(), 0);
    BOOST_CHECK(s["signature_free"].get_bool());
    // Core 27.1 mined both (regtest, -acceptnonstdtxn standing in for the policy)
    BOOST_CHECK(v["core_validated"]["testmempool_accept"].get_bool());
}

BOOST_AUTO_TEST_SUITE_END()

} // namespace

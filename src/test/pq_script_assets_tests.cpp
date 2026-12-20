// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/script_error.h>
#include <script/sigcache.h>
#include <streams.h>
#include <test/data/pq_script_assets.json.h>
#include <test/util/json.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>
#include <univalue.h>

#include <string>
#include <vector>

script_verify_flags ParseScriptFlags(std::string strFlags);

namespace {

/** Flags whose presence changes these spends. The others are always as the entry lists them. */
constexpr script_verify_flags VARIED{SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_TAPROOT |
                                     SCRIPT_VERIFY_P2MR | SCRIPT_VERIFY_CHECKSHRINCS |
                                     SCRIPT_VERIFY_P521};

/** Every combination of the VARIED flags that a chain can have. */
std::vector<script_verify_flags> VariedCombinations()
{
    const script_verify_flags bits[]{SCRIPT_VERIFY_P2SH, SCRIPT_VERIFY_WITNESS, SCRIPT_VERIFY_TAPROOT,
                                     SCRIPT_VERIFY_P2MR, SCRIPT_VERIFY_CHECKSHRINCS,
                                     SCRIPT_VERIFY_P521};
    std::vector<script_verify_flags> ret;
    for (unsigned i = 0; i < (1u << std::size(bits)); ++i) {
        script_verify_flags f{SCRIPT_VERIFY_NONE};
        for (size_t b = 0; b < std::size(bits); ++b) {
            if (i & (1u << b)) f |= bits[b];
        }
        if ((f & SCRIPT_VERIFY_WITNESS) && !(f & SCRIPT_VERIFY_P2SH)) continue;
        if ((f & SCRIPT_VERIFY_TAPROOT) && !(f & SCRIPT_VERIFY_WITNESS)) continue;
        if ((f & SCRIPT_VERIFY_P2MR) && !(f & SCRIPT_VERIFY_WITNESS)) continue;
        ret.push_back(f);
    }
    return ret;
}

bool Verify(const UniValue& spend, CMutableTransaction mtx, const std::vector<CTxOut>& prevouts, size_t idx,
            script_verify_flags flags, SignatureCache& cache, ScriptError& err)
{
    mtx.vin[idx].scriptSig = CScript{};
    const auto script_sig{ParseHex(spend["scriptSig"].get_str())};
    mtx.vin[idx].scriptSig = CScript(script_sig.begin(), script_sig.end());
    std::vector<std::vector<unsigned char>> stack;
    for (const UniValue& item : spend["witness"].getValues()) stack.push_back(ParseHex(item.get_str()));
    mtx.vin[idx].scriptWitness = CScriptWitness{stack};
    const CTransaction tx{mtx};
    PrecomputedTransactionData txdata;
    txdata.Init(tx, std::vector<CTxOut>(prevouts));
    CachingTransactionSignatureChecker checker{&tx, static_cast<unsigned>(idx), prevouts[idx].nValue, /*storeIn=*/false, cache, txdata};
    return VerifyScript(tx.vin[idx].scriptSig, prevouts[idx].scriptPubKey, &tx.vin[idx].scriptWitness, flags, checker, &err);
}

} // namespace

BOOST_AUTO_TEST_SUITE(pq_script_assets_tests)

/**
 * Spends of P2TR and P2MR outputs under the deployments of this branch, as its feature_*.py
 * tests make them with --dumpassets. A valid spend stays valid under every subset
 * of its flags (each rule is a soft fork); an invalid one fails under every superset, with
 * the listed error under its own flags.
 */
BOOST_AUTO_TEST_CASE(pq_script_assets)
{
    SignatureCache cache{DEFAULT_SIGNATURE_CACHE_BYTES};
    const auto combinations{VariedCombinations()};
    const UniValue tests{read_json(json_tests::pq_script_assets)};
    BOOST_REQUIRE(tests.size() > 0);
    for (const UniValue& test : tests.getValues()) {
        const std::string comment{test["comment"].get_str()};
        CMutableTransaction mtx;
        SpanReader{ParseHex(test["tx"].get_str())} >> TX_NO_WITNESS(mtx);
        std::vector<CTxOut> prevouts;
        for (const UniValue& p : test["prevouts"].getValues()) {
            CTxOut txout;
            SpanReader{ParseHex(p.get_str())} >> txout;
            prevouts.push_back(txout);
        }
        BOOST_REQUIRE_EQUAL(prevouts.size(), mtx.vin.size());
        const size_t idx{static_cast<size_t>(test["index"].getInt<int64_t>())};
        const script_verify_flags test_flags{ParseScriptFlags(test["flags"].get_str())};
        const bool success{test.exists("success")};
        const UniValue& spend{success ? test["success"] : test["failure"]};

        ScriptError err;
        const bool own{Verify(spend, mtx, prevouts, idx, test_flags, cache, err)};
        BOOST_CHECK_MESSAGE(own == success, comment);
        if (!success) {
            BOOST_CHECK_MESSAGE(ScriptErrorString(err) == test["error"].get_str(),
                                comment + ": " + ScriptErrorString(err));
            // "requires" names every deployment whose rules make the spend fail: without the
            // others it fails the same way, so an implementation of only those can check it.
            script_verify_flags required{SCRIPT_VERIFY_NONE};
            for (const UniValue& name : test["requires"].getValues()) required |= ParseScriptFlags(name.get_str());
            const script_verify_flags deployments{SCRIPT_VERIFY_P2MR | SCRIPT_VERIFY_CHECKSHRINCS | SCRIPT_VERIFY_P521};
            BOOST_CHECK_MESSAGE(!Verify(spend, mtx, prevouts, idx, test_flags & ~(deployments & ~required), cache, err), comment + " (only required deployments)");
            BOOST_CHECK_MESSAGE(ScriptErrorString(err) == test["error"].get_str(),
                                comment + " (only required deployments): " + ScriptErrorString(err));
        }
        for (const script_verify_flags varied : combinations) {
            const script_verify_flags flags{(test_flags & ~VARIED) | varied};
            if (success && (flags & test_flags) == flags) {
                BOOST_CHECK_MESSAGE(Verify(spend, mtx, prevouts, idx, flags, cache, err), comment + " (subset of flags)");
            }
            if (!success && (flags & test_flags) == test_flags) {
                BOOST_CHECK_MESSAGE(!Verify(spend, mtx, prevouts, idx, flags, cache, err), comment + " (superset of flags)");
            }
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()

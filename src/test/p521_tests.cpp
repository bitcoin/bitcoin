// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/p521.h>

#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/sigcache.h>
#include <secp521r1.h>
#include <secp521r1_schnorrsig.h>
#include <test/data/p521_schnorr_vectors.json.h>
#include <test/util/json.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <span>
#include <string>
#include <vector>

namespace {
struct P521Vector {
    std::vector<unsigned char> pubkey, msg, sig;
    bool valid;
    std::string comment;
};

std::vector<P521Vector> ReadVectors()
{
    std::vector<P521Vector> out;
    const UniValue vectors{read_json(json_tests::p521_schnorr_vectors)};
    for (const UniValue& v : vectors.getValues()) {
        out.push_back({ParseHex(v["pubkey"].get_str()), ParseHex(v["msg"].get_str()), ParseHex(v["sig"].get_str()),
                       v["valid"].get_bool(), v["comment"].get_str()});
    }
    return out;
}

uint256 Msg32(std::span<const unsigned char> msg)
{
    uint256 out;
    std::copy(msg.begin(), msg.end(), out.begin());
    return out;
}
} // namespace

BOOST_FIXTURE_TEST_SUITE(p521_tests, BasicTestingSetup)

// Every bip-p521-schnorr test vector (bip-p521-schnorr/test-vectors.csv), messages of any length,
// through the library's parser and verifier as P521Verify calls them, with the 66-byte key.
BOOST_AUTO_TEST_CASE(library_vectors)
{
    secp521r1_selftest(); // as P521Verify does before it uses the static context
    size_t rows{0}, valid{0};
    for (const P521Vector& v : ReadVectors()) {
        ++rows;
        secp521r1_pubkey pk;
        const bool ok{v.pubkey.size() == 66 && v.sig.size() == 132 &&
                      secp521r1_ec_pubkey_parse(secp521r1_context_static, &pk, v.pubkey.data(), v.pubkey.size()) &&
                      secp521r1_schnorrsig_verify(secp521r1_context_static, v.sig.data(), v.msg.data(), v.msg.size(), &pk)};
        BOOST_CHECK_MESSAGE(ok == v.valid, v.comment);
        valid += v.valid;
    }
    BOOST_CHECK_EQUAL(rows, 19U);
    BOOST_CHECK_EQUAL(valid, 5U);
    // x = 0 is a point on P-521: both of its 66-byte encodings are keys.
    for (const unsigned char top : {0x00, 0x80}) {
        std::vector<unsigned char> zero(66, 0);
        zero[0] = top;
        secp521r1_pubkey pk;
        BOOST_CHECK(secp521r1_ec_pubkey_parse(secp521r1_context_static, &pk, zero.data(), zero.size()));
    }
}

// The vectors with 32-byte messages, the only messages P521Verify signs for, through P521Verify.
BOOST_AUTO_TEST_CASE(bip_vectors)
{
    size_t valid{0}, msg32{0};
    for (const P521Vector& v : ReadVectors()) {
        if (v.msg.size() != 32) continue;
        ++msg32;
        const uint256 msg{Msg32(v.msg)};
        BOOST_CHECK_MESSAGE(P521Verify(v.sig, v.pubkey, msg) == v.valid, v.comment);
        if (!v.valid) continue;
        ++valid;
        // A change to the signature, key or message fails.
        for (size_t pos = 0; pos < v.sig.size(); ++pos) {
            auto bad{v.sig};
            bad[pos] ^= 1 << (pos % 8);
            BOOST_CHECK_MESSAGE(!P521Verify(bad, v.pubkey, msg), v.comment << ", signature byte " << pos);
        }
        auto other_key{v.pubkey};
        other_key[0] ^= 0x80; // the other y
        BOOST_CHECK(!P521Verify(v.sig, other_key, msg));
        uint256 other_msg{msg};
        other_msg.begin()[31] ^= 1;
        BOOST_CHECK(!P521Verify(v.sig, v.pubkey, other_msg));
        // Only a 66-byte key and a 132-byte signature: shorter or longer fail.
        auto longer{v.sig};
        longer.push_back(0);
        BOOST_CHECK(!P521Verify(longer, v.pubkey, msg));
        BOOST_CHECK(!P521Verify(std::span{v.sig}.first(v.sig.size() - 1), v.pubkey, msg));
        BOOST_CHECK(!P521Verify(v.sig, std::span{v.pubkey}.first(v.pubkey.size() - 1), msg));
        // The SEC1 compressed (67-byte) encoding of the key, which the library's parser
        // takes, is not a P-521 tapscript key.
        std::vector<unsigned char> compressed{static_cast<unsigned char>((v.pubkey[0] & 0x80) ? 0x03 : 0x02)};
        compressed.push_back(v.pubkey[0] & 0x01);
        compressed.insert(compressed.end(), v.pubkey.begin() + 1, v.pubkey.end());
        BOOST_CHECK(!P521Verify(v.sig, compressed, msg));
    }
    BOOST_CHECK_EQUAL(msg32, 16U);
    BOOST_CHECK_EQUAL(valid, 2U);
}

BOOST_AUTO_TEST_CASE(p521_signature_cache)
{
    const CTransaction tx{CMutableTransaction{}};
    PrecomputedTransactionData txdata;
    SignatureCache cache{DEFAULT_SIGNATURE_CACHE_BYTES};
    const auto entry{[&](const uint256& hash, std::span<const unsigned char> s, std::span<const unsigned char> key) {
        uint256 e;
        cache.ComputeEntryP521(e, hash, s, key);
        return e;
    }};
    const CachingTransactionSignatureChecker storing{&tx, 0, 0, /*storeIn=*/true, cache, txdata};
    const CachingTransactionSignatureChecker reading{&tx, 0, 0, /*storeIn=*/false, cache, txdata};
    size_t checked{0};
    for (const P521Vector& v : ReadVectors()) {
        if (!v.valid || v.msg.size() != 32) continue;
        ++checked;
        const uint256 sighash{Msg32(v.msg)};
        // A failed verification is not stored.
        auto bad_sig{v.sig};
        bad_sig[v.sig.size() - 1] ^= 1;
        BOOST_CHECK(!storing.VerifyP521Signature(bad_sig, v.pubkey, sighash));
        BOOST_CHECK(!cache.Get(entry(sighash, bad_sig, v.pubkey), /*erase=*/false));
        // A valid one is stored under its message, key and signature.
        BOOST_CHECK(!cache.Get(entry(sighash, v.sig, v.pubkey), /*erase=*/false));
        BOOST_CHECK(storing.VerifyP521Signature(v.sig, v.pubkey, sighash));
        BOOST_CHECK(cache.Get(entry(sighash, v.sig, v.pubkey), /*erase=*/false));
        // Another message, key or signature misses.
        uint256 other_hash{sighash};
        other_hash.begin()[0] ^= 1;
        auto other_key{v.pubkey};
        other_key[0] ^= 0x80;
        BOOST_CHECK(!cache.Get(entry(other_hash, v.sig, v.pubkey), /*erase=*/false));
        BOOST_CHECK(!cache.Get(entry(sighash, v.sig, other_key), /*erase=*/false));
        // A hit is accepted without verification: an entry set for the invalid signature passes it.
        BOOST_CHECK(!reading.VerifyP521Signature(bad_sig, v.pubkey, sighash));
        cache.Set(entry(sighash, bad_sig, v.pubkey));
        BOOST_CHECK(reading.VerifyP521Signature(bad_sig, v.pubkey, sighash));
    }
    BOOST_CHECK_EQUAL(checked, 2U);
}

BOOST_AUTO_TEST_SUITE_END()

// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <key.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <random.h>
#include <script/interpreter.h>
#include <script/sigcache.h>
#include <test/util/setup_common.h>
#include <uint256.h>

#include <boost/test/unit_test.hpp>

#include <vector>

BOOST_FIXTURE_TEST_SUITE(sigcache_tests, BasicTestingSetup)

BOOST_AUTO_TEST_CASE(signature_cache_test)
{
    SignatureCache signature_cache{DEFAULT_SIGNATURE_CACHE_BYTES};
    const CTransaction tx{CMutableTransaction{}};
    PrecomputedTransactionData txdata;
    const CachingTransactionSignatureChecker storing_checker{&tx, /*nInIn=*/0, /*amountIn=*/0, /*storeIn=*/true, signature_cache, txdata};
    const CachingTransactionSignatureChecker non_storing_checker{&tx, /*nInIn=*/0, /*amountIn=*/0, /*storeIn=*/false, signature_cache, txdata};

    const CKey key{GenerateRandomKey()};
    const CKey other_key{GenerateRandomKey()};
    const uint256 sighash{m_rng.rand256()};
    const uint256 wrong_sighash{m_rng.rand256()};

    const auto check_cache{[&](const std::vector<unsigned char>& sig, const auto& pubkey, const auto& other_pubkey, const auto& compute_entry, const auto& verify) {
        uint256 entry, invalid_entry;
        compute_entry(entry, sighash, sig, pubkey);
        compute_entry(invalid_entry, wrong_sighash, sig, pubkey);

        // A valid signature is only cached if requested.
        BOOST_CHECK(verify(non_storing_checker, sig, pubkey, sighash));
        BOOST_CHECK(!signature_cache.Get(entry, /*erase=*/false));
        BOOST_CHECK(verify(storing_checker, sig, pubkey, sighash));
        BOOST_CHECK(signature_cache.Get(entry, /*erase=*/false));

        // The cached entry does not make another signature, public key or sighash pass.
        std::vector<unsigned char> wrong_sig{sig};
        wrong_sig.back() ^= 1;
        BOOST_CHECK(!verify(storing_checker, wrong_sig, pubkey, sighash));
        BOOST_CHECK(!verify(storing_checker, sig, other_pubkey, sighash));
        BOOST_CHECK(!verify(storing_checker, sig, pubkey, wrong_sighash));

        // An invalid signature is never cached.
        BOOST_CHECK(!signature_cache.Get(invalid_entry, /*erase=*/false));

        // Manually cache the invalid signature. It is now accepted, as a cache hit skips verification.
        signature_cache.Set(invalid_entry);
        BOOST_CHECK(verify(storing_checker, sig, pubkey, wrong_sighash));
    }};

    std::vector<unsigned char> ecdsa_sig;
    BOOST_REQUIRE(key.Sign(sighash, ecdsa_sig));
    check_cache(ecdsa_sig, key.GetPubKey(), other_key.GetPubKey(),
                [&](uint256& entry, const auto&... args) { signature_cache.ComputeEntryECDSA(entry, args...); },
                [](const auto& checker, const auto&... args) { return checker.VerifyECDSASignature(args...); });

    std::vector<unsigned char> schnorr_sig(64);
    BOOST_REQUIRE(key.SignSchnorr(sighash, schnorr_sig, /*merkle_root=*/nullptr, /*aux=*/{}));
    check_cache(schnorr_sig, XOnlyPubKey{key.GetPubKey()}, XOnlyPubKey{other_key.GetPubKey()},
                [&](uint256& entry, const auto&... args) { signature_cache.ComputeEntrySchnorr(entry, args...); },
                [](const auto& checker, const auto&... args) { return checker.VerifySchnorrSignature(args...); });
}

BOOST_AUTO_TEST_SUITE_END()

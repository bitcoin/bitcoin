// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/shrincs.h>

#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/sigcache.h>
#include <test/data/shrincs_vectors.json.h>
#include <test/util/json.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <univalue.h>
#include <util/strencodings.h>
#include <random.h>

#ifdef HAVE_SHRINCS_NATIVE
#include <shrincs_verify.h>
#include <test/data/shrincs_native_vectors.bin.h>
#endif

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

BOOST_FIXTURE_TEST_SUITE(shrincs_tests, BasicTestingSetup)

// The vectors come from the reference implementation of the specification,
// test/functional/test_framework/crypto/shrincs.py. They cover both shapes of
// the stateful tree, leaf depths on both sides of the 64-bit leaf index, the
// stateless fallback, and messages and contexts of several sizes.
BOOST_AUTO_TEST_CASE(reference_vectors)
{
    const UniValue vectors{read_json(json_tests::shrincs_vectors)};
    size_t valid{0}, stateless{0};
    for (const UniValue& vec : vectors.getValues()) {
        const auto pubkey{ParseHex(vec["pubkey"].get_str())};
        const auto msg{ParseHex(vec["msg"].get_str())};
        const auto ctx{ParseHex(vec["ctx"].get_str())};
        const auto sig{ParseHex(vec["sig"].get_str())};
        const bool expected{vec["valid"].get_bool()};
        BOOST_CHECK_MESSAGE(shrincs::Verify(msg, sig, ctx, pubkey) == expected, vec["comment"].get_str());
        if (!expected) continue;
        ++valid;
        stateless += sig.size() == shrincs::STATELESS_SIGNATURE_SIZE;
        BOOST_CHECK(sig.size() == shrincs::STATELESS_SIGNATURE_SIZE ||
                    (sig.size() >= shrincs::STATEFUL_SIGNATURE_SIZE_MIN && sig.size() <= shrincs::STATEFUL_SIGNATURE_SIZE_MAX));

        // A valid signature stops verifying when any part of it, the key, the
        // message or the context changes. Flipping every byte of a stateless
        // signature is slow, so sample those.
        const size_t step{sig.size() == shrincs::STATELESS_SIGNATURE_SIZE ? size_t{97} : size_t{7}};
        for (size_t pos = 0; pos < sig.size(); pos += (pos < 32 ? 1 : step)) {
            auto bad{sig};
            bad[pos] ^= 1 << (pos % 8);
            BOOST_CHECK_MESSAGE(!shrincs::Verify(msg, bad, ctx, pubkey), vec["comment"].get_str() << ", signature byte " << pos);
        }
        for (size_t pos = 0; pos < pubkey.size(); ++pos) {
            auto bad{pubkey};
            bad[pos] ^= 0x80;
            BOOST_CHECK(!shrincs::Verify(msg, sig, ctx, bad));
        }
        for (const size_t cut : {size_t{1}, size_t{16}, sig.size() - 1, sig.size()}) {
            BOOST_CHECK(!shrincs::Verify(msg, std::span{sig}.first(sig.size() - cut), ctx, pubkey));
        }
        auto longer{sig};
        longer.push_back(0);
        BOOST_CHECK(!shrincs::Verify(msg, longer, ctx, pubkey));
        longer.resize(sig.size() + 16);
        BOOST_CHECK(!shrincs::Verify(msg, longer, ctx, pubkey));
        auto other_msg{msg};
        other_msg.push_back(0);
        BOOST_CHECK(!shrincs::Verify(other_msg, sig, ctx, pubkey));
        auto other_ctx{ctx};
        if (other_ctx.size() < shrincs::CONTEXT_SIZE_MAX) {
            other_ctx.push_back(0);
        } else {
            other_ctx.back() ^= 1;
        }
        BOOST_CHECK(!shrincs::Verify(msg, sig, other_ctx, pubkey));
        BOOST_CHECK(!shrincs::Verify(msg, sig, ctx, std::span{pubkey}.first(47)));
    }
    BOOST_CHECK_GE(valid, 25U);
    BOOST_CHECK_GE(stateless, 2U);
}

#ifdef HAVE_SHRINCS_NATIVE
namespace {

/** One vector of the upstream shrincs-native tests/vectors.bin. */
struct NativeVector {
    std::string name;
    std::vector<unsigned char> msg;
    std::vector<unsigned char> ctx;
    std::vector<unsigned char> sig;
    std::vector<unsigned char> pk;
    uint32_t is_bench;
};

/** Little-endian reader over the embedded upstream vectors.bin. */
class NativeVectorReader
{
    std::span<const std::byte> m_data;
    size_t m_pos{0};

public:
    explicit NativeVectorReader(std::span<const std::byte> data) : m_data{data} {}

    std::span<const std::byte> Read(size_t count)
    {
        BOOST_REQUIRE_LE(m_pos + count, m_data.size());
        const auto out{m_data.subspan(m_pos, count)};
        m_pos += count;
        return out;
    }

    uint32_t ReadU32()
    {
        uint32_t value{0};
        unsigned shift{0};
        for (const std::byte b : Read(sizeof(uint32_t))) {
            value |= static_cast<uint32_t>(std::to_integer<unsigned char>(b)) << shift;
            shift += 8;
        }
        return value;
    }

    std::vector<unsigned char> ReadBytes(size_t count)
    {
        std::vector<unsigned char> out;
        out.reserve(count);
        for (const std::byte b : Read(count)) out.push_back(std::to_integer<unsigned char>(b));
        return out;
    }
};

std::vector<NativeVector> LoadNativeVectors()
{
    NativeVectorReader reader{test::data::shrincs_native_vectors};
    BOOST_REQUIRE_EQUAL(reader.ReadU32(), 0x53485256U); // 'SHRV'
    const uint32_t count{reader.ReadU32()};
    BOOST_REQUIRE_GT(count, 0U);
    std::vector<NativeVector> vectors;
    vectors.reserve(count);
    for (uint32_t i = 0; i < count; ++i) {
        NativeVector v;
        const auto name_len{reader.ReadU32()};
        const auto msg_len{reader.ReadU32()};
        const auto ctx_len{reader.ReadU32()};
        const auto sig_len{reader.ReadU32()};
        const auto pk_len{reader.ReadU32()};
        v.is_bench = reader.ReadU32();
        const auto name{reader.ReadBytes(name_len)};
        v.name.assign(name.begin(), name.end());
        v.msg = reader.ReadBytes(msg_len);
        v.ctx = reader.ReadBytes(ctx_len);
        v.sig = reader.ReadBytes(sig_len);
        v.pk = reader.ReadBytes(pk_len);
        vectors.push_back(std::move(v));
    }
    return vectors;
}

int VerifyNative(shrincs_backend_t backend,
                 std::span<const unsigned char> msg,
                 std::span<const unsigned char> sig,
                 std::span<const unsigned char> ctx,
                 std::span<const unsigned char> pk)
{
    return shrincs_verify_with_backend(backend, msg.data(), msg.size(), sig.data(), sig.size(),
                                       ctx.data(), ctx.size(), pk.data(), pk.size());
}

/** The backend and the portable reference must agree on expected (1 valid, 0 invalid). */
void CheckNativeAndReference(shrincs_backend_t backend,
                             std::span<const unsigned char> msg,
                             std::span<const unsigned char> sig,
                             std::span<const unsigned char> ctx,
                             std::span<const unsigned char> pk,
                             int expected)
{
    BOOST_CHECK_EQUAL(VerifyNative(backend, msg, sig, ctx, pk), expected);
    BOOST_CHECK_EQUAL(shrincs::VerifyReference(msg, sig, ctx, pk), expected == 1);
}

/** The checks of upstream tests/test_verify.c, run for one backend. */
void RunNativeBackendChecks(shrincs_backend_t backend, const std::vector<NativeVector>& vectors)
{
    // 1. Every vector is a valid signature.
    for (const auto& v : vectors) {
        CheckNativeAndReference(backend, v.msg, v.sig, v.ctx, v.pk, 1);
    }

    // 2. Mutations of every vector are rejected.
    for (const auto& v : vectors) {
        const std::array<size_t, 14> sig_flips{
            0, 1, 8, 16, 17, 18, 19, 20, 64, 128,
            v.sig.size() / 4, v.sig.size() / 2, (3 * v.sig.size()) / 4, v.sig.size() - 1};
        for (size_t k = 0; k < sig_flips.size(); ++k) {
            const size_t pos{sig_flips[k]};
            if (pos >= v.sig.size()) continue;
            auto bad_sig{v.sig};
            bad_sig[pos] ^= static_cast<unsigned char>(1U << (k & 7U));
            CheckNativeAndReference(backend, v.msg, bad_sig, v.ctx, v.pk, 0);
        }

        // Truncated and oversized signatures.
        CheckNativeAndReference(backend, v.msg, std::span{v.sig}.first(v.sig.size() - 1), v.ctx, v.pk, 0);
        auto longer_sig{v.sig};
        longer_sig.push_back(0);
        CheckNativeAndReference(backend, v.msg, longer_sig, v.ctx, v.pk, 0);

        // Flipped public key bytes: pk_seed, sl_root and sf_root.
        for (const size_t pos : std::array<size_t, 8>{0, 15, 16, 24, 31, 32, 40, 47}) {
            auto bad_pk{v.pk};
            bad_pk[pos] ^= 0x04;
            CheckNativeAndReference(backend, v.msg, v.sig, v.ctx, bad_pk, 0);
        }

        // Flipped message bits, or a non-empty message for an empty one.
        if (!v.msg.empty()) {
            auto bad_msg{v.msg};
            bad_msg[0] ^= 0x80;
            CheckNativeAndReference(backend, bad_msg, v.sig, v.ctx, v.pk, 0);
            bad_msg = v.msg;
            bad_msg.back() ^= 0x01;
            CheckNativeAndReference(backend, bad_msg, v.sig, v.ctx, v.pk, 0);
        } else {
            const unsigned char one{0};
            CheckNativeAndReference(backend, std::span{&one, 1}, v.sig, v.ctx, v.pk, 0);
        }

        // Wrong context.
        const std::array<unsigned char, 4> alt_ctx{'x', 'y', 'z', '!'};
        CheckNativeAndReference(backend, v.msg, v.sig, alt_ctx, v.pk, 0);
    }

    // 3. Boundary and malformed input.
    const auto& v0{vectors.at(0)};
    CheckNativeAndReference(backend, v0.msg, v0.sig, std::vector<unsigned char>(256), v0.pk, 0);
    CheckNativeAndReference(backend, v0.msg, v0.sig, v0.ctx, std::span{v0.pk}.first(47), 0);
    auto longer_pk{v0.pk};
    longer_pk.push_back(0);
    CheckNativeAndReference(backend, v0.msg, v0.sig, v0.ctx, longer_pk, 0);
    CheckNativeAndReference(backend, v0.msg, std::span<const unsigned char>{}, v0.ctx, v0.pk, 0);
    // An out-of-range leaf index for a leaf at depth 1 (indicator 254 accepts only 0 and 1).
    auto bad_index{v0.sig};
    bad_index.resize(548);
    bad_index[0] = 254;
    bad_index[17] = 2;
    CheckNativeAndReference(backend, v0.msg, bad_index, v0.ctx, v0.pk, 0);
}

} // namespace

// The upstream vectors and negative checks of shrincs-native, cross-checked
// against the portable reference implementation on every backend this CPU
// supports. The vectors come from the SHRINCS BIP reference implementation.
BOOST_AUTO_TEST_CASE(native_vectors)
{
    const auto vectors{LoadNativeVectors()};
    BOOST_CHECK(shrincs_backend_supported(SHRINCS_BACKEND_AUTO));
    BOOST_CHECK(shrincs_backend_supported(SHRINCS_BACKEND_SCALAR));
    BOOST_CHECK(shrincs_backend_supported(shrincs_active_backend()));
    BOOST_CHECK_NE(static_cast<int>(shrincs_active_backend()), static_cast<int>(SHRINCS_BACKEND_AUTO));
    for (int i = 0; i < SHRINCS_BACKEND_COUNT; ++i) {
        const auto backend{static_cast<shrincs_backend_t>(i)};
        if (!shrincs_backend_supported(backend)) {
            // Unsupported backends report -1 instead of a verdict.
            BOOST_CHECK_EQUAL(VerifyNative(backend, vectors[0].msg, vectors[0].sig, vectors[0].ctx, vectors[0].pk), -1);
            continue;
        }
        RunNativeBackendChecks(backend, vectors);
    }
    // The integrated verifier accepts every vector.
    for (const auto& v : vectors) {
        BOOST_CHECK(shrincs::Verify(v.msg, v.sig, v.ctx, v.pk));
    }
}

// Inputs outside the upstream corpus: the native verifier and the reference
// must give the same verdict for arbitrary mutations and garbage.
BOOST_AUTO_TEST_CASE(native_random_cross_check)
{
    const auto vectors{LoadNativeVectors()};
    FastRandomContext rng{/*fDeterministic=*/true};
    for (const auto& v : vectors) {
        for (int i = 0; i < 8; ++i) {
            auto msg{v.msg};
            auto sig{v.sig};
            auto ctx{v.ctx};
            auto pk{v.pk};
            switch (rng.randrange(4)) {
            case 0:
                sig[rng.randrange(sig.size())] ^= static_cast<unsigned char>(rng.randbits(8));
                break;
            case 1:
                msg.push_back(static_cast<unsigned char>(rng.randbits(8)));
                break;
            case 2:
                pk[rng.randrange(pk.size())] ^= static_cast<unsigned char>(rng.randbits(8));
                break;
            case 3:
                ctx.push_back(static_cast<unsigned char>(rng.randbits(8)));
                break;
            }
            BOOST_CHECK_EQUAL(VerifyNative(SHRINCS_BACKEND_AUTO, msg, sig, ctx, pk) == 1,
                              shrincs::VerifyReference(msg, sig, ctx, pk));
        }
    }

    // Random signatures of random size against a fixed key.
    const std::vector<unsigned char> pk(shrincs::PUBKEY_SIZE, 0x11);
    for (int i = 0; i < 32; ++i) {
        std::vector<unsigned char> sig(rng.randrange(shrincs::SIGNATURE_SIZE_MAX + 1));
        for (auto& b : sig) b = static_cast<unsigned char>(rng.randbits(8));
        std::vector<unsigned char> msg(rng.randrange(65));
        for (auto& b : msg) b = static_cast<unsigned char>(rng.randbits(8));
        BOOST_CHECK_EQUAL(VerifyNative(SHRINCS_BACKEND_AUTO, msg, sig, {}, pk) == 1,
                          shrincs::VerifyReference(msg, sig, {}, pk));
    }
}
#endif // HAVE_SHRINCS_NATIVE

// Sizes from the reference implementation (shrincs-bip 5a6878a), on both sides of
// each change in the width of the leaf index (8, 16, 64 bits) and at the ends.
BOOST_AUTO_TEST_CASE(signature_size)
{
    const std::pair<uint8_t, size_t> sizes[]{
        {255, 5777}, {254, 548}, {247, 660}, {246, 677}, {239, 789}, {238, 806},
        {191, 1563}, {190, 1579}, {1, 4603}, {0, 4619}};
    for (const auto& [indicator, size] : sizes) BOOST_CHECK_EQUAL(shrincs::SignatureSize(indicator), size);
    const UniValue vectors{read_json(json_tests::shrincs_vectors)};
    for (const UniValue& vec : vectors.getValues()) {
        if (!vec["valid"].get_bool()) continue;
        const auto sig{ParseHex(vec["sig"].get_str())};
        BOOST_CHECK_EQUAL(shrincs::SignatureSize(sig[0]), sig.size());
    }
}

BOOST_AUTO_TEST_CASE(malformed_input)
{
    const std::vector<unsigned char> pubkey(shrincs::PUBKEY_SIZE, 0x42);
    const std::vector<unsigned char> msg(32, 0x01);
    // Every size up to past the largest signature, for every kind of indicator byte.
    for (const unsigned char indicator : {0x00, 0x01, 0x7f, 0xbf, 0xc0, 0xfd, 0xfe, 0xff}) {
        for (size_t size = 0; size <= shrincs::SIGNATURE_SIZE_MAX + 20; size += (size < 700 ? 1 : 13)) {
            std::vector<unsigned char> sig(size, 0);
            if (size > 0) sig[0] = indicator;
            BOOST_CHECK(!shrincs::Verify(msg, sig, {}, pubkey));
        }
    }
    // A context that is too long is rejected.
    BOOST_CHECK(!shrincs::Verify(msg, std::vector<unsigned char>(548), std::vector<unsigned char>(256), pubkey));
}

BOOST_AUTO_TEST_CASE(shrincs_signature_cache)
{
    // A stateful signature at leaf 0 of a key with 24 stateful leaves, over msg, with the tapscript
    // context "bitcoin/tapscript", made by the reference (test_framework/crypto/shrincs.py).
    const std::vector<unsigned char> pubkey{ParseHex(
        "edad6f3e3c3bbb8636a2eddb4a64052771e41b14fa0ee9e15c148ecd8d73281e1b49701ecc6dda7c11f3fefb6b71baaa")};
    const std::vector<unsigned char> msg{ParseHex(
        "ffb741088498acf841d54f9f4d8a83fe76c24151cd5295529bd643a6ecddd3f5")};
    const std::vector<unsigned char> sig{ParseHex(
        "febe7d3d6019c948afeb8383c72af5ee3401000055756b0fa1cbbdc5b518d67543fda847e0f61e760fdadd127cfcf9ee"
        "6a4b8cc02b2069b41cdc39a2add86c88cc1ee1e397c0c4c9d80da4a90ed82d41d0e242ea3c4ca674b4d884a6c12b55d0"
        "321ccacc3d264445cd284a33c478fb7545b3a6fa268d69352dfa8b0fd03e6326ab0f13f4ceca8aa17764966a026d8d8d"
        "0a1fd91e82fcdccae1e49d45b7d522df1ecff9bee732ebd85ffadfbafb0694a9208317f7c6f3049abdf2dd45b671e542"
        "386d528795caeb84a0e32b921f2b45359d8afe531b53a58bf443f2dcf17033ac583b6fbb4c3b80c7e9c0abb2e0224454"
        "1c69ca20e0918002607961fd52c64f900d98ac7e13a3b15a5fed8337e07a5f76cc1189825a029c102e0ffe494dc2ac22"
        "166340f8583de2e6bfe6c64c27a5b5aeaca1da0d8ce0cd9008f1718eb58bfab78137044ed3027223458e4617b7116a35"
        "0ed2b5410ddfbc0fd1271cd23e9b0dbeeb3dc3c11f24eb2a3e5ccbfcd4a10e4bcc5fcef26973122f8300c0c70bb84c98"
        "7f8d2f567a7e4477f0e9820043af872a77e0f717013c0692f89ef44b3bd863e36d6013766160535ab8647fa7b1c41221"
        "6b15b7edf861b2177fc6252cb47b881f74ca42c65971606b360b4ec013eca488f9fef5a57d21ac3b4e68623a08b3d135"
        "7f35af00848887607ba1c7729a0691ccf174e570df94aef0b80991fea10278e7d36873de441c076913235dfd228fb933"
        "fb231a75b200d38d68c80e842b8699e3bcfcd47e")};
    uint256 sighash;
    std::copy(msg.begin(), msg.end(), sighash.begin());
    const CTransaction tx{CMutableTransaction{}};
    PrecomputedTransactionData txdata;
    SignatureCache cache{DEFAULT_SIGNATURE_CACHE_BYTES};
    const auto entry{[&](const uint256& hash, std::span<const unsigned char> s, std::span<const unsigned char> key) {
        uint256 e;
        cache.ComputeEntryShrincs(e, hash, s, key);
        return e;
    }};
    const CachingTransactionSignatureChecker storing{&tx, 0, 0, /*storeIn=*/true, cache, txdata};
    const CachingTransactionSignatureChecker reading{&tx, 0, 0, /*storeIn=*/false, cache, txdata};

    // A failed verification is not stored.
    auto bad_sig{sig};
    bad_sig[100] ^= 1;
    BOOST_CHECK(!storing.VerifyShrincsSignature(bad_sig, pubkey, sighash));
    BOOST_CHECK(!cache.Get(entry(sighash, bad_sig, pubkey), /*erase=*/false));
    // A valid one is stored under its message, key and signature.
    BOOST_CHECK(!cache.Get(entry(sighash, sig, pubkey), /*erase=*/false));
    BOOST_CHECK(storing.VerifyShrincsSignature(sig, pubkey, sighash));
    BOOST_CHECK(cache.Get(entry(sighash, sig, pubkey), /*erase=*/false));
    // Another message, key or signature misses.
    uint256 other_hash{sighash};
    other_hash.begin()[0] ^= 1;
    auto other_key{pubkey};
    other_key[0] ^= 1;
    BOOST_CHECK(!cache.Get(entry(other_hash, sig, pubkey), /*erase=*/false));
    BOOST_CHECK(!cache.Get(entry(sighash, sig, other_key), /*erase=*/false));
    BOOST_CHECK(!cache.Get(entry(sighash, bad_sig, pubkey), /*erase=*/false));
    // A hit is accepted without verification: an entry set for the invalid signature passes it.
    BOOST_CHECK(!reading.VerifyShrincsSignature(bad_sig, pubkey, sighash));
    cache.Set(entry(sighash, bad_sig, pubkey));
    BOOST_CHECK(reading.VerifyShrincsSignature(bad_sig, pubkey, sighash));
}

BOOST_AUTO_TEST_SUITE_END()

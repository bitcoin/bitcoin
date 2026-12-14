// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <test/data/pqsb_mainnet.json.h>

#include <addresstype.h>
#include <arith_uint256.h>
#include <core_io.h>
#include <crypto/common.h>
#include <hash.h>
#include <key.h>
#include <policy/policy.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/pqsb.h>
#include <script/pqsb_prefilter.h>
#include <script/pqsb_sign.h>
#include <script/script.h>
#include <test/util/json.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>
#include <univalue.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <limits>
#include <numeric>
#include <ranges>
#include <set>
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

//! A digest as limbs, the least significant first. Limbs at the ends of their range make every case of a borrow.
std::array<uint64_t, 4> RandomLimbs(FastRandomContext& rng)
{
    std::array<uint64_t, 4> limbs;
    for (uint64_t& limb : limbs) limb = rng.randbool() ? rng.rand64() : rng.randbool() ? 0 : std::numeric_limits<uint64_t>::max();
    return limbs;
}

arith_uint256 ToNum(const std::array<uint64_t, 4>& limbs)
{
    arith_uint256 num;
    for (const uint64_t limb : limbs | std::views::reverse) num = (num << 64) | arith_uint256{limb};
    return num;
}

//! Distance of two values modulo 2^64, by operations that do not wrap around.
uint64_t Apart(uint64_t a, uint64_t b)
{
    const uint64_t apart{a >= b ? a - b : b - a};
    return apart == 0 ? 0 : std::min(apart, std::numeric_limits<uint64_t>::max() - apart + 1);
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

BOOST_AUTO_TEST_CASE(secret_key)
{
    const CKey seed{GenerateRandomKey()};
    const pqsb::Params params{pqsb::MAX_COMMITMENTS, 56};
    const pqsb::SecretKey key{params, seed};
    BOOST_CHECK(pqsb::SecretKey(params, seed).Commitments() == key.Commitments());
    BOOST_CHECK(pqsb::SecretKey(params, GenerateRandomKey()).Commitments() != key.Commitments());
    BOOST_CHECK_EQUAL(std::set(key.Commitments().begin(), key.Commitments().end()).size(), params.commitments);
    // A wallet derives the secrets of a lock again when it spends it, so a seed has to give the same ones forever.
    CKey fixed_seed;
    fixed_seed.Set(uint256::ONE.begin(), uint256::ONE.end(), /*fCompressedIn=*/true);
    const pqsb::SecretKey fixed{params, fixed_seed};
    BOOST_CHECK_EQUAL(HexStr(fixed.Commitments().front()), "cffab8cc82a64593c0de20e776fc7f6f122e7026");
    BOOST_CHECK_EQUAL(HexStr(fixed.Commitments().back()), "6db029051009ea92b1b57fc4a6fca9209ec57341");
    BOOST_CHECK_EQUAL((HashWriter{} << fixed.Commitments()).GetSHA256().ToString(), "ed8ad0b6e8f5bff62976c161356d7d0b2202badb43d628509750d128bb36c976");
    for (uint32_t i{0}; i < params.commitments; ++i) {
        const auto opening{key.Opening(i)};
        BOOST_CHECK(Hash160(opening) == key.Commitments()[i]);
        BOOST_CHECK(CheckSignatureEncoding({opening.begin(), opening.end()}, STANDARD_SCRIPT_VERIFY_FLAGS, nullptr));
    }

    // A short signature of the largest size must not fit two scalars.
    const arith_uint256 order{UintToArith256(uint256{"fffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141"})};
    const arith_uint256 reach{(arith_uint256{1} << 247) - arith_uint256{1}};
    std::vector<arith_uint256> points;
    for (const arith_uint256& scalar : key.Scalars()) {
        points.push_back(scalar);
        points.emplace_back(order - scalar);
    }
    std::ranges::sort(points);
    for (size_t i{0}; i < points.size(); ++i) {
        const arith_uint256 gap{i == 0 ? points[0] + (order - points.back()) : points[i] - points[i - 1]};
        BOOST_CHECK(gap > reach + reach);
    }
}

BOOST_AUTO_TEST_CASE(selection_vectors)
{
    // Openings by position, with the commitments of the pins, the witness numbers and the number of arrangements
    // that the reference implementation finds for them (pqsb-lean/PQSB/MultiPins113.lean).
    struct Vector {
        std::vector<uint32_t> opened, pins, numbers;
        uint64_t arrangements;
    };
    const pqsb::Params params{pqsb::MAX_COMMITMENTS, 56};
    for (const Vector& vector : {
             Vector{{58, 18, 112, 82, 90, 91, 73, 39}, {107, 22, 2}, {60, 19, 110, 81, 87, 86, 69, 36}, 1},
             Vector{{3, 83, 111, 103, 92, 35, 2, 61}, {}, {}, 0},
             Vector{{70, 44, 30, 55, 112, 3, 109, 8}, {}, {}, 0},
             Vector{{38, 16, 76, 63, 36, 55, 43, 50}, {58, 21, 24}, {40, 17, 74, 61, 35, 51, 38, 44}, 2},
             Vector{{45, 22, 79, 97, 28, 77, 34, 82}, {52, 2, 66}, {47, 23, 77, 94, 28, 72, 31, 73}, 1},
             Vector{{95, 38, 67, 109, 78, 106, 16, 19}, {70, 30, 27}, {96, 39, 67, 106, 75, 100, 16, 18}, 1},
             Vector{{55, 53, 8, 30, 11, 70, 54, 7}, {47, 51, 16}, {56, 53, 10, 31, 12, 63, 47, 7}, 3},
         }) {
        const auto selection{pqsb::Select(params, vector.opened)};
        BOOST_CHECK_EQUAL(selection.has_value(), vector.arrangements > 0);
        if (!selection) continue;
        BOOST_CHECK(selection->pins == vector.pins);
        BOOST_CHECK(selection->numbers == vector.numbers);
        BOOST_CHECK_EQUAL(pqsb::CountArrangements(params, vector.opened, vector.pins), vector.arrangements);
    }
    // An opening is for one position only.
    BOOST_CHECK(!pqsb::Select(params, std::vector<uint32_t>{58, 18, 112, 82, 90, 91, 73, 58}));
}

BOOST_AUTO_TEST_CASE(arrangements)
{
    // On a small pool, compare the signer with the interpreter: whether some commitments for the pins make
    // it accept an order of openings, and in how many ways it accepts the openings and the tags of a signature.
    const pqsb::Params params{14, 59};
    pqsb::Lock lock{.params = params, .commitments = {}, .pubkey = GenerateRandomKey().GetPubKey()};
    std::vector<std::vector<unsigned char>> openings, tags;
    for (uint32_t i{0}; i < params.commitments; ++i) {
        openings.push_back(m_rng.randbytes<unsigned char>(60));
        tags.push_back(ToByteVector((HashWriter{} << std::span{openings.back()}).GetSHA256()));
        lock.commitments.push_back(Hash160(openings.back()));
    }
    // The script up to the signature checks, which take 15 bytes per position.
    const CScript script{pqsb::BuildScript(lock)};
    const CScript selection_script{script.begin(), script.end() - 15 * pqsb::POSITIONS - 35};

    // The script takes the commitments of a pin and its positions at fixed places of the pool, so openings and
    // tags leave one choice of witness numbers. Section 7.2 of the paper gives the order in which the script
    // takes commitments, and how many numbers are on the stack above the pool then.
    const auto accepts{[&](const std::vector<uint32_t>& opened, const std::vector<uint32_t>& pins) {
        std::vector<uint32_t> pool(params.commitments);
        std::iota(pool.begin(), pool.end(), 0);
        const auto take{[&](uint32_t commitment) {
            const auto it{std::ranges::find(pool, commitment)};
            const int64_t depth{it - pool.begin()};
            pool.erase(it);
            return depth;
        }};
        std::vector<std::vector<unsigned char>> stack{{0}, tags[pins[0]], tags[pins[1]], tags[pins[2]]}, groups;
        for (uint32_t i{0}; i < pqsb::POSITIONS; ++i) {
            if (i == 0) take(pins[0]);
            if (i == 2) take(pins[1]);
            if (i == 3) take(pins[2]);
            const unsigned char id{static_cast<unsigned char>(i)};
            groups.push_back(CScriptNum::serialize(take(opened[i]) + std::array{2, 1, 2, 3, 2, 1, 0, 0}[i]));
            groups.push_back({'B', id});
            groups.push_back(openings[opened[i]]);
            groups.push_back({'A', id});
            groups.push_back({'T', id});
        }
        stack.insert(stack.end(), groups.rbegin(), groups.rend());
        if (!EvalScript(stack, selection_script, STANDARD_SCRIPT_VERIFY_FLAGS, BaseSignatureChecker{}, SigVersion::WITNESS_V0)) return false;
        // It leaves T, A, the opening and B of every position.
        std::vector<std::vector<unsigned char>> expected{{0}};
        for (const size_t i : std::views::iota(size_t{0}, groups.size()) | std::views::reverse) {
            if (i % 5 != 0) expected.push_back(groups[i]);
        }
        BOOST_CHECK(stack == expected);
        return true;
    }};

    int counted{0}, without_pins{0};
    while (counted < 2 || without_pins < 20) {
        std::vector<uint32_t> entries(params.commitments);
        std::iota(entries.begin(), entries.end(), 0);
        std::ranges::shuffle(entries, m_rng);
        std::vector<uint32_t> opened{entries.begin(), entries.begin() + pqsb::POSITIONS};
        const std::vector<uint32_t> others{entries.begin() + pqsb::POSITIONS, entries.end()};

        const auto selection{pqsb::Select(params, opened)};
        if (!selection) {
            if (without_pins++ >= 20) continue;
            for (const uint32_t first : others) {
                for (const uint32_t second : others) {
                    for (const uint32_t third : others) {
                        if (first != second && first != third && second != third) BOOST_CHECK(!accepts(opened, {first, second, third}));
                    }
                }
            }
            continue;
        }
        BOOST_CHECK(accepts(opened, selection->pins));
        if (counted++ >= 2) continue;
        uint64_t accepted{0};
        std::vector<uint32_t> pins{selection->pins};
        std::ranges::sort(pins);
        do {
            std::vector<uint32_t> order{opened};
            std::ranges::sort(order);
            do {
                accepted += accepts(order, pins);
            } while (std::ranges::next_permutation(order).found);
        } while (std::ranges::next_permutation(pins).found);
        BOOST_CHECK_EQUAL(pqsb::CountArrangements(params, opened, selection->pins), accepted);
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

    for (const pqsb::Params& params : {pqsb::Params{pqsb::MAX_COMMITMENTS, 59}, pqsb::Params{pqsb::MAX_COMMITMENTS, 58}, pqsb::Params{38, 59}}) {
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
        const auto items{witness.ToVectors()};
        BOOST_CHECK_EQUAL(witness.size(), pqsb::WITNESS_ITEMS + 1);
        BOOST_CHECK_LE(static_cast<int64_t>(GetSerializeSize(witness) - GetSerializeSize(CScript{witness.back().begin(), witness.back().end()}) - 1), params.MaxWitnessSize());
        BOOST_CHECK(std::ranges::all_of(items | std::views::take(pqsb::WITNESS_ITEMS), [](const auto& item) { return item.size() <= MAX_STANDARD_P2WSH_STACK_ITEM_SIZE; }));

        // Above the ordinary signature the witness has the tags of the pins, then the groups of the positions,
        // the last position first, each with its opening in the middle and its number on top. The openings
        // and the tags have no other arrangement.
        const auto commitment{[&](const uint160& hash) { return static_cast<uint32_t>(std::ranges::find(key.Commitments(), hash) - key.Commitments().begin()); }};
        std::vector<uint32_t> opened, pins;
        for (uint32_t i{0}; i < pqsb::PINS; ++i) pins.push_back(commitment(RIPEMD160(items[1 + i])));
        for (uint32_t i{0}; i < pqsb::POSITIONS; ++i) opened.insert(opened.begin(), commitment(Hash160(items[1 + pqsb::PINS + 5 * i + 2])));
        BOOST_CHECK(Assert(pqsb::Select(params, opened))->pins == pins);
        BOOST_CHECK_EQUAL(pqsb::CountArrangements(params, opened, pins), 1U);

        // Neither exchanged tags nor another number at a position pass.
        CMutableTransaction changed{mtx};
        auto stack{items};
        std::swap(stack[1], stack[2]);
        changed.vin[0].scriptWitness = CScriptWitness{stack};
        BOOST_CHECK(!Verify(changed, spent));
        for (uint32_t i{0}; i < pqsb::POSITIONS; ++i) {
            stack = items;
            std::vector<unsigned char>& number{stack[1 + pqsb::PINS + 5 * i + 4]};
            number = CScriptNum::serialize(CScriptNum{number, /*fRequireMinimal=*/true}.GetInt64() + 1);
            changed.vin[0].scriptWitness = CScriptWitness{stack};
            BOOST_CHECK(!Verify(changed, spent));
        }

        // The signature is for one transaction only.
        --mtx.vout[0].nValue;
        BOOST_CHECK(!Verify(mtx, spent));
    }

    const pqsb::SecretKey hard{{pqsb::MAX_COMMITMENTS, pqsb::MIN_SIG_LEN}, seed};
    mtx = unsigned_tx;
    BOOST_CHECK(!pqsb::Sign(hard, cosigner, mtx, 0, spent_by(hard), {.threads = 2, .interrupted = [](uint64_t) { return true; }}));
    BOOST_CHECK(mtx.vin[0].scriptWitness.empty() && mtx.nLockTime == 0 && mtx.vin[0].nSequence == CTxIn::SEQUENCE_FINAL);
}

BOOST_AUTO_TEST_CASE(near_any)
{
    // The search without branches finds a point within the bound exactly if there is one, for every number of
    // points that a lock can have.
    constexpr uint64_t MAX{std::numeric_limits<uint64_t>::max()};
    for (size_t size{0}; size <= 2 * pqsb::MAX_COMMITMENTS; ++size) {
        std::vector<uint64_t> sorted(size);
        for (uint64_t& point : sorted) point = m_rng.randbool() ? m_rng.rand64() : m_rng.randbool() ? m_rng.randrange<uint64_t>(64) : MAX - m_rng.randrange<uint64_t>(64);
        std::ranges::sort(sorted);
        for (const uint64_t bound : {uint64_t{0}, uint64_t{1}, uint64_t{5}, m_rng.rand64() >> 8, MAX}) {
            std::vector<uint64_t> values{0, 1, MAX - 1, MAX, m_rng.rand64()};
            for (const uint64_t point : sorted) {
                // On both sides of a point and of the ends of its window, where they exist.
                for (const uint64_t offset : {uint64_t{0}, uint64_t{1}, bound, bound == MAX ? bound : bound + 1}) {
                    if (point >= offset) values.push_back(point - offset);
                    if (MAX - point >= offset) values.push_back(point + offset);
                }
            }
            for (const uint64_t value : values) {
                const bool expected{std::ranges::any_of(sorted, [&](uint64_t point) { return (point > value ? point - value : value - point) <= bound; })};
                BOOST_CHECK_EQUAL(pqsb::NearAny(sorted, value, bound), expected);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(near_buckets)
{
    // The buckets of a set of points hold every value within the bound of a point, also where the window of a
    // point wraps around, and they leave out what is far from all of them.
    constexpr uint64_t MAX{std::numeric_limits<uint64_t>::max()};
    constexpr uint64_t WIDTH{uint64_t{1} << (64 - pqsb::NEAR_BUCKET_BITS)};
    // Sum, difference and distance modulo 2^64, by operations that do not wrap around.
    const auto add{[](uint64_t a, uint64_t b) { return b > MAX - a ? b - (MAX - a) - 1 : a + b; }};
    const auto subtract{[](uint64_t a, uint64_t b) { return a >= b ? a - b : MAX - (b - a) + 1; }};
    const auto distance{[&](uint64_t a, uint64_t b) { return std::min(subtract(a, b), subtract(b, a)); }};
    for (size_t size{0}; size <= 2 * pqsb::MAX_COMMITMENTS; size += 1 + size / 8) {
        std::vector<uint64_t> points(size);
        for (uint64_t& point : points) point = m_rng.randbool() ? m_rng.rand64() : m_rng.randbool() ? m_rng.randrange<uint64_t>(64) : MAX - m_rng.randrange<uint64_t>(64);
        for (const uint64_t bound : {uint64_t{0}, uint64_t{2}, WIDTH - 1, WIDTH, WIDTH + 1, m_rng.rand64() >> 20, m_rng.rand64() >> 8, (MAX >> 1) - WIDTH, MAX >> 1, MAX}) {
            const auto buckets{pqsb::NearBuckets(points, bound)};
            BOOST_REQUIRE_EQUAL(buckets.size(), (size_t{1} << pqsb::NEAR_BUCKET_BITS) / 64);
            std::vector<uint64_t> values{0, 1, MAX - 1, MAX, m_rng.rand64()};
            for (const uint64_t point : points) {
                // On both sides of a point, of the ends of its window and of the ends of the buckets there.
                for (const uint64_t offset : {uint64_t{0}, uint64_t{1}, bound, add(bound, 1), add(bound, WIDTH)}) {
                    for (const uint64_t value : {subtract(point, offset), add(point, offset)}) {
                        values.insert(values.end(), {value, value & ~(WIDTH - 1), value | (WIDTH - 1)});
                    }
                }
            }
            for (const uint64_t value : values) {
                const bool is_near{std::ranges::any_of(points, [&](uint64_t point) { return distance(point, value) <= bound; })};
                if (is_near) BOOST_CHECK(pqsb::InNearBuckets(buckets, value));
                // A value two buckets or more from every window is in none of their buckets.
                const bool is_far{std::ranges::all_of(points, [&](uint64_t point) { return bound < MAX - 2 * WIDTH && distance(point, value) > bound + 2 * WIDTH; })};
                if (is_far) BOOST_CHECK(!pqsb::InNearBuckets(buckets, value));
            }
        }
    }
    // One point with a narrow window takes one bucket, or two if the window lies across their border.
    const auto count{[](const auto& buckets) { return std::accumulate(buckets.begin(), buckets.end(), 0, [](int sum, uint64_t word) { return sum + std::popcount(word); }); }};
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 1>{5 * WIDTH + 100}, 50)), 1);
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 1>{5 * WIDTH + 100}, 200)), 2);
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 1>{100}, 200)), 2);
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 1>{MAX - 100}, 200)), 2);
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 0>{}, MAX)), 0);
    BOOST_CHECK_EQUAL(count(pqsb::NearBuckets(std::array<uint64_t, 1>{0}, MAX)), 1 << pqsb::NEAR_BUCKET_BITS);
}

BOOST_AUTO_TEST_CASE(first_prefix)
{
    // The most significant limbs of two digests give the prefix of their challenge up to FIRST_PREFIX_ERROR, and
    // that far off it they get.
    uint64_t most{0};
    for (int i{0}; i < 10'000; ++i) {
        const auto before{RandomLimbs(m_rng)}, after{RandomLimbs(m_rng)};
        const uint64_t prefix{(((ToNum(after) - ToNum(before)) << 1) >> 192).GetLow64()};
        const uint64_t distance{Apart(prefix, pqsb::FirstPrefix(before[3], after[3]))};
        BOOST_CHECK_LE(distance, pqsb::FIRST_PREFIX_ERROR);
        most = std::max(most, distance);
    }
    BOOST_CHECK_EQUAL(most, pqsb::FIRST_PREFIX_ERROR);
}

BOOST_AUTO_TEST_CASE(challenge_prefix)
{
    // The limbs of two digests give the prefix of their challenge, which is reduced modulo the order of the group,
    // up to one. Some digests are larger than the order, and some differences are close to zero.
    const arith_uint256 order{UintToArith256(uint256{"fffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141"})};
    const auto scalar{[&](const std::array<uint64_t, 4>& limbs) {
        const arith_uint256 num{ToNum(limbs)};
        return num >= order ? arith_uint256{num - order} : num;
    }};
    uint64_t most{0};
    for (int i{0}; i < 10'000; ++i) {
        const auto before{RandomLimbs(m_rng)};
        auto after{RandomLimbs(m_rng)};
        if (m_rng.randrange(8) == 0) after = {before[0] ^ m_rng.randrange(4), before[1], before[2], before[3]};
        const arith_uint256 a{scalar(after)}, b{scalar(before)};
        const arith_uint256 difference{a >= b ? a - b : order - (b - a)};
        const arith_uint256 challenge{difference >= order - difference ? difference - (order - difference) : difference + difference};
        const uint64_t distance{Apart((challenge >> 192).GetLow64(), pqsb::ChallengePrefix(before, after))};
        BOOST_CHECK_LE(distance, 1U);
        most = std::max(most, distance);
    }
    BOOST_CHECK_EQUAL(most, 1U);
}

BOOST_AUTO_TEST_CASE(prefilter_first_position)
{
    // Every nonce that solves a lock passes the prefilter, and the prefilter turns nearly all others away. Which
    // ones solve the lock tells Try, which does not look at the buckets of the prefilter. At this level a window
    // at the first position is as wide as a bucket, so it lies across two of them.
    constexpr uint32_t NONCES{1 << 16};
    const CKey cosigner{GenerateRandomKey()}, seed{GenerateRandomKey()};
    const pqsb::Params params{pqsb::MAX_COMMITMENTS, 58};
    const pqsb::SecretKey key{params, seed};
    const CTxOut spent{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({params, key.Commitments(), cosigner.GetPubKey()})})};
    CMutableTransaction mtx;
    mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 1});
    mtx.vout.emplace_back(COIN - 1000, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
    const pqsb::Signer exact{key, cosigner, mtx, 0, spent, /*output_nonce=*/false};
    for (const pqsb::prefilter::Hasher* hasher : pqsb::prefilter::Hashers()) {
        BOOST_TEST_MESSAGE("hasher " << hasher->name);
        const size_t lanes{hasher->lanes};
        const pqsb::Signer signer{key, cosigner, mtx, 0, spent, /*output_nonce=*/false, hasher};
        const auto midstates{signer.Prepare(CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG | static_cast<uint32_t>(m_rng.randbits(31)))};
        uint32_t solved{0}, passed{0};
        for (uint32_t tried{0}; tried < NONCES; tried += static_cast<uint32_t>(lanes)) {
            std::array<uint32_t, pqsb::prefilter::MAX_LANES> locktimes;
            std::array<bool, pqsb::prefilter::MAX_LANES> may_solve;
            std::iota(locktimes.begin(), locktimes.end(), LOCKTIME_THRESHOLD + tried);
            signer.Prefilter(midstates, std::span{locktimes}.first(lanes), std::span{may_solve}.first(lanes));
            for (size_t i{0}; i < lanes; ++i) {
                passed += may_solve[i];
                if (!exact.Try(midstates, locktimes[i])) continue;
                ++solved;
                BOOST_CHECK(may_solve[i]);
            }
        }
        // About one nonce in 2^11.5 solves a lock of this level, and the first position lets about one in 290 through.
        BOOST_CHECK_GT(solved, 0U);
        BOOST_CHECK_LT(passed, NONCES / 100);
    }
}

BOOST_AUTO_TEST_CASE(prefilter_hashers)
{
    // A hasher computes the two signature hashes of the first position that the search computes without it, and
    // the prefilter decides about a nonce as the search does, wherever the locktime lies in its block of the hash.
    using Limbs = pqsb::Signer::Limbs;
    const CKey cosigner{GenerateRandomKey()}, seed{GenerateRandomKey()};
    std::vector<pqsb::Params> all_params;
    // The size of the script sets where the locktime lies in the hash before the first OP_CODESEPARATOR. In the
    // hash after it the place is the same for every lock.
    for (uint32_t commitments{pqsb::POSITIONS + pqsb::PINS}; commitments <= pqsb::MAX_COMMITMENTS; ++commitments) all_params.push_back({commitments, pqsb::MAX_SIG_LEN});
    all_params.insert(all_params.end(), {pqsb::Params{pqsb::MAX_COMMITMENTS, 56}, pqsb::Params{pqsb::MAX_COMMITMENTS, 54}});

    for (const pqsb::prefilter::Hasher* hasher : pqsb::prefilter::Hashers()) {
        BOOST_TEST_MESSAGE("hasher " << hasher->name);
        BOOST_REQUIRE(hasher->lanes >= 1 && hasher->lanes <= pqsb::prefilter::MAX_LANES);
        const size_t lanes{hasher->lanes};
        std::set<uint32_t> first_places, second_places;
        size_t passed{0}, failed{0}, two_blocks{0}, shared_second{0};
        for (const pqsb::Params& params : all_params) {
            BOOST_REQUIRE(params.IsValid());
            const pqsb::SecretKey key{params, seed};
            const CTxOut spent{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({params, key.Commitments(), cosigner.GetPubKey()})})};
            CMutableTransaction mtx;
            mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 1});
            if (m_rng.randbool()) mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 0}, CScript{}, CTxIn::MAX_SEQUENCE_NONFINAL);
            mtx.vout.emplace_back(COIN - 1000, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
            const pqsb::Signer signer{key, cosigner, mtx, 0, spent, /*output_nonce=*/false, hasher};
            const pqsb::Signer exact{key, cosigner, mtx, 0, spent, /*output_nonce=*/false};
            BOOST_CHECK(signer.CheckHasher());
            const auto midstates{signer.Prepare(CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG | static_cast<uint32_t>(m_rng.randbits(31)))};
            for (size_t i{0}; i < 2; ++i) {
                const auto& tail{midstates.tails[i]};
                // The byte of the block at which the locktime starts.
                const uint32_t place{4 * static_cast<uint32_t>(std::ranges::find(tail.high, ~uint32_t{0}) - std::begin(tail.high)) + tail.shift / 8};
                (i == 0 ? first_places : second_places).insert(place);
                two_blocks += tail.count == 2;
                shared_second += tail.shared_second;
            }

            for (int round{0}; round < 4; ++round) {
                std::array<uint32_t, pqsb::prefilter::MAX_LANES> locktimes;
                for (uint32_t& locktime : locktimes) locktime = round == 0 ? std::numeric_limits<uint32_t>::max() : m_rng.rand32();
                std::array<Limbs, pqsb::prefilter::MAX_LANES> before, after;
                std::array<bool, pqsb::prefilter::MAX_LANES> may_solve;
                signer.FirstHashes(midstates, std::span{locktimes}.first(lanes), std::span{before}.first(lanes), std::span{after}.first(lanes));
                signer.Prefilter(midstates, std::span{locktimes}.first(lanes), std::span{may_solve}.first(lanes));
                for (size_t i{0}; i < lanes; ++i) {
                    BOOST_CHECK(exact.FirstHashes(midstates, locktimes[i]) == std::pair(before[i], after[i]));
                    // A nonce that solves the lock passes the prefilter.
                    if (exact.Try(midstates, locktimes[i])) BOOST_CHECK(may_solve[i]);
                    ++(may_solve[i] ? passed : failed);
                }
            }
        }
        // Many places of the locktime in a block came up, with one and with two blocks left to hash, and nonces
        // on both sides of the test. The test prefilter_tails goes through every place.
        BOOST_CHECK_GT(first_places.size(), 32U);
        BOOST_CHECK_EQUAL(second_places.size(), 1U);
        BOOST_CHECK(two_blocks > 0 && shared_second > 0 && shared_second < two_blocks);
        BOOST_CHECK(passed > 100 && failed > 100);
    }
}

BOOST_AUTO_TEST_CASE(prefilter_tails)
{
    // A hasher computes the double SHA256 of a message wherever its nonce lies in a block, with one and with two
    // blocks left to hash, and whatever follows the nonce. A lock has one such place in the hash after its first
    // OP_CODESEPARATOR, so this goes through all of them without one.
    constexpr std::array<uint32_t, 4> EDGES{0, 1, 0x80000000, std::numeric_limits<uint32_t>::max()};
    for (const pqsb::prefilter::Hasher* hasher : pqsb::prefilter::Hashers()) {
        BOOST_TEST_MESSAGE("hasher " << hasher->name);
        size_t two_blocks{0}, shared_second{0};
        for (size_t before{0}; before < 3 * 64; ++before) {
            for (size_t after{0}; after <= 48; ++after) {
                const auto prefix{m_rng.randbytes(before)};
                const auto suffix{m_rng.randbytes(after)};
                const auto tail{pqsb::prefilter::MakeTail(prefix, suffix, m_rng.randbool() ? hasher : nullptr)};
                two_blocks += tail.count == 2;
                shared_second += tail.shared_second;
                std::array<uint32_t, pqsb::prefilter::MAX_LANES> nonces;
                for (uint32_t& nonce : nonces) nonce = m_rng.randbool() ? m_rng.rand32() : EDGES[m_rng.randrange(EDGES.size())];
                std::array<uint64_t, 4 * pqsb::prefilter::MAX_LANES> limbs{};
                hasher->hash(tail, nonces.data(), limbs.data());
                for (size_t i{0}; i < hasher->lanes; ++i) {
                    const uint256 expected{(HashWriter{} << std::span{prefix} << nonces[i] << std::span{suffix}).GetHash()};
                    for (size_t limb{0}; limb < 4; ++limb) BOOST_CHECK_EQUAL(limbs[4 * i + limb], ReadBE64(expected.begin() + 24 - 8 * limb));
                }
            }
        }
        BOOST_CHECK(two_blocks > 0 && shared_second > 0 && shared_second < two_blocks);
    }
}

BOOST_AUTO_TEST_CASE(sign_prefiltered)
{
    // The search finds a signature with every hasher and without the prefilter.
    const CKey cosigner{GenerateRandomKey()}, seed{GenerateRandomKey()};
    const pqsb::Params params{pqsb::MAX_COMMITMENTS, 58};
    const pqsb::SecretKey key{params, seed};
    const CTxOut spent{COIN, GetScriptForDestination(WitnessV0ScriptHash{pqsb::BuildScript({params, key.Commitments(), cosigner.GetPubKey()})})};
    std::vector<const pqsb::prefilter::Hasher*> hashers{pqsb::prefilter::Hashers()};
    hashers.push_back(nullptr);
    for (const pqsb::prefilter::Hasher* hasher : hashers) {
        CMutableTransaction mtx;
        mtx.vin.emplace_back(COutPoint{Txid::FromUint256(m_rng.rand256()), 1});
        mtx.vout.emplace_back(COIN - 1000, GetScriptForDestination(WitnessV0KeyHash{cosigner.GetPubKey()}));
        BOOST_REQUIRE(pqsb::Sign(key, cosigner, mtx, 0, spent, {.threads = 4, .output_nonce = false, .hasher = hasher}));
        BOOST_CHECK(mtx.nLockTime >= LOCKTIME_THRESHOLD && mtx.nLockTime < LOCKTIME_THRESHOLD + (1U << pqsb::NONCE_LOCKTIME_BITS));
        BOOST_CHECK(mtx.vin[0].nSequence >= CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG && mtx.vin[0].nSequence < CTxIn::SEQUENCE_FINAL);
        BOOST_CHECK(Verify(mtx, spent));
    }
}

BOOST_AUTO_TEST_SUITE_END()

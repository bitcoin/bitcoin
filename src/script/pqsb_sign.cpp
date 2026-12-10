// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb_sign.h>

#include <addresstype.h>
#include <arith_uint256.h>
#include <crypto/common.h>
#include <hash.h>
#include <key.h>
#include <policy/policy.h>
#include <prevector.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <random.h>
#include <script/interpreter.h>
#include <script/pqsb.h>
#include <script/pqsb_prefilter.h>
#include <script/script.h>
#include <script/verify_flags.h>
#include <secp256k1.h>
#include <span.h>
#include <streams.h>
#include <tinyformat.h>
#include <uint256.h>
#include <util/check.h>
#include <util/exception.h>
#include <util/log.h>
#include <util/threadnames.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <compare>
#include <cstdlib>
#include <exception>
#include <limits>
#include <numeric>
#include <ranges>
#include <string>
#include <system_error>
#include <thread>
#include <utility>

namespace pqsb {
namespace {
using Num = arith_uint256;
using Limbs = Signer::Limbs;

//! Order of the secp256k1 group. All scalars are reduced modulo it.
const Num ORDER{UintToArith256(uint256{"fffffffffffffffffffffffffffffffebaaedce6af48a03bbfd25e8cd0364141"})};
//! 1/2. The x-coordinate R of half the generator is short and is the first component of all signatures here.
const Num HALF{UintToArith256(uint256{"7fffffffffffffffffffffffffffffff5d576e7357a4501ddfe92f46681b20a1"})};
constexpr std::array<unsigned char, 21> R{0x3b, 0x78, 0xce, 0x56, 0x3f, 0x89, 0xa0, 0xed, 0x94, 0x14, 0xf5,
                                          0xaa, 0x28, 0xad, 0x0d, 0x96, 0xd6, 0x79, 0x5f, 0x9c, 0x63};
//! 1/R
const Num R_INVERSE{UintToArith256(uint256{"8eb3eaf183366f8dec875d3d1a86c367b75ca84a06febfc7bd1b542981399a44"})};
//! Size of a signature without its second component.
constexpr uint32_t SIG_OVERHEAD{28};
//! Number of nonces that a thread tries with one nSequence.
constexpr uint64_t BATCH{1 << 14};
//! Most by which twice the difference of the most significant limbs of two digests is off the prefix of the challenge.
constexpr uint64_t FIRST_PREFIX_ERROR{2};

Num FromBytes(std::span<const unsigned char> big_endian)
{
    uint256 reversed;
    std::ranges::reverse_copy(big_endian, reversed.begin());
    return UintToArith256(reversed);
}

uint256 ToBytes(const Num& num)
{
    uint256 big_endian{ArithToUint256(num)};
    std::ranges::reverse(big_endian);
    return big_endian;
}

Num ToScalar(const uint256& digest)
{
    const Num num{FromBytes(digest)};
    return num >= ORDER ? Num{num - ORDER} : num;
}

Num Negate(const Num& a) { return a == 0 ? a : Num{ORDER - a}; }
Num Add(const Num& a, const Num& b) { return a >= ORDER - b ? Num{a - (ORDER - b)} : Num{a + b}; }
Num Subtract(const Num& a, const Num& b) { return Add(a, Negate(b)); }

//! a - b - borrow modulo 2^64, as the sum of a, the complement of b and one, in halves that do not wrap around.
uint64_t SubtractLimb(uint64_t a, uint64_t b, bool borrow)
{
    const uint64_t low{(a & 0xffffffff) + (~b & 0xffffffff) + !borrow};
    const uint64_t high{(a >> 32) + (~b >> 32) + (low >> 32)};
    return (high & 0xffffffff) << 32 | (low & 0xffffffff);
}

Limbs ToLimbs(const uint256& digest)
{
    Limbs limbs;
    for (int i{0}; i < 4; ++i) limbs[i] = ReadBE64(digest.begin() + 24 - 8 * i);
    return limbs;
}

//! Most significant 64 bits of twice the difference of two digests modulo the order, give or take one.
uint64_t ChallengePrefix(std::span<const uint64_t, 4> before, std::span<const uint64_t, 4> after)
{
    uint64_t limbs[4];
    bool borrow{false};
    for (int i{0}; i < 4; ++i) {
        const uint64_t a{after[i]}, b{before[i]};
        limbs[i] = SubtractLimb(a, b, borrow);
        // Without a branch: the digests are random, so one would be mispredicted every other time.
        borrow = static_cast<bool>(static_cast<int>(a < b) | (static_cast<int>(a == b) & static_cast<int>(borrow)));
    }
    return (limbs[3] & (std::numeric_limits<uint64_t>::max() >> 1)) << 1 | limbs[2] >> 63;
}

//! Product of two scalars that are not zero.
Num Multiply(const Num& a, const Num& b)
{
    uint256 product{ToBytes(a)};
    Assert(secp256k1_ec_seckey_tweak_mul(secp256k1_context_static, product.data(), ToBytes(b).data()));
    return FromBytes(product);
}

CPubKey PubKey(const Num& secret)
{
    const uint256 bytes{ToBytes(secret)};
    CKey key;
    key.Set(bytes.begin(), bytes.end(), /*fCompressedIn=*/true);
    return key.GetPubKey();
}

//! Bounds of the second component of a signature of exactly this size. The larger one is L in the paper.
std::pair<Num, Num> ComponentRange(uint32_t sig_len)
{
    const int bits{8 * static_cast<int>(sig_len - SIG_OVERHEAD)};
    return {bits == 8 ? Num{1} : Num{Num{1} << (bits - 9)}, (Num{1} << (bits - 1)) - Num{1}};
}

//! DER encoding of the signature (R, s) with its sighash type. That of a secret scalar is a secret as well.
SecureVector<unsigned char> EncodeSig(const Num& s)
{
    const uint256 bytes{ToBytes(s)};
    SecureVector<unsigned char> component{std::ranges::find_if(bytes, [](unsigned char byte) { return byte != 0; }), bytes.end()};
    if (component.front() & 0x80) component.insert(component.begin(), 0);
    SecureVector<unsigned char> sig{0x30, static_cast<unsigned char>(SIG_OVERHEAD - 3 + component.size()), 0x02, R.size()};
    sig.insert(sig.end(), R.begin(), R.end());
    sig.insert(sig.end(), {0x02, static_cast<unsigned char>(component.size())});
    sig.insert(sig.end(), component.begin(), component.end());
    sig.push_back(SIGHASH_ALL);
    return sig;
}

//! A uniform number below the bound.
Num Uniform(const HashWriter& hasher, const Num& bound)
{
    for (uint32_t counter{0};; ++counter) {
        Num candidate{UintToArith256((HashWriter{hasher} << counter).GetSHA256())};
        candidate >>= 256 - bound.bits();
        if (candidate < bound) return candidate;
    }
}

//! The pool of commitments while the script takes them out of it.
struct Run {
    std::vector<uint32_t> pool;
    std::array<int64_t, POSITIONS> numbers{};
    //! What the witness numbers of the positions of a pin have to select.
    std::array<int64_t, PINS> selected{};
    //! Bits for the openings and for the pins that were used.
    uint32_t used{0};
};

int64_t Join(const Pin& pin, const std::array<int64_t, POSITIONS>& numbers)
{
    const int64_t first{numbers[pin.positions[0]]}, second{numbers[pin.positions[1]]};
    return pin.count == 3 ? first - second + numbers[pin.positions[2]] : std::abs(first - second);
}

//! The pool after a step took this commitment, if the script accepts that.
std::optional<Run> Take(const Run& run, const Step& step, uint32_t commitment)
{
    const auto it{std::ranges::find(run.pool, commitment)};
    if (it == run.pool.end()) return {};
    Run next{run};
    const int64_t number{it - run.pool.begin() + step.above};
    next.pool.erase(next.pool.begin() + (it - run.pool.begin()));
    if (step.pin) {
        next.selected[step.index] = number;
        return next;
    }
    next.numbers[step.index] = number;
    // The position whose number a pin fetches first is the last one to get its number.
    for (uint32_t i{0}; i < PINS; ++i) {
        if (PIN_LAYOUT[i].positions[0] == step.index && Join(PIN_LAYOUT[i], next.numbers) != next.selected[i]) return {};
    }
    return next;
}

//! The commitments that the last pin can select. No later pin moves the pool before its positions are done, so
//! their numbers are known up to which of their commitments are below that of the pin.
std::vector<uint32_t> LastPinCandidates(Run run, size_t at, std::span<const uint32_t> opened)
{
    const Step& step{STEPS[at]};
    const Pin& pin{PIN_LAYOUT[step.index]};
    const std::vector<uint32_t> pool{run.pool};
    do {
        const Step& next{STEPS[++at]};
        const auto it{std::ranges::find(run.pool, opened[next.index])};
        if (it == run.pool.end()) return {};
        run.numbers[next.index] = it - run.pool.begin() + next.above;
        run.pool.erase(it);
    } while (STEPS[at].index != pin.positions[0]);
    std::vector<uint32_t> candidates;
    for (uint32_t below{0}; below < 1U << pin.count; ++below) {
        auto numbers{run.numbers};
        for (uint32_t i{0}; i < pin.count; ++i) numbers[pin.positions[i]] -= below >> i & 1;
        const int64_t index{Join(pin, numbers) - step.above};
        if (index < 0 || index >= static_cast<int64_t>(pool.size())) continue;
        const uint32_t candidate{pool[index]};
        bool fits{std::ranges::find(opened, candidate) == opened.end()};
        for (uint32_t i{0}; i < pin.count; ++i) fits = fits && (candidate < opened[pin.positions[i]]) == ((below >> i & 1) != 0);
        if (fits) candidates.push_back(candidate);
    }
    return candidates;
}

// NOLINTNEXTLINE(misc-no-recursion)
bool FindPins(const Run& run, size_t at, std::span<const uint32_t> opened, Selection& selection)
{
    if (at == STEPS.size()) {
        selection.numbers.assign(run.numbers.begin(), run.numbers.end());
        return true;
    }
    const Step& step{STEPS[at]};
    if (!step.pin) {
        const auto next{Take(run, step, opened[step.index])};
        return next && FindPins(*next, at + 1, opened, selection);
    }
    for (const uint32_t candidate : step.index == PINS - 1 ? LastPinCandidates(run, at, opened) : run.pool) {
        if (std::ranges::find(opened, candidate) != opened.end()) continue;
        selection.pins[step.index] = candidate;
        if (FindPins(*Assert(Take(run, step, candidate)), at + 1, opened, selection)) return true;
    }
    return false;
}

// NOLINTNEXTLINE(misc-no-recursion)
uint64_t CountFrom(const Run& run, size_t at, std::span<const uint32_t> opened, std::span<const uint32_t> pins)
{
    if (at == STEPS.size()) return 1;
    const Step& step{STEPS[at]};
    const auto choices{step.pin ? pins : opened};
    uint64_t count{0};
    for (uint32_t i{0}; i < choices.size(); ++i) {
        const uint32_t bit{1U << (step.pin ? POSITIONS + i : i)};
        if (run.used & bit) continue;
        auto next{Take(run, step, choices[i])};
        if (!next) continue;
        next->used |= bit;
        count += CountFrom(*next, at + 1, opened, pins);
    }
    return count;
}

//! A value of nSequence that is no relative lock time and lets nLockTime count.
uint32_t RandomSequence(FastRandomContext& rng)
{
    const uint32_t sequence{CTxIn::SEQUENCE_LOCKTIME_DISABLE_FLAG | static_cast<uint32_t>(rng.randbits(31))};
    return sequence == CTxIn::SEQUENCE_FINAL ? sequence - 1 : sequence;
}

std::vector<uint32_t> Pool(const Params& params)
{
    std::vector<uint32_t> pool(params.commitments);
    std::iota(pool.begin(), pool.end(), 0);
    return pool;
}
} // namespace

SecretKey::SecretKey(const Params& params, const CKey& seed) : m_params{params}
{
    Assert(params.IsValid() && seed.IsValid());
    // A challenge may be within reach of one scalar or negated scalar only, so there are gaps of more
    // than twice the reach between them: every scalar is drawn from the start of a cell of its own.
    const Num reach{ComponentRange(MAX_SIG_LEN).second};
    const Num width{((ORDER - Num{1}) / Num{2} - reach - reach) / Num{params.commitments}};
    const Num spread{width - reach - reach - Num{1}};

    HashWriter cell_hasher{TaggedHash("PQSB/cell")}, scalar_hasher{TaggedHash("PQSB/scalar")};
    cell_hasher.write(std::span{seed.begin(), seed.end()});
    scalar_hasher.write(std::span{seed.begin(), seed.end()});
    std::vector<uint32_t> cells{Pool(params)};
    for (uint32_t i{params.commitments - 1}; i > 0; --i) {
        std::swap(cells[i], cells[Uniform(HashWriter{cell_hasher} << i, Num{i + 1}).GetLow64()]);
    }
    for (uint32_t i{0}; i < params.commitments; ++i) {
        m_scalars.emplace_back(reach + Num{1} + width * cells[i] + Uniform(HashWriter{scalar_hasher} << i, spread));
        m_commitments.push_back(Hash160(Opening(i)));
    }
}

SecureVector<unsigned char> SecretKey::Opening(uint32_t scalar) const
{
    return EncodeSig(m_scalars.at(scalar));
}

CScript NonceScript(const uint256& nonce)
{
    return CScript{} << OP_RETURN << ToByteVector(nonce);
}

std::optional<Selection> Select(const Params& params, std::span<const uint32_t> opened)
{
    Assert(opened.size() == POSITIONS);
    Selection selection{.numbers = {}, .pins = std::vector<uint32_t>(PINS)};
    if (!FindPins({.pool = Pool(params)}, 0, opened, selection)) return {};
    return selection;
}

uint64_t CountArrangements(const Params& params, std::span<const uint32_t> opened, std::span<const uint32_t> pins)
{
    Assert(opened.size() == POSITIONS && pins.size() == PINS);
    return CountFrom({.pool = Pool(params)}, 0, opened, pins);
}

struct Signer::Match {
    uint32_t scalar;
    //! Whether the challenge is close to the negated scalar.
    bool negated;
    //! Second component of the short signature.
    Num distance;
};

Signer::Signer(const SecretKey& key, const CKey& cosigner, const CMutableTransaction& tx, unsigned int nIn, const CTxOut& spent, bool output_nonce, const prefilter::Hasher* hasher)
    : m_key{key}, m_cosigner{cosigner}, m_tx{tx}, m_in{nIn}, m_spent{spent},
      m_script{BuildScript({key.GetParams(), key.Commitments(), cosigner.GetPubKey()})}, m_output_nonce{output_nonce},
      m_hasher{output_nonce ? nullptr : hasher}
{
    Assert(m_in < m_tx.vin.size() && m_tx.vin[m_in].scriptSig.empty());
    Assert(!m_output_nonce || (!m_tx.vout.empty() && m_tx.vout.back().scriptPubKey.size() == NonceScript().size()));
    Assert(m_spent.scriptPubKey == GetScriptForDestination(WitnessV0ScriptHash{m_script}));

    m_points.reserve(2 * key.Scalars().size());
    m_prefixes.reserve(2 * key.Scalars().size());
    for (uint32_t i{0}; i < key.Scalars().size(); ++i) {
        m_points.push_back({key.Scalars()[i], i, false});
        m_points.push_back({ORDER - key.Scalars()[i], i, true});
    }
    std::ranges::sort(m_points, {}, &Point::value);
    for (const Point& point : m_points) m_prefixes.push_back((point.value >> 192).GetLow64());
    for (uint32_t i{0}; i < POSITIONS; ++i) {
        const auto [min, max]{ComponentRange(key.GetParams().SigLen(i))};
        m_ranges.push_back({min, max, (max >> 192).GetLow64() + 2});
    }
    if (m_hasher) m_first_buckets = NearBuckets(m_prefixes, m_ranges[0].coarse + FIRST_PREFIX_ERROR);

    DataStream outputs;
    for (const CTxOut& txout : m_tx.vout) outputs << txout;
    m_outputs.write(std::span{outputs.data(), outputs.size() - (m_output_nonce ? uint256::size() : 0)});

    HashWriter prevouts;
    for (const CTxIn& txin : m_tx.vin) prevouts << txin.prevout;
    m_hash_prevouts = prevouts.GetHash();
    m_start << m_tx.version << m_hash_prevouts;

    m_codes.push_back(m_script);
    opcodetype opcode;
    for (auto it{m_script.begin()}; it != m_script.end();) {
        Assert(m_script.GetOp(it, opcode));
        if (opcode == OP_CODESEPARATOR) m_codes.emplace_back(it, m_script.end());
    }
}

Signer::Midstates Signer::Prepare(uint32_t sequence) const
{
    HashWriter sequences;
    for (unsigned int i{0}; i < m_tx.vin.size(); ++i) sequences << (i == m_in ? sequence : m_tx.vin[i].nSequence);
    const uint256 hash_sequences{sequences.GetHash()};
    HashWriter start{m_start};
    start << hash_sequences << m_tx.vin[m_in].prevout;
    const uint256 hash_outputs{HashWriter{m_outputs}.GetHash()};

    Midstates midstates{sequence, {}, {}};
    for (const CScript& code : m_codes) {
        midstates.digests.push_back(start);
        midstates.digests.back() << code << m_spent.nValue << sequence;
        if (!m_output_nonce) midstates.digests.back() << hash_outputs;
    }
    if (m_hasher) {
        // The hasher starts at the block that holds the locktime, which only the sighash type follows.
        std::array<unsigned char, 4> hash_type;
        WriteLE32(hash_type.data(), SIGHASH_ALL);
        for (size_t i{0}; i < midstates.tails.size(); ++i) {
            DataStream preimage;
            preimage << m_tx.version << m_hash_prevouts << hash_sequences << m_tx.vin[m_in].prevout << m_codes[i] << m_spent.nValue << sequence << hash_outputs;
            midstates.tails[i] = prefilter::MakeTail(MakeUCharSpan(preimage), hash_type, m_hasher);
        }
    }
    return midstates;
}

bool NearAny(std::span<const uint64_t> sorted, uint64_t value, uint64_t bound)
{
    if (sorted.empty()) return false;
    // The number of values below this one, by a binary search that multiplies where it would branch.
    const uint64_t* base{sorted.data()};
    for (size_t size{sorted.size()}; size > 1;) {
        const size_t half{size / 2};
        base += half * static_cast<size_t>(base[half - 1] < value);
        size -= half;
    }
    const size_t index{static_cast<size_t>(base - sorted.data()) + static_cast<size_t>(*base < value)};
    // The closest value on either side, if there is one.
    const uint64_t above{sorted[index - static_cast<size_t>(index == sorted.size())]}, below{sorted[index - static_cast<size_t>(index > 0)]};
    const uint64_t distance_above{above >= value ? above - value : std::numeric_limits<uint64_t>::max()};
    const uint64_t distance_below{below < value ? value - below : std::numeric_limits<uint64_t>::max()};
    return static_cast<bool>(static_cast<int>(distance_above <= bound) | static_cast<int>(distance_below <= bound));
}

SecureVector<uint64_t> NearBuckets(std::span<const uint64_t> points, uint64_t bound)
{
    constexpr int SHIFT{64 - NEAR_BUCKET_BITS};
    constexpr uint64_t COUNT{uint64_t{1} << NEAR_BUCKET_BITS}, WIDTH{uint64_t{1} << SHIFT};
    SecureVector<uint64_t> buckets(COUNT / 64);
    for (const uint64_t point : points) {
        // The window of a point starts in the bucket of its lowest value and may wrap around. A window nearly as
        // wide as all values together takes all buckets.
        const uint64_t lowest{SubtractLimb(point, bound, /*borrow=*/false)};
        const bool all{bound >= (uint64_t{1} << 63) - WIDTH};
        const uint64_t last{all ? COUNT - 1 : ((lowest & (WIDTH - 1)) + 2 * bound) >> SHIFT};
        for (uint64_t i{0}; i <= last; ++i) {
            const uint64_t bucket{((lowest >> SHIFT) + i) % COUNT};
            buckets[bucket / 64] |= uint64_t{1} << (bucket % 64);
        }
    }
    return buckets;
}

bool Signer::Near(uint32_t position, uint64_t prefix) const
{
    // Which half a binary search goes on in depends on the secret scalars and is as good as random, so a branch
    // would be mispredicted every other time.
    return NearAny(m_prefixes, prefix, m_ranges[position].coarse);
}

std::pair<Limbs, Limbs> Signer::FirstHashes(const Midstates& midstates, uint32_t locktime) const
{
    const auto digest{[&](size_t separators) {
        return ToLimbs((HashWriter{midstates.digests[separators]} << locktime << int32_t{SIGHASH_ALL}).GetHash());
    }};
    Assert(!m_output_nonce);
    return {digest(0), digest(1)};
}

void Signer::FirstHashes(const Midstates& midstates, std::span<const uint32_t> locktimes, std::span<Limbs> before, std::span<Limbs> after) const
{
    Assert(m_hasher && locktimes.size() == m_hasher->lanes && before.size() == locktimes.size() && after.size() == locktimes.size());
    std::array<uint64_t, 4 * prefilter::MAX_LANES> limbs;
    for (const auto& [tail, digests] : {std::pair{&midstates.tails[0], before}, std::pair{&midstates.tails[1], after}}) {
        m_hasher->hash(*tail, locktimes.data(), limbs.data());
        for (size_t i{0}; i < digests.size(); ++i) std::copy_n(limbs.begin() + 4 * i, 4, digests[i].begin());
    }
}

void Signer::Prefilter(const Midstates& midstates, std::span<const uint32_t> locktimes, std::span<bool> may_solve) const
{
    // A hasher writes the four limbs of every digest one after the other.
    std::array<uint64_t, 4 * prefilter::MAX_LANES> before, after;
    const size_t lanes{locktimes.size()};
    Assert(m_hasher && lanes == m_hasher->lanes && lanes <= prefilter::MAX_LANES && may_solve.size() == lanes);
    m_hasher->hash(midstates.tails[0], locktimes.data(), before.data());
    m_hasher->hash(midstates.tails[1], locktimes.data(), after.data());
    for (size_t i{0}; i < lanes; ++i) {
        // Twice the difference of the most significant limbs alone is the prefix of the challenge up to
        // FIRST_PREFIX_ERROR: the limbs below them take one from the difference or nothing, and give the lowest
        // bit of its double. Its bucket tells about nearly every nonce that it does not solve the first position,
        // so the limbs below and the search among the points are for the few that are left.
        const uint64_t difference{SubtractLimb(after[4 * i + 3], before[4 * i + 3], /*borrow=*/false)};
        const uint64_t approximate{(difference & (std::numeric_limits<uint64_t>::max() >> 1)) << 1};
        may_solve[i] = InNearBuckets(m_first_buckets, approximate) &&
                       Near(0, ChallengePrefix(std::span{before}.subspan(4 * i).first<4>(), std::span{after}.subspan(4 * i).first<4>()));
    }
}

bool Signer::CheckHasher() const
{
    if (!m_hasher) return true;
    FastRandomContext rng;
    const auto midstates{Prepare(RandomSequence(rng))};
    std::array<uint32_t, prefilter::MAX_LANES> locktimes;
    std::array<Limbs, prefilter::MAX_LANES> before, after;
    const size_t lanes{m_hasher->lanes};
    for (uint32_t& locktime : locktimes) locktime = LOCKTIME_THRESHOLD + static_cast<uint32_t>(rng.randbits(NONCE_LOCKTIME_BITS));
    FirstHashes(midstates, std::span{locktimes}.first(lanes), std::span{before}.first(lanes), std::span{after}.first(lanes));
    for (size_t i{0}; i < lanes; ++i) {
        if (FirstHashes(midstates, locktimes[i]) != std::pair{before[i], after[i]}) return false;
    }
    return true;
}

std::optional<Signer::Match> Signer::Find(uint32_t position, const uint256& before, const uint256& after) const
{
    // A position is solved if twice the difference of the digests around its OP_CODESEPARATOR is close to a
    // scalar or its negation. Their distance is then the second component of a short signature. No point
    // is that close to zero, so the distance does not wrap around.
    const Range& range{m_ranges[position]};
    if (!Near(position, ChallengePrefix(ToLimbs(before), ToLimbs(after)))) return {};

    const Num difference{Subtract(ToScalar(after), ToScalar(before))};
    const Num challenge{Add(difference, difference)};
    const auto above{std::ranges::lower_bound(m_points, challenge, {}, &Point::value)};
    for (const auto& point : {above, above == m_points.begin() ? m_points.end() : std::prev(above)}) {
        if (point == m_points.end()) continue;
        const Num distance{point->value > challenge ? point->value - challenge : challenge - point->value};
        if (distance >= range.min && distance <= range.max) return Match{point->scalar, point->negated, distance};
    }
    return {};
}

std::optional<CMutableTransaction> Signer::Try(const Midstates& midstates, uint32_t locktime, const uint256& output) const
{
    const Params& params{m_key.GetParams()};
    const uint256 hash_outputs{m_output_nonce ? (HashWriter{m_outputs} << output).GetHash() : uint256{}};
    const auto digest{[&](size_t separators) {
        HashWriter writer{midstates.digests[separators]};
        if (m_output_nonce) writer << hash_outputs;
        return (writer << locktime << int32_t{SIGHASH_ALL}).GetHash();
    }};

    // Nearly all nonces fail at the first position.
    const uint256 first{digest(0)}, second{digest(1)};
    const auto first_match{Find(0, first, second)};
    if (!first_match) return {};
    std::array<uint256, POSITIONS + 1> digests;
    std::vector<Match> matches;
    std::vector<uint32_t> opened;
    digests[0] = first;
    digests[1] = second;
    matches.push_back(*first_match);
    opened.push_back(first_match->scalar);
    for (uint32_t i{1}; i < POSITIONS; ++i) {
        digests[i + 1] = digest(i + 1);
        const auto match{Find(i, digests[i], digests[i + 1])};
        if (!match) return {};
        matches.push_back(*match);
        opened.push_back(match->scalar);
    }
    const auto selection{Select(params, opened)};
    if (!selection || CountArrangements(params, opened, selection->pins) > MAX_ARRANGEMENTS) return {};

    std::vector<std::vector<unsigned char>> stack(1);
    for (const uint32_t pin : selection->pins) {
        const auto pinned{m_key.Opening(pin)};
        stack.push_back(ToByteVector((HashWriter{} << std::span{pinned}).GetSHA256()));
    }
    for (const uint32_t i : std::views::iota(0U, POSITIONS) | std::views::reverse) {
        // The keys A and B are those under which the opening and the short signature verify.
        Num half_scalar{Multiply(m_key.Scalars()[matches[i].scalar], HALF)};
        if (!matches[i].negated) half_scalar = Negate(half_scalar);
        const Num a{Subtract(half_scalar, ToScalar(digests[i]))};
        const Num b{Subtract(Negate(half_scalar), ToScalar(digests[i + 1]))};
        if (a == 0 || b == 0) return {};
        stack.push_back(ToByteVector(EncodeSig(matches[i].distance)));
        stack.push_back(ToByteVector(PubKey(Multiply(a, R_INVERSE))));
        stack.push_back(ToByteVector(m_key.Opening(matches[i].scalar)));
        stack.push_back(ToByteVector(PubKey(Multiply(b, R_INVERSE))));
        stack.push_back(CScriptNum::serialize(selection->numbers[i]));
    }
    Assert(m_cosigner.Sign(digests[POSITIONS], stack.front()));
    stack.front().push_back(SIGHASH_ALL);
    stack.emplace_back(m_script.begin(), m_script.end());

    CMutableTransaction tx{m_tx};
    tx.nLockTime = locktime;
    tx.vin[m_in].nSequence = midstates.sequence;
    if (m_output_nonce) tx.vout.back().scriptPubKey = NonceScript(output);
    tx.vin[m_in].scriptWitness = CScriptWitness{stack};
    const MutableTransactionSignatureChecker checker{&tx, m_in, m_spent.nValue, MissingDataBehavior::FAIL};
    if (!Assume(VerifyScript(tx.vin[m_in].scriptSig, m_spent.scriptPubKey, &tx.vin[m_in].scriptWitness, STANDARD_SCRIPT_VERIFY_FLAGS, checker))) {
        // The search goes on, so without this a lock whose signatures never verify looks like one that takes long.
        LogError("Dropped a signature of PQSB input %s that does not verify", tx.vin[m_in].prevout.ToString());
        return {};
    }
    return tx;
}

std::optional<uint64_t> Sign(const SecretKey& key, const CKey& cosigner, CMutableTransaction& tx, unsigned int nIn, const CTxOut& spent, const SignOptions& options)
{
    // A hasher that does not compute the signature hashes of Try would let no solution through: search without it.
    const prefilter::Hasher* hasher{options.hasher.value_or(prefilter::BestHasher())};
    if (hasher) {
        const bool agrees{Signer{key, cosigner, tx, nIn, spent, options.output_nonce, hasher}.CheckHasher()};
        if (!Assume(agrees)) hasher = nullptr;
    }
    const Signer signer{key, cosigner, tx, nIn, spent, options.output_nonce, hasher};
    const size_t lanes{signer.GetHasher() ? signer.GetHasher()->lanes : 0};
    std::atomic<uint64_t> tries{0};
    std::atomic<bool> done{false};
    std::optional<CMutableTransaction> signed_tx;
    const auto search{[&] {
        FastRandomContext rng;
        while (!done) {
            const auto midstates{signer.Prepare(options.output_nonce ? tx.vin[nIn].nSequence : RandomSequence(rng))};
            uint64_t batch{0};
            while (batch < BATCH && !done) {
                if (lanes == 0) {
                    ++batch;
                    auto solution{options.output_nonce ? signer.Try(midstates, tx.nLockTime, rng.rand256()) :
                                                         signer.Try(midstates, LOCKTIME_THRESHOLD + static_cast<uint32_t>(rng.randbits(NONCE_LOCKTIME_BITS)))};
                    // Only the first thread with a solution gets to store it.
                    if (solution && !done.exchange(true)) signed_tx = std::move(solution);
                    continue;
                }
                // Nearly all nonces fail at the first position, which the prefilter finds out for several of them at once.
                std::array<uint32_t, prefilter::MAX_LANES> locktimes;
                std::array<bool, prefilter::MAX_LANES> may_solve;
                // The nonces are drawn as without the prefilter: a random locktime for every one of them.
                for (size_t i{0}; i < lanes; ++i) locktimes[i] = LOCKTIME_THRESHOLD + static_cast<uint32_t>(rng.randbits(NONCE_LOCKTIME_BITS));
                signer.Prefilter(midstates, std::span{locktimes}.first(lanes), std::span{may_solve}.first(lanes));
                batch += lanes;
                for (size_t i{0}; i < lanes; ++i) {
                    if (!may_solve[i]) continue;
                    auto solution{signer.Try(midstates, locktimes[i])};
                    if (solution && !done.exchange(true)) signed_tx = std::move(solution);
                }
            }
            tries += batch;
            if (options.interrupted(batch)) done = true;
        }
    }};
    std::vector<std::thread> threads;
    for (int i{1}; i < options.threads; ++i) {
        // The search works with the threads that could be started.
        try {
            threads.emplace_back([&search, i] {
                const std::string name{strprintf("pqsb.%d", i)};
                util::ThreadRename(name);
                try {
                    search();
                } catch (const std::exception& e) {
                    PrintExceptionContinue(&e, name);
                    throw;
                }
            });
        } catch (const std::system_error&) {
            break;
        }
    }
    search();
    for (std::thread& thread : threads) thread.join();
    if (!signed_tx) return {};
    tx = std::move(*signed_tx);
    return tries;
}
} // namespace pqsb

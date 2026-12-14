// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_SCRIPT_PQSB_SIGN_H
#define BITCOIN_SCRIPT_PQSB_SIGN_H

#include <arith_uint256.h>
#include <attributes.h>
#include <hash.h>
#include <primitives/transaction.h>
#include <script/pqsb.h>
#include <script/pqsb_prefilter.h>
#include <script/script.h>
#include <support/allocators/secure.h>
#include <uint256.h>

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <utility>
#include <vector>

class CKey;

namespace pqsb {
//! A vector for secrets: its memory is not swapped to disk and is wiped when it is freed.
template <typename T>
using SecureVector = std::vector<T, secure_allocator<T>>;

/** The secret scalars behind the commitments of a lock. They sign one transaction only. */
class SecretKey
{
    Params m_params;
    SecureVector<arith_uint256> m_scalars;
    std::vector<uint160> m_commitments;

public:
    //! The seed is 32 secret bytes in a key object. They must not be used for anything else, also not as a key.
    SecretKey(const Params& params, const CKey& seed);
    SecretKey(const SecretKey&) = delete;
    SecretKey& operator=(const SecretKey&) = delete;

    const Params& GetParams() const { return m_params; }
    const SecureVector<arith_uint256>& Scalars() const { return m_scalars; }
    const std::vector<uint160>& Commitments() const { return m_commitments; }
    //! The signature encoding of a scalar that its commitment hashes.
    SecureVector<unsigned char> Opening(uint32_t scalar) const;
};

//! Script of an output that carries the nonce. It has to be the last output of a spending transaction.
CScript NonceScript(const uint256& nonce = {});

//! As nLockTime the search uses the 2^29 times from LOCKTIME_THRESHOLD, which are before the genesis block of every chain.
inline constexpr int NONCE_LOCKTIME_BITS{29};

struct Selection {
    //! Witness number of every position: the depth of its commitment on the stack when the script takes it.
    std::vector<uint32_t> numbers;
    //! Commitment whose tag every pin shows.
    std::vector<uint32_t> pins;
};

//! The witness numbers and the commitments for the pins with which the script accepts these commitments at the
//! positions, in this order. About half of all orders have none. Where the pins have more than one choice, a
//! fixed order of search decides.
std::optional<Selection> Select(const Params& params, std::span<const uint32_t> opened);

//! Number of ways to give these openings to the positions and the tags of these commitments to the pins that
//! the script accepts.
uint64_t CountArrangements(const Params& params, std::span<const uint32_t> opened, std::span<const uint32_t> pins);

//! Whether a value of `sorted`, which is ascending, differs from `value` by at most `bound`. The comparisons with the
//! values are written without branches, because a branch predictor cannot guess them. This is not constant time.
bool NearAny(std::span<const uint64_t> sorted, uint64_t value, uint64_t bound);

//! Most significant 64 bits of twice the difference of two digests modulo the order of the group, the prefix of
//! their challenge, give or take one. A digest is four limbs of 64 bits, the least significant first.
uint64_t ChallengePrefix(std::span<const uint64_t, 4> before, std::span<const uint64_t, 4> after);

//! Most by which FirstPrefix is off the prefix of a challenge.
inline constexpr uint64_t FIRST_PREFIX_ERROR{2};

//! Most significant 64 bits of twice the difference of two digests modulo 2^256, the prefix of their challenge,
//! from the most significant limbs of the digests alone. It is off by at most FIRST_PREFIX_ERROR: the limbs below
//! take one from the difference or nothing, and give the lowest bit of its double.
uint64_t FirstPrefix(uint64_t before, uint64_t after);

//! Number of the most significant bits of a value that give its bucket.
inline constexpr int NEAR_BUCKET_BITS{16};

/**
 * The buckets of all values that differ from one of `points` by at most `bound`, modulo 2^64: bit b % 64 of
 * word b / 64 is set for bucket b. Nearly all values that are far from every point are in none of them, which one
 * look at a bit tells, where NearAny takes a step for every bit of the number of points.
 */
SecureVector<uint64_t> NearBuckets(std::span<const uint64_t> points, uint64_t bound);

//! Whether the bucket of `value` is one of `buckets`. If it is not, no point is within the bound of the value.
inline bool InNearBuckets(std::span<const uint64_t> buckets, uint64_t value)
{
    const uint64_t bucket{value >> (64 - NEAR_BUCKET_BITS)};
    return (buckets[bucket / 64] >> (bucket % 64) & 1) != 0;
}

/**
 * Signs one input of a transaction in which only the nonce is left to choose. The nonce is nLockTime and the
 * nSequence of the input, as in the reference implementation, or the data of the last output, as in the paper.
 */
class Signer
{
    struct Point {
        arith_uint256 value;
        uint32_t scalar;
        bool negated;
    };
    struct Range {
        //! Bounds of the second component of the short signature.
        arith_uint256 min, max;
        //! Bound for the most significant 64 bits of a distance in the range.
        uint64_t coarse;
    };
    struct Match;

    const SecretKey& m_key;
    const CKey& m_cosigner;
    const CMutableTransaction m_tx;
    const unsigned int m_in;
    const CTxOut m_spent;
    const CScript m_script;
    const bool m_output_nonce;
    //! Hashes for the prefilter in front of Try, if nLockTime is the nonce and there is a hasher for this CPU.
    const prefilter::Hasher* const m_hasher;
    //! The scalars and their negations in ascending order.
    SecureVector<Point> m_points;
    //! Most significant 64 bits of the points.
    SecureVector<uint64_t> m_prefixes;
    //! Distance to a point that solves a position.
    std::vector<Range> m_ranges;
    //! Buckets of the prefixes that may solve the first position, if there is a hasher. Only the prefilter looks at them.
    SecureVector<uint64_t> m_first_buckets;
    //! The script that a signature hash commits to: all of it, and what follows every OP_CODESEPARATOR.
    std::vector<CScript> m_codes;
    //! Signature hash up to the hash of the sequences.
    HashWriter m_start;
    //! Hash of the outputs, up to the nonce if an output carries it.
    HashWriter m_outputs;
    //! Hash of the outpoints of all inputs.
    uint256 m_hash_prevouts;

    //! Whether the most significant 64 bits of a challenge are close enough to those of a point to solve a position.
    bool Near(uint32_t position, uint64_t prefix) const;
    std::optional<Match> Find(uint32_t position, const uint256& before, const uint256& after) const;

public:
    //! A signature hash as four limbs of 64 bits, the least significant first.
    using Limbs = std::array<uint64_t, 4>;

    //! Signature hashes for one nSequence of the input, up to what changes with every nonce.
    struct Midstates {
        uint32_t sequence;
        //! One for every script of m_codes.
        std::vector<HashWriter> digests;
        //! For the hasher: the signature hashes before and after the first OP_CODESEPARATOR.
        std::array<prefilter::Tail, 2> tails;
    };

    Signer(const SecretKey& key LIFETIMEBOUND, const CKey& cosigner LIFETIMEBOUND, const CMutableTransaction& tx, unsigned int nIn, const CTxOut& spent, bool output_nonce, const prefilter::Hasher* hasher = nullptr);

    Midstates Prepare(uint32_t sequence) const;
    //! The signed transaction if this nonce solves the lock, which few do.
    std::optional<CMutableTransaction> Try(const Midstates& midstates, uint32_t locktime, const uint256& output = {}) const;

    //! The hasher of the prefilter, if there is one.
    const prefilter::Hasher* GetHasher() const { return m_hasher; }
    //! The signature hashes before and after the first OP_CODESEPARATOR, as Try computes them.
    std::pair<Limbs, Limbs> FirstHashes(const Midstates& midstates, uint32_t locktime) const;
    //! The same from the hasher, for as many locktimes as it has lanes.
    void FirstHashes(const Midstates& midstates, std::span<const uint32_t> locktimes, std::span<Limbs> before, std::span<Limbs> after) const;
    /**
     * Whether each of these locktimes, as many as the hasher has lanes, may solve the first position. This is
     * never wrong about a locktime that does, and Try decides about those that it lets through.
     */
    void Prefilter(const Midstates& midstates, std::span<const uint32_t> locktimes, std::span<bool> may_solve) const;
    //! Whether the hasher computes the signature hashes that Try computes, for a few nonces.
    bool CheckHasher() const;
};

struct SignOptions {
    int threads{1};
    //! Called from all threads with the number of nonces that they tried since their last call.
    std::function<bool(uint64_t)> interrupted{[](uint64_t) { return false; }};
    //! Vary the data of the last output in place of nLockTime and the nSequence of the input.
    bool output_nonce{false};
    //! The hasher of the prefilter if nLockTime is the nonce, or none for no prefilter. By default that of this CPU.
    std::optional<const prefilter::Hasher*> hasher{};
};

/**
 * Search for a nonce with which the input can be signed, then set it and the witness in tx.
 *
 * @return The number of nonces tried, or nothing if the search was interrupted.
 */
std::optional<uint64_t> Sign(const SecretKey& key, const CKey& cosigner, CMutableTransaction& tx, unsigned int nIn, const CTxOut& spent, const SignOptions& options = {});

} // namespace pqsb

#endif // BITCOIN_SCRIPT_PQSB_SIGN_H

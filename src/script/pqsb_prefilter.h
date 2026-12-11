// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_SCRIPT_PQSB_PREFILTER_H
#define BITCOIN_SCRIPT_PQSB_PREFILTER_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

/**
 * A prefilter for the search of a PQSB signature whose nonce is nLockTime.
 *
 * Nearly every nonce fails at the first position of a lock, so the search spends its time on the two signature
 * hashes that decide that: the one before and the one after the first OP_CODESEPARATOR. nLockTime is near the end
 * of what they hash, so the hash state before the block that holds it is the same for all nonces of an nSequence.
 * A hasher starts from that state and does what is left, one or two blocks and the second SHA-256 of a signature
 * hash, for several nonces at once.
 *
 * A round of SHA-256 waits for the round before it. With the SHA instructions a hasher therefore takes the rounds
 * of two or four nonces in turn, and the CPU works on one nonce while it waits for another. With AVX2 every
 * instruction works on eight nonces.
 *
 * The prefilter only rejects nonces. The few that it lets through are tried as every nonce is tried without it, so
 * it changes the speed of the search and nothing else.
 */
namespace pqsb::prefilter {

//! Most nonces of one call of a hasher.
inline constexpr size_t MAX_LANES{8};

/**
 * End of a message that is hashed twice and has a nonce of four bytes near its end: the hash state before the
 * block that holds the first byte of the nonce, and the padded rest of the message.
 */
struct Tail {
    uint32_t midstate[8];
    //! Number of blocks left to hash, one or two.
    uint32_t count;
    //! Number of bits by which the nonce is shifted right in the first word that takes bits of it.
    uint32_t shift;
    //! Bit i is set if words 4 * i to 4 * i + 3 take bits of the nonce.
    uint32_t patched;
    //! Whether there is a second block that takes no bit of the nonce.
    bool shared_second;
    //! The blocks as the words that SHA-256 reads, with the bytes of the nonce zero.
    alignas(32) uint32_t words[32];
    //! All bits set in the word that takes the nonce shifted right, and in the one that takes the bits shifted out.
    alignas(32) uint32_t high[32];
    alignas(32) uint32_t low[32];
    //! Message schedule of the second block with the round constants added, if it is the same for all nonces.
    alignas(32) uint32_t schedule[64];
};

//! The double SHA256 of a tail for several nonces at once, with the instructions that one kind of CPU has.
struct Hasher {
    const char* name;
    //! Number of nonces of one call.
    size_t lanes;
    /**
     * Double SHA256 of the message that ends with a tail, for `lanes` nonces, which the message has least
     * significant byte first. A digest is four limbs of 64 bits, the least significant first.
     */
    void (*hash)(const Tail& tail, const uint32_t* nonces, uint64_t* digests);
    //! The SHA-256 compression function over consecutive blocks, if the hasher has a faster one than Transform.
    void (*transform)(uint32_t* state, const unsigned char* blocks, size_t count);
};

//! Initial hash state and round constants of SHA-256.
extern const uint32_t INITIAL_STATE[8];
extern const uint32_t ROUND_CONSTANTS[64];

//! The SHA-256 compression function over consecutive 64-byte blocks, in plain C++.
void Transform(uint32_t* state, const unsigned char* blocks, size_t count);

//! The tail of a message from all that comes before its nonce and the few bytes that follow it.
Tail MakeTail(std::span<const unsigned char> prefix, std::span<const unsigned char> suffix, const Hasher* hasher = nullptr);

//! The hashers of this build that this CPU can run, the one that the search uses first.
std::vector<const Hasher*> Hashers();

//! The hasher that the search uses, if this build has one for this CPU.
const Hasher* BestHasher();

} // namespace pqsb::prefilter

#endif // BITCOIN_SCRIPT_PQSB_PREFILTER_H

// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_SCRIPT_PQSB_H
#define BITCOIN_SCRIPT_PQSB_H

#include <pubkey.h>
#include <script/script.h>
#include <uint256.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

class SigningProvider;

/**
 * PQSB-segwit, a P2WSH lock that is spent with a hash-based one-time signature.
 * See "Practical Quantum Safe Bitcoin" (Espresso Systems, 2026), section 7 and appendix D.
 */
namespace pqsb {

//! Number of positions, each of which opens one commitment (h).
inline constexpr uint32_t POSITIONS{8};
//! Number of pins, each of which shows the tag of one more commitment (c).
inline constexpr uint32_t PINS{3};
//! Length of the short signature at every position but the first.
inline constexpr uint32_t MAX_SIG_LEN{59};
//! A short signature whose second component has a single byte.
inline constexpr uint32_t MIN_SIG_LEN{29};
//! More commitments take more operations to drop than a script may have.
inline constexpr uint32_t MAX_COMMITMENTS{113};
//! Number of arrangements a released signature may have at most (mu).
inline constexpr uint64_t MAX_ARRANGEMENTS{1};

/** A pin ties positions together: their witness numbers select the commitment whose tag it shows. */
struct Pin {
    //! The positions in the order in which the script fetches their witness numbers.
    std::array<uint32_t, 3> positions;
    //! Three numbers select by the first minus the second plus the third, two by their distance.
    uint32_t count;
};
inline constexpr std::array<Pin, PINS> PIN_LAYOUT{{{{6, 1, 0}, 3}, {{5, 2}, 2}, {{4, 3}, 2}}};

/** The script takes one commitment out of the pool. */
struct Step {
    //! For a pin, otherwise for a position.
    bool pin;
    //! Index of the pin or the position.
    uint32_t index;
    //! Number of witness numbers that are on the stack above the pool at that time.
    uint32_t above;
};
//! A pin comes before its positions, so that it leaves their witness numbers on the stack for them. The last
//! position has no pin: with the others fixed, one opening is left for it.
inline constexpr std::array<Step, PINS + POSITIONS> STEPS{{
    {true, 0, 3}, {false, 0, 2}, {false, 1, 1}, {true, 1, 3}, {false, 2, 2}, {true, 2, 4},
    {false, 3, 3}, {false, 4, 2}, {false, 5, 1}, {false, 6, 0}, {false, 7, 0}}};

struct Params {
    //! Number of commitments (N).
    uint32_t commitments;
    //! Length of the short signature at the first position (D_1). It sets the forgery target.
    uint32_t first_sig_len;

    bool operator==(const Params&) const = default;

    uint32_t SigLen(uint32_t position) const { return position == 0 ? first_sig_len : MAX_SIG_LEN; }
    //! Upper bound for the serialized size of the witness stack items below the script.
    int64_t MaxWitnessSize() const;
    //! Size of the script, for valid parameters.
    size_t ScriptSize() const;
    //! Whether a lock with these parameters is spendable and standard as P2WSH.
    bool IsValid() const;
};

//! Number of witness stack items below the script.
inline constexpr uint32_t WITNESS_ITEMS{1 + PINS + 5 * POSITIONS};

struct Lock {
    Params params;
    //! In the order of the pool: commitments[0] is on top.
    std::vector<uint160> commitments;
    //! Key of the ordinary signature.
    CPubKey pubkey;

    bool operator==(const Lock&) const = default;
};

CScript BuildScript(const Lock& lock);

std::optional<Lock> ParseScript(const CScript& script);

//! The lock of a P2WSH output, if the provider has the script of the output and that is the script of a lock.
std::optional<Lock> GetLock(const SigningProvider& provider, const CScript& script_pubkey);

} // namespace pqsb

#endif // BITCOIN_SCRIPT_PQSB_H

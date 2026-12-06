// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_SCRIPT_PQSB_H
#define BITCOIN_SCRIPT_PQSB_H

#include <pubkey.h>
#include <script/script.h>
#include <uint256.h>

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

/**
 * PQSB-segwit, a P2WSH lock that is spent with a hash-based one-time signature.
 * See "Practical Quantum Safe Bitcoin" (Espresso Systems, 2026), section 6 and appendix C.
 */
namespace pqsb {

//! Length of the short signature at every position but the first.
inline constexpr uint32_t MAX_SIG_LEN{59};
//! A short signature whose second component has a single byte.
inline constexpr uint32_t MIN_SIG_LEN{29};
//! More commitments leave no room to keep the acceptance windows of the secret scalars apart.
inline constexpr uint32_t MAX_COMMITMENTS{126};

struct Params {
    //! Number of positions, each of which opens one commitment (h).
    uint32_t positions;
    //! Number of leading positions that also consume a pin (c).
    uint32_t pins;
    //! Number of commitments (N).
    uint32_t commitments;
    //! Length of the short signature at the first position (D_1). It sets the forgery target.
    uint32_t first_sig_len;

    bool operator==(const Params&) const = default;

    uint32_t SigLen(uint32_t position) const { return position == 0 ? first_sig_len : MAX_SIG_LEN; }
    //! Number of arrangements a released signature may have at most (mu).
    uint64_t MaxArrangements() const;
    //! Number of witness stack items below the script.
    uint32_t WitnessItems() const { return 1 + 5 * positions + pins; }
    //! Upper bound for the serialized size of those items.
    int64_t MaxWitnessSize() const;
    //! Size of the script, for valid parameters.
    size_t ScriptSize() const;
    //! Whether a lock with these parameters is spendable and standard as P2WSH.
    bool IsValid() const;
};

struct Lock {
    Params params;
    //! In the order of witness indexes: commitments[0] is on top of the pool.
    std::vector<uint160> commitments;
    //! Key of the ordinary signature.
    CPubKey pubkey;

    bool operator==(const Lock&) const = default;
};

CScript BuildScript(const Lock& lock);

std::optional<Lock> ParseScript(const CScript& script);

} // namespace pqsb

#endif // BITCOIN_SCRIPT_PQSB_H

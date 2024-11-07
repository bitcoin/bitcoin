// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

// The Solver functions are used by policy and the wallet, but not consensus.

#ifndef BITCOIN_SCRIPT_SOLVER_H
#define BITCOIN_SCRIPT_SOLVER_H

#include <attributes.h>
#include <script/script.h>

#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

class CPubKey;
class CTxIn;

enum class TxoutType {
    NONSTANDARD,
    // 'standard' transaction types:
    ANCHOR, //!< anyone can spend script
    PUBKEY,
    PUBKEYHASH,
    SCRIPTHASH,
    MULTISIG,
    NULL_DATA, //!< unspendable OP_RETURN script that carries data
    WITNESS_V0_SCRIPTHASH,
    WITNESS_V0_KEYHASH,
    WITNESS_V1_TAPROOT,
    WITNESS_UNKNOWN, //!< Only for Witness versions not already defined above
};

/** Get the name of a TxoutType as a string */
std::string GetTxnOutputType(TxoutType t);

constexpr bool IsPushdataOp(opcodetype opcode)
{
    return opcode > OP_FALSE && opcode <= OP_PUSHDATA4;
}

/**
 * Parse a scriptPubKey and identify script type for standard scripts. If
 * successful, returns script type and parsed pubkeys or hashes, depending on
 * the type. For example, for a P2SH script, vSolutionsRet will contain the
 * script hash, for P2PKH it will contain the key hash, etc.
 *
 * @param[in]   scriptPubKey   Script to parse
 * @param[out]  vSolutionsRet  Vector of parsed pubkeys and hashes
 * @return                     The script type. TxoutType::NONSTANDARD represents a failed solve.
 */
TxoutType Solver(const CScript& scriptPubKey, std::vector<std::vector<unsigned char>>& vSolutionsRet);

/** Generate a P2PK script for the given pubkey. */
CScript GetScriptForRawPubKey(const CPubKey& pubkey);

/** Determine if script is a "multi_a" script. Returns (threshold, keyspans) if so, and nullopt otherwise.
 *  The keyspans refer to bytes in the passed script. */
std::optional<std::pair<int, std::vector<std::span<const unsigned char>>>> MatchMultiA(const CScript& script LIFETIMEBOUND);

/** Generate a multisig script. */
CScript GetScriptForMultisig(int nRequired, const std::vector<CPubKey>& keys);

/**
 * Result type for GetRedeemAndWitnessScripts.
 *
 * For P2SH inputs, `redeem_script` is set.
 * For P2WSH inputs, `witness_script` is set.
 * For nested segwit inputs:
 * - P2SH-P2WSH: both are set. `redeem_script` is the P2WSH program extracted
 *   from the scriptSig, and `witness_script` is the actual script extracted
 *   from the witness stack.
 * - P2SH-P2WPKH: `redeem_script` is the witness program extracted from the
 *   scriptSig (BIP 141); no witness script exists.
 * A missing script is represented by std::nullopt. An extracted script may be empty.
 */
struct RedeemAndWitnessScripts {
    std::optional<CScript> redeem_script;
    std::optional<CScript> witness_script;
};

/**
 * Returns the redeem script and/or witness script being executed for a given
 * transaction input, when the previous output's scriptPubKey is available.
 */
RedeemAndWitnessScripts GetRedeemAndWitnessScripts(const CScript& prevScript, const CTxIn& txin);

#endif // BITCOIN_SCRIPT_SOLVER_H

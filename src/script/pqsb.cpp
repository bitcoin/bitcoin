// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb.h>

#include <policy/policy.h>
#include <pubkey.h>
#include <script/script.h>
#include <uint256.h>
#include <util/check.h>

#include <algorithm>
#include <cstddef>
#include <ranges>
#include <span>

namespace pqsb {
namespace {
//! Sizes including the sighash type.
constexpr int64_t MAX_ORDINARY_SIG_LEN{72};
constexpr int64_t MAX_OPENING_LEN{60};

//! The script up to the key of the ordinary signature.
CScript BuildBody(const Params& params, const std::vector<uint160>& commitments)
{
    const int64_t n{params.commitments};
    CScript script;
    for (const uint160& commitment : commitments | std::views::reverse) script << ToByteVector(commitment);
    // The witness has one group (T, A, opening, B, index) per position, the first position on top,
    // and the tag of a pin below its group. Every position leaves T, A, opening and B behind.
    for (int64_t i{0}; i < params.positions; ++i) {
        if (i < params.pins) {
            const int64_t index_depth{n + 2 * i};
            script << index_depth << OP_PICK << OP_ROLL << index_depth + 2 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY;
            // The pin takes the commitment that is now i places below the place of the selected one.
            script << index_depth - 1 << OP_ROLL;
            if (i > 0) script << i << OP_ADD;
            script << OP_ROLL << index_depth + 3 << OP_ROLL << OP_RIPEMD160 << OP_EQUALVERIFY;
        } else {
            const int64_t index_depth{n + 3 * i - params.pins};
            script << index_depth << OP_ROLL << OP_ROLL << index_depth + 1 << OP_PICK << OP_HASH160 << OP_EQUALVERIFY;
        }
    }
    const uint32_t unused{params.commitments - params.positions - params.pins};
    for (uint32_t i{0}; i < unused / 2; ++i) script << OP_2DROP;
    if (unused % 2) script << OP_DROP;
    // Stack: B, opening, A, T. Both signatures are checked under both keys, the opening under A and
    // T under B at the digest before the separator, the opening under B and T under A after it.
    for (uint32_t i{0}; i < params.positions; ++i) {
        script << OP_OVER << 3 << OP_PICK << OP_CHECKSIGVERIFY
               << 3 << OP_PICK << OP_SIZE << params.SigLen(i) << OP_EQUALVERIFY << OP_OVER << OP_CHECKSIGVERIFY
               << OP_CODESEPARATOR << OP_CHECKSIGVERIFY << OP_CHECKSIGVERIFY;
    }
    return script;
}
} // namespace

uint64_t Params::MaxArrangements() const
{
    uint64_t ret{1};
    for (uint64_t i{2}; i <= positions - pins; ++i) ret *= i;
    return ret;
}

int64_t Params::MaxWitnessSize() const
{
    // Every item has a one byte length prefix, and a witness index has at most one byte.
    int64_t size{1 + MAX_ORDINARY_SIG_LEN + pins * (1 + uint256::size())};
    for (uint32_t i{0}; i < positions; ++i) {
        size += (1 + SigLen(i)) + (1 + MAX_OPENING_LEN) + 2 * (1 + CPubKey::COMPRESSED_SIZE) + (1 + 1);
    }
    return size;
}

size_t Params::ScriptSize() const
{
    // The body is followed by the push of a compressed key and OP_CHECKSIG.
    return BuildBody(*this, std::vector<uint160>(commitments)).size() + 1 + CPubKey::COMPRESSED_SIZE + 1;
}

bool Params::IsValid() const
{
    if (positions == 0 || pins > positions || positions > MAX_OPS_PER_SCRIPT / 16) return false;
    if (first_sig_len < MIN_SIG_LEN || first_sig_len > MAX_SIG_LEN) return false;
    // The i-th pin needs i commitments below the one that its position selects.
    if (commitments > MAX_COMMITMENTS || commitments < positions + pins || commitments + 1 < 3 * pins) return false;
    if (WitnessItems() > MAX_STANDARD_P2WSH_STACK_ITEMS) return false;
    const uint32_t unused{commitments - positions - pins};
    const uint32_t ops{16 * positions + (pins > 0 ? 6 * pins - 1 : 0) + (unused + 1) / 2 + 1};
    return ops <= MAX_OPS_PER_SCRIPT && ScriptSize() <= MAX_STANDARD_P2WSH_SCRIPT_SIZE;
}

CScript BuildScript(const Lock& lock)
{
    Assert(lock.params.IsValid() && lock.commitments.size() == lock.params.commitments && lock.pubkey.IsCompressed());
    CScript script{BuildBody(lock.params, lock.commitments)};
    script << ToByteVector(lock.pubkey) << OP_CHECKSIG;
    return script;
}

std::optional<Lock> ParseScript(const CScript& script)
{
    if (script.size() > MAX_STANDARD_P2WSH_SCRIPT_SIZE || script.empty() || script.front() != uint160::size() || script.back() != OP_CHECKSIG) return {};

    Lock lock{};
    opcodetype opcode;
    std::vector<unsigned char> data, last_push;
    std::optional<uint32_t> first_sig_len;
    bool in_pool{true}, after_size{false};
    for (auto it{script.begin()}; it != script.end();) {
        if (!script.GetOp(it, opcode, data)) return {};
        in_pool = in_pool && data.size() == uint160::size();
        if (in_pool) {
            lock.commitments.emplace_back(data);
            continue;
        }
        if (opcode == OP_CODESEPARATOR) ++lock.params.positions;
        if (opcode == OP_RIPEMD160) ++lock.params.pins;
        if (after_size && !first_sig_len) first_sig_len = data.size() == 1 ? data[0] : 0;
        after_size = opcode == OP_SIZE;
        if (opcode <= OP_PUSHDATA4) last_push = data;
    }
    std::ranges::reverse(lock.commitments);
    lock.params.commitments = lock.commitments.size();
    lock.params.first_sig_len = first_sig_len.value_or(0);
    lock.pubkey = CPubKey{last_push};

    // The fields above are only what a lock would have at these places, so compare the whole script.
    if (!lock.params.IsValid() || !lock.pubkey.IsCompressed() || !lock.pubkey.IsFullyValid()) return {};
    if (BuildScript(lock) != script) return {};
    return lock;
}
} // namespace pqsb

// Copyright (c) The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <script/pqsb.h>

#include <hash.h>
#include <policy/policy.h>
#include <pubkey.h>
#include <script/script.h>
#include <script/signingprovider.h>
#include <script/solver.h>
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

// 61 operations for the steps, 11 for the signature checks of a position, one for every two unused commitments
// and OP_CHECKSIG.
static_assert(61 + 11 * POSITIONS + (MAX_COMMITMENTS - POSITIONS - PINS + 1) / 2 + 1 == MAX_OPS_PER_SCRIPT);
static_assert(WITNESS_ITEMS <= MAX_STANDARD_P2WSH_STACK_ITEMS);

//! The script up to the key of the ordinary signature.
CScript BuildBody(const Params& params, const std::vector<uint160>& commitments)
{
    CScript script;
    for (const uint160& commitment : commitments | std::views::reverse) script << ToByteVector(commitment);
    // Below the pool the witness has one group (T, A, opening, B, number) per position, the first position on top,
    // and below the groups the tags of the pins, the last pin on top. Their places count from the pool.
    int64_t pool{params.commitments};
    std::vector<int64_t> moved;
    // An item of the witness is this deep when `above` items are over the pool.
    const auto fetch{[&](int64_t above, int64_t place, opcodetype opcode) {
        const int64_t depth{above + pool + place - std::ranges::count_if(moved, [&](int64_t other) { return other < place; })};
        script << depth << opcode;
        if (opcode == OP_ROLL) moved.push_back(place);
    }};
    for (const Step& step : STEPS) {
        if (step.pin) {
            const Pin& pin{PIN_LAYOUT[step.index]};
            for (uint32_t i{0}; i < pin.count; ++i) fetch(step.above - pin.count + i, 5 * pin.positions[i], OP_ROLL);
            if (pin.count == 3) {
                script << OP_3DUP << OP_SUB << OP_SUB;
            } else {
                script << OP_2DUP << OP_SUB << OP_ABS;
            }
            // The numbers stay for their positions. The commitment that they select has to hash the tag.
            script << OP_ROLL;
            --pool;
            fetch(step.above + 1, 5 * POSITIONS + PINS - 1 - step.index, OP_ROLL);
            script << OP_RIPEMD160 << OP_EQUALVERIFY;
        } else {
            if (step.index == POSITIONS - 1) fetch(step.above, 5 * step.index, OP_ROLL);
            script << OP_ROLL;
            --pool;
            fetch(step.above + 1, 5 * step.index + 2, OP_PICK);
            script << OP_HASH160 << OP_EQUALVERIFY;
        }
    }
    const uint32_t unused{params.commitments - POSITIONS - PINS};
    for (uint32_t i{0}; i < unused / 2; ++i) script << OP_2DROP;
    if (unused % 2) script << OP_DROP;
    // Stack: B, opening, A, T. Both signatures are checked under both keys, the opening under A and
    // T under B at the digest before the separator, the opening under B and T under A after it.
    for (uint32_t i{0}; i < POSITIONS; ++i) {
        script << OP_OVER << 3 << OP_PICK << OP_CHECKSIGVERIFY
               << 3 << OP_PICK << OP_SIZE << params.SigLen(i) << OP_EQUALVERIFY << OP_OVER << OP_CHECKSIGVERIFY
               << OP_CODESEPARATOR << OP_CHECKSIGVERIFY << OP_CHECKSIGVERIFY;
    }
    return script;
}
} // namespace

int64_t Params::MaxWitnessSize() const
{
    // Every item has a one byte length prefix, and a witness number has at most one byte.
    int64_t size{1 + MAX_ORDINARY_SIG_LEN + PINS * (1 + uint256::size())};
    for (uint32_t i{0}; i < POSITIONS; ++i) {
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
    if (first_sig_len < MIN_SIG_LEN || first_sig_len > MAX_SIG_LEN) return false;
    // Every position and every pin takes a commitment of its own.
    return commitments >= POSITIONS + PINS && commitments <= MAX_COMMITMENTS;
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

std::optional<Lock> GetLock(const SigningProvider& provider, const CScript& script_pubkey)
{
    std::vector<std::vector<unsigned char>> solutions;
    CScript script;
    if (Solver(script_pubkey, solutions) != TxoutType::WITNESS_V0_SCRIPTHASH || !provider.GetCScript(CScriptID{RIPEMD160(solutions[0])}, script)) return {};
    return ParseScript(script);
}
} // namespace pqsb

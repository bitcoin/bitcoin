// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <crypto/shrincs.h>

#include <crypto/common.h>
#include <crypto/sha256.h>

#ifdef HAVE_SHRINCS_NATIVE
#include <shrincs_verify.h>
#endif

#include <algorithm>
#include <array>
#include <cassert>
#include <cstdint>
#include <optional>

namespace shrincs {
namespace {

// Names follow the specification.

//! Size of every tree node, seed and randomizer.
constexpr size_t N{16};

constexpr unsigned WOTS_CHAIN_BITS{4};
constexpr unsigned WOTS_CHAIN_MAX{(1U << WOTS_CHAIN_BITS) - 1};

// Stateless component (an SLH-DSA variant).
constexpr unsigned SPHX_LAYER_COUNT{5};
constexpr unsigned SPHX_XMSS_HEIGHT{9};
constexpr unsigned SPHX_FORS_HEIGHT{13};
constexpr unsigned SPHX_FORS_COUNT{10};
constexpr unsigned WOTS_TW_CHAIN_COUNT1{32};
constexpr unsigned WOTS_TW_CHAIN_COUNT2{3};
constexpr unsigned WOTS_TW_CHAIN_COUNT{WOTS_TW_CHAIN_COUNT1 + WOTS_TW_CHAIN_COUNT2};
constexpr unsigned WOTS_TW_CHECKSUM_MAX{WOTS_TW_CHAIN_COUNT1 * WOTS_CHAIN_MAX};
constexpr size_t WOTS_TW_CHAINS_SIZE{WOTS_TW_CHAIN_COUNT * N};
constexpr size_t SPHX_XMSS_SIGNATURE_SIZE{WOTS_TW_CHAINS_SIZE + N * SPHX_XMSS_HEIGHT};
constexpr size_t HYPERTREE_SIGNATURE_SIZE{SPHX_LAYER_COUNT * SPHX_XMSS_SIGNATURE_SIZE};
constexpr size_t FORS_DIGEST_SIZE{(SPHX_FORS_COUNT * SPHX_FORS_HEIGHT + 7) / 8};
constexpr size_t FORS_SIGNATURE_SIZE{N * SPHX_FORS_COUNT * (SPHX_FORS_HEIGHT + 1)};
constexpr unsigned SPHX_TREE_INDEX_BITS{SPHX_XMSS_HEIGHT * (SPHX_LAYER_COUNT - 1)};
constexpr size_t SPHX_DIGEST_TREE_INDEX_SIZE{(SPHX_TREE_INDEX_BITS + 7) / 8};
constexpr size_t SPHX_DIGEST_LEAF_INDEX_SIZE{(SPHX_XMSS_HEIGHT + 7) / 8};
constexpr size_t SPHX_SIGNATURE_SIZE{N + FORS_SIGNATURE_SIZE + HYPERTREE_SIGNATURE_SIZE};

// Stateful component (FXMSS over WOTS+C).
constexpr unsigned FXMSS_HEIGHT{255};
constexpr unsigned FXMSS_INDEX_BITS{64};
constexpr unsigned WOTS_C_CHAIN_COUNT{32};
constexpr unsigned WOTS_C_CONSTANT_SUM{240};
constexpr size_t WOTS_C_CHAINS_SIZE{WOTS_C_CHAIN_COUNT * N};

static_assert(1 + SPHX_SIGNATURE_SIZE == STATELESS_SIGNATURE_SIZE);
static_assert(1 + N + 1 + 2 + WOTS_C_CHAINS_SIZE + N == STATEFUL_SIGNATURE_SIZE_MIN);
static_assert(1 + N + 8 + 2 + WOTS_C_CHAINS_SIZE + N * FXMSS_HEIGHT == STATEFUL_SIGNATURE_SIZE_MAX);
static_assert(FORS_DIGEST_SIZE + SPHX_DIGEST_TREE_INDEX_SIZE + SPHX_DIGEST_LEAF_INDEX_SIZE <= CSHA256::OUTPUT_SIZE);

// ADRS types.
constexpr uint8_t SL_WOTS_TW_HASH{0};
constexpr uint8_t SL_WOTS_TW_PK{1};
constexpr uint8_t SL_XMSS_TREE{2};
constexpr uint8_t SL_FORS_TREE{3};
constexpr uint8_t SL_FORS_ROOTS{4};
constexpr uint8_t SF_WOTS_C_HASH{16};
constexpr uint8_t SF_WOTS_C_PK{17};
constexpr uint8_t SF_FXMSS_TREE{18};
constexpr uint8_t SF_WOTS_C_GRIND{22};

using Node = std::array<unsigned char, N>;
using Bytes = std::span<const unsigned char>;

constexpr size_t ADRS_SIZE{22};

/** A hash address: where in the key's structure a hash is computed. */
struct Adrs {
    uint8_t height;
    uint64_t index;
    uint8_t type;
    uint32_t word1{0};
    uint32_t word2{0};
    uint32_t word3{0};

    std::array<unsigned char, ADRS_SIZE> Pack() const
    {
        std::array<unsigned char, ADRS_SIZE> out;
        out[0] = height;
        WriteBE64(out.data() + 1, index);
        out[9] = type;
        WriteBE32(out.data() + 10, word1);
        WriteBE32(out.data() + 14, word2);
        WriteBE32(out.data() + 18, word3);
        return out;
    }
};

/** The tweakable hash functions of one public key. */
class Hasher
{
    //! SHA256 state after pk_seed || zeros(48), which is exactly one block.
    CSHA256 m_seeded;

    Node Finish(CSHA256& hasher) const
    {
        unsigned char out[CSHA256::OUTPUT_SIZE];
        hasher.Finalize(out);
        Node node;
        std::copy(out, out + N, node.begin());
        return node;
    }

public:
    explicit Hasher(Bytes pk_seed)
    {
        assert(pk_seed.size() == N);
        static constexpr unsigned char PADDING[64 - N]{};
        m_seeded.Write(pk_seed.data(), N).Write(PADDING, sizeof(PADDING));
    }

    /** T_sl, T_sf, T_k, F and H: they differ only in the address and input size. */
    Node Tweaked(const Adrs& adrs, Bytes input) const
    {
        CSHA256 hasher{m_seeded};
        const auto packed{adrs.Pack()};
        hasher.Write(packed.data(), packed.size()).Write(input.data(), input.size());
        return Finish(hasher);
    }

    /** F over one node, in place. */
    void Chain(const Adrs& adrs, Node& node) const
    {
        node = Tweaked(adrs, node);
    }

    /** H over two nodes, ordered by whether node is a right child. */
    Node Parent(const Adrs& adrs, const Node& node, Bytes sibling, bool node_is_right) const
    {
        assert(sibling.size() == N);
        unsigned char both[2 * N];
        std::copy(node.begin(), node.end(), both + (node_is_right ? N : 0));
        std::copy(sibling.begin(), sibling.end(), both + (node_is_right ? 0 : N));
        return Tweaked(adrs, both);
    }

    Node Grind(const Adrs& adrs, Bytes digest, uint16_t counter) const
    {
        assert(digest.size() == CSHA256::OUTPUT_SIZE);
        CSHA256 hasher{m_seeded};
        const auto packed{adrs.Pack()};
        unsigned char tail[10]{};
        WriteBE16(tail + 8, counter);
        hasher.Write(packed.data(), 10).Write(digest.data(), digest.size()).Write(tail, sizeof(tail));
        return Finish(hasher);
    }
};

/** base_2b for b = 4: the nibbles of x, most significant first. */
template <size_t COUNT>
std::array<uint8_t, COUNT> Nibbles(Bytes x)
{
    assert(x.size() * 2 >= COUNT);
    std::array<uint8_t, COUNT> out;
    for (size_t i = 0; i < COUNT; ++i) {
        out[i] = (i % 2 == 0) ? (x[i / 2] >> 4) : (x[i / 2] & 0x0f);
    }
    return out;
}

/** x >> shift, defined (as zero) for any shift. */
uint64_t ShiftRight(uint64_t x, unsigned shift)
{
    return shift >= 64 ? 0 : x >> shift;
}

Node wots_tw_pubkey_from_sig(const Hasher& hasher, Bytes signature, const Node& message, uint8_t layer, uint64_t tree_address, uint32_t keypair_index)
{
    assert(signature.size() == WOTS_TW_CHAINS_SIZE);
    // wots_tw_message_to_indexes
    std::array<uint8_t, WOTS_TW_CHAIN_COUNT> indexes;
    const auto msg_indexes{Nibbles<WOTS_TW_CHAIN_COUNT1>(message)};
    unsigned sum{0};
    for (unsigned i = 0; i < WOTS_TW_CHAIN_COUNT1; ++i) {
        indexes[i] = msg_indexes[i];
        sum += msg_indexes[i];
    }
    const unsigned checksum{WOTS_TW_CHECKSUM_MAX - sum};
    for (unsigned i = 0; i < WOTS_TW_CHAIN_COUNT2; ++i) {
        indexes[WOTS_TW_CHAIN_COUNT - 1 - i] = (checksum >> (WOTS_CHAIN_BITS * i)) & WOTS_CHAIN_MAX;
    }

    unsigned char wots_pk[WOTS_TW_CHAINS_SIZE];
    for (unsigned i = 0; i < WOTS_TW_CHAIN_COUNT; ++i) {
        Node node;
        std::copy_n(signature.begin() + i * N, N, node.begin());
        for (unsigned j = indexes[i]; j < WOTS_CHAIN_MAX; ++j) {
            hasher.Chain({.height = layer, .index = tree_address, .type = SL_WOTS_TW_HASH, .word1 = keypair_index, .word2 = i, .word3 = j}, node);
        }
        std::copy(node.begin(), node.end(), wots_pk + i * N);
    }
    return hasher.Tweaked({.height = layer, .index = tree_address, .type = SL_WOTS_TW_PK, .word1 = keypair_index}, wots_pk);
}

Node xmss_pubkey_from_sig(const Hasher& hasher, uint32_t keypair_index, Bytes signature, const Node& message, uint8_t layer, uint64_t tree_address)
{
    assert(signature.size() == SPHX_XMSS_SIGNATURE_SIZE);
    const Bytes xmss_auth{signature.subspan(WOTS_TW_CHAINS_SIZE)};
    Node node{wots_tw_pubkey_from_sig(hasher, signature.first(WOTS_TW_CHAINS_SIZE), message, layer, tree_address, keypair_index)};
    for (unsigned k = 0; k < SPHX_XMSS_HEIGHT; ++k) {
        const Adrs parent{.height = layer, .index = tree_address, .type = SL_XMSS_TREE, .word2 = k + 1, .word3 = keypair_index >> (k + 1)};
        node = hasher.Parent(parent, node, xmss_auth.subspan(k * N, N), (keypair_index >> k) & 1);
    }
    return node;
}

bool hypertree_verify(const Hasher& hasher, Node message, Bytes signature, uint64_t tree_index, uint32_t leaf_index, Bytes sl_root)
{
    assert(signature.size() == HYPERTREE_SIGNATURE_SIZE);
    for (unsigned j = 0; j < SPHX_LAYER_COUNT; ++j) {
        message = xmss_pubkey_from_sig(hasher, leaf_index, signature.subspan(j * SPHX_XMSS_SIGNATURE_SIZE, SPHX_XMSS_SIGNATURE_SIZE), message, j, tree_index);
        leaf_index = tree_index & ((1U << SPHX_XMSS_HEIGHT) - 1);
        tree_index >>= SPHX_XMSS_HEIGHT;
    }
    return std::ranges::equal(message, sl_root);
}

Node fors_pubkey_from_sig(const Hasher& hasher, Bytes signature, Bytes message_digest, uint64_t tree_address, uint32_t keypair_index)
{
    assert(signature.size() == FORS_SIGNATURE_SIZE);
    assert(message_digest.size() == FORS_DIGEST_SIZE);
    unsigned char roots[SPHX_FORS_COUNT * N];
    // base_2b(message_digest, SPHX_FORS_HEIGHT, SPHX_FORS_COUNT), one index at a time.
    size_t byte_pos{0};
    unsigned bits{0};
    uint32_t total{0};
    for (unsigned i = 0; i < SPHX_FORS_COUNT; ++i) {
        while (bits < SPHX_FORS_HEIGHT) {
            total = (total << 8) | message_digest[byte_pos++];
            bits += 8;
        }
        bits -= SPHX_FORS_HEIGHT;
        const uint32_t index{total >> bits};
        total &= (uint32_t{1} << bits) - 1;

        const Bytes tree_sig{signature.subspan(i * N * (SPHX_FORS_HEIGHT + 1), N * (SPHX_FORS_HEIGHT + 1))};
        const uint32_t tree_index{(i << SPHX_FORS_HEIGHT) + index};
        Node node{hasher.Tweaked({.height = 0, .index = tree_address, .type = SL_FORS_TREE, .word1 = keypair_index, .word2 = 0, .word3 = tree_index}, tree_sig.first(N))};
        for (unsigned j = 0; j < SPHX_FORS_HEIGHT; ++j) {
            const Adrs parent{.height = 0, .index = tree_address, .type = SL_FORS_TREE, .word1 = keypair_index, .word2 = j + 1, .word3 = tree_index >> (j + 1)};
            node = hasher.Parent(parent, node, tree_sig.subspan(N * (j + 1), N), (tree_index >> j) & 1);
        }
        std::copy(node.begin(), node.end(), roots + i * N);
    }
    return hasher.Tweaked({.height = 0, .index = tree_address, .type = SL_FORS_ROOTS, .word1 = keypair_index}, roots);
}

/** Write the prefix 0x00 || len(ctx) || ctx that binds a message to its context. */
void WriteContext(CSHA256& hasher, Bytes ctx)
{
    const unsigned char prefix[2]{0, static_cast<unsigned char>(ctx.size())};
    hasher.Write(prefix, sizeof(prefix)).Write(ctx.data(), ctx.size());
}

bool slh_dsa_verify(const Hasher& hasher, Bytes sf_root, Bytes message, Bytes signature, Bytes ctx, Bytes pk_seed, Bytes sl_root)
{
    if (signature.size() != SPHX_SIGNATURE_SIZE) return false;
    const Bytes R{signature.first(N)};
    const Bytes fors_signature{signature.subspan(N, FORS_SIGNATURE_SIZE)};
    const Bytes hypertree_signature{signature.subspan(N + FORS_SIGNATURE_SIZE)};

    // H_msg_sl over the contextualized message 0x00 || len(ctx) || ctx || sf_root || message.
    unsigned char inner[CSHA256::OUTPUT_SIZE];
    CSHA256 inner_hasher;
    inner_hasher.Write(R.data(), N).Write(pk_seed.data(), N).Write(sl_root.data(), N);
    WriteContext(inner_hasher, ctx);
    inner_hasher.Write(sf_root.data(), N).Write(message.data(), message.size()).Finalize(inner);
    static constexpr unsigned char ZEROS[4]{};
    unsigned char digest[CSHA256::OUTPUT_SIZE];
    CSHA256().Write(R.data(), N).Write(pk_seed.data(), N).Write(inner, sizeof(inner)).Write(ZEROS, sizeof(ZEROS)).Finalize(digest);

    // slh_dsa_digest_message
    uint64_t tree_index{0};
    for (size_t i = 0; i < SPHX_DIGEST_TREE_INDEX_SIZE; ++i) {
        tree_index = (tree_index << 8) | digest[FORS_DIGEST_SIZE + i];
    }
    tree_index &= (uint64_t{1} << SPHX_TREE_INDEX_BITS) - 1;
    uint32_t leaf_index{0};
    for (size_t i = 0; i < SPHX_DIGEST_LEAF_INDEX_SIZE; ++i) {
        leaf_index = (leaf_index << 8) | digest[FORS_DIGEST_SIZE + SPHX_DIGEST_TREE_INDEX_SIZE + i];
    }
    leaf_index &= (1U << SPHX_XMSS_HEIGHT) - 1;

    const Node fors_pubkey{fors_pubkey_from_sig(hasher, fors_signature, Bytes{digest}.first(FORS_DIGEST_SIZE), tree_index, leaf_index)};
    return hypertree_verify(hasher, fors_pubkey, hypertree_signature, tree_index, leaf_index, sl_root);
}

std::optional<Node> wots_c_pubkey_from_sig(const Hasher& hasher, Bytes signature, Bytes message_digest, uint8_t node_height, uint64_t node_index)
{
    assert(signature.size() == 2 + WOTS_C_CHAINS_SIZE);
    const uint16_t counter{ReadBE16(signature.data())};
    // wots_c_map_digest
    const Node hashed{hasher.Grind({.height = node_height, .index = node_index, .type = SF_WOTS_C_GRIND}, message_digest, counter)};
    const auto indexes{Nibbles<WOTS_C_CHAIN_COUNT>(hashed)};
    unsigned sum{0};
    for (const uint8_t index : indexes) sum += index;
    if (sum != WOTS_C_CONSTANT_SUM) return std::nullopt;

    unsigned char wots_pk[WOTS_C_CHAINS_SIZE];
    for (unsigned i = 0; i < WOTS_C_CHAIN_COUNT; ++i) {
        Node node;
        std::copy_n(signature.begin() + 2 + i * N, N, node.begin());
        for (unsigned j = indexes[i]; j < WOTS_CHAIN_MAX; ++j) {
            hasher.Chain({.height = node_height, .index = node_index, .type = SF_WOTS_C_HASH, .word2 = i, .word3 = j}, node);
        }
        std::copy(node.begin(), node.end(), wots_pk + i * N);
    }
    return hasher.Tweaked({.height = node_height, .index = node_index, .type = SF_WOTS_C_PK}, wots_pk);
}

std::optional<Node> fxmss_pubkey_from_sig(const Hasher& hasher, uint64_t leaf_index, uint8_t leaf_height, Bytes signature, Bytes message_digest)
{
    const unsigned leaf_depth{FXMSS_HEIGHT - leaf_height};
    assert(signature.size() == 2 + WOTS_C_CHAINS_SIZE + leaf_depth * N);
    const Bytes xmss_auth{signature.subspan(2 + WOTS_C_CHAINS_SIZE)};
    auto node{wots_c_pubkey_from_sig(hasher, signature.first(2 + WOTS_C_CHAINS_SIZE), message_digest, leaf_height, leaf_index)};
    if (!node) return std::nullopt;
    for (unsigned level = 0; level < leaf_depth; ++level) {
        const uint64_t ancestor_index{ShiftRight(leaf_index, level)};
        const Adrs parent{.height = static_cast<uint8_t>(leaf_height + level + 1), .index = ancestor_index >> 1, .type = SF_FXMSS_TREE};
        node = hasher.Parent(parent, *node, xmss_auth.subspan(level * N, N), ancestor_index & 1);
    }
    return node;
}

} // namespace

size_t SignatureSize(uint8_t indicator)
{
    if (indicator == FXMSS_HEIGHT) return STATELESS_SIGNATURE_SIZE;
    const unsigned leaf_depth{FXMSS_HEIGHT - indicator};
    const size_t leaf_index_size{(std::min(leaf_depth, FXMSS_INDEX_BITS) + 7) / 8};
    return 1 + N + leaf_index_size + 2 + WOTS_C_CHAINS_SIZE + size_t{leaf_depth} * N;
}

bool VerifyReference(Bytes message, Bytes sig, Bytes ctx, Bytes pubkey)
{
    if (pubkey.size() != PUBKEY_SIZE) return false;
    if (ctx.size() > CONTEXT_SIZE_MAX) return false;
    const Bytes pk_seed{pubkey.first(N)};
    const Bytes sl_root{pubkey.subspan(N, N)};
    const Bytes sf_root{pubkey.subspan(2 * N, N)};
    if (sig.empty()) return false;
    const Hasher hasher{pk_seed};

    const uint8_t indicator{sig[0]};
    if (indicator == FXMSS_HEIGHT) {
        // Stateless signature.
        return slh_dsa_verify(hasher, sf_root, message, sig.subspan(1), ctx, pk_seed, sl_root);
    }

    // Stateful signature: indicator is the height of the signing leaf. Check the
    // exact size before reading the index.
    if (sig.size() != SignatureSize(indicator)) return false;
    const Bytes R{sig.subspan(1, N)};
    const uint8_t leaf_height{indicator};
    const unsigned leaf_depth{FXMSS_HEIGHT - leaf_height};
    const size_t leaf_index_size{(std::min(leaf_depth, FXMSS_INDEX_BITS) + 7) / 8};
    uint64_t leaf_index{0};
    for (size_t i = 0; i < leaf_index_size; ++i) {
        leaf_index = (leaf_index << 8) | sig[1 + N + i];
    }
    if (leaf_depth < FXMSS_INDEX_BITS && leaf_index >= (uint64_t{1} << leaf_depth)) return false;
    const Bytes fxmss_signature{sig.subspan(1 + N + leaf_index_size)};

    // H_msg_sf over the bound message 0x00 || len(ctx) || ctx || sl_root || message.
    unsigned char leaf[9];
    leaf[0] = leaf_height;
    WriteBE64(leaf + 1, leaf_index);
    unsigned char inner[CSHA256::OUTPUT_SIZE];
    CSHA256 inner_hasher;
    inner_hasher.Write(R.data(), N).Write(pk_seed.data(), N).Write(sf_root.data(), N).Write(leaf, sizeof(leaf));
    WriteContext(inner_hasher, ctx);
    inner_hasher.Write(sl_root.data(), N).Write(message.data(), message.size()).Finalize(inner);
    unsigned char message_digest[CSHA256::OUTPUT_SIZE];
    CSHA256().Write(R.data(), N).Write(pk_seed.data(), N).Write(inner, sizeof(inner)).Write(leaf, sizeof(leaf)).Finalize(message_digest);

    const auto root{fxmss_pubkey_from_sig(hasher, leaf_index, leaf_height, fxmss_signature, message_digest)};
    return root && std::ranges::equal(*root, sf_root);
}

bool Verify(Bytes message, Bytes sig, Bytes ctx, Bytes pubkey)
{
#ifdef HAVE_SHRINCS_NATIVE
    return shrincs_verify(message.data(), message.size(), sig.data(), sig.size(), ctx.data(), ctx.size(), pubkey.data(), pubkey.size()) == 1;
#else
    return VerifyReference(message, sig, ctx, pubkey);
#endif
}

} // namespace shrincs

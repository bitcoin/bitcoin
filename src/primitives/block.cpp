// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <primitives/block.h>

#include <hash.h>
#include <serialize.h>
#include <streams.h>
#include <tinyformat.h>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <span>
#include <sstream>
#include <vector>

uint256 CBlockHeader::GetHash() const
{
    return (HashWriter{} << *this).GetHash();
}

std::string CBlock::ToString() const
{
    std::stringstream s;
    s << strprintf("CBlock(hash=%s, ver=0x%08x, hashPrevBlock=%s, hashMerkleRoot=%s, nTime=%u, nBits=%08x, nNonce=%u, vtx=%u)\n",
        GetHash().ToString(),
        nVersion,
        hashPrevBlock.ToString(),
        hashMerkleRoot.ToString(),
        nTime, nBits, nNonce,
        vtx.size());
    for (const auto& tx : vtx) {
        s << "  " << tx->ToString() << "\n";
    }
    return s.str();
}

std::vector<std::byte> StripBlockWitness(std::vector<std::byte> data)
{
    SpanReader reader{data};
    const auto read_pos{[&] { return data.size() - reader.size(); }};
    size_t copy_begin{0}, write_pos{0};
    // Keep [copy_begin, gap_begin), then drop the already-read gap [gap_begin, read_pos()).
    const auto drop_from{[&](size_t gap_begin) {
        const auto count{gap_begin - copy_begin};
        if (write_pos != copy_begin) std::memmove(data.data() + write_pos, data.data() + copy_begin, count);
        write_pos += count;
        copy_begin = read_pos();
    }};

    reader.ignore(GetSerializeSize(CBlockHeader{}));
    const auto tx_count{ReadCompactSize(reader)};
    for (uint64_t tx{0}; tx < tx_count; ++tx) {
        reader.ignore(sizeof(CTransaction::version));
        const auto marker{read_pos()};
        auto input_count{ReadCompactSize(reader)};
        uint8_t flags{0};
        if (input_count == 0) {
            reader >> flags;
            if (flags) {
                drop_from(marker);
                input_count = ReadCompactSize(reader);
            }
        }
        for (uint64_t input{0}; input < input_count; ++input) {
            reader.ignore(GetSerializeSize(COutPoint{}));
            reader.ignore(ReadCompactSize(reader)); // scriptSig
            reader.ignore(sizeof(CTxIn::nSequence));
        }
        // With no inputs and no flags, the two zero bytes already encode both empty vectors.
        if (input_count || flags) {
            const auto output_count{ReadCompactSize(reader)};
            for (uint64_t output{0}; output < output_count; ++output) {
                reader.ignore(sizeof(CTxOut::nValue));
                reader.ignore(ReadCompactSize(reader)); // scriptPubKey
            }
        }
        if (flags & 1) {
            flags ^= 1;
            const auto witness{read_pos()};
            bool has_witness{false};
            for (uint64_t input{0}; input < input_count; ++input) {
                const auto stack_size{ReadCompactSize(reader)};
                has_witness |= (stack_size != 0);
                for (uint64_t item{0}; item < stack_size; ++item) reader.ignore(ReadCompactSize(reader));
            }
            if (!has_witness) throw std::ios_base::failure("Superfluous witness record");
            drop_from(witness);
        }
        if (flags) throw std::ios_base::failure("Unknown transaction optional data");
        reader.ignore(sizeof(CTransaction::nLockTime));
    }
    drop_from(read_pos());
    data.resize(write_pos);
    return data;
}

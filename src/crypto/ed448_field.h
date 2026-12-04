// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#ifndef BITCOIN_CRYPTO_ED448_FIELD_H
#define BITCOIN_CRYPTO_ED448_FIELD_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

namespace ed448 {
// Canonical field elements modulo p = 2^448 - 2^224 - 1, in radix 2^28.
// The verifier processes public data only.
class Field
{
    static constexpr size_t LIMBS{16};
    static constexpr uint32_t RADIX{uint32_t{1} << 28};
    static constexpr uint32_t MASK{RADIX - 1};

    std::array<uint32_t, LIMBS> m_limbs{};

    static constexpr uint32_t ModulusLimb(size_t i)
    {
        return i == 8 ? MASK - 1 : MASK;
    }

    constexpr bool IsCanonical() const
    {
        for (size_t i = LIMBS; i-- > 0;) {
            if (m_limbs[i] != ModulusLimb(i)) return m_limbs[i] < ModulusLimb(i);
        }
        return false;
    }

    static constexpr Field Normalize(std::span<uint64_t, LIMBS> wide)
    {
        // Carry into limb 16 and fold it back using b^16 = b^8 + 1 (mod p).
        uint64_t carry;
        do {
            carry = 0;
            for (uint64_t& limb : wide) {
                limb += carry;
                carry = limb >> 28;
                limb &= MASK;
            }
            wide[0] += carry;
            wide[8] += carry;
        } while (carry != 0);

        Field result;
        for (size_t i = 0; i < LIMBS; ++i) result.m_limbs[i] = static_cast<uint32_t>(wide[i]);

        // The carried value is less than b^16, so at most one subtraction is needed.
        if (!result.IsCanonical()) {
            uint32_t borrow{0};
            for (size_t i = 0; i < LIMBS; ++i) {
                const uint32_t limb{RADIX + result.m_limbs[i] - ModulusLimb(i) - borrow};
                result.m_limbs[i] = limb & MASK;
                borrow = limb < RADIX;
            }
        }
        return result;
    }

public:
    constexpr Field() = default;
    constexpr explicit Field(uint32_t small) : m_limbs{small} {}

    static constexpr std::optional<Field> Decode(std::span<const unsigned char, 56> bytes)
    {
        Field field;
        for (size_t i = 0; i < LIMBS / 2; ++i) {
            uint64_t pair{0};
            for (size_t j = 0; j < 7; ++j) pair |= uint64_t{bytes[7 * i + j]} << (8 * j);
            field.m_limbs[2 * i] = static_cast<uint32_t>(pair) & MASK;
            field.m_limbs[2 * i + 1] = static_cast<uint32_t>(pair >> 28);
        }
        if (!field.IsCanonical()) return std::nullopt;
        return field;
    }

    bool IsOdd() const { return (m_limbs[0] & 1) != 0; }
    bool operator==(const Field&) const = default;

    friend constexpr Field operator+(const Field& a, const Field& b)
    {
        std::array<uint64_t, LIMBS> wide;
        for (size_t i = 0; i < LIMBS; ++i) wide[i] = uint64_t{a.m_limbs[i]} + b.m_limbs[i];
        return Normalize(wide);
    }

    friend constexpr Field operator-(const Field& a, const Field& b)
    {
        // Offset by 2p to keep each intermediate limb nonnegative.
        std::array<uint64_t, LIMBS> wide;
        for (size_t i = 0; i < LIMBS; ++i) wide[i] = uint64_t{a.m_limbs[i]} + 2 * ModulusLimb(i) - b.m_limbs[i];
        return Normalize(wide);
    }

    friend Field operator*(const Field& a, const Field& b)
    {
        std::array<uint64_t, 2 * LIMBS - 1> wide{};
        for (size_t i = 0; i < LIMBS; ++i) {
            for (size_t j = 0; j < LIMBS; ++j) {
                wide[i + j] += uint64_t{a.m_limbs[i]} * b.m_limbs[j];
            }
        }
        // Each original coefficient contains at most 16 products below 2^56.
        // Folding twice at most leaves coefficients below 2^63.
        for (size_t i = wide.size(); i-- > LIMBS;) {
            wide[i - 16] += wide[i];
            wide[i - 8] += wide[i];
        }
        return Normalize(std::span{wide}.first<LIMBS>());
    }
};
} // namespace ed448

#endif // BITCOIN_CRYPTO_ED448_FIELD_H

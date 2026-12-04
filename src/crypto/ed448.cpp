// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <crypto/ed448.h>

#include <crypto/ed448_field.h>
#include <crypto/sha3.h>
#include <util/strencodings.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <span>

namespace {
using namespace util::hex_literals;

using ed448::Field;

constexpr Field ZERO;
constexpr Field ONE{1};
constexpr Field D{ZERO - Field{39081}};

struct Point {
    Field x;
    Field y;
    Field z;
};

constexpr Point IDENTITY{ZERO, ONE, ONE};
constexpr Point BASE{
    *Field::Decode("5ec00cc72ba826268e93008be1803b431165b62af71aae1264a4d3a324e36dea"
                   "67170f477065149eda36bf22a6151d22ed0ded6bc670194f"_hex_u8),
    *Field::Decode("14fa30f25b790898adc8d74e2c13bdfdc4397ce61cffd33ad7c2a0051e9c788"
                   "74098a36c7373ea4b62c7c9563720768824bcb66e71463f69"_hex_u8),
    ONE,
};

constexpr auto ORDER{"f34458ab92c27823558fc58d72c26c219036d6ae49db4ec4e923ca7c"
                     "ffffffffffffffffffffffffffffffffffffffffffffffffffffff3f"_hex_u8};
static_assert(ORDER.size() == 56);

bool IsCanonicalScalar(std::span<const unsigned char, 56> scalar)
{
    return std::lexicographical_compare(scalar.rbegin(), scalar.rend(), ORDER.rbegin(), ORDER.rend());
}

std::array<unsigned char, 56> ReduceScalar(std::span<const unsigned char> bytes)
{
    std::array<unsigned char, 56> scalar{};
    for (auto byte = bytes.rbegin(); byte != bytes.rend(); ++byte) {
        for (int bit = 7; bit >= 0; --bit) {
            // Before each shift scalar is less than L, so 2*scalar + 1 fits in 56 bytes.
            unsigned carry{(unsigned{*byte} >> bit) & 1U};
            for (auto& limb : scalar) {
                const unsigned value{2U * limb + carry};
                limb = static_cast<unsigned char>(value);
                carry = value >> 8;
            }
            if (!IsCanonicalScalar(scalar)) {
                unsigned borrow{0};
                for (size_t i = 0; i < scalar.size(); ++i) {
                    const unsigned value{256U + scalar[i] - ORDER[i] - borrow};
                    scalar[i] = static_cast<unsigned char>(value);
                    borrow = value < 256;
                }
            }
        }
    }
    return scalar;
}

std::optional<Point> DecodePoint(std::span<const unsigned char, ED448_PUBLIC_KEY_SIZE> bytes)
{
    if (bytes.back() & 0x7f) return std::nullopt;
    const bool odd{(bytes.back() & 0x80) != 0};
    const auto y{Field::Decode(bytes.first<56>())};
    if (!y) return std::nullopt;

    // RFC 8032 section 5.2.3, using one modular exponentiation.
    const Field y_squared{*y * *y};
    const Field u{y_squared - ONE};
    const Field v{D * y_squared - ONE};
    const Field u_squared{u * u};
    const Field u_cubed_v{u_squared * u * v};
    const Field power_base{u_cubed_v * u_squared * v * v};
    Field power{ONE};
    // (p - 3) / 4 = 2^446 - 2^222 - 1.
    for (int bit = 445; bit >= 0; --bit) {
        power = power * power;
        if (bit != 222) power = power * power_base;
    }
    Field x{u_cubed_v * power};
    if (v * x * x != u || (x == ZERO && odd)) return std::nullopt;
    if (x.IsOdd() != odd) x = ZERO - x;
    return Point{x, *y, ONE};
}

Point Add(const Point& left, const Point& right)
{
    // Complete projective addition from RFC 8032 section 5.2.4.
    const Field zz{left.z * right.z};
    const Field xx{left.x * right.x};
    const Field yy{left.y * right.y};
    const Field product{D * xx * yy};
    const Field squared{zz * zz};
    const Field minus{squared - product};
    const Field plus{squared + product};
    const Field cross{(left.x + left.y) * (right.x + right.y) - xx - yy};
    return {
        zz * minus * cross,
        zz * plus * (yy - xx),
        minus * plus,
    };
}

Point Double(const Point& point)
{
    // Projective doubling from RFC 8032 section 5.2.4.
    const Field xy{point.x + point.y};
    const Field xx{point.x * point.x};
    const Field yy{point.y * point.y};
    const Field sum{xx + yy};
    const Field zz{point.z * point.z};
    const Field j{sum - zz - zz};
    return {(xy * xy - sum) * j, sum * (xx - yy), sum * j};
}

Point Multiply(std::span<const unsigned char, 56> scalar, Point point)
{
    Point result{IDENTITY};
    for (size_t bit = 0; bit < 446; ++bit) {
        if ((scalar[bit / 8] >> (bit % 8)) & 1U) result = Add(result, point);
        point = Double(point);
    }
    return result;
}

bool Equal(const Point& left, const Point& right)
{
    return left.x * right.z == right.x * left.z && left.y * right.z == right.y * left.z;
}

std::array<unsigned char, 56> Challenge(std::span<const unsigned char> r,
                                        std::span<const unsigned char> pubkey,
                                        std::span<const unsigned char> message)
{
    // dom4(0, "") followed by R, A and the message, squeezed with SHAKE256.
    constexpr auto DOMAIN{"53696745643434380000"_hex_u8};
    constexpr size_t RATE{136};
    uint64_t state[25]{};
    size_t pos{0};
    const auto xor_byte = [&](size_t index, unsigned char byte) {
        state[index / 8] ^= uint64_t{byte} << (8 * (index % 8));
    };
    for (std::span<const unsigned char> part : {std::span<const unsigned char>{DOMAIN}, r, pubkey, message}) {
        for (unsigned char byte : part) {
            xor_byte(pos++, byte);
            if (pos == RATE) {
                KeccakF(state);
                pos = 0;
            }
        }
    }
    xor_byte(pos, 0x1f);
    xor_byte(RATE - 1, 0x80);
    KeccakF(state);
    std::array<unsigned char, 114> output;
    for (size_t i = 0; i < output.size(); ++i) {
        output[i] = static_cast<unsigned char>(state[i / 8] >> (8 * (i % 8)));
    }
    return ReduceScalar(output);
}
} // namespace

bool VerifyEd448(std::span<const unsigned char> pubkey, std::span<const unsigned char> signature,
                 std::span<const unsigned char> message)
{
    if (pubkey.size() != ED448_PUBLIC_KEY_SIZE || signature.size() != ED448_SIGNATURE_SIZE) return false;

    const auto r_bytes{signature.first<ED448_PUBLIC_KEY_SIZE>()};
    const auto s{signature.subspan<ED448_PUBLIC_KEY_SIZE, 56>()};
    if (signature.back() != 0 || !IsCanonicalScalar(s)) return false;
    const auto key{DecodePoint(pubkey.first<ED448_PUBLIC_KEY_SIZE>())};
    const auto r{DecodePoint(r_bytes)};
    if (!key || !r) return false;

    const Point cofactored_key{Double(Double(*key))};
    if (Equal(cofactored_key, IDENTITY)) return false;

    const auto k{Challenge(r_bytes, pubkey, message)};
    return Equal(Double(Double(Multiply(s, BASE))), Add(Double(Double(*r)), Multiply(k, cofactored_key)));
}

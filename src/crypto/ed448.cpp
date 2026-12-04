// Copyright (c) 2026-present The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or https://opensource.org/license/mit/.

#include <crypto/ed448.h>

#include <crypto/sha3.h>

#include <boost/multiprecision/cpp_int.hpp>

#include <array>
#include <cstdint>
#include <optional>

namespace {
// Reference arithmetic for the regtest prototype. All operands here are public.
using Int = boost::multiprecision::cpp_int;

const Int FIELD{(Int{1} << 448) - (Int{1} << 224) - 1};
const Int ORDER{(Int{1} << 446) - Int{"13818066809895115352007386748515426880336692474882178609894547503885"}};
const Int X_SIGN_BIT{Int{1} << 455};
constexpr int D{-39081};

struct Point {
    Int x;
    Int y;
    Int z;
};

const Point IDENTITY{0, 1, 1};
const Point BASE{
    Int{"224580040295924300187604334099896036246789641632564134246125461686950415467406032909029192869357953282578032075146446173674602635247710"},
    Int{"298819210078481492676017930443930673437544040154080242095928241372331506189835876003536878655418784733982303233503462500531545062832660"},
    1,
};

Int Mod(Int x)
{
    x %= FIELD;
    if (x < 0) x += FIELD;
    return x;
}

Int DecodeInt(std::span<const unsigned char> bytes)
{
    Int value;
    boost::multiprecision::import_bits(value, bytes.begin(), bytes.end(), /*chunk_size=*/8, /*msv_first=*/false);
    return value;
}

std::optional<Point> DecodePoint(std::span<const unsigned char> bytes)
{
    const Int encoded{DecodeInt(bytes)};
    const bool odd{encoded >= X_SIGN_BIT};
    const Int y{encoded & (X_SIGN_BIT - 1)};
    if (y >= FIELD) return std::nullopt;

    // RFC 8032 section 5.2.3, using one modular exponentiation.
    const Int y_squared{Mod(y * y)};
    const Int u{Mod(y_squared - 1)};
    const Int v{Mod(D * y_squared - 1)};
    const Int u_squared{Mod(u * u)};
    const Int v_squared{Mod(v * v)};
    const Int u_cubed_v{Mod(u_squared * u * v)};
    const Int power_base{Mod(u_cubed_v * u_squared * v_squared)};
    const Int power{boost::multiprecision::powm(power_base, (FIELD - 3) / 4, FIELD)};
    Int x{Mod(u_cubed_v * power)};
    if (Mod(v * x * x) != u || (x == 0 && odd)) return std::nullopt;
    if (static_cast<bool>(x & 1) != odd) x = FIELD - x;
    return Point{x, y, 1};
}

Point Add(const Point& left, const Point& right)
{
    // Complete projective addition from RFC 8032 section 5.2.4.
    const Int zz{Mod(left.z * right.z)};
    const Int xx{Mod(left.x * right.x)};
    const Int yy{Mod(left.y * right.y)};
    const Int product{Mod(D * xx * yy)};
    const Int minus{Mod(zz * zz - product)};
    const Int plus{Mod(zz * zz + product)};
    return {
        Mod(zz * minus * (left.x * right.y + right.x * left.y)),
        Mod(zz * plus * (yy - xx)),
        Mod(minus * plus),
    };
}

Point Multiply(Int scalar, Point point)
{
    Point result{IDENTITY};
    while (scalar != 0) {
        if (static_cast<bool>(scalar & 1)) result = Add(result, point);
        point = Add(point, point);
        scalar >>= 1;
    }
    return result;
}

bool Equal(const Point& left, const Point& right)
{
    return Mod(left.x * right.z - right.x * left.z) == 0 &&
           Mod(left.y * right.z - right.y * left.z) == 0;
}

Int Challenge(std::span<const unsigned char> r, std::span<const unsigned char> pubkey,
              std::span<const unsigned char> message)
{
    // dom4(0, "") followed by R, A and the message, squeezed with SHAKE256.
    constexpr std::array<unsigned char, 10> DOMAIN{'S', 'i', 'g', 'E', 'd', '4', '4', '8', 0, 0};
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
    return DecodeInt(output) % ORDER;
}
} // namespace

bool VerifyEd448(std::span<const unsigned char> pubkey, std::span<const unsigned char> signature,
                 std::span<const unsigned char> message)
{
    if (pubkey.size() != ED448_PUBLIC_KEY_SIZE || signature.size() != ED448_SIGNATURE_SIZE) return false;

    const auto r_bytes{signature.first(ED448_PUBLIC_KEY_SIZE)};
    const Int s{DecodeInt(signature.last(ED448_PUBLIC_KEY_SIZE))};
    if (s >= ORDER) return false;
    const auto key{DecodePoint(pubkey)};
    const auto r{DecodePoint(r_bytes)};
    if (!key || !r) return false;

    const Point cofactored_key{Multiply(4, *key)};
    if (Equal(cofactored_key, IDENTITY)) return false;

    const Int k{Challenge(r_bytes, pubkey, message)};
    return Equal(Multiply(4 * s, BASE), Add(Multiply(4, *r), Multiply(k, cofactored_key)));
}

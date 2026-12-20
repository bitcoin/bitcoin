#!/usr/bin/env python3
"""Generate p521/src/curves/secp521r1.h and secp521r1_field_mul.h.

Derives every field, scalar, modinv, SWU, and curve constant from reference.py
and verifies every magnitude/carry bound analytically before emitting C89 code.

    python3 p521/tools/gen_curve.py
"""

import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import reference as ref  # noqa: E402

OUT = os.path.join(HERE, "..", "src", "curves")

# 64-bit layout: 9 x 58-bit limbs (limb 8 is 57 bits: 8*58 + 57 = 521).
# 2^521 == 1 (mod p), 2^(9*58) == 2^522 == 2 (mod p).
L64 = dict(N=9, R=58, TOP=57, FOLD=2)

# 32-bit INT64 fallback layout: 21 x 25-bit limbs (limb 20 is 21 bits: 20*25 + 21 = 521).
# 2^521 == 1 (mod p), 2^(21*25) == 2^525 == 16 (mod p).
L32 = dict(N=21, R=25, TOP=21, FOLD=16)

MAX_MAG = 32
MUL_MAG = 8


def words(v, count, bits=64):
    assert 0 <= v < (1 << (bits * count)), (v, count, bits)
    return [(v >> (bits * i)) & ((1 << bits) - 1) for i in range(count)]


def c_arr(ws, fmt="0x%016xULL"):
    return "{" + ", ".join(fmt % w for w in ws) + "}"


def check_bounds():
    p = ref.P
    assert p == (1 << 521) - 1
    assert 8 * L64["R"] + L64["TOP"] == 521
    assert (1 << (L64["N"] * L64["R"])) % p == L64["FOLD"]
    assert 20 * L32["R"] + L32["TOP"] == 521
    assert (1 << (L32["N"] * L32["R"])) % p == L32["FOLD"]

    # 64-bit mul/sqr max accumulator bound at MUL_MAG = 8.
    # Unnormalized limbs at magnitude m satisfy limb[i] <= 2 * m * M_i.
    a64 = [2 * MUL_MAG * ((1 << 58) - 1)] * 8 + [2 * MUL_MAG * ((1 << 57) - 1)]
    # Pre-doubled d[i] = 2*a[i] < 2^63; pre-quadrupled q[i] = 4*a[i] < 2^64.
    assert max(4 * x for x in a64) < (1 << 64)
    carry = 0
    for k in range(9):
        col = carry
        for i in range(9):
            j = (k - i) % 9
            mult = 1 if i + j < 9 else 2
            col += mult * a64[i] * a64[j]
        assert col < (1 << 128), f"64-bit col {k} overflow: {col.bit_length()} bits"
        carry = col >> (57 if k == 8 else 58)
    # Final fold in uint128: c += t0; t0 = c & M; c >>= 58; t1 += (uint64_t)c
    c_fold = carry + ((1 << 58) - 1)
    assert c_fold < (1 << 128)
    c_hi = c_fold >> 58
    assert c_hi < (1 << 64)
    # Resulting t1 <= (2^58 - 1) + c_hi must satisfy magnitude 1 (<= 2*(2^58 - 1))
    assert ((1 << 58) - 1) + c_hi <= 2 * ((1 << 58) - 1)
    # Also check neg/add uint64_t limb bound at MAX_MAG = 32 (negate allows m <= 31 -> 2*(m+1) = 64)
    assert 2 * MAX_MAG * ((1 << 58) - 1) < (1 << 64)

    # 32-bit 21x25 mul/sqr max uint64_t accumulator bound at MUL_MAG = 8 (2*m = 16):
    a32 = [2 * MUL_MAG * ((1 << 25) - 1)] * 20 + [2 * MUL_MAG * ((1 << 21) - 1)]
    assert 2 * MAX_MAG * ((1 << 25) - 1) < (1 << 32)
    carry = 0
    for k in range(21):
        hi = 0
        lo = carry
        for i in range(21):
            j = k - i
            if 0 <= j < 21:
                lo += a32[i] * a32[j]
            else:
                j2 = k + 21 - i
                hi += a32[i] * a32[j2]
        assert hi < (1 << 64), f"32-bit hi {k} overflow: {hi.bit_length()}"
        lo += (hi & ((1 << 25) - 1)) * 16
        assert lo < (1 << 64), f"32-bit lo {k} overflow: {lo.bit_length()}"
        carry = (lo >> (21 if k == 20 else 25)) + ((hi >> 25) * 16 if k < 20 else 0)
        # Note for k == 20 there are NO wrapped pairs (i + j <= 40 < 41)!
        if k == 20:
            assert hi == 0
    c32_fold = carry + ((1 << 25) - 1)
    assert c32_fold < (1 << 64)
    c32_hi = c32_fold >> 25
    assert ((1 << 25) - 1) + c32_hi <= 2 * ((1 << 25) - 1)


def emit_secp521r1_h():
    p = ref.P
    n = ref.N
    nc = (1 << 521) - n
    assert nc.bit_length() == 259
    half_n = (n - 1) // 2
    p_minus_n = p - n
    assert p_minus_n > 0

    # Modinv constants: modulus^{-1} mod 2^62 (and mod 2^30)
    p_inv62 = pow(p, -1, 1 << 62)
    n_inv62 = pow(n, -1, 1 << 62)
    p_inv30 = pow(p, -1, 1 << 30)
    n_inv30 = pow(n, -1, 1 << 30)
    assert (p * p_inv62) % (1 << 62) == 1
    assert (n * n_inv62) % (1 << 62) == 1
    assert (p * p_inv30) % (1 << 30) == 1
    assert (n * n_inv30) % (1 << 30) == 1

    # SWU constants: Z = -4 mod p, exc_x = B / (Z * A) mod p
    swu_z = ref.SWU_Z
    swu_exc_x = (ref.B * pow((swu_z * ref.A) % p, p - 2, p)) % p
    # Also -B/A = B/3 mod p for simplified SWU: x1 = (B/3) * (1 + 1/tv2)
    b_div_3 = (ref.B * pow(3, p - 2, p)) % p
    assert (3 * b_div_3) % p == ref.B

    # Constant-time ecmult_const offset:
    # We use WNAF_SIZE = 4 (window bits = 4, digits in {-15, -13, ..., 15}).
    # Split 521-bit scalar into 131 signed odd 4-bit digits?
    # With 131 digits of 4 bits: sum_{i=0}^{130} d_i * 2^(4*i) covers odd values
    # in [-(2^524 - 1), +(2^524 - 1)]. Shifting by (2^524 - 1)/2? Standard
    # secp256k1 ecmult_const uses odd-only wNAF with skew:
    # For scalar s in [0, n-1], skew = 1 if s even else 0; s' = s + skew (odd).
    # Write s' = sum_{i=0}^{130} d_i * 2^(4*i) with d_i in {+-1, +-3, ..., +-15}
    # Directly via p521_wnaf_const (bitlen = 521 -> 131 buckets)!
    # No GLV offset needed on P-521.

    p_bytes = p.to_bytes(66, "big")

    lines = [
        "/* Generated by p521/tools/gen_curve.py. Do not edit. */",
        "#ifndef P521_CURVE_SECP521R1_H",
        "#define P521_CURVE_SECP521R1_H",
        "",
        "#define P521_FE_BITS 521",
        "#define P521_FE_BYTES 66",
        "#define P521_FE_P_BYTES { " + ", ".join("0x%02x" % b for b in p_bytes) + " }",
        "",
        "#if defined(SECP256K1_WIDEMUL_INT64)",
        f"#define P521_FE_N {L32['N']}",
        f"#define P521_FE_R {L32['R']}",
        f"#define P521_FE_TOP {L32['TOP']}",
        f"#define P521_FE_FOLD {L32['FOLD']}UL",
        "#define P521_FE_WORDS 17 /* 17 x 32-bit storage words */",
        "#define P521_FE_P_LIMBS " + c_arr(words(p, 21, 25), "0x%08xUL"),
        "#define P521_B_LIMBS " + c_arr(words(ref.B, 21, 25), "0x%08xUL"),
        "#define P521_GX_LIMBS " + c_arr(words(ref.GX, 21, 25), "0x%08xUL"),
        "#define P521_GY_LIMBS " + c_arr(words(ref.GY, 21, 25), "0x%08xUL"),
        "#define P521_FE_ORDER_LIMBS " + c_arr(words(n, 21, 25), "0x%08xUL"),
        "#define P521_FE_P_MINUS_ORDER_LIMBS " + c_arr(words(p_minus_n, 21, 25), "0x%08xUL"),
        "#define P521_SWU_EXC_X_LIMBS " + c_arr(words(swu_exc_x, 21, 25), "0x%08xUL"),
        "#define P521_B_DIV_3_LIMBS " + c_arr(words(b_div_3, 21, 25), "0x%08xUL"),
        "#define P521_MODINV32_LIMBS 18",
        "#define P521_MODINV32_P " + c_arr(words(p, 18, 30), "0x%08xL"),
        f"#define P521_MODINV32_P_INV30 0x{p_inv30:08x}UL",
        "#define P521_MODINV32_N " + c_arr(words(n, 18, 30), "0x%08xL"),
        f"#define P521_MODINV32_N_INV30 0x{n_inv30:08x}UL",
        "/* Half-delta SafeGCD bound for b=521: <= 1203 (invariant-hull proof checked by",
        " * p521/tools/verify_safegcd_bound.py; 1201 via sipa/safegcd-bounds/genproofhd.md).",
        " * 43 * 30 = 1290 divsteps (+87 over 1203; see p521/doc/safegcd_p521.md). */",
        "#define P521_MODINV32_CT_ITERS 43",
        "#define P521_MODINV32_MAX_ITERS 55",
        "#else",
        f"#define P521_FE_N {L64['N']}",
        f"#define P521_FE_R {L64['R']}",
        f"#define P521_FE_TOP {L64['TOP']}",
        f"#define P521_FE_FOLD {L64['FOLD']}ULL",
        "#define P521_FE_WORDS 9 /* 9 x 64-bit storage words */",
        "#define P521_FE_P_LIMBS " + c_arr(words(p, 9, 58)),
        "#define P521_B_LIMBS " + c_arr(words(ref.B, 9, 58)),
        "#define P521_GX_LIMBS " + c_arr(words(ref.GX, 9, 58)),
        "#define P521_GY_LIMBS " + c_arr(words(ref.GY, 9, 58)),
        "#define P521_FE_ORDER_LIMBS " + c_arr(words(n, 9, 58)),
        "#define P521_FE_P_MINUS_ORDER_LIMBS " + c_arr(words(p_minus_n, 9, 58)),
        "#define P521_SWU_EXC_X_LIMBS " + c_arr(words(swu_exc_x, 9, 58)),
        "#define P521_B_DIV_3_LIMBS " + c_arr(words(b_div_3, 9, 58)),
        "#define P521_MODINV64_LIMBS 9",
        "#define P521_MODINV64_P " + c_arr(words(p, 9, 62)),
        f"#define P521_MODINV64_P_INV62 0x{p_inv62:016x}ULL",
        "#define P521_MODINV64_N " + c_arr(words(n, 9, 62)),
        f"#define P521_MODINV64_N_INV62 0x{n_inv62:016x}ULL",
        "/* Half-delta SafeGCD bound for b=521: <= 1203 (invariant-hull proof checked by",
        " * p521/tools/verify_safegcd_bound.py; 1201 via sipa/safegcd-bounds/genproofhd.md).",
        " * 22 * 59 = 1298 divsteps (+95 over 1203; see p521/doc/safegcd_p521.md). */",
        "#define P521_MODINV64_CT_ITERS 22",
        "#define P521_MODINV64_MAX_ITERS 28",
        "#endif",
        "",
        "#define P521_SC_BITS 521",
        "#define P521_SC_BYTES 66",
        "#define P521_SC_WORDS 9",
        "#define P521_SC_N " + c_arr(words(n, 9, 64)),
        "#define P521_SC_NC_WORDS 5",
        "#define P521_SC_NC " + c_arr(words(nc, 5, 64)) + " /* 2^521 - n */",
        "#define P521_SC_HALF_N " + c_arr(words(half_n, 9, 64)) + " /* (n - 1) / 2 */",
        "/* 2D Antipa Half-GCD split for generator scalar: w = w0 + w1 * 2^261. */",
        "#define P521_SC_SPLIT_G 261",
        "#define P521_WNAF_LEN 522",
        "#define P521_WNAF_HALF_LEN 265",
        "",
        "#endif /* P521_CURVE_SECP521R1_H */",
        "",
    ]
    return "\n".join(lines)


def emit_mul64():
    """Emit straight-line 9x58 mul and sqr for native __int128 and int128_struct."""
    out = []
    # ---- Native __int128 path ----
    out.append("/* Invariant: at contractual max input magnitude 8 (limbs <= 16*M, top <= 16*MTOP),")
    out.append(" * worst mul/sqr accumulator rows reach 15 * 2^124 = 93.75% of 2^128 (6.25% headroom).")
    out.append(" * Do not widen limb counts or input magnitude bounds without re-deriving check_bounds(). */")
    out.append("#if defined(SECP256K1_INT128_NATIVE)")
    out.append("static SECP256K1_INLINE void p521_fe_mul_inner(uint64_t *r, const uint64_t *a, const uint64_t *b) {")
    out.append("    const uint64_t M = 0x03ffffffffffffffULL;")
    out.append("    const uint64_t MTOP = 0x01ffffffffffffffULL;")
    out.append("    const uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4],")
    out.append("                   a5 = a[5], a6 = a[6], a7 = a[7], a8 = a[8];")
    out.append("    const uint64_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4],")
    out.append("                   b5 = b[5], b6 = b[6], b7 = b[7], b8 = b[8];")
    out.append("    const uint64_t d1 = a1 << 1, d2 = a2 << 1, d3 = a3 << 1, d4 = a4 << 1,")
    out.append("                   d5 = a5 << 1, d6 = a6 << 1, d7 = a7 << 1, d8 = a8 << 1;")
    out.append("    uint64_t t0, t1, t2, t3, t4, t5, t6, t7, t8;")
    out.append("    secp256k1_uint128 c = 0;")
    for k in range(9):
        terms = []
        for i in range(9):
            j = k - i
            if 0 <= j < 9:
                terms.append(f"(secp256k1_uint128)a{i} * b{j}")
            else:
                j2 = k + 9 - i
                terms.append(f"(secp256k1_uint128)d{i} * b{j2}")
        out.append(f"    c += {' + '.join(terms)};")
        if k < 8:
            out.append(f"    t{k} = (uint64_t)c & M; c >>= 58;")
        else:
            out.append("    t8 = (uint64_t)c & MTOP; c >>= 57;")
    out.append("    c += t0; t0 = (uint64_t)c & M; t1 += (uint64_t)(c >> 58);")
    out.append("    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4;")
    out.append("    r[5] = t5; r[6] = t6; r[7] = t7; r[8] = t8;")
    out.append("}")
    out.append("")
    out.append("static SECP256K1_INLINE void p521_fe_sqr_inner(uint64_t *r, const uint64_t *a) {")
    out.append("    const uint64_t M = 0x03ffffffffffffffULL;")
    out.append("    const uint64_t MTOP = 0x01ffffffffffffffULL;")
    out.append("    const uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4],")
    out.append("                   a5 = a[5], a6 = a[6], a7 = a[7], a8 = a[8];")
    out.append("    const uint64_t d0 = a0 << 1, d1 = a1 << 1, d2 = a2 << 1, d3 = a3 << 1,")
    out.append("                   d5 = a5 << 1, d6 = a6 << 1, d7 = a7 << 1, d8 = a8 << 1;")
    out.append("    const uint64_t q1 = a1 << 2, q2 = a2 << 2, q3 = a3 << 2, q4 = a4 << 2,")
    out.append("                   q5 = a5 << 2, q6 = a6 << 2, q7 = a7 << 2;")
    out.append("    uint64_t t0, t1, t2, t3, t4, t5, t6, t7, t8;")
    out.append("    secp256k1_uint128 c = 0;")
    for k in range(9):
        terms = []
        for i in range(9):
            for j in range(i, 9):
                if (i + j) % 9 != k:
                    continue
                wrapped = (i + j) >= 9
                if i == j:
                    terms.append(f"(secp256k1_uint128){'d' if wrapped else 'a'}{i} * a{j}")
                else:
                    terms.append(f"(secp256k1_uint128){'q' if wrapped else 'd'}{i} * a{j}")
        out.append(f"    c += {' + '.join(terms)};")
        if k < 8:
            out.append(f"    t{k} = (uint64_t)c & M; c >>= 58;")
        else:
            out.append("    t8 = (uint64_t)c & MTOP; c >>= 57;")
    out.append("    c += t0; t0 = (uint64_t)c & M; t1 += (uint64_t)(c >> 58);")
    out.append("    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4;")
    out.append("    r[5] = t5; r[6] = t6; r[7] = t7; r[8] = t8;")
    out.append("}")
    out.append("#else /* SECP256K1_INT128_STRUCT */")
    # ---- Struct uint128 path (MSVC x64 / portable 64-bit) ----
    out.append("static SECP256K1_INLINE void p521_fe_mul_inner(uint64_t *r, const uint64_t *a, const uint64_t *b) {")
    out.append("    const uint64_t M = 0x03ffffffffffffffULL;")
    out.append("    const uint64_t MTOP = 0x01ffffffffffffffULL;")
    out.append("    const uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4],")
    out.append("                   a5 = a[5], a6 = a[6], a7 = a[7], a8 = a[8];")
    out.append("    const uint64_t b0 = b[0], b1 = b[1], b2 = b[2], b3 = b[3], b4 = b[4],")
    out.append("                   b5 = b[5], b6 = b[6], b7 = b[7], b8 = b[8];")
    out.append("    const uint64_t d1 = a1 << 1, d2 = a2 << 1, d3 = a3 << 1, d4 = a4 << 1,")
    out.append("                   d5 = a5 << 1, d6 = a6 << 1, d7 = a7 << 1, d8 = a8 << 1;")
    out.append("    uint64_t t0, t1, t2, t3, t4, t5, t6, t7, t8;")
    out.append("    secp256k1_uint128 c;")
    out.append("    secp256k1_u128_from_u64(&c, 0);")
    for k in range(9):
        for i in range(9):
            j = k - i
            if 0 <= j < 9:
                out.append(f"    secp256k1_u128_accum_mul(&c, a{i}, b{j});")
            else:
                j2 = k + 9 - i
                out.append(f"    secp256k1_u128_accum_mul(&c, d{i}, b{j2});")
        if k < 8:
            out.append(f"    t{k} = secp256k1_u128_to_u64(&c) & M; secp256k1_u128_rshift(&c, 58);")
        else:
            out.append("    t8 = secp256k1_u128_to_u64(&c) & MTOP; secp256k1_u128_rshift(&c, 57);")
    out.append("    secp256k1_u128_accum_u64(&c, t0); t0 = secp256k1_u128_to_u64(&c) & M;")
    out.append("    secp256k1_u128_rshift(&c, 58); t1 += secp256k1_u128_to_u64(&c);")
    out.append("    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4;")
    out.append("    r[5] = t5; r[6] = t6; r[7] = t7; r[8] = t8;")
    out.append("}")
    out.append("")
    out.append("static SECP256K1_INLINE void p521_fe_sqr_inner(uint64_t *r, const uint64_t *a) {")
    out.append("    const uint64_t M = 0x03ffffffffffffffULL;")
    out.append("    const uint64_t MTOP = 0x01ffffffffffffffULL;")
    out.append("    const uint64_t a0 = a[0], a1 = a[1], a2 = a[2], a3 = a[3], a4 = a[4],")
    out.append("                   a5 = a[5], a6 = a[6], a7 = a[7], a8 = a[8];")
    out.append("    const uint64_t d0 = a0 << 1, d1 = a1 << 1, d2 = a2 << 1, d3 = a3 << 1,")
    out.append("                   d5 = a5 << 1, d6 = a6 << 1, d7 = a7 << 1, d8 = a8 << 1;")
    out.append("    const uint64_t q1 = a1 << 2, q2 = a2 << 2, q3 = a3 << 2, q4 = a4 << 2,")
    out.append("                   q5 = a5 << 2, q6 = a6 << 2, q7 = a7 << 2;")
    out.append("    uint64_t t0, t1, t2, t3, t4, t5, t6, t7, t8;")
    out.append("    secp256k1_uint128 c;")
    out.append("    secp256k1_u128_from_u64(&c, 0);")
    for k in range(9):
        for i in range(9):
            for j in range(i, 9):
                if (i + j) % 9 != k:
                    continue
                wrapped = (i + j) >= 9
                if i == j:
                    out.append(f"    secp256k1_u128_accum_mul(&c, {'d' if wrapped else 'a'}{i}, a{j});")
                else:
                    out.append(f"    secp256k1_u128_accum_mul(&c, {'q' if wrapped else 'd'}{i}, a{j});")
        if k < 8:
            out.append(f"    t{k} = secp256k1_u128_to_u64(&c) & M; secp256k1_u128_rshift(&c, 58);")
        else:
            out.append("    t8 = secp256k1_u128_to_u64(&c) & MTOP; secp256k1_u128_rshift(&c, 57);")
    out.append("    secp256k1_u128_accum_u64(&c, t0); t0 = secp256k1_u128_to_u64(&c) & M;")
    out.append("    secp256k1_u128_rshift(&c, 58); t1 += secp256k1_u128_to_u64(&c);")
    out.append("    r[0] = t0; r[1] = t1; r[2] = t2; r[3] = t3; r[4] = t4;")
    out.append("    r[5] = t5; r[6] = t6; r[7] = t7; r[8] = t8;")
    out.append("}")
    out.append("#endif /* SECP256K1_INT128_NATIVE */")
    return "\n".join(out)


def emit_mul32():
    """Emit compact, overflow-free 21x25 mul and sqr for 32-bit INT64 fallback."""
    out = [
        "static void p521_fe_mul_inner(uint32_t *r, const uint32_t *a, const uint32_t *b) {",
        "    const uint64_t M = 0x01ffffffULL;",
        "    const uint64_t MTOP = 0x001fffffULL;",
        "    uint32_t t[21];",
        "    uint64_t c = 0;",
        "    int k, i;",
        "    for (k = 0; k < 21; k++) {",
        "        uint64_t lo = c;",
        "        uint64_t hi = 0;",
        "        for (i = 0; i <= k; i++) {",
        "            lo += (uint64_t)a[i] * b[k - i];",
        "        }",
        "        for (i = k + 1; i < 21; i++) {",
        "            hi += (uint64_t)a[i] * b[k + 21 - i];",
        "        }",
        "        lo += (hi & M) << 4;",
        "        if (k < 20) {",
        "            t[k] = (uint32_t)(lo & M);",
        "            c = (lo >> 25) + ((hi >> 25) << 4);",
        "        } else {",
        "            t[20] = (uint32_t)(lo & MTOP);",
        "            c = lo >> 21;",
        "        }",
        "    }",
        "    c += t[0];",
        "    t[0] = (uint32_t)(c & M);",
        "    t[1] += (uint32_t)(c >> 25);",
        "    for (k = 0; k < 21; k++) {",
        "        r[k] = t[k];",
        "    }",
        "}",
        "",
        "static void p521_fe_sqr_inner(uint32_t *r, const uint32_t *a) {",
        "    const uint64_t M = 0x01ffffffULL;",
        "    const uint64_t MTOP = 0x001fffffULL;",
        "    uint32_t t[21];",
        "    uint64_t c = 0;",
        "    int k, i;",
        "    for (k = 0; k < 21; k++) {",
        "        uint64_t lo = c;",
        "        uint64_t hi = 0;",
        "        int half_lo = k >> 1;",
        "        int hi_start = k + 1;",
        "        int hi_mid = (k + 21) >> 1;",
        "        for (i = 0; i < half_lo; i++) {",
        "            lo += ((uint64_t)a[i] * a[k - i]) << 1;",
        "        }",
        "        if ((k & 1) == 0) {",
        "            lo += (uint64_t)a[half_lo] * a[half_lo];",
        "        } else {",
        "            lo += ((uint64_t)a[half_lo] * a[half_lo + 1]) << 1;",
        "        }",
        "        for (i = hi_start; i < hi_mid; i++) {",
        "            hi += ((uint64_t)a[i] * a[k + 21 - i]) << 1;",
        "        }",
        "        if (hi_start < 21) {",
        "            if (((k + 21) & 1) == 0) {",
        "                hi += (uint64_t)a[hi_mid] * a[hi_mid];",
        "            } else if (hi_mid < 20) {",
        "                hi += ((uint64_t)a[hi_mid] * a[hi_mid + 1]) << 1;",
        "            }",
        "        }",
        "        lo += (hi & M) << 4;",
        "        if (k < 20) {",
        "            t[k] = (uint32_t)(lo & M);",
        "            c = (lo >> 25) + ((hi >> 25) << 4);",
        "        } else {",
        "            t[20] = (uint32_t)(lo & MTOP);",
        "            c = lo >> 21;",
        "        }",
        "    }",
        "    c += t[0];",
        "    t[0] = (uint32_t)(c & M);",
        "    t[1] += (uint32_t)(c >> 25);",
        "    for (k = 0; k < 21; k++) {",
        "        r[k] = t[k];",
        "    }",
        "}",
    ]
    return "\n".join(out)


def main():
    check_bounds()
    os.makedirs(OUT, exist_ok=True)
    with open(os.path.join(OUT, "secp521r1.h"), "w") as f:
        f.write(emit_secp521r1_h())
    mul_h = "\n".join([
        "/* Generated by p521/tools/gen_curve.py. Do not edit. */",
        "#ifndef P521_CURVE_SECP521R1_FIELD_MUL_H",
        "#define P521_CURVE_SECP521R1_FIELD_MUL_H",
        "",
        "#if defined(SECP256K1_WIDEMUL_INT64)",
        emit_mul32(),
        "#else",
        emit_mul64(),
        "#endif",
        "",
        "#endif /* P521_CURVE_SECP521R1_FIELD_MUL_H */",
        "",
    ])
    with open(os.path.join(OUT, "secp521r1_field_mul.h"), "w") as f:
        f.write(mul_h)
    print("Generated p521/src/curves/secp521r1.h and secp521r1_field_mul.h cleanly.")


if __name__ == "__main__":
    main()

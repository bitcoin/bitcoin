#!/usr/bin/env python3
"""Exact-rational SafeGCD invariant-hull verifier for NIST P-521 (b=521).

Machine-checks the finite computational obligations of the invariant convex-hull
contraction proof in p521/doc/safegcd_p521.md (using only exact Python int and
Fraction arithmetic, zero floating-point) and asserts that the iteration counts
configured in p521/src/curves/secp521r1.h exceed the resulting bounds for every
odd modulus f <= 2^521 - 1 (covering both field prime p = 2^521 - 1 and group
order n < p) and every input 0 <= g <= f (as well as 0 <= f, g <= 2^521 - 1).

Proof methodology follows Daniel J. Bernstein & Bo-Yin Yang (2019, "Fast
constant-time gcd computation and modular inversion") and Pieter Wuille's
invariant convex-hull framework (sipa/safegcd-bounds, genproofhd.md),
instantiated here with exact rational contraction factor alpha = 1481/2000.

See p521/doc/safegcd_p521.md for the complete theorem statements, including the
algebraic/inductive steps (Theorems 3-5) connecting these finite checks to
termination in <= 1203 half-delta divsteps.
"""

from fractions import Fraction
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CURVE_HEADER = os.path.join(ROOT, "src", "curves", "secp521r1.h")

P521_BITS = 521
P521_P = (1 << 521) - 1
P521_N = int(
    "01ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff"
    "fa51868783bf2f966b7fcc0148f709a5d03bb5c9b8899c47aebb6fb71e91386409",
    16,
)

# Exact rational contraction factor alpha = 1481/2000 = 0.7405 (close to the
# algebraic optimum ~0.740147 from genproofhd.md, yielding a bound of 1203
# half-delta divsteps for b = 521 vs. 1201 in genproofhd.md).
ALPHA = Fraction(1481, 2000)
EXPECTED_K = 1203
EXPECTED_N_POS = 34
EXPECTED_N_NEG = 32


def convex_hull(points):
    """Exact rational 2D convex hull in counter-clockwise order (monotone chain)."""
    pts = sorted(set(points))
    if len(pts) <= 1:
        return pts
    lower = []
    for p in pts:
        while len(lower) >= 2 and (
            (lower[-1][0] - lower[-2][0]) * (p[1] - lower[-2][1])
            <= (lower[-1][1] - lower[-2][1]) * (p[0] - lower[-2][0])
        ):
            lower.pop()
        lower.append(p)
    upper = []
    for p in reversed(pts):
        while len(upper) >= 2 and (
            (upper[-1][0] - upper[-2][0]) * (p[1] - upper[-2][1])
            <= (upper[-1][1] - upper[-2][1]) * (p[0] - upper[-2][0])
        ):
            upper.pop()
        upper.append(p)
    return lower[:-1] + upper[:-1]


def point_in_ccw_hull(poly, pt):
    """Exact test that pt lies inside or on the boundary of CCW convex polygon poly."""
    n = len(poly)
    assert n >= 3
    px, py = pt
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        if (x2 - x1) * (py - y1) - (y2 - y1) * (px - x1) < 0:
            return False
    return True


def mat_mul(A, B):
    return (
        A[0] * B[0] + A[1] * B[2],
        A[0] * B[1] + A[1] * B[3],
        A[2] * B[0] + A[3] * B[2],
        A[2] * B[1] + A[3] * B[3],
    )


def mat_inv(A):
    det = A[0] * A[3] - A[1] * A[2]
    assert det != 0
    return (A[3] / det, -A[1] / det, -A[2] / det, A[0] / det)


def mat_apply(M, pts):
    a, b, c, d = M
    return [(a * f + b * g, c * f + d * g) for f, g in pts]


def max_ray_scale(poly, dx, dy):
    """Exact maximum t > 0 such that (t*dx, t*dy) lies in CCW hull containing (0, 0)."""
    best = None
    n = len(poly)
    for i in range(n):
        x1, y1 = poly[i]
        x2, y2 = poly[(i + 1) % n]
        rhs = x1 * y2 - y1 * x2
        assert rhs > 0, "origin must lie strictly inside polygon"
        denom = -((x2 - x1) * dy - (y2 - y1) * dx)
        if denom > 0:
            t = rhs / denom
            if best is None or t < best:
                best = t
    assert best is not None
    return best


def verify_invariant_hull_proof(alpha, target_M):
    """Construct and machine-check all finite proof obligations (Theorems 1, 2, 6, 7)."""
    # Exact scalar preconditions for the Theorem 4 & 5 induction (safegcd_p521.md):
    assert 2 * alpha > 1, "Theorem 5 requires 2*alpha > 1"
    assert 2 * alpha * alpha >= 1, "Theorem 4 negative-delta step requires 2*alpha^2 >= 1"

    inv_a = Fraction(1) / alpha
    inv_a2 = inv_a * inv_a
    inv_a4 = inv_a2 * inv_a2

    # Transition matrices in normalized H_{+1/2}, H_{-1/2} coordinates:
    #   H_delta = alpha^(1/2 - delta) * [[1, 0], [0, 2^(1/2 - delta)]] * H_{1/2}        (delta >= 1/2)
    #   H_delta = alpha^(delta - 3/2) * [[0, 2^(delta - 1/2)], [-1/2, 2^(delta - 3/2)]] * H_{1/2}  (delta <= -3/2)
    #
    # 1. delta = +1/2, odd (d):  T_d(H_{1/2}) <= alpha * H_{1/2}
    M_pos_d = (Fraction(0), inv_a, -inv_a / 2, inv_a / 2)
    # 2. delta = -1/2, even (a) & odd (b): T_{a,b}(H_{-1/2}) <= alpha * H_{1/2}
    M_neg_a = (inv_a, Fraction(0), Fraction(0), inv_a / 2)
    M_neg_b = (inv_a, Fraction(0), inv_a / 2, inv_a / 2)
    # 3. delta = +3/2, odd (d): T_d(H_{3/2}) <= alpha * H_{-1/2}
    M_32_d = (Fraction(0), inv_a2 / 2, -inv_a2 / 2, inv_a2 / 4)
    # 4. delta = -3/2, even (a) & odd (b): T_{a,b}(H_{-3/2}) <= alpha * H_{-1/2}
    M_m32_a = (Fraction(0), inv_a4 / 4, -inv_a4 / 4, inv_a4 / 16)
    M_m32_b = (Fraction(0), inv_a4 / 4, -inv_a4 / 4, 3 * inv_a4 / 16)
    # 5. delta = -5/2, even (a) & odd (b): alpha^-2 * [[1/2, +-1/16], [0, 1/2]] * H_{1/2} <= H_{1/2}
    M_m52_a = (inv_a2 / 2, inv_a2 / 16, Fraction(0), inv_a2 / 2)
    M_m52_b = (inv_a2 / 2, -inv_a2 / 16, Fraction(0), inv_a2 / 2)

    # Spot-check the algebraic H_{delta+1}^-1 * T_{a,b} * H_delta identity for delta = -5/2, -7/2, -9/2:
    Ta = (Fraction(1), Fraction(0), Fraction(0), Fraction(1, 2))
    Tb = (Fraction(1), Fraction(0), Fraction(1, 2), Fraction(1, 2))
    for k in (2, 3, 4):  # delta = -(k + 1/2)
        Hd = (Fraction(0), Fraction(1, 1 << (k + 1)), Fraction(-1, 2), Fraction(1, 1 << (k + 2)))
        Hd1 = (Fraction(0), Fraction(1, 1 << k), Fraction(-1, 2), Fraction(1, 1 << (k + 1)))
        Ma = mat_mul(mat_inv(Hd1), mat_mul(Ta, Hd))
        Mb = mat_mul(mat_inv(Hd1), mat_mul(Tb, Hd))
        assert Ma == (Fraction(1, 2), Fraction(1, 1 << (k + 2)), Fraction(0), Fraction(1, 2))
        assert Mb == (Fraction(1, 2), -Fraction(1, 1 << (k + 2)), Fraction(0), Fraction(1, 2))

    # Fixed-point hull construction from a symmetric unit diamond:
    P_pos = [
        (Fraction(1), Fraction(0)),
        (Fraction(-1), Fraction(0)),
        (Fraction(0), Fraction(1)),
        (Fraction(0), Fraction(-1)),
    ]
    P_neg = [(Fraction(0), Fraction(0))]

    converged = False
    for _ in range(100):
        next_neg = convex_hull(
            P_neg
            + mat_apply(M_32_d, P_pos)
            + mat_apply(M_m32_a, P_pos)
            + mat_apply(M_m32_b, P_pos)
        )
        next_pos = convex_hull(
            P_pos
            + mat_apply(M_pos_d, P_pos)
            + mat_apply(M_neg_a, next_neg)
            + mat_apply(M_neg_b, next_neg)
            + mat_apply(M_m52_a, P_pos)
            + mat_apply(M_m52_b, P_pos)
        )
        if next_pos == P_pos and next_neg == P_neg:
            converged = True
            break
        P_pos, P_neg = next_pos, next_neg
    assert converged, "Invariant hull fixed-point iteration failed to converge"

    # Normalize both hulls so max_{(f,g) in P_pos} |g| == 1 (Theorem 2, delta > 0).
    max_g = max(abs(g) for _, g in P_pos)
    assert max_g > 0
    P_pos = [(f / max_g, g / max_g) for f, g in P_pos]
    P_neg = [(f / max_g, g / max_g) for f, g in P_neg]
    assert max(abs(g) for _, g in P_pos) == 1

    # Independently verify EVERY Theorem 1 finite boundary inclusion vertex by vertex:
    inclusions = [
        ("delta=+1/2 odd (d)", M_pos_d, P_pos, P_pos),
        ("delta=-1/2 even (a)", M_neg_a, P_neg, P_pos),
        ("delta=-1/2 odd (b)", M_neg_b, P_neg, P_pos),
        ("delta=+3/2 odd (d)", M_32_d, P_pos, P_neg),
        ("delta=-3/2 even (a)", M_m32_a, P_pos, P_neg),
        ("delta=-3/2 odd (b)", M_m32_b, P_pos, P_neg),
        ("delta<=-5/2 even (a)", M_m52_a, P_pos, P_pos),
        ("delta<=-5/2 odd (b)", M_m52_b, P_pos, P_pos),
    ]
    for label, M, src, dst in inclusions:
        for pt in mat_apply(M, src):
            assert point_in_ccw_hull(dst, pt), f"Theorem 1 failed on {label}: {pt}"

    # Verify Theorem 6/7 enclosing constants C_tri (0 <= g <= f <= M) and C_sq (0 <= f,g <= M):
    t10 = max_ray_scale(P_pos, Fraction(1), Fraction(0))
    t11 = max_ray_scale(P_pos, Fraction(1), Fraction(1))
    t01 = max_ray_scale(P_pos, Fraction(0), Fraction(1))
    C_tri = max(Fraction(1) / t10, Fraction(1) / t11)
    C_sq = max(C_tri, Fraction(1) / t01)

    assert point_in_ccw_hull(P_pos, (Fraction(0), Fraction(0)))
    assert point_in_ccw_hull(P_pos, (Fraction(1) / C_tri, Fraction(0)))
    assert point_in_ccw_hull(P_pos, (Fraction(1) / C_tri, Fraction(1) / C_tri))
    assert point_in_ccw_hull(P_pos, (Fraction(0), Fraction(1) / C_sq))

    # Find minimal exact integer K such that C_tri * target_M * alpha^K < 1:
    lo, hi = 1, 2000
    while lo < hi:
        mid = (lo + hi) // 2
        if C_tri * target_M * (alpha ** mid) < 1:
            hi = mid
        else:
            lo = mid + 1
    K_tri = lo
    assert C_tri * target_M * (alpha ** K_tri) < 1
    assert C_tri * target_M * (alpha ** (K_tri - 1)) >= 1

    lo, hi = 1, 2000
    while lo < hi:
        mid = (lo + hi) // 2
        if C_sq * target_M * (alpha ** mid) < 1:
            hi = mid
        else:
            lo = mid + 1
    K_sq = lo
    assert C_sq * target_M * (alpha ** K_sq) < 1
    assert C_sq * target_M * (alpha ** (K_sq - 1)) >= 1

    return {
        "n_pos": len(P_pos),
        "n_neg": len(P_neg),
        "C_tri": C_tri,
        "C_sq": C_sq,
        "K_tri": K_tri,
        "K_sq": K_sq,
    }


def verify_zeta_recurrence_model(bound_k, mod_p, mod_n):
    """Cross-check the Python model of the zeta=-(delta+1/2) bit-twiddling step
    against mathematical hddivstep on boundary and Fibonacci-like P-521 inputs.

    Note: this validates the mathematical zeta encoding used in modinv64/modinv32;
    the compiled C implementations (p521_modinv64_divsteps_59 and
    p521_modinv32_divsteps_30) are exercised directly by test_core_verify (-DVERIFY).
    """
    def hddivstep(d2, f, g):
        # d2 = 2 * delta (odd integer), initially +1 (delta = 1/2)
        if d2 > 0 and (g & 1):
            return 2 - d2, g, (g - f) >> 1
        elif g & 1:
            return 2 + d2, f, (g + f) >> 1
        else:
            return 2 + d2, f, g >> 1

    def zeta_step_model(zeta, f, g):
        # Exact mathematical model of the branchless zeta update where
        # zeta = -(delta + 1/2) = -(d2 + 1) // 2.
        mask1 = -1 if zeta < 0 else 0
        mask2 = -1 if (g & 1) else 0
        x = (f ^ mask1) - mask1
        g = g + (x & mask2)
        mask1 &= mask2
        zeta = (zeta ^ mask1) - 1
        f = f + (g & mask1)
        g >>= 1
        return zeta, f, g

    fib_a, fib_b = 1, 1
    while fib_b < mod_p:
        fib_a, fib_b = fib_b, fib_a + fib_b
    test_cases = [
        (mod_p, 0),
        (mod_p, 1),
        (mod_p, mod_p - 1),
        (mod_p, mod_p - 2),
        (mod_p, fib_a),
        (mod_n, 1),
        (mod_n, mod_n - 1),
        (mod_n, fib_a % mod_n),
    ]
    max_seen = 0
    for f0, g0 in test_cases:
        d2, f1, g1 = 1, f0, g0
        zeta, f2, g2 = -1, f0, g0
        steps = 0
        while g1 != 0:
            d2, f1, g1 = hddivstep(d2, f1, g1)
            zeta, f2, g2 = zeta_step_model(zeta, f2, g2)
            steps += 1
            assert f1 == f2 and g1 == g2 and zeta == -(d2 + 1) // 2
            assert steps <= bound_k
        if g0 != 0:
            assert abs(f1) == 1
        if steps > max_seen:
            max_seen = steps
    return max_seen


def parse_header_constants(path):
    with open(path, "r", encoding="utf-8") as fh:
        text = fh.read()
    macros = {}
    for name in (
        "P521_FE_BITS",
        "P521_MODINV64_CT_ITERS",
        "P521_MODINV64_MAX_ITERS",
        "P521_MODINV32_CT_ITERS",
        "P521_MODINV32_MAX_ITERS",
    ):
        m = re.search(rf"^#define\s+{name}\s+(\d+)\b", text, re.MULTILINE)
        assert m is not None, f"Missing macro {name} in {path}"
        macros[name] = int(m.group(1))

    # Parse P521_SC_N (9 little-endian 64-bit limbs) and cross-check against P521_N:
    m_n = re.search(r"^#define\s+P521_SC_N\s+\{([^}]+)\}", text, re.MULTILINE)
    assert m_n is not None, f"Missing P521_SC_N in {path}"
    limbs = [int(tok.strip().rstrip("ULLull"), 0) for tok in m_n.group(1).split(",")]
    assert len(limbs) == 9
    parsed_n = sum(limb << (64 * i) for i, limb in enumerate(limbs))
    macros["P521_SC_N"] = parsed_n
    return macros


def main():
    macros = parse_header_constants(CURVE_HEADER)
    assert macros["P521_FE_BITS"] == P521_BITS
    assert macros["P521_SC_N"] == P521_N, "P521_SC_N in header does not match P521_N"
    assert P521_N < P521_P and (P521_P & 1) == 1 and (P521_N & 1) == 1

    proof = verify_invariant_hull_proof(ALPHA, P521_P)
    # Lock exact documented proof values so safegcd_p521.md / secp521r1.h cannot drift silently:
    assert proof["n_pos"] == EXPECTED_N_POS and proof["n_neg"] == EXPECTED_N_NEG
    assert proof["K_tri"] == EXPECTED_K and proof["K_sq"] == EXPECTED_K
    assert Fraction(1107, 1000) < proof["C_tri"] < Fraction(1108, 1000)

    max_empirical = verify_zeta_recurrence_model(proof["K_tri"], P521_P, P521_N)

    # Cross-check against published external formulas:
    # 1. Pieter Wuille's universal half-delta formula (sipa/safegcd-bounds/genproofhd.md):
    genproofhd_tri = (45907 * P521_BITS + 26313) // 19929
    genproofhd_sq = (45907 * P521_BITS + 30179) // 19929
    # 2. Bernstein & Yang (2019), Theorem 11.2 for full-delta (delta_0 = 1, variable-time):
    #    Precondition f^2 + 4*g^2 <= 5 * 2^(2*d) holds for all 0 <= g <= f <= 2^521 - 1:
    assert P521_P * P521_P + 4 * P521_P * P521_P <= 5 * (1 << (2 * P521_BITS))
    by_thm11_2_bound = (49 * P521_BITS + 57) // 17

    assert genproofhd_tri == 1201 and genproofhd_sq == 1201
    assert proof["K_tri"] >= genproofhd_tri
    assert by_thm11_2_bound == 1505

    ct64_steps = macros["P521_MODINV64_CT_ITERS"] * 59
    ct32_steps = macros["P521_MODINV32_CT_ITERS"] * 30
    # Variable-time loops run VERIFY_CHECK(++i < MAX_ITERS) only at the end of each
    # non-final iteration, so up to MAX_ITERS chunks (1736 / 1650 divsteps) can run.
    # We assert even the stricter (MAX_ITERS - 1) pre-check ceiling exceeds Theorem 11.2.
    var64_total = macros["P521_MODINV64_MAX_ITERS"] * 62
    var32_total = macros["P521_MODINV32_MAX_ITERS"] * 30
    var64_precheck = (macros["P521_MODINV64_MAX_ITERS"] - 1) * 62
    var32_precheck = (macros["P521_MODINV32_MAX_ITERS"] - 1) * 30

    assert ct64_steps >= proof["K_tri"] and ct64_steps >= proof["K_sq"]
    assert ct32_steps >= proof["K_tri"] and ct32_steps >= proof["K_sq"]
    assert var64_precheck >= by_thm11_2_bound
    assert var32_precheck >= by_thm11_2_bound

    print(
        "verify_safegcd_bound: OK "
        f"(b={P521_BITS}, exact rational hull alpha={ALPHA}, "
        f"|P+1/2|={proof['n_pos']}, |P-1/2|={proof['n_neg']})"
    )
    print(
        f"  Half-delta bound (in-repo hull): <= {proof['K_tri']} divsteps "
        f"(square <= {proof['K_sq']}; genproofhd.md formula = {genproofhd_tri}; "
        f"edge-case max observed = {max_empirical})"
    )
    print(
        f"  P521_MODINV64_CT_ITERS={macros['P521_MODINV64_CT_ITERS']} -> {ct64_steps} divsteps "
        f"(+{ct64_steps - proof['K_tri']} over 1203, +{ct64_steps - genproofhd_tri} over 1201)"
    )
    print(
        f"  P521_MODINV32_CT_ITERS={macros['P521_MODINV32_CT_ITERS']} -> {ct32_steps} divsteps "
        f"(+{ct32_steps - proof['K_tri']} over 1203, +{ct32_steps - genproofhd_tri} over 1201)"
    )
    print(
        f"  Variable-time MAX_ITERS (Bernstein-Yang Theorem 11.2 full-delta bound <= {by_thm11_2_bound}): "
        f"modinv64={macros['P521_MODINV64_MAX_ITERS']} ({var64_total} total / {var64_precheck} pre-check), "
        f"modinv32={macros['P521_MODINV32_MAX_ITERS']} ({var32_total} total / {var32_precheck} pre-check)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())

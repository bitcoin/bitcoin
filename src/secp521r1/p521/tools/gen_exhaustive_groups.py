#!/usr/bin/env python3
"""Generate p521/src/curves/p521_exhaustive_groups.h for EXHAUSTIVE_TEST_ORDER builds.

Finds verified prime-order subgroups of small prime orders 7, 17, and 61 on
genuine a = -3 Weierstrass curves y^2 = x^3 - 3*x + b' over the real NIST P-521
prime field F_p (p = 2^521 - 1):
  - Order  7: P-521 quadratic twist y^2 = x^3 - 3*x - b_p521
  - Order 17: CM curve D = -187 (class number 2, rescaled to a = -3)
  - Order 61: CM curve D = -187 (class number 2, rescaled to a = -3)

Usage:
  python3 p521/tools/gen_exhaustive_groups.py
"""

import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import reference as ref  # noqa: E402

OUT = os.path.join(HERE, "..", "src", "curves", "p521_exhaustive_groups.h")
P = ref.P
B_P521 = ref.B
N_P521 = ref.N


def is_sq(x):
    return x != 0 and pow(x, (P - 1) // 2, P) == 1


def sqrt_p(x):
    return pow(x, (P + 1) // 4, P)


def pt_add(b, P1, P2):
    if P1 is None:
        return P2
    if P2 is None:
        return P1
    x1, y1 = P1
    x2, y2 = P2
    if x1 == x2:
        if (y1 + y2) % P == 0:
            return None
        lam = (3 * x1 * x1 - 3) * pow(2 * y1, -1, P) % P
    else:
        lam = (y2 - y1) * pow(x2 - x1, -1, P) % P
    x3 = (lam * lam - x1 - x2) % P
    y3 = (lam * (x1 - x3) - y1) % P
    return (x3, y3)


def pt_mul(b, k, Pt):
    R = None
    A = Pt
    while k:
        if k & 1:
            R = pt_add(b, R, A)
        A = pt_add(b, A, A)
        k >>= 1
    return R


def to_limbs(v, n, r, suffix):
    mask = (1 << r) - 1
    w = (r + 3) // 4
    fmt = "0x%%0%dx%s" % (w, suffix)
    return "{" + ", ".join(fmt % ((v >> (r * i)) & mask) for i in range(n)) + "}"


def fe_macro_def(name, val):
    return (
        "#if defined(SECP256K1_WIDEMUL_INT128)\n"
        "#  define %s_LIMBS %s\n"
        "#else\n"
        "#  define %s_LIMBS %s\n"
        "#endif"
        % (
            name,
            to_limbs(val, 9, 58, "ULL"),
            name,
            to_limbs(val, 21, 25, "U"),
        )
    )


def find_d187_curve():
    """Find the a = -3 curve over F_p with CM D = -187 whose order is divisible by 17 and 61."""
    D = 187
    c1 = 4545336381788160000
    c0 = -3845689020776448000000
    # Cornacchia for 4*p = t^2 + 187*v^2
    r = sqrt_p((-D) % P)
    if (r * r + D) % 4 != 0:
        r = P - r
    a0, b0 = 2 * P, r
    lim = math.isqrt(4 * P)
    while b0 > lim:
        a0, b0 = b0, a0 % b0
    t = b0
    assert (4 * P - t * t) % D == 0

    disc = (c1 * c1 - 4 * c0) % P
    s = sqrt_p(disc)
    inv2 = (P + 1) // 2
    for j in [((-c1 + s) * inv2) % P, ((-c1 - s) * inv2) % P]:
        k = (j * pow((1728 - j) % P, -1, P)) % P
        A = (3 * k) % P
        B = (2 * k) % P
        ratio = ((-3) * pow(A, -1, P)) % P
        if not is_sq(ratio):
            continue
        w = sqrt_p(ratio)
        if not is_sq(w):
            w = (-w) % P
        u = sqrt_p(w)
        assert pow(u, 4, P) == ratio
        b_cand = (B * pow(u, 6, P)) % P
        for b_use in [b_cand, (P - b_cand) % P]:
            ord_minus = P + 1 - t
            assert ord_minus % 17 == 0 and ord_minus % 61 == 0
            for x in range(1, 200):
                rhs = (x * x * x - 3 * x + b_use) % P
                if is_sq(rhs):
                    Pt = (x, sqrt_p(rhs))
                    if pt_mul(b_use, ord_minus, Pt) is None:
                        return b_use, ord_minus
                    break
    raise RuntimeError("Failed to find D=-187 a=-3 curve")


def find_generator(b_val, full_order, target_r):
    assert full_order % target_r == 0
    cof = full_order // target_r
    for x in range(1, 500):
        rhs = (x * x * x - 3 * x + b_val) % P
        if is_sq(rhs):
            y = sqrt_p(rhs)
            if y & 1:
                y = P - y
            Pt = (x, y)
            assert pt_mul(b_val, full_order, Pt) is None
            G = pt_mul(b_val, cof, Pt)
            if G is not None:
                assert (G[1] * G[1] - (G[0] ** 3 - 3 * G[0] + b_val)) % P == 0
                assert pt_mul(b_val, target_r, G) is None
                # Verify all 1..target_r-1 multiples are distinct and non-infinity
                seen = set()
                cur = None
                for k in range(1, target_r):
                    cur = pt_add(b_val, cur, G)
                    assert cur is not None and cur not in seen
                    seen.add(cur)
                assert pt_add(b_val, cur, G) is None
                return G
    raise RuntimeError("Failed to find generator of order %d" % target_r)


def main():
    b_tw = (P - B_P521) % P
    ord_tw = 2 * (P + 1) - N_P521
    g7 = find_generator(b_tw, ord_tw, 7)

    b_187, ord_187 = find_d187_curve()
    g17 = find_generator(b_187, ord_187, 17)
    g61 = find_generator(b_187, ord_187, 61)

    groups = [
        (7, "P-521 quadratic twist y^2 = x^3 - 3*x - b", b_tw, g7),
        (17, "CM D = -187 a = -3 curve over F_(2^521 - 1)", b_187, g17),
        (61, "CM D = -187 a = -3 curve over F_(2^521 - 1)", b_187, g61),
    ]

    lines = [
        "/* Generated by p521/tools/gen_exhaustive_groups.py. Do not edit. */",
        "#ifndef P521_EXHAUSTIVE_GROUPS_H",
        "#define P521_EXHAUSTIVE_GROUPS_H",
        "",
        "/* Small prime-order subgroups on genuine a = -3 curves y^2 = x^3 - 3*x + b",
        " * over the real NIST P-521 base field F_(2^521 - 1). */",
        "",
    ]
    for idx, (order, desc, b_val, (gx, gy)) in enumerate(groups):
        kw = "#if" if idx == 0 else "#elif"
        lines.append("%s EXHAUSTIVE_TEST_ORDER == %d" % (kw, order))
        lines.append("/* %s */" % desc)
        lines.append(fe_macro_def("P521_EXHAUSTIVE_B", b_val))
        lines.append(fe_macro_def("P521_EXHAUSTIVE_GX", gx))
        lines.append(fe_macro_def("P521_EXHAUSTIVE_GY", gy))
        lines.append("")
    lines.append("#else")
    lines.append('#  error "Unsupported EXHAUSTIVE_TEST_ORDER for P-521 (supported: 7, 17, 61)"')
    lines.append("#endif")
    lines.append("")
    lines.append("#endif /* P521_EXHAUSTIVE_GROUPS_H */")

    with open(OUT, "w") as f:
        f.write("\n".join(lines) + "\n")
    print("Generated %s (orders 7, 17, 61 verified on genuine a = -3 curves over F_(2^521-1))" % OUT)


if __name__ == "__main__":
    main()

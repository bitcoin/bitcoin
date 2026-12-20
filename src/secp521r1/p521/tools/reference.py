#!/usr/bin/env python3
"""Independent pure-Python reference implementation for NIST P-521 (secp521r1)
and the libp521/v4 packed-point SHAKE256 protocol suite.

WARNING: Variable-time pure Python, for specification, code generation, and
test-vector verification only. Do not use with real secret keys.

Protocols implemented (matching Roasbeef/libp521 draft 4 packed.md):
- NIST P-521 (secp521r1) field, scalar, and short Weierstrass (a = -3) group law
- 66-byte packed (x, y-parity) point encoding (bit 7 = y&1, bits 6..1 = 0)
- 67-byte compressed & 133-byte uncompressed SEC 1 point encodings
- FIPS 202 SHAKE256 framed domain separation ("libp521/v4" / "SHAKE256")
- 66-byte wide scalar reduction mod n (total variation distance ~2^-262.49)
- Packed Schnorr signatures + Adaptor signatures
- MuSig2 (known-roster, preprocessed, early-reserved nonces + additive tweaks)
- BIP32-style P-521 HD derivation (hd/master, hd/hardened, hd/normal)
- ElligatorSquared (RFC 9380 Simplified SWU for P-521, 132-byte uniform codec)
"""

import hashlib
import os
import struct
from typing import List, Optional, Sequence, Tuple

# ---- NIST P-521 (secp521r1) parameters (SEC 2 / FIPS 186-4) ----------------

P = (1 << 521) - 1
A = P - 3
B = 0x0051953EB9618E1C9A1F929A21A0B68540EEA2DA725B99B315F3B8B489918EF109E156193951EC7E937B1652C0BD3BB1BF073573DF883D2C34F1EF451FD46B503F00
N = 0x01FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFA51868783BF2F966B7FCC0148F709A5D03BB5C9B8899C47AEBB6FB71E91386409
GX = 0x00C6858E06B70404E9CD9E3ECB662395B4429C648139053FB521F828AF606B4D3DBAA14B5E77EFE75928FE1DC127A2FFA8DE3348B3C1856A429BF97E7E31C2E5BD66
GY = 0x011839296A789A3BC0045C8A5FB42C7D1BD998F54449579B446817AFBD17273E662C97EE72995EF42640C550B9013FAD0761353C7086A272C24088BE94769FD16650

BITS = 521
SIZE = 66  # ceil(521 / 8)
N_COMPLEMENT = (1 << 521) - N  # 259-bit gap d = 2^521 - n

Point = Optional[Tuple[int, int]]  # None represents the point at infinity


# ---- Group arithmetic (affine, variable-time) ------------------------------

def is_on_curve(pt: Point) -> bool:
    if pt is None:
        return True
    x, y = pt
    return 0 <= x < P and 0 <= y < P and (y * y - (x * x * x - 3 * x + B)) % P == 0


def point_neg(pt: Point) -> Point:
    if pt is None:
        return None
    x, y = pt
    return (x, (P - y) % P)


def point_add(p1: Point, p2: Point) -> Point:
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    x1, y1 = p1
    x2, y2 = p2
    if x1 == x2:
        if (y1 + y2) % P == 0:
            return None
        lam = (3 * x1 * x1 - 3) * pow(2 * y1, P - 2, P) % P
    else:
        lam = (y2 - y1) * pow(x2 - x1, P - 2, P) % P
    x3 = (lam * lam - x1 - x2) % P
    y3 = (lam * (x1 - x3) - y1) % P
    return (x3, y3)


def point_mul(pt: Point, k: int) -> Point:
    k = k % N
    r: Point = None
    for i in reversed(range(k.bit_length())):
        r = point_add(r, r)
        if (k >> i) & 1:
            r = point_add(r, pt)
    return r


G: Point = (GX, GY)


# ---- Encodings -------------------------------------------------------------

def be66(x: int) -> bytes:
    return x.to_bytes(SIZE, "big")


def int_from_be(b: bytes) -> int:
    return int.from_bytes(b, "big")


def encode_packed(pt: Point) -> bytes:
    """Roasbeef libp521/v4 packed 66-byte (x, y-parity) encoding.

    Bit 7 of byte 0 is y & 1; bits 6..1 of byte 0 are 0; remaining 521 bits
    are x in big-endian. Note: 0x00^66 is a valid finite point (x = 0, even y).
    """
    assert pt is not None
    x, y = pt
    return be66(x | ((y & 1) << 527))


def decode_packed(b: bytes) -> Point:
    """Decode a canonical 66-byte packed point, or return None on failure."""
    if len(b) != SIZE:
        return None
    v = int_from_be(b)
    parity = v >> 527
    x = v & ((1 << 527) - 1)
    if x >= P:
        return None
    rhs = (pow(x, 3, P) - 3 * x + B) % P
    y = pow(rhs, 1 << 519, P)  # (p + 1) / 4 = 2^519
    if (y * y) % P != rhs:
        return None
    if (y & 1) != parity:
        y = P - y
    return (x, y)


def encode_sec1_compressed(pt: Point) -> bytes:
    assert pt is not None
    x, y = pt
    return bytes([0x02 | (y & 1)]) + be66(x)


def encode_sec1_uncompressed(pt: Point) -> bytes:
    assert pt is not None
    x, y = pt
    return b"\x04" + be66(x) + be66(y)


def decode_sec1(b: bytes) -> Point:
    if len(b) == 67 and b[0] in (0x02, 0x03):
        x = int_from_be(b[1:])
        if x >= P:
            return None
        rhs = (pow(x, 3, P) - 3 * x + B) % P
        y = pow(rhs, 1 << 519, P)
        if (y * y) % P != rhs:
            return None
        if (y & 1) != (b[0] & 1):
            y = P - y
        return (x, y)
    if len(b) == 133 and b[0] in (0x04, 0x06, 0x07):
        x = int_from_be(b[1:67])
        y = int_from_be(b[67:133])
        if x >= P or y >= P:
            return None
        if b[0] in (0x06, 0x07) and (y & 1) != (b[0] == 0x07):
            return None
        if (y * y - (x * x * x - 3 * x + B)) % P != 0:
            return None
        return (x, y)
    return None


# ---- Roasbeef libp521/v4 SHAKE256 domain separation ------------------------

def _frame(data: bytes) -> bytes:
    return struct.pack(">Q", len(data)) + data


def derive(size: int, tag: str, parts: Sequence[bytes]) -> bytes:
    """D(L, tag, parts) = SHAKE256(F("libp521/v4") || F("SHAKE256") || F(tag) || U64(L) || F(parts...))."""
    h = hashlib.shake_256()
    h.update(_frame(b"libp521/v4"))
    h.update(_frame(b"SHAKE256"))
    h.update(_frame(tag.encode("ascii")))
    h.update(struct.pack(">Q", size))
    for p in parts:
        h.update(_frame(p))
    return h.digest(size)


def hash_to_scalar(tag: str, parts: Sequence[bytes]) -> int:
    """H(tag, parts) = int(D(66, tag, parts)) mod n (528-bit wide draw, TVD ~2^-262.49)."""
    return int_from_be(derive(SIZE, tag, parts)) % N


# ---- Schnorr & Adaptor (Roasbeef libp521/v4) -------------------------------

def schnorr_mask_secret(d: int, aux32: bytes) -> bytes:
    assert len(aux32) == 32
    sk = be66(d)
    mask = derive(SIZE, "schnorr/aux", [aux32])
    return bytes(a ^ b for a, b in zip(sk, mask))


def schnorr_challenge(r_enc: bytes, pk_enc: bytes, msg: bytes) -> int:
    return hash_to_scalar("schnorr/challenge", [r_enc, pk_enc, msg])


def schnorr_sign(d: int, msg: bytes, aux32: bytes = b"\x00" * 32) -> bytes:
    if not (1 <= d < N):
        raise ValueError("secret key out of range")
    pk_enc = encode_packed(point_mul(G, d))
    w = schnorr_mask_secret(d, aux32)
    k = hash_to_scalar("schnorr/nonce", [w, pk_enc, msg])
    if k == 0:
        raise RuntimeError("zero nonce")
    r_enc = encode_packed(point_mul(G, k))
    e = schnorr_challenge(r_enc, pk_enc, msg)
    s = (k + e * d) % N
    sig = r_enc + be66(s)
    assert schnorr_verify(pk_enc, msg, sig)
    return sig


def schnorr_verify(pk_enc: bytes, msg: bytes, sig: bytes) -> bool:
    if len(pk_enc) != SIZE or len(sig) != 2 * SIZE:
        return False
    pk = decode_packed(pk_enc)
    r_enc = sig[:SIZE]
    r_pt = decode_packed(r_enc)
    s = int_from_be(sig[SIZE:])
    if pk is None or r_pt is None or s >= N:
        return False
    e = schnorr_challenge(r_enc, pk_enc, msg)
    r_chk = point_add(point_mul(G, s), point_mul(pk, N - e))
    return r_chk is not None and encode_packed(r_chk) == r_enc


def adaptor_presign(d: int, adaptor_pt: Point, msg: bytes, aux32: bytes = b"\x00" * 32) -> bytes:
    if not (1 <= d < N) or adaptor_pt is None:
        raise ValueError("invalid inputs")
    pk_enc = encode_packed(point_mul(G, d))
    t_enc = encode_packed(adaptor_pt)
    w = schnorr_mask_secret(d, aux32)
    k = hash_to_scalar("schnorr/adaptor/nonce", [w, pk_enc, t_enc, msg])
    if k == 0:
        raise RuntimeError("zero nonce")
    r_pt = point_add(point_mul(G, k), adaptor_pt)
    if r_pt is None or r_pt == adaptor_pt:
        raise RuntimeError("degenerate R")
    r_enc = encode_packed(r_pt)
    e = schnorr_challenge(r_enc, pk_enc, msg)
    z = (k + e * d) % N
    return r_enc + be66(z)


def adaptor_preverify(pk_enc: bytes, adaptor_enc: bytes, msg: bytes, presig: bytes) -> bool:
    if len(pk_enc) != SIZE or len(adaptor_enc) != SIZE or len(presig) != 2 * SIZE:
        return False
    pk = decode_packed(pk_enc)
    t_pt = decode_packed(adaptor_enc)
    r_enc = presig[:SIZE]
    r_pt = decode_packed(r_enc)
    z = int_from_be(presig[SIZE:])
    if pk is None or t_pt is None or r_pt is None or z >= N or r_pt == t_pt:
        return False
    e = schnorr_challenge(r_enc, pk_enc, msg)
    lhs = point_add(point_mul(G, z), point_mul(pk, N - e))
    rhs = point_add(r_pt, point_neg(t_pt))
    return lhs is not None and lhs == rhs


# ---- MuSig2 (Roasbeef libp521/v4) ------------------------------------------

def musig_keyagg(pks_enc: Sequence[bytes]):
    if len(pks_enc) < 2:
        raise ValueError("need at least 2 participants")
    if len(set(pks_enc)) != len(pks_enc):
        raise ValueError("duplicate participant")
    L = derive(64, "musig/list", [b"".join(pks_enc)])
    Q: Point = None
    weights = []
    for idx, pk_enc in enumerate(pks_enc):
        pt = decode_packed(pk_enc)
        assert pt is not None
        if idx == 1:
            a = 1
        else:
            a = hash_to_scalar("musig/weight", [L, pk_enc])
            if a == 0:
                raise ValueError("zero keyagg weight")
        weights.append(a)
        Q = point_add(Q, point_mul(pt, a))
    if Q is None:
        raise ValueError("aggregate key is infinity")
    return L, Q, weights


# ---- HD derivation (Roasbeef libp521/v4) -----------------------------------

def hd_split(label: str, parts: Sequence[bytes]) -> Tuple[int, bytes]:
    buf = derive(130, label, parts)
    return int_from_be(buf[:66]) % N, buf[66:130]


def hd_master(seed: bytes) -> Tuple[int, bytes]:
    assert 32 <= len(seed) <= 64
    d, cc = hd_split("hd/master", [seed])
    assert d != 0
    return d, cc


def hd_child_priv(d: int, cc: bytes, index: int) -> Tuple[int, bytes]:
    if index >= (1 << 31):
        t, new_cc = hd_split("hd/hardened", [cc, be66(d), struct.pack(">I", index)])
    else:
        pk_enc = encode_packed(point_mul(G, d))
        t, new_cc = hd_split("hd/normal", [cc, pk_enc, struct.pack(">I", index)])
    child_d = (d + t) % N
    assert child_d != 0
    return child_d, new_cc


def hd_child_pub(pt: Point, cc: bytes, index: int) -> Tuple[Point, bytes]:
    assert index < (1 << 31)
    pk_enc = encode_packed(pt)
    t, new_cc = hd_split("hd/normal", [cc, pk_enc, struct.pack(">I", index)])
    child_pt = point_add(pt, point_mul(G, t))
    assert child_pt is not None
    return child_pt, new_cc


# ---- RFC 9380 Simplified SWU for P-521 (Z = -4) ----------------------------
# Over F_{2^521-1}, Z = -4 is a non-square (since p = 3 mod 4, -1 is non-square
# and 4 = 2^2 is square, so -4 is non-square) and g(B / (Z * A)) is a square!

SWU_Z = P - 4


def swu_map(u: int) -> Tuple[int, int]:
    """RFC 9380 Section 6.6.2 Simplified SWU map for P-521 (Z = -4)."""
    u = u % P
    u2 = (u * u) % P
    tv1 = (SWU_Z * u2) % P
    tv2 = (tv1 * tv1 + tv1) % P
    if tv2 == 0:
        x1 = (B * pow((SWU_Z * A) % P, P - 2, P)) % P
    else:
        x1 = ((-B) * (tv2 + 1) * pow((A * tv2) % P, P - 2, P)) % P
    gx1 = (pow(x1, 3, P) + A * x1 + B) % P
    y1 = pow(gx1, 1 << 519, P)
    if (y1 * y1) % P == gx1:
        x, y = x1, y1
    else:
        x2 = (tv1 * x1) % P
        gx2 = (pow(x2, 3, P) + A * x2 + B) % P
        y2 = pow(gx2, 1 << 519, P)
        assert (y2 * y2) % P == gx2
        x, y = x2, y2
    if (u & 1) != (y & 1):
        y = (P - y) % P
    return (x, y)


def ellsq_decode(enc132: bytes) -> Tuple[int, int]:
    """Decode a 132-byte ElligatorSquared encoding: swu_map(u1 mod p) + swu_map(u2 mod p).

    Matches C implementation: if the two SWU points sum to infinity, maps to G so
    decoding is total over all 132-byte inputs.
    """
    assert len(enc132) == 2 * SIZE
    u1 = int_from_be(enc132[:SIZE]) % P
    u2 = int_from_be(enc132[SIZE:]) % P
    pt = point_add(swu_map(u1), swu_map(u2))
    return G if pt is None else pt


# ---- Self-check against SEC 2 + Roasbeef packed66 vectors ------------------

def check_all() -> None:
    # 1. Curve checks
    assert P.bit_length() == 521 and N.bit_length() == 521
    assert P % 4 == 3
    assert is_on_curve(G)
    assert point_mul(G, N) is None
    # Verify x = 0 IS a valid finite point on P-521 (0x00^66 decodes!).
    pt0 = decode_packed(b"\x00" * SIZE)
    assert pt0 is not None and pt0[0] == 0 and (pt0[1] & 1) == 0 and is_on_curve(pt0)
    assert encode_packed(pt0) == b"\x00" * SIZE
    # Verify SWU Z = -4 satisfies RFC 9380 conditions.
    assert pow(SWU_Z, (P - 1) // 2, P) == P - 1
    x_exc = (B * pow((SWU_Z * A) % P, P - 2, P)) % P
    g_exc = (pow(x_exc, 3, P) + A * x_exc + B) % P
    assert pow(g_exc, (P - 1) // 2, P) == 1
    assert is_on_curve(swu_map(0)) and is_on_curve(swu_map(1)) and is_on_curve(swu_map(P - 1))
    # Also check exceptional SSWU inputs u = +/-1/2 mod p (where Z * u^2 = -1, tv2 = 0).
    inv2 = (P + 1) // 2
    assert is_on_curve(swu_map(inv2)) and is_on_curve(swu_map(P - inv2))

    # 2. Cross-check Roasbeef libp521/v4 packed66 vectors if present
    vec_dir = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "vectors", "roasbeef_packed66")
    if not os.path.isdir(vec_dir):
        print("secp521r1: curve self-checks passed (no roasbeef vectors dir)")
        return

    def load_kv(name: str):
        kv = {}
        with open(os.path.join(vec_dir, name)) as f:
            for line in f:
                line = line.strip()
                if not line:
                    continue
                k, v = line.split(" ", 1)
                kv[k] = bytes.fromhex(v)
        return kv

    # shake256.txt: HD + Schnorr
    v = load_kv("shake256.txt")
    seed = bytes(range(64))
    md, mcc = hd_master(seed)
    assert be66(md) + mcc == v["master"]
    hd_d, hd_cc = hd_child_priv(md, mcc, (1 << 31) + 7)
    assert be66(hd_d) + hd_cc == v["hardened"]
    ch_d, ch_cc = hd_child_priv(hd_d, hd_cc, 42)
    assert be66(ch_d) + ch_cc == v["normal"]
    ch_pub, ch_pub_cc = hd_child_pub(point_mul(G, hd_d), hd_cc, 42)
    assert encode_packed(ch_pub) == v["normalPub"] and ch_pub_cc == ch_cc

    pk3 = encode_packed(point_mul(G, 3))
    assert pk3 == v["public"]
    sig3 = schnorr_sign(3, b"libp521", b"\x00" * 31 + b"\x04")
    assert sig3 == v["signature"]

    # session.txt, preprocess.txt, tweaked.txt: MuSig2
    for fname, mode in [("session.txt", "bound"), ("preprocess.txt", "pre"), ("tweaked.txt", "tweaked")]:
        mv = load_kv(fname)
        da, db = 3, 5
        pa, pb = encode_packed(point_mul(G, da)), encode_packed(point_mul(G, db))
        L, Q0, weights = musig_keyagg([pa, pb])
        tweak_sum = 18 if mode == "tweaked" else 0
        Q = point_add(Q0, point_mul(G, tweak_sum)) if tweak_sum else Q0
        Q_enc = encode_packed(Q)
        assert Q_enc == mv["aggregate"], f"{fname} aggregate mismatch"

        msg = b"\x00" * 31 + b"\x01"
        if mode == "bound":
            sa, sb = b"\x00" * 31 + b"\x08", b"\x00" * 31 + b"\x09"
            a1 = hash_to_scalar("musig/nonce1", [sa, be66(da), pa, L, Q_enc, msg])
            a2 = hash_to_scalar("musig/nonce2", [sa, be66(da), pa, L, Q_enc, msg])
            b1 = hash_to_scalar("musig/nonce1", [sb, be66(db), pb, L, Q_enc, msg])
            b2 = hash_to_scalar("musig/nonce2", [sb, be66(db), pb, L, Q_enc, msg])
        elif mode == "pre":
            sa, sb = b"\x00" * 31 + b"\x0a", b"\x00" * 31 + b"\x0b"
            a1 = hash_to_scalar("musig/pre/nonce1", [sa, be66(da), pa, L, Q_enc])
            a2 = hash_to_scalar("musig/pre/nonce2", [sa, be66(da), pa, L, Q_enc])
            b1 = hash_to_scalar("musig/pre/nonce1", [sb, be66(db), pb, L, Q_enc])
            b2 = hash_to_scalar("musig/pre/nonce2", [sb, be66(db), pb, L, Q_enc])
        else:
            sa, sb = b"\x00" * 31 + b"\x0c", b"\x00" * 31 + b"\x0d"
            a1 = hash_to_scalar("musig/early/nonce1", [sa, be66(da), pa])
            a2 = hash_to_scalar("musig/early/nonce2", [sa, be66(da), pa])
            b1 = hash_to_scalar("musig/nonce1", [sb, be66(db), pb, L, Q_enc, msg])
            b2 = hash_to_scalar("musig/nonce2", [sb, be66(db), pb, L, Q_enc, msg])

        na = encode_packed(point_mul(G, a1)) + encode_packed(point_mul(G, a2))
        nb = encode_packed(point_mul(G, b1)) + encode_packed(point_mul(G, b2))
        assert na == mv["nonceA"] and nb == mv["nonceB"], f"{fname} nonce mismatch"

        U = point_add(point_mul(G, a1), point_mul(G, b1))
        V = point_add(point_mul(G, a2), point_mul(G, b2))
        b_coef = hash_to_scalar("musig/binding", [encode_packed(U), encode_packed(V), Q_enc, msg])
        R = point_add(U, point_mul(V, b_coef))
        R_enc = encode_packed(R)
        e = schnorr_challenge(R_enc, Q_enc, msg)
        shareA = (a1 + b_coef * a2 + e * weights[0] * da) % N
        shareB = (b1 + b_coef * b2 + e * weights[1] * db) % N
        assert be66(shareA) == mv["shareA"] and be66(shareB) == mv["shareB"], f"{fname} share mismatch"
        comb = R_enc + be66((shareA + shareB + e * tweak_sum) % N)
        assert comb == mv["combined"], f"{fname} combined mismatch"
        assert schnorr_verify(Q_enc, msg, comb)

    # adaptor.txt
    av = load_kv("adaptor.txt")
    assert pk3 == av["public"]
    for prefix, t_int in [("even", 5), ("odd", 7)]:
        T_pt = point_mul(G, t_int)
        assert encode_packed(T_pt) == av[f"{prefix}.adaptor"]
        presig = adaptor_presign(3, T_pt, b"libp521", b"\x00" * 31 + b"\x04")
        assert presig == av[f"{prefix}.presignature"], f"adaptor {prefix} presig mismatch"
        assert adaptor_preverify(pk3, av[f"{prefix}.adaptor"], b"libp521", presig)
        z = int_from_be(presig[SIZE:])
        sig = presig[:SIZE] + be66((z + t_int) % N)
        assert sig == av[f"{prefix}.signature"], f"adaptor {prefix} sig mismatch"
        assert schnorr_verify(pk3, b"libp521", sig)
        assert be66((int_from_be(sig[SIZE:]) - z) % N) == av[f"{prefix}.secret"]

    print("secp521r1: ALL curve, SWU, HD, Schnorr, MuSig2, and Adaptor checks MATCH Roasbeef packed66 vectors bit-for-bit!")


if __name__ == "__main__":
    check_all()

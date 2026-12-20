# Copyright (c) 2026 The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
# Copied from rbitcoin-org/bips p521-tapscript bip-p521-schnorr/reference.py.
"""Reference implementation: P-521 packed66 Schnorr signatures (bip-p521-schnorr).

The scheme is libp521 draft 4 ("libp521/v4", packed66 points), as libsecp521r1
implements it.

WARNING: Pure Python, variable-time, for specification and test vectors only.
Do not use with real secret keys.
"""

import hashlib
from typing import Optional, Tuple

# secp521r1 (SEC 2 section 2.6.1): y^2 = x^3 - 3x + b over F_p, prime order n, cofactor 1.
P = 2**521 - 1
B = 0x0051953EB9618E1C9A1F929A21A0B68540EEA2DA725B99B315F3B8B489918EF109E156193951EC7E937B1652C0BD3BB1BF073573DF883D2C34F1EF451FD46B503F00
N = 0x01FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFA51868783BF2F966B7FCC0148F709A5D03BB5C9B8899C47AEBB6FB71E91386409
GX = 0x00C6858E06B70404E9CD9E3ECB662395B4429C648139053FB521F828AF606B4D3DBAA14B5E77EFE75928FE1DC127A2FFA8DE3348B3C1856A429BF97E7E31C2E5BD66
GY = 0x011839296A789A3BC0045C8A5FB42C7D1BD998F54449579B446817AFBD17273E662C97EE72995EF42640C550B9013FAD0761353C7086A272C24088BE94769FD16650
SIZE = 66  # bytes of a field element, a scalar and a packed66 point

Point = Optional[Tuple[int, int]]  # None is the point at infinity
G: Point = (GX, GY)


def is_on_curve(p: Point) -> bool:
    if p is None:
        return True
    x, y = p
    return 0 <= x < P and 0 <= y < P and (y * y - (x * x * x - 3 * x + B)) % P == 0


def point_add(p1: Point, p2: Point) -> Point:
    if p1 is None:
        return p2
    if p2 is None:
        return p1
    (x1, y1), (x2, y2) = p1, p2
    if x1 == x2:
        if (y1 + y2) % P == 0:
            return None
        lam = (3 * x1 * x1 - 3) * pow(2 * y1, P - 2, P) % P
    else:
        lam = (y2 - y1) * pow(x2 - x1, P - 2, P) % P
    x3 = (lam * lam - x1 - x2) % P
    return (x3, (lam * (x1 - x3) - y1) % P)


def point_mul(p: Point, k: int) -> Point:
    r = None
    for i in reversed(range(k.bit_length())):
        r = point_add(r, r)
        if (k >> i) & 1:
            r = point_add(r, p)
    return r


def bytes_from_int(x: int) -> bytes:
    return x.to_bytes(SIZE, "big")


def int_from_bytes(b: bytes) -> int:
    return int.from_bytes(b, "big")


def encode_point(p: Point) -> bytes:
    """packed66: bit 7 of byte 0 is y's parity, bits 6..1 are zero, the rest is x."""
    assert p is not None
    x, y = p
    b = bytearray(bytes_from_int(x))
    if y & 1:
        b[0] |= 0x80
    return bytes(b)


def decode_point(b: bytes) -> Point:
    """Decode a packed66 point. Returns None for any invalid encoding."""
    if len(b) != SIZE or b[0] & 0x7E:
        return None
    parity = b[0] >> 7
    x = int_from_bytes(bytes([b[0] & 1]) + b[1:])
    if x >= P:
        return None
    c = (x * x * x - 3 * x + B) % P
    y = pow(c, 2**519, P)  # (P + 1) / 4 = 2^519
    if y * y % P != c:
        return None
    if y & 1 != parity:
        y = P - y
    if y & 1 != parity:  # y = 0 has no odd lift (never on this curve)
        return None
    return (x, y)


def frame(data: bytes) -> bytes:
    return len(data).to_bytes(8, "big") + data


def expand(tag: str, size: int, *parts: bytes) -> bytes:
    """libp521/v4 SHAKE256 expansion of the framed parts under a tag, to size bytes."""
    t = frame(b"libp521/v4") + frame(b"SHAKE256") + frame(tag.encode()) + size.to_bytes(8, "big")
    for part in parts:
        t += frame(part)
    return hashlib.shake_256(t).digest(size)


def hash_to_scalar(tag: str, *parts: bytes) -> int:
    """66 bytes of expansion, reduced modulo n."""
    return int_from_bytes(expand(tag, SIZE, *parts)) % N


def challenge(r: bytes, pk: bytes, msg: bytes) -> int:
    return hash_to_scalar("schnorr/challenge", r, pk, msg)


def pubkey_gen(seckey: bytes) -> bytes:
    d = int_from_bytes(seckey)
    if len(seckey) != SIZE or not 1 <= d < N:
        raise ValueError("secret key must be 66 bytes, an integer in 1..n-1")
    return encode_point(point_mul(G, d))


def sign(msg: bytes, seckey: bytes, aux_rand: bytes = bytes(32)) -> bytes:
    if len(aux_rand) != 32:
        raise ValueError("aux_rand must be 32 bytes")
    d = int_from_bytes(seckey)
    pk = pubkey_gen(seckey)
    mask = expand("schnorr/aux", SIZE, aux_rand)
    masked = bytes(a ^ b for a, b in zip(bytes_from_int(d), mask))
    k = hash_to_scalar("schnorr/nonce", masked, pk, msg)
    if k == 0:
        raise RuntimeError("nonce is zero")
    r = encode_point(point_mul(G, k))
    e = challenge(r, pk, msg)
    sig = r + bytes_from_int((k + e * d) % N)
    assert verify(msg, pk, sig)
    return sig


def verify(msg: bytes, pubkey: bytes, sig: bytes) -> bool:
    if len(pubkey) != SIZE or len(sig) != 2 * SIZE:
        return False
    pk = decode_point(pubkey)
    r = decode_point(sig[:SIZE])
    s = int_from_bytes(sig[SIZE:])
    if pk is None or r is None or s >= N:
        return False
    e = challenge(sig[:SIZE], pubkey, msg)
    # s*G == R + e*P
    return point_mul(G, s) == point_add(r, point_mul(pk, e))


def check_curve() -> None:
    assert is_on_curve(G)
    assert point_mul(G, N) is None
    assert P % 4 == 3 and (P + 1) // 4 == 2**519


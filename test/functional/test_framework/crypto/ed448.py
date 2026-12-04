# Copyright (c) 2026-present The Bitcoin Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or https://opensource.org/license/mit/.

"""Test-only RFC 8032 Ed448 arithmetic for the experimental witness program.

This is variable-time code. Use it only with test keys.
"""

from hashlib import shake_256
import unittest


FIELD = 2**448 - 2**224 - 1
ORDER = 2**446 - 13818066809895115352007386748515426880336692474882178609894547503885
D = -39081
SIZE = 57
IDENTITY = (0, 1, 1)
BASE = (
    224580040295924300187604334099896036246789641632564134246125461686950415467406032909029192869357953282578032075146446173674602635247710,
    298819210078481492676017930443930673437544040154080242095928241372331506189835876003536878655418784733982303233503462500531545062832660,
    1,
)
DOMAIN = b'SigEd448\x00\x00'  # Pure Ed448 with empty context.


def point_add(left, right):
    """Complete addition in projective coordinates (RFC 8032, section 5.2.4)."""
    x1, y1, z1 = left
    x2, y2, z2 = right
    zz = z1 * z2 % FIELD
    xx = x1 * x2 % FIELD
    yy = y1 * y2 % FIELD
    product = D * xx * yy % FIELD
    minus = (zz * zz - product) % FIELD
    plus = (zz * zz + product) % FIELD
    return (
        zz * minus * (x1 * y2 + x2 * y1) % FIELD,
        zz * plus * (yy - xx) % FIELD,
        minus * plus % FIELD,
    )


def point_mul(scalar, point):
    result = IDENTITY
    while scalar:
        if scalar & 1:
            result = point_add(result, point)
        point = point_add(point, point)
        scalar >>= 1
    return result


def encode_point(point):
    x, y, z = point
    inverse = pow(z, -1, FIELD)
    x = x * inverse % FIELD
    y = y * inverse % FIELD
    return (y | ((x & 1) << 455)).to_bytes(SIZE, 'little')


def decode_point(encoded):
    if len(encoded) != SIZE:
        return None
    value = int.from_bytes(encoded, 'little')
    y = value & (2**455 - 1)
    sign = value >> 455
    if y >= FIELD:
        return None
    y_squared = y * y % FIELD
    x_squared = (y_squared - 1) * pow(D * y_squared - 1, -1, FIELD) % FIELD
    x = pow(x_squared, (FIELD + 1) // 4, FIELD)
    if x * x % FIELD != x_squared or (x == 0 and sign):
        return None
    if x & 1 != sign:
        x = FIELD - x
    return x, y, 1


def hash_scalar(data):
    return int.from_bytes(shake_256(DOMAIN + data).digest(114), 'little') % ORDER


def expand_secret(seed):
    assert len(seed) == SIZE
    expanded = bytearray(shake_256(seed).digest(114))
    expanded[0] &= 252
    expanded[55] |= 128
    expanded[56] = 0
    return int.from_bytes(expanded[:SIZE], 'little'), expanded[SIZE:]


def sign(seed, message):
    """Generate the public key and signature for a test seed."""
    scalar, prefix = expand_secret(seed)
    public_key = encode_point(point_mul(scalar, BASE))
    nonce = hash_scalar(prefix + message)
    r = encode_point(point_mul(nonce, BASE))
    challenge = hash_scalar(r + public_key + message)
    s = (nonce + challenge * scalar) % ORDER
    return public_key, r + s.to_bytes(SIZE, 'little')


def verify(public_key, signature, message):
    """Check the cofactored equation and reject small-order public keys."""
    if len(signature) != 2 * SIZE:
        return False
    key = decode_point(public_key)
    r = decode_point(signature[:SIZE])
    s = int.from_bytes(signature[SIZE:], 'little')
    if key is None or r is None or s >= ORDER:
        return False
    cofactored_key = point_mul(4, key)
    if encode_point(cofactored_key) == encode_point(IDENTITY):
        return False
    challenge = hash_scalar(signature[:SIZE] + public_key + message)
    left = point_mul(4 * s, BASE)
    right = point_add(point_mul(4, r), point_mul(challenge, cofactored_key))
    return encode_point(left) == encode_point(right)


class TestEd448(unittest.TestCase):
    def test_rfc8032_blank(self):
        seed = bytes.fromhex(
            '6c82a562cb808d10d632be89c8513ebf6c929f34ddfa8c9f63c9960ef6e348a3'
            '528c8a3fcc2f044e39a3fc5b94492f8f032e7549a20098f95b'
        )
        public_key = bytes.fromhex(
            '5fd7449b59b461fd2ce787ec616ad46a1da1342485a70e1f8a0ea75d80e96778'
            'edf124769b46c7061bd6783df1e50f6cd1fa1abeafe8256180'
        )
        signature = bytes.fromhex(
            '533a37f6bbe457251f023c0d88f976ae2dfb504a843e34d2074fd823d41a591f'
            '2b233f034f628281f2fd7a22ddd47d7828c59bd0a21bfd3980ff0d2028d4b18a'
            '9df63e006c5d1c2d345b925d8dc00b4104852db99ac5c7cdda8530a113a0f4db'
            'b61149f05a7363268c71d95808ff2e652600'
        )
        self.assertEqual(sign(seed, b''), (public_key, signature))
        self.assertTrue(verify(public_key, signature, b''))
        self.assertFalse(verify(public_key, signature, b'changed'))
        self.assertFalse(verify(public_key, signature[:-1], b''))
        scalar = int.from_bytes(signature[SIZE:], 'little')
        self.assertFalse(verify(public_key, signature[:SIZE] + (scalar + ORDER).to_bytes(SIZE, 'little'), b''))
        self.assertFalse(verify(FIELD.to_bytes(SIZE, 'little'), signature, b''))

    def test_small_order(self):
        # With the identity for both A and R, S=0 satisfies the raw equation.
        identity = encode_point(IDENTITY)
        signature = identity + bytes(SIZE)
        for key in (identity, bytes(SIZE), (FIELD - 1).to_bytes(SIZE, 'little'), (2**455).to_bytes(SIZE, 'little')):
            self.assertFalse(verify(key, signature, b''))

    def test_cofactored_equation(self):
        scalar, _ = expand_secret(bytes(SIZE))
        key = encode_point(point_mul(scalar, BASE))
        message = bytes(32)
        # Add the order-two point to a test nonce point. The signature satisfies
        # the cofactored equation only, since the public key is in the prime subgroup.
        nonce = 7
        r_encoded = encode_point(point_add(point_mul(nonce, BASE), (0, FIELD - 1, 1)))
        challenge = hash_scalar(r_encoded + key + message)
        s = (nonce + challenge * scalar) % ORDER
        signature = r_encoded + s.to_bytes(SIZE, 'little')
        right = point_add(decode_point(r_encoded), point_mul(challenge, decode_point(key)))
        self.assertNotEqual(encode_point(point_mul(s, BASE)), encode_point(right))
        self.assertTrue(verify(key, signature, message))


if __name__ == '__main__':
    unittest.main()

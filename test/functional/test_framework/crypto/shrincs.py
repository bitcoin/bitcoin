#!/usr/bin/env python3
# Copyright (c) 2026-present The SHRINCS BIP authors
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
#
# This is the reference implementation of SHRINCS, copied unchanged below this
# header from impl/shrincs.py of https://github.com/SHRINCS/shrincs-bip at commit
# f6ec72bce4835a4b881a759c464c34c1aeb6d7a8, where it is licensed under CC0-1.0 OR MIT,
# except that every int.to_bytes and int.from_bytes call names its byte order ("big", the
# default since Python 3.11), so that it runs on the Python versions Bitcoin Core supports.
# Its type annotations (Bytes[n], Array[...]) are documentation, not checked by mypy.
# mypy: ignore-errors
#
# WARNING: test-only code. It is slow and does not protect keys or signing state.

# SHRINCS implementation
#
# WARNING: This implementation is for demonstration purposes only and _not_ to
# be used in production environments. It exists to generate test vectors and to
# serve as an executable specification to write independent implementations
# against. It is naive, highly inefficient, and non-constant-time. It does not
# sample or protect secret key material, and it performs no state management at
# all.

import hashlib
from dataclasses import dataclass
from typing import Annotated, Generic, Optional, TypeVar, Union

#  Helper functions

def ceildiv(a: int, b: int) -> int:
  """
  Divides `a` by `b`, rounding the quotient up. Every call site passes a
  non-negative `a` and a positive `b`.
  """
  return (a + b - 1) // b

def replicate(b: int, n: int) -> bytes:
  return bytes((b for _ in range(n)))

def zeros(n: int) -> bytes:
  return replicate(0, n)

def concat(array: list[bytes]) -> bytes:
  return b''.join(array)

def xor(s1: bytes, s2: bytes) -> bytes:
  """
  Requires `len(s1) == len(s2)`. Returns a byte string of the same length
  by applying `^` to the corresponding bytes of `s1` and `s2`.
  """
  assert len(s1) == len(s2)
  return bytes((b1 ^ b2 for (b1, b2) in zip(s1, s2)))

def base_2b(x: bytes, b: int, out_len: int) -> list[int]:
  """
  Decomposes the bytes `x` into `out_len` groups of `b` bits which are each
  parsed as an integer in the range `[0, 2**b)`. The leading `out_len * b` bits
  of `x` are parsed. If `x` is shorter than `out_len * b` bits, the missing
  trailing bits are treated as zero. Requires `b > 0` and `out_len > 0`.

  This version is equivalent to SLH-DSA Algorithm 4[^slhdsa] when `x`
  contains at least `out_len * b` bits.

  The FIPS `while` loop terminates because each byte adds eight bits.
  Computing the refill count up front lets us write it as a `for` loop with
  an explicit bound. We can then reason about every loop used by SHRINCS
  the same way.
  """
  assert b > 0
  assert out_len > 0

  baseb = [0] * out_len # output array
  j = 0                 # counts the bytes read from the input x.
  bits = 0              # counts the bits accumulated
  total = 0             # accumulator, collects bits from x

  for out in range(out_len):
    for _ in range(ceildiv(b - bits if b > bits else 0, 8)): # FIPS-205 DIVERGENCE
      total = (total << 8) + (x[j] if j < len(x) else 0) # FIPS-205 DIVERGENCE
      j = j + 1
      bits = bits + 8

    bits = bits - b
    baseb[out] = total >> bits
    total %= 2**bits # prevent accumulator from overflowing

  return baseb


#  Parameters
WOTS_C_CHAIN_BITS  = 4
WOTS_TW_CHAIN_BITS = 4
SPHX_LAYER_COUNT   = 5
SPHX_XMSS_HEIGHT   = 9
SPHX_FORS_HEIGHT   = 13
SPHX_FORS_COUNT    = 10
FXMSS_HEIGHT       = 255
BXMSS_MAX_DEPTH    = 64
FXMSS_INDEX_BITS   = 64

assert BXMSS_MAX_DEPTH <= FXMSS_INDEX_BITS

# Informational
STATELESS_SIGNATURE_BUDGET = 2**40
SHRINCS_SECURITY_BITS      = 128

#  Derived constants
WOTS_TW_CHAIN_COUNT1          = ceildiv(128, WOTS_TW_CHAIN_BITS)
WOTS_TW_CHECKSUM_MAX          = WOTS_TW_CHAIN_COUNT1 * (2**WOTS_TW_CHAIN_BITS - 1)
WOTS_TW_CHAIN_COUNT2          = ceildiv(WOTS_TW_CHECKSUM_MAX.bit_length(), WOTS_TW_CHAIN_BITS)
WOTS_TW_CHAIN_COUNT           = WOTS_TW_CHAIN_COUNT1 + WOTS_TW_CHAIN_COUNT2
WOTS_TW_CHAINS_SIZE           = WOTS_TW_CHAIN_COUNT * 16
WOTS_C_CHAIN_COUNT            = ceildiv(128, WOTS_C_CHAIN_BITS)
WOTS_C_CHAINS_SIZE            = WOTS_C_CHAIN_COUNT * 16
WOTS_C_CONSTANT_SUM           = ceildiv(
  (WOTS_C_CHAIN_COUNT - 1) * (2**WOTS_C_CHAIN_BITS - 1)
  + 2**WOTS_C_CHAIN_BITS - 2**(WOTS_C_CHAIN_BITS * WOTS_C_CHAIN_COUNT - 128),
  2,
)
SPHX_XMSS_SIGNATURE_SIZE      = WOTS_TW_CHAINS_SIZE + 16 * SPHX_XMSS_HEIGHT
HYPERTREE_SIGNATURE_SIZE      = SPHX_LAYER_COUNT * SPHX_XMSS_SIGNATURE_SIZE
FXMSS_SIGNATURE_SIZE_MIN      = 2 + WOTS_C_CHAINS_SIZE + 16
FXMSS_SIGNATURE_SIZE_MAX      = 2 + WOTS_C_CHAINS_SIZE + 16 * FXMSS_HEIGHT
SHRINCS_SF_SIGNATURE_SIZE_MIN = 1 + 16 + 1 + FXMSS_SIGNATURE_SIZE_MIN
SHRINCS_SF_SIGNATURE_SIZE_MAX = 1 + 16 + 8 + FXMSS_SIGNATURE_SIZE_MAX
FORS_DIGEST_SIZE              = ceildiv(SPHX_FORS_COUNT * SPHX_FORS_HEIGHT, 8)
FORS_SIGNATURE_SIZE           = 16 * SPHX_FORS_COUNT * (SPHX_FORS_HEIGHT + 1)
SPHX_TREE_INDEX_BITS          = SPHX_XMSS_HEIGHT * (SPHX_LAYER_COUNT - 1)
SPHX_DIGEST_TREE_INDEX_SIZE   = ceildiv(SPHX_TREE_INDEX_BITS, 8)
SPHX_DIGEST_LEAF_INDEX_SIZE   = ceildiv(SPHX_XMSS_HEIGHT, 8)
SPHX_DIGEST_PREFIX_SIZE       = (
  FORS_DIGEST_SIZE + SPHX_DIGEST_TREE_INDEX_SIZE + SPHX_DIGEST_LEAF_INDEX_SIZE
)
SPHX_SIGNATURE_SIZE           = 16 + FORS_SIGNATURE_SIZE + HYPERTREE_SIGNATURE_SIZE
SHRINCS_SL_SIGNATURE_SIZE     = 1 + SPHX_SIGNATURE_SIZE

# We shouldn't allow stateful signatures to exceed the size of stateless signatures.
assert SHRINCS_SF_SIGNATURE_SIZE_MAX < SHRINCS_SL_SIGNATURE_SIZE

#  FXMSS structure types
FXMSS_SHAPE_UNBALANCED = 0
FXMSS_SHAPE_BALANCED   = 1

#  ADRS type flags
SL_WOTS_TW_HASH = 0
SL_WOTS_TW_PK   = 1
SL_XMSS_TREE    = 2
SL_FORS_TREE    = 3
SL_FORS_ROOTS   = 4
SL_WOTS_TW_PRF  = 5
SL_FORS_PRF     = 6
SF_WOTS_C_HASH  = 16
SF_WOTS_C_PK    = 17
SF_FXMSS_TREE   = 18
SF_WOTS_C_PRF   = 21
SF_WOTS_C_GRIND = 22


#  Value types
#
#  Every quantity here is a mathematical integer and every operation on one is
#  exact: nothing wraps, saturates, or is truncated. The annotations state where
#  a value lies, not how it is stored.

class LEN:
  """
  The metadata behind a `Bytes` or `Array` annotation: an exact `size`, or a
  range bounded below by `min` and above by `max`.
  """
  def __init__(self, size: Optional[int] = None, min: int = 0, max: Optional[int] = None):
    self.size, self.min, self.max = size, min, max

class UINT:
  """
  The metadata behind `UInt8` and its siblings, carrying the width in `bits`.
  What the annotation requires is stated under Value Types.
  """
  def __init__(self, bits: int):
    self.bits = bits

class Bytes:
  """
  Builds the annotation `Bytes[n]` and `Bytes[a:b]` stand for. What they
  require is stated under Value Types.
  """
  def __class_getitem__(cls, size: Union[int, slice]):
    if isinstance(size, slice):
      return Annotated[bytes, LEN(min = size.start or 0, max = size.stop)]
    return Annotated[bytes, LEN(size)]

class Array:
  """
  Builds the annotation `Array[T, n]` stands for. What it requires is stated
  under Value Types.
  """
  def __class_getitem__(cls, item: tuple):
    element, count = item
    # The element type is supplied at runtime, not declared as a static type alias.
    return Annotated[list[element], LEN(count)] # type: ignore[valid-type]

UInt8  = Annotated[int, UINT(8)]
UInt16 = Annotated[int, UINT(16)]
UInt32 = Annotated[int, UINT(32)]
UInt64 = Annotated[int, UINT(64)]


Success = TypeVar('Success')
Failure = TypeVar('Failure', covariant=True)

@dataclass(frozen=True)
class Err(Generic[Failure]):
  # The generated __replace__ creates a new Err,
  # so it can accept the covariant payload.
  error: Failure # type: ignore[misc]

Result = Union[Success, Err[Failure]]

@dataclass(frozen=True)
class ShrincsError:
  """Base class for SHRINCS error values."""

@dataclass(frozen=True)
class InvalidFxmssStructure(ShrincsError):
  """The FXMSS structure specifies an unknown shape or a balanced depth above BXMSS_MAX_DEPTH."""

@dataclass(frozen=True)
class WotsCGrindExhausted(ShrincsError):
  """No WOTS+C counter yielded the required sum."""


#  Addresses

@dataclass(frozen=True)
class Address:
  """
  Base class for typed addresses used by tweakable hash functions. `height` and
  `index` encode the common 9-byte prefix. On the stateless path they identify a
  hypertree layer and XMSS tree. On the stateful path they identify an FXMSS node.
  Concrete subclasses select the address type and expose its meaningful payload
  fields.
  """
  height: UInt8
  index: UInt64

  def pack(
      self,
      address_type: UInt8,
      word1: UInt32 = 0,
      word2: UInt32 = 0,
      word3: UInt32 = 0,
  ) -> Bytes[22]:
    """
    Serializes the common prefix, address type, and three payload words to 22 bytes.
    """
    return (self.height.to_bytes(1, "big")
            + self.index.to_bytes(8, "big")
            + address_type.to_bytes(1, "big")
            + word1.to_bytes(4, "big")
            + word2.to_bytes(4, "big")
            + word3.to_bytes(4, "big"))

@dataclass(frozen=True)
class WotsTwHash(Address):
  keypair_index: UInt32
  chain_index: UInt32
  hash_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_WOTS_TW_HASH,
                     word1=self.keypair_index, word2=self.chain_index, word3=self.hash_index)

@dataclass(frozen=True)
class WotsTwPrf(Address):
  keypair_index: UInt32
  chain_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_WOTS_TW_PRF, word1=self.keypair_index, word2=self.chain_index)

@dataclass(frozen=True)
class WotsTwPk(Address):
  keypair_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_WOTS_TW_PK, word1=self.keypair_index)

@dataclass(frozen=True)
class XmssTree(Address):
  tree_height: UInt32
  tree_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_XMSS_TREE, word2=self.tree_height, word3=self.tree_index)

@dataclass(frozen=True)
class ForsTree(Address):
  keypair_index: UInt32
  tree_height: UInt32
  tree_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_FORS_TREE,
                     word1=self.keypair_index, word2=self.tree_height, word3=self.tree_index)

@dataclass(frozen=True)
class ForsRoots(Address):
  keypair_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_FORS_ROOTS, word1=self.keypair_index)

@dataclass(frozen=True)
class ForsPrf(Address):
  keypair_index: UInt32
  tree_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SL_FORS_PRF, word1=self.keypair_index, word3=self.tree_index)

@dataclass(frozen=True)
class WotsCHash(Address):
  chain_index: UInt32
  hash_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SF_WOTS_C_HASH, word2=self.chain_index, word3=self.hash_index)

@dataclass(frozen=True)
class WotsCPrf(Address):
  tree_balanced: bool
  tree_depth: UInt8
  chain_index: UInt32
  def to_bytes(self) -> Bytes[22]:
    return self.pack(
      SF_WOTS_C_PRF,
      word1=(int(self.tree_balanced) << 24) + (self.tree_depth << 16),
      word2=self.chain_index,
    )

@dataclass(frozen=True)
class WotsCPk(Address):
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SF_WOTS_C_PK)

@dataclass(frozen=True)
class WotsCGrind(Address):
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SF_WOTS_C_GRIND)

@dataclass(frozen=True)
class FxmssTree(Address):
  def to_bytes(self) -> Bytes[22]:
    return self.pack(SF_FXMSS_TREE)


#  Primitive cryptographic functions

def sha256(message: Bytes[:2**61 - 1]) -> Bytes[32]:
  """
  The `sha256` hash function.

  - Inputs:
    - `message`: a message of at most `2**61 - 1` bytes.
  - Output:
    - a 32-byte hash.
  """
  return hashlib.sha256(bytes(message)).digest()

def hmac_sha256(key: Bytes[:64], message: Bytes[:2**61 - 1 - 64]) -> Bytes[32]:
  """
  The `hmac_sha256` keyed hash function.

  - Inputs:
    - `key`: a key of at most 64 bytes.
    - `message`: a message of at most `2**61 - 1 - 64` bytes.
  - Output:
    - a 32-byte hash.
  """
  padded_key = key + zeros(64 - len(key))
  inner = sha256(xor(padded_key, replicate(0x36, 64)) + message)
  return sha256(xor(padded_key, replicate(0x5C, 64)) + inner)


# Tweaked hash functions

def T_sl(pk_seed: Bytes[16], ADRS: WotsTwPk, M_l: Bytes[WOTS_TW_CHAINS_SIZE]) -> Bytes[16]:
  """
  The `T_sl` tweaked hash function. Compresses `WOTS_TW_CHAIN_COUNT` Winternitz chain tips into a
  single 16-byte hash.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: a `WotsTwPk` address.
    - `M_l`: a `WOTS_TW_CHAINS_SIZE`-byte concatenation of chain tips.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateless path, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + M_l)[:16]

def T_sf(pk_seed: Bytes[16], ADRS: WotsCPk, M_l: Bytes[WOTS_C_CHAINS_SIZE]) -> Bytes[16]:
  """
  The `T_sf` tweaked hash function. Compresses `WOTS_C_CHAIN_COUNT` Winternitz chain tips into a
  single 16-byte hash.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: a `WotsCPk` address.
    - `M_l`: a `WOTS_C_CHAINS_SIZE`-byte concatenation of chain tips.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateful path, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + M_l)[:16]

def T_k(pk_seed: Bytes[16], ADRS: ForsRoots, M_k: Bytes[SPHX_FORS_COUNT * 16]) -> Bytes[16]:
  """
  The `T_k` tweaked hash function. Compresses `SPHX_FORS_COUNT` FORS tree roots into a single
  16-byte hash.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: a `ForsRoots` address.
    - `M_k`: a `SPHX_FORS_COUNT * 16`-byte concatenation of FORS tree roots.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateless path, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + M_k)[:16]

def F(pk_seed: Bytes[16], ADRS: Union[WotsTwHash, WotsCHash, ForsTree], M_1: Bytes[16]) -> Bytes[16]:
  """
  The `F` tweaked hash function. Hashes a single 16-byte input, to generate and iterate Winternitz
  hash chains and to hash FORS leaves.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: a `WotsTwHash`, `WotsCHash` or `ForsTree` address.
    - `M_1`: a 16-byte hash.
  - Output:
    - a 16-byte hash.

  This function is used in both stateful and stateless paths, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + M_1)[:16]

def H(pk_seed: Bytes[16], ADRS: Union[XmssTree, FxmssTree, ForsTree], M_2: Bytes[32]) -> Bytes[16]:
  """
  The `H` tweaked hash function. Combines a pair of 16-byte Merkle child nodes into their 16-byte
  parent, building the Merkle trees in XMSS and FORS.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: an `XmssTree`, `FxmssTree` or `ForsTree` address.
    - `M_2`: a 32-byte concatenation of two child node hashes.
  - Output:
    - a 16-byte hash.

  This function is used in both stateful and stateless paths, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + M_2)[:16]

def H_grind(pk_seed: Bytes[16], ADRS: WotsCGrind, digest: Bytes[32], counter: UInt16) -> Bytes[16]:
  """
  The `H_grind` tweaked hash function. Hashes a 32-byte `digest` and a grinding `counter` to produce
  a candidate for WOTS+C.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `ADRS`: a `WotsCGrind` address, of which only the leading 10 bytes are hashed.
    - `digest`: a 32-byte digest.
    - `counter`: a 16-bit unsigned integer.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateful path, and by both the signer and the verifier.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes()[:10] + digest + zeros(8) + counter.to_bytes(2, "big"))[:16]

def PRF(
    pk_seed: Bytes[16], sk_seed: Bytes[16], ADRS: Union[WotsTwPrf, WotsCPrf, ForsPrf]
) -> Bytes[16]:
  """
  The `PRF` pseudorandom function. Derives a secret 16-byte preimage from `sk_seed`, for signing
  and key generation.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `sk_seed`: a 16-byte secret.
    - `ADRS`: a `WotsTwPrf`, `WotsCPrf` or `ForsPrf` address.
  - Output:
    - a 16-byte hash.

  This function is used in both stateful and stateless paths, but only by the signer.
  """
  return sha256(pk_seed + zeros(48) + ADRS.to_bytes() + sk_seed)[:16]

def H_msg_sl(R: Bytes[16], pk_seed: Bytes[16], sl_root: Bytes[16], M: bytes) -> Bytes[32]:
  """
  The `H_msg_sl` message hash function. Produces the 32-byte signing digest for the stateless path.

  - Inputs:
    - `R`: a 16-byte randomizer.
    - `pk_seed`: a 16-byte public seed.
    - `sl_root`: the 16-byte stateless root hash.
    - `M`: a variable-length message.
  - Output:
    - a 32-byte hash.

  This function is only used in the stateless path, and by both the signer and the verifier.

  Note that `pk_seed` is not padded in this keyed hash function.
  """
  return sha256(R + pk_seed + sha256(R + pk_seed + sl_root + M) + zeros(4))

def H_msg_sf(
    R: Bytes[16],
    pk_seed: Bytes[16],
    sf_root: Bytes[16],
    leaf_height: UInt8,
    leaf_index: UInt64,
    M: bytes,
) -> Bytes[32]:
  """
  The `H_msg_sf` message hash function. Produces the 32-byte signing digest for the stateful path.

  - Inputs:
    - `R`: a 16-byte randomizer.
    - `pk_seed`: a 16-byte public seed.
    - `sf_root`: the 16-byte stateful root hash.
    - `leaf_height`: an 8-bit unsigned integer, the height of the signing leaf.
    - `leaf_index`: a 64-bit unsigned integer, the index of the signing leaf.
    - `M`: a variable-length message.
  - Output:
    - a 32-byte hash.

  This function is only used in the stateful path, and by both the signer and the verifier.

  Note that `pk_seed` is not padded in this tweakable hash function.
  """
  leaf = leaf_height.to_bytes(1, "big") + leaf_index.to_bytes(8, "big")
  return sha256(R + pk_seed + sha256(R + pk_seed + sf_root + leaf + M) + leaf)

def PRF_msg_sl(sk_prf: Bytes[16], opt_rand: Bytes[16], M: bytes) -> Bytes[16]:
  """
  The `PRF_msg_sl` pseudorandom function. Derives the per-message randomizer for the stateless path via
  HMAC-SHA256.

  - Inputs:
    - `sk_prf`: a 16-byte secret.
    - `opt_rand`: a 16-byte value.
    - `M`: a variable-length message.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateless path, and only by the signer.

  `opt_rand` is set to either `pk_seed` (giving the "deterministic variant" of SLH-DSA[^slhdsa]),
  or a 16-byte random value sampled from a secure RNG (the "hedged variant" of SLH-DSA, which increases
  resistance to side-channel attacks).
  """
  return hmac_sha256(key=sk_prf, message=opt_rand + M)[:16]

def PRF_msg_sf(
    sk_prf: Bytes[16], pk_seed: Bytes[16], leaf_height: UInt8, leaf_index: UInt64, M: bytes
) -> Bytes[16]:
  """
  The `PRF_msg_sf` function. Derives the per-message randomizer for the stateful path via
  HMAC-SHA256.

  - Inputs:
    - `sk_prf`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `leaf_height`: an 8-bit unsigned integer, the height of the signing leaf.
    - `leaf_index`: a 64-bit unsigned integer, the index of the signing leaf.
    - `M`: a variable-length message.
  - Output:
    - a 16-byte hash.

  This function is only used in the stateful path, and only by the signer.
  """
  leaf = leaf_height.to_bytes(1, "big") + leaf_index.to_bytes(8, "big")
  return hmac_sha256(key=sk_prf + replicate(0xFF, 48), message=pk_seed + leaf + M)[:16]


#  Winternitz algorithms

def wots_tw_chain_iter(
    node: Bytes[16],
    start: UInt32,
    stop: UInt32,
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
    chain_index: UInt32,
) -> Bytes[16]:
  """
  The WOTS-TW hash chain iteration function. Iterates the hash chain from index `start` to `stop`,
  returning the node at index `stop`. Each step is tweaked by the address of the
  chain, with the hash index set to that step.

  - Inputs:
    - `node`: a 16-byte hash.
    - `start`: a 32-bit unsigned integer, the index of `node` in its hash chain, less than
      `2**WOTS_TW_CHAIN_BITS`.
    - `stop`: a 32-bit unsigned integer, the final chain index, at least `start` and at most
      `2**WOTS_TW_CHAIN_BITS - 1`.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair.
    - `chain_index`: a 32-bit unsigned integer, the index of the chain within the keypair.
  - Output:
    - a 16-byte hash at index `stop`.

  This function is only used in the stateless path, and by both the signer and the verifier.

  Corresponds to SLH-DSA Algorithm 5[^slhdsa].
  """
  assert start <= stop <= 2**WOTS_TW_CHAIN_BITS - 1
  for j in range(start, stop):
    node = F(pk_seed, WotsTwHash(layer, tree_address, keypair_index, chain_index, j), node)
  return node

def wots_c_chain_iter(
    node: Bytes[16],
    start: UInt32,
    stop: UInt32,
    pk_seed: Bytes[16],
    node_height: UInt8,
    node_index: UInt64,
    chain_index: UInt32,
) -> Bytes[16]:
  """
  The WOTS+C hash chain iteration function. Iterates the hash chain from index `start` to `stop`,
  returning the node at index `stop`. Each step is tweaked by the address of the
  chain, with the hash index set to that step.

  - Inputs:
    - `node`: a 16-byte hash.
    - `start`: a 32-bit unsigned integer, the index of `node` in its hash chain, less than
      `2**WOTS_C_CHAIN_BITS`.
    - `stop`: a 32-bit unsigned integer, the final chain index, at least `start` and at most
      `2**WOTS_C_CHAIN_BITS - 1`.
    - `pk_seed`: a 16-byte public seed.
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
    - `chain_index`: a 32-bit unsigned integer, the index of the chain within the keypair.
  - Output:
    - a 16-byte hash at index `stop`.

  This function is only used in the stateful path, and by both the signer and the verifier.
  """
  assert start <= stop <= 2**WOTS_C_CHAIN_BITS - 1
  for j in range(start, stop):
    node = F(pk_seed, WotsCHash(node_height, node_index, chain_index, j), node)
  return node

def wots_tw_message_to_indexes(message: Bytes[16]) -> Array[UInt16, WOTS_TW_CHAIN_COUNT]:
  """
  The WOTS-TW message map function. Converts a 16-byte `message` into a checksummed array of
  `WOTS_TW_CHAIN_COUNT` chain indexes in `[0, 2**WOTS_TW_CHAIN_BITS)`.

  - Inputs:
    - `message`: a 16-byte hash.
  - Output:
    - a checksummed array of `WOTS_TW_CHAIN_COUNT` `WOTS_TW_CHAIN_BITS`-bit unsigned integers.

  This function is only used in the stateless path, and by both the signer and the verifier.
  """
  msg_indexes = base_2b(message, WOTS_TW_CHAIN_BITS, WOTS_TW_CHAIN_COUNT1)
  checksum = WOTS_TW_CHECKSUM_MAX - sum(msg_indexes)

  checksum_indexes = [0] * WOTS_TW_CHAIN_COUNT2
  for i in range(WOTS_TW_CHAIN_COUNT2):
    checksum_indexes[WOTS_TW_CHAIN_COUNT2 - 1 - i] = (checksum >> (WOTS_TW_CHAIN_BITS * i)) % 2**WOTS_TW_CHAIN_BITS

  return msg_indexes + checksum_indexes

def wots_tw_message_to_indexes_alt(message: Bytes[16]) -> Array[UInt16, WOTS_TW_CHAIN_COUNT]:
  """
  Alternative implementation, equivalent to `wots_tw_message_to_indexes` but using the
  more complex FIPS-205 algorithm.
  """
  SPHX_WOTS_CHECKSUM_SHIFT = (8 - (WOTS_TW_CHAIN_BITS * WOTS_TW_CHAIN_COUNT2) % 8) % 8
  SPHX_WOTS_CHECKSUM_BYTE_LEN = ceildiv(WOTS_TW_CHAIN_COUNT2 * WOTS_TW_CHAIN_BITS, 8)
  msg_indexes = base_2b(message, WOTS_TW_CHAIN_BITS, WOTS_TW_CHAIN_COUNT1)
  checksum = (WOTS_TW_CHECKSUM_MAX - sum(msg_indexes)) << SPHX_WOTS_CHECKSUM_SHIFT
  checksum_bytes = checksum.to_bytes(SPHX_WOTS_CHECKSUM_BYTE_LEN, "big")
  checksum_indexes = base_2b(checksum_bytes, WOTS_TW_CHAIN_BITS, WOTS_TW_CHAIN_COUNT2)
  return msg_indexes + checksum_indexes

def wots_tw_pubkey_gen(
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[16]:
  """
  The WOTS-TW public key generation function. Computes the 16-byte WOTS-TW public key of the
  keypair at `keypair_index` in the XMSS tree at `layer` and `tree_address`.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair.
  - Output:
    - a 16-byte hash representing the WOTS-TW public key.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 6[^slhdsa].
  """
  wots_pk = [b''] * WOTS_TW_CHAIN_COUNT
  for i in range(WOTS_TW_CHAIN_COUNT):
    sk = PRF(pk_seed, sk_seed, WotsTwPrf(layer, tree_address, keypair_index, i))
    wots_pk[i] = wots_tw_chain_iter(
      sk, 0, 2**WOTS_TW_CHAIN_BITS - 1, pk_seed, layer, tree_address, keypair_index, i
    )

  return T_sl(pk_seed, WotsTwPk(layer, tree_address, keypair_index), concat(wots_pk))

def wots_tw_sign(
    message: Bytes[16],
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[WOTS_TW_CHAINS_SIZE]:
  """
  The WOTS-TW signing function. Produces a WOTS-TW signature on a 16-byte `message`, with the
  keypair at `keypair_index` in the XMSS tree at `layer` and `tree_address`.

  - Inputs:
    - `message`: a 16-byte message to sign.
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair.
  - Output:
    - a `WOTS_TW_CHAINS_SIZE`-byte signature.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 7[^slhdsa].
  """
  indexes = wots_tw_message_to_indexes(message)
  signature = [b''] * WOTS_TW_CHAIN_COUNT
  for i in range(WOTS_TW_CHAIN_COUNT):
    sk = PRF(pk_seed, sk_seed, WotsTwPrf(layer, tree_address, keypair_index, i))
    signature[i] = wots_tw_chain_iter(
      sk, 0, indexes[i], pk_seed, layer, tree_address, keypair_index, i
    )
  return concat(signature)

def wots_tw_pubkey_from_sig(
    signature: Bytes[WOTS_TW_CHAINS_SIZE],
    message: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[16]:
  """
  The WOTS-TW verification function. Recovers a WOTS-TW public key from a `signature` on a 16-byte
  `message`.

  - Inputs:
    - `signature`: a `WOTS_TW_CHAINS_SIZE`-byte signature.
    - `message`: a 16-byte message.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair.
  - Output:
    - a 16-byte hash representing the WOTS-TW public key.

  This function is only used in the stateless path, and by both the signer and the verifier.

  Corresponds to SLH-DSA Algorithm 8[^slhdsa].
  """
  indexes = wots_tw_message_to_indexes(message)
  wots_pk = [b''] * WOTS_TW_CHAIN_COUNT
  for i in range(WOTS_TW_CHAIN_COUNT):
    wots_pk[i] = wots_tw_chain_iter(
      signature[i*16 : (i+1)*16], indexes[i], 2**WOTS_TW_CHAIN_BITS - 1, pk_seed,
      layer, tree_address, keypair_index, i
    )

  return T_sl(pk_seed, WotsTwPk(layer, tree_address, keypair_index), concat(wots_pk))

def wots_c_grind_to_constant_sum(
    pk_seed: Bytes[16], message_digest: Bytes[32], node_height: UInt8, node_index: UInt64
) -> Result[tuple[UInt16, Array[UInt16, WOTS_C_CHAIN_COUNT]], WotsCGrindExhausted]:
  """
  The WOTS+C grinding function. Grinds up to `2**16` counters until one maps `message_digest` to a
  constant-sum index set, returning the lowest such counter and its index set.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `message_digest`: a 32-byte intermediate message digest (from `H_msg_sf`).
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
  - Outputs:
    - the smallest valid grinding `counter`: a 16-bit unsigned integer.
    - the constant-sum set of hash chain indexes it yields: `WOTS_C_CHAIN_COUNT` `WOTS_C_CHAIN_BITS`-bit unsigned integers.
    - or `Err(WotsCGrindExhausted())`, in place of both.

  This function is only used in the stateful path, and only by the signer.
  """
  ADRS = WotsCGrind(node_height, node_index)
  for i in range(2**16):
    hashed = H_grind(pk_seed, ADRS, message_digest, i)
    indexes = base_2b(hashed, WOTS_C_CHAIN_BITS, WOTS_C_CHAIN_COUNT)
    if sum(indexes) == WOTS_C_CONSTANT_SUM:
      return (i, indexes)

  return Err(WotsCGrindExhausted()) # practically impossible

def wots_c_map_digest(
    pk_seed: Bytes[16],
    message_digest: Bytes[32],
    node_height: UInt8,
    node_index: UInt64,
    counter: UInt16,
) -> Optional[Array[UInt16, WOTS_C_CHAIN_COUNT]]:
  """
  The WOTS+C digest validation function. Evaluates a signature's grinding `counter` and returns the
  constant-sum index set it yields, or null if the counter is invalid.

  - Inputs:
    - `pk_seed`: a 16-byte public seed.
    - `message_digest`: a 32-byte intermediate message digest (from `H_msg_sf`).
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
    - `counter`: a 16-bit unsigned integer.
  - Output:
    - a constant-sum set of hash chain indexes (`WOTS_C_CHAIN_COUNT` `WOTS_C_CHAIN_BITS`-bit unsigned integers), or null.

  This function is only used in the stateful path, and only by the verifier.
  """
  hashed = H_grind(pk_seed, WotsCGrind(node_height, node_index), message_digest, counter)
  indexes = base_2b(hashed, WOTS_C_CHAIN_BITS, WOTS_C_CHAIN_COUNT)
  if sum(indexes) == WOTS_C_CONSTANT_SUM:
    return indexes
  else:
    return None

def wots_c_pubkey_gen(
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    node_height: UInt8,
    node_index: UInt64,
    tree_balanced: bool,
    tree_depth: UInt8,
) -> Bytes[16]:
  """
  The WOTS+C public key generation function. Computes the 16-byte WOTS+C public key of the leaf
  at `node_height` and `node_index` in the FXMSS tree.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
    - `tree_balanced`: a boolean, true for a balanced (BXMSS) tree and false for an
      unbalanced (UXMSS) tree.
    - `tree_depth`: an 8-bit unsigned integer, the depth of the FXMSS tree.
  - Output:
    - a 16-byte hash representing the WOTS+C public key.

  This function is only used in the stateful path, and only by the signer.
  """
  wots_pk = [b''] * WOTS_C_CHAIN_COUNT
  for i in range(WOTS_C_CHAIN_COUNT):
    sk = PRF(
      pk_seed, sk_seed,
      WotsCPrf(node_height, node_index, tree_balanced, tree_depth, i)
    )
    wots_pk[i] = wots_c_chain_iter(
      sk, 0, 2**WOTS_C_CHAIN_BITS - 1, pk_seed, node_height, node_index, i
    )

  return T_sf(pk_seed, WotsCPk(node_height, node_index), concat(wots_pk))

def wots_c_sign(
    message_digest: Bytes[32],
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    node_height: UInt8,
    node_index: UInt64,
    tree_balanced: bool,
    tree_depth: UInt8,
) -> Result[Bytes[2 + WOTS_C_CHAINS_SIZE], WotsCGrindExhausted]:
  """
  The WOTS+C signing function. Produces a WOTS+C signature on a 32-byte `message_digest`, with the
  leaf at `node_height` and `node_index` in the FXMSS tree.

  - Inputs:
    - `message_digest`: a 32-byte message digest to sign.
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
    - `tree_balanced`: a boolean, true for a balanced (BXMSS) tree and false for an
      unbalanced (UXMSS) tree.
    - `tree_depth`: an 8-bit unsigned integer, the depth of the FXMSS tree.
  - Output:
    - a `2 + WOTS_C_CHAINS_SIZE`-byte signature, or `Err(WotsCGrindExhausted())`.

  This function is only used in the stateful path, and only by the signer.
  """
  grinded = wots_c_grind_to_constant_sum(pk_seed, message_digest, node_height, node_index)
  if isinstance(grinded, Err):
    return grinded # practically impossible

  counter, indexes = grinded
  signature = [b''] * WOTS_C_CHAIN_COUNT

  for i in range(WOTS_C_CHAIN_COUNT):
    sk = PRF(
      pk_seed, sk_seed,
      WotsCPrf(node_height, node_index, tree_balanced, tree_depth, i)
    )
    signature[i] = wots_c_chain_iter(
      sk, 0, indexes[i], pk_seed, node_height, node_index, i
    )
  return counter.to_bytes(2, "big") + concat(signature)

def wots_c_pubkey_from_sig(
    signature: Bytes[2 + WOTS_C_CHAINS_SIZE],
    message_digest: Bytes[32],
    pk_seed: Bytes[16],
    node_height: UInt8,
    node_index: UInt64,
) -> Optional[Bytes[16]]:
  """
  The WOTS+C verification function. Recovers a WOTS+C public key from a `signature` on a 32-byte
  `message_digest`.

  - Inputs:
    - `signature`: a `2 + WOTS_C_CHAINS_SIZE`-byte signature.
    - `message_digest`: a 32-byte message digest.
    - `pk_seed`: a 16-byte public seed.
    - `node_height`: an 8-bit unsigned integer, the height of the WOTS+C leaf in the FXMSS tree.
    - `node_index`: a 64-bit unsigned integer, the index of the WOTS+C leaf in the FXMSS tree.
  - Output:
    - a 16-byte hash representing the WOTS+C public key, or null.

  This function is only used in the stateful path, and only by the verifier.
  """
  counter = int.from_bytes(signature[0:2], "big")
  indexes = wots_c_map_digest(pk_seed, message_digest, node_height, node_index, counter)

  # Reject if counter doesn't satisfy the constant-sum requirement.
  if indexes is None:
    return None

  wots_pk = [b''] * WOTS_C_CHAIN_COUNT
  for i in range(WOTS_C_CHAIN_COUNT):
    wots_pk[i] = wots_c_chain_iter(
      signature[2+i*16 : 2+(i+1)*16], indexes[i], 2**WOTS_C_CHAIN_BITS - 1, pk_seed,
      node_height, node_index, i
    )

  return T_sf(pk_seed, WotsCPk(node_height, node_index), concat(wots_pk))


#  XMSS algorithms

def xmss_node(
    sk_seed: Bytes[16],
    node_index: UInt32,
    node_height: UInt32,
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
) -> Bytes[16]:
  """
  The XMSS internal node computation function. Recursively computes the XMSS node at the given
  `node_index` and `node_height`, in the XMSS tree at `layer` and `tree_address`.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `node_index`: a 32-bit unsigned integer, the index (from the left) of the node in the XMSS layer.
    - `node_height`: a 32-bit unsigned integer, the height (from the bottom) of the node in the XMSS layer.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
  - Output:
    - a 16-byte XMSS node hash.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 9[^slhdsa].
  """
  if node_height == 0: # Bottom layer: return the WOTS-TW pubkey hash.
    return wots_tw_pubkey_gen(sk_seed, pk_seed, layer, tree_address, node_index)

  # Recursively derive the left/right child nodes.
  lchild_index = node_index << 1
  child_height = node_height - 1
  lchild = xmss_node(sk_seed, lchild_index, child_height, pk_seed, layer, tree_address)
  rchild = xmss_node(sk_seed, lchild_index + 1, child_height, pk_seed, layer, tree_address)

  # Compute and return the parent node.
  parent = XmssTree(layer, tree_address, node_height, node_index)
  return H(pk_seed, parent, lchild + rchild)

def xmss_sign(
    message: Bytes[16],
    sk_seed: Bytes[16],
    keypair_index: UInt32,
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
) -> Bytes[SPHX_XMSS_SIGNATURE_SIZE]:
  """
  The XMSS signing function. Produces a deterministic WOTS-TW signature at leaf `keypair_index` and
  appends the Merkle authentication path to form an XMSS signature, in the XMSS tree at `layer` and
  `tree_address`.

  - Inputs:
    - `message`: a 16-byte message to sign.
    - `sk_seed`: a 16-byte secret.
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair to sign with.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
  - Output:
    - a `SPHX_XMSS_SIGNATURE_SIZE`-byte signature.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 10[^slhdsa].
  """
  # Sign the message with WOTS-TW.
  sig = wots_tw_sign(message, sk_seed, pk_seed, layer, tree_address, keypair_index)

  # Append the Merkle authentication path.
  for j in range(SPHX_XMSS_HEIGHT):
    sibling_index = (keypair_index >> j) ^ 1
    sig += xmss_node(sk_seed, sibling_index, j, pk_seed, layer, tree_address)

  return sig

def xmss_pubkey_from_sig(
    keypair_index: UInt32,
    signature: Bytes[SPHX_XMSS_SIGNATURE_SIZE],
    message: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
) -> Bytes[16]:
  """
  The XMSS verification function. Recovers an XMSS root from a `signature` on a 16-byte `message`
  at leaf `keypair_index`, in the XMSS tree at `layer` and `tree_address`.

  - Inputs:
    - `keypair_index`: a 32-bit unsigned integer, the index of the WOTS-TW keypair to sign with.
    - `signature`: a `SPHX_XMSS_SIGNATURE_SIZE`-byte signature.
    - `message`: a 16-byte message.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
  - Output:
    - a 16-byte XMSS root node hash.

  This function is only used in the stateless path, and by both the signer and the verifier.

  Corresponds to SLH-DSA Algorithm 11[^slhdsa].
  """
  wots_sig = signature[0 : WOTS_TW_CHAINS_SIZE]
  xmss_auth = signature[WOTS_TW_CHAINS_SIZE : SPHX_XMSS_SIGNATURE_SIZE]

  node = wots_tw_pubkey_from_sig(wots_sig, message, pk_seed, layer, tree_address, keypair_index)

  for k in range(SPHX_XMSS_HEIGHT):
    parent = XmssTree(layer, tree_address, k + 1, keypair_index >> (k + 1))
    sibling = xmss_auth[k*16 : (k+1)*16]
    if (keypair_index >> k) % 2 == 1:
      node = H(pk_seed, parent, sibling + node)
    else:
      node = H(pk_seed, parent, node + sibling)

  return node


#  Hypertree algorithms

def hypertree_sign(
    message: Bytes[16],
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    tree_index: UInt64,
    leaf_index: UInt32,
) -> Bytes[HYPERTREE_SIGNATURE_SIZE]:
  """
  The hypertree signing function. Signs a 16-byte `message` through a hypertree of XMSS trees.

  - Inputs:
    - `message`: a 16-byte message to sign.
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `tree_index`: a 64-bit unsigned integer, the index (from the left) of the bottom-layer XMSS tree to sign with.
    - `leaf_index`: a 32-bit unsigned integer, the index (from the left) of the WOTS-TW key in the bottom-layer XMSS tree to sign with.
  - Output:
    - a `HYPERTREE_SIGNATURE_SIZE`-byte signature.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 12[^slhdsa].
  """
  sig = b""
  for j in range(SPHX_LAYER_COUNT):
    layer_sig = xmss_sign(message, sk_seed, leaf_index, pk_seed, j, tree_index)
    message = xmss_pubkey_from_sig(leaf_index, layer_sig, message, pk_seed, j, tree_index)
    leaf_index = tree_index % (2**SPHX_XMSS_HEIGHT)
    tree_index >>= SPHX_XMSS_HEIGHT
    sig += layer_sig

  return sig

def hypertree_verify(
    message: Bytes[16],
    signature: Bytes[HYPERTREE_SIGNATURE_SIZE],
    pk_seed: Bytes[16],
    tree_index: UInt64,
    leaf_index: UInt32,
    sl_root: Bytes[16],
) -> bool:
  """
  The hypertree verification function. Recovers the hypertree root from a `signature` and compares
  it against `sl_root`.

  - Inputs:
    - `message`: a 16-byte message.
    - `signature`: a `HYPERTREE_SIGNATURE_SIZE`-byte signature.
    - `pk_seed`: a 16-byte public seed.
    - `tree_index`: a 64-bit unsigned integer, the index (from the left) of the bottom-layer XMSS tree to sign with.
    - `leaf_index`: a 32-bit unsigned integer, the index (from the left) of the WOTS-TW key in the bottom-layer XMSS tree to sign with.
    - `sl_root`: the 16-byte root hash of the stateless root tree.
  - Output:
    - a boolean indicating if the signature is valid.

  This function is only used in the stateless path, and only by the verifier.

  Corresponds to SLH-DSA Algorithm 13[^slhdsa].
  """
  for j in range(SPHX_LAYER_COUNT):
    layer_sig = signature[j * SPHX_XMSS_SIGNATURE_SIZE : (j+1) * SPHX_XMSS_SIGNATURE_SIZE]
    message = xmss_pubkey_from_sig(leaf_index, layer_sig, message, pk_seed, j, tree_index)
    leaf_index = tree_index % (2**SPHX_XMSS_HEIGHT)
    tree_index >>= SPHX_XMSS_HEIGHT

  return message == sl_root


#  FXMSS algorithms

def fxmss_node(
    sk_seed: Bytes[16],
    node_index: UInt64,
    node_height: UInt8,
    pk_seed: Bytes[16],
    tree_balanced: bool,
    tree_depth: UInt8,
) -> Bytes[16]:
  """
  The FXMSS internal node computation function. Recursively computes the FXMSS node at the given
  `node_index` and `node_height` for a tree of the given shape and depth.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `node_index`: a 64-bit unsigned integer, the index (from the left) of the node in the FXMSS layer.
    - `node_height`: an 8-bit unsigned integer, equal to `FXMSS_HEIGHT` minus the depth of the node.
    - `pk_seed`: a 16-byte public seed.
    - `tree_balanced`: a boolean, true for a balanced (BXMSS) tree and false for an
      unbalanced (UXMSS) tree.
    - `tree_depth`: an 8-bit unsigned integer, the depth of the FXMSS tree.
  - Output:
    - a 16-byte FXMSS node hash.

  This function is only used in the stateful path, and only by the signer.
  """
  node_depth = FXMSS_HEIGHT - node_height

  # Leaves are at the bottom layer or right children on the unbalanced spine.
  if node_depth == tree_depth or (not tree_balanced and node_index == 1):
    return wots_c_pubkey_gen(
      sk_seed, pk_seed, node_height, node_index, tree_balanced, tree_depth
    )

  # Recursively derive the left/right child nodes.
  lchild_index = node_index << 1
  child_height = node_height - 1
  lchild = fxmss_node(
    sk_seed, lchild_index, child_height, pk_seed, tree_balanced, tree_depth
  )
  rchild = fxmss_node(
    sk_seed, lchild_index + 1, child_height, pk_seed, tree_balanced, tree_depth
  )

  # Compute and return the parent node.
  return H(pk_seed, FxmssTree(node_height, node_index), lchild + rchild)

def fxmss_sign(
    message_digest: Bytes[32],
    sk_seed: Bytes[16],
    leaf_index: UInt64,
    leaf_height: UInt8,
    pk_seed: Bytes[16],
    tree_balanced: bool,
    tree_depth: UInt8,
) -> Result[Bytes[FXMSS_SIGNATURE_SIZE_MIN:FXMSS_SIGNATURE_SIZE_MAX], WotsCGrindExhausted]:
  """
  The FXMSS signing function. Produces a deterministic WOTS+C signature at the leaf given by
  `leaf_index`/`leaf_height` and appends the Merkle authentication path to form an FXMSS signature.

  - Inputs:
    - `message_digest`: a 32-byte message digest.
    - `sk_seed`: a 16-byte secret.
    - `leaf_index`: a 64-bit unsigned integer, the index (from the left) of the signing leaf in the FXMSS layer.
    - `leaf_height`: an 8-bit unsigned integer, equal to `FXMSS_HEIGHT` minus the depth of the signing leaf.
    - `pk_seed`: a 16-byte public seed.
    - `tree_balanced`: a boolean, true for a balanced (BXMSS) tree and false for an
      unbalanced (UXMSS) tree.
    - `tree_depth`: an 8-bit unsigned integer, the depth of the FXMSS tree.
  - Output:
    - a `2 + 16 * (WOTS_C_CHAIN_COUNT + FXMSS_HEIGHT - leaf_height)`-byte signature, or `Err(WotsCGrindExhausted())`.

  This function is only used in the stateful path, and only by the signer.
  """
  leaf_depth = FXMSS_HEIGHT - leaf_height

  # Validate the leaf is positioned correctly for the specified tree structure.
  if tree_balanced:
    assert leaf_depth == tree_depth
  else:
    assert leaf_index == 1 or leaf_depth == tree_depth

  sig = wots_c_sign(
    message_digest, sk_seed, pk_seed, leaf_height, leaf_index, tree_balanced, tree_depth
  )
  if isinstance(sig, Err):
    return sig # practically impossible

  # Append the Merkle authentication path.
  for level in range(leaf_depth):
    sibling_index = (leaf_index >> level) ^ 1
    sibling_height = leaf_height + level
    sig += fxmss_node(
      sk_seed, sibling_index, sibling_height, pk_seed, tree_balanced, tree_depth
    )

  return sig

def fxmss_pubkey_from_sig(
    leaf_index: UInt64,
    leaf_height: UInt8,
    signature: Bytes[FXMSS_SIGNATURE_SIZE_MIN:FXMSS_SIGNATURE_SIZE_MAX],
    message_digest: Bytes[32],
    pk_seed: Bytes[16],
) -> Optional[Bytes[16]]:
  """
  The FXMSS verification function. Recovers an FXMSS root from a `signature` on a 32-byte
  `message_digest`. The `leaf_height` and `leaf_index` arguments give the position of the
  WOTS+C leaf in the tree.

  - Inputs:
    - `leaf_index`: a 64-bit unsigned integer, the left-to-right position of the WOTS+C signing leaf.
    - `leaf_height`: an 8-bit unsigned integer, the height of the WOTS+C signing leaf.
    - `signature`: a signature of length proportional to the leaf depth
      `FXMSS_HEIGHT - leaf_height`. Specifically:
      `len(signature) == 2 + 16 * (WOTS_C_CHAIN_COUNT + FXMSS_HEIGHT - leaf_height)`.
    - `message_digest`: a 32-byte message digest.
    - `pk_seed`: a 16-byte public seed.
  - Output:
    - a 16-byte FXMSS root node hash, or null.

  This function is only used in the stateful path, and only by the verifier.
  """
  wots_sig = signature[0 : 2+WOTS_C_CHAINS_SIZE]
  xmss_auth = signature[2+WOTS_C_CHAINS_SIZE : len(signature)]
  leaf_depth = FXMSS_HEIGHT - leaf_height

  # Ensure the XMSS path size matches leaf_depth.
  assert len(xmss_auth) == leaf_depth * 16

  # At the index width or deeper, every input index fits and the bound would overflow.
  assert leaf_depth >= FXMSS_INDEX_BITS or leaf_index < 2**leaf_depth

  node = wots_c_pubkey_from_sig(
    wots_sig, message_digest, pk_seed, leaf_height, leaf_index
  )
  if node is None:
    return None

  for level in range(leaf_depth):
    ancestor_index = leaf_index >> level
    parent = FxmssTree(leaf_height + level + 1, ancestor_index >> 1)
    sibling = xmss_auth[level*16 : (level+1)*16]

    if ancestor_index % 2 == 0:
      node = H(pk_seed, parent, node + sibling)
    else:
      node = H(pk_seed, parent, sibling + node)

  return node


#  FORS algorithms

def fors_sk_gen(
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
    node_index: UInt32,
) -> Bytes[16]:
  """
  The FORS secret preimage generation function. Generates the secret 16-byte preimage of the FORS
  leaf at forest-wide index `node_index`, for the FORS keypair at `keypair_index` in the XMSS tree
  at `layer` and `tree_address`.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the FORS keypair.
    - `node_index`: a 32-bit unsigned integer, a forest-wide leaf index in `[0, SPHX_FORS_COUNT * 2**SPHX_FORS_HEIGHT)`.
  - Output:
    - a 16-byte preimage.

  This function is only used in the stateless path, and only by the signer.

  Note the `node_index` of a FORS leaf or node is _indexed across the entire forest,_ not just
  within a single tree. The index of leaf `l` in tree `t` is `t * 2**SPHX_FORS_HEIGHT + l`.

  Corresponds to SLH-DSA Algorithm 14[^slhdsa].
  """
  return PRF(pk_seed, sk_seed, ForsPrf(layer, tree_address, keypair_index, node_index))

def fors_node(
    sk_seed: Bytes[16],
    node_index: UInt32,
    node_height: UInt32,
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[16]:
  """
  The FORS internal node computation function. Recursively computes the FORS node at the forest-wide
  `node_index` and `node_height`, for the FORS keypair at `keypair_index` in the XMSS tree at
  `layer` and `tree_address`.

  - Inputs:
    - `sk_seed`: a 16-byte secret.
    - `node_index`: a 32-bit unsigned integer, a forest-wide node index in
      `[0, SPHX_FORS_COUNT * 2**(SPHX_FORS_HEIGHT - node_height))`.
    - `node_height`: a 32-bit unsigned integer, a node height in `[0, SPHX_FORS_HEIGHT]`.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the FORS keypair.
  - Output:
    - a 16-byte FORS node hash.

  This function is only used in the stateless path, and only by the signer.

  Note the `node_index` of a FORS leaf or node is _indexed across the entire forest,_ not just
  within a single tree. The index of node `l` in tree `t` at height `h` is
  `t * 2**(SPHX_FORS_HEIGHT - h) + l`.

  Corresponds to SLH-DSA Algorithm 15[^slhdsa].
  """
  if node_height == 0:
    preimage = fors_sk_gen(
      sk_seed, pk_seed, layer, tree_address, keypair_index, node_index
    )
    leaf = ForsTree(layer, tree_address, keypair_index, 0, node_index)
    return F(pk_seed, leaf, preimage)

  lchild_index = node_index << 1
  child_height = node_height - 1
  lchild = fors_node(
    sk_seed, lchild_index, child_height, pk_seed, layer, tree_address, keypair_index
  )
  rchild = fors_node(
    sk_seed, lchild_index + 1, child_height, pk_seed, layer, tree_address, keypair_index
  )

  parent = ForsTree(layer, tree_address, keypair_index, node_height, node_index)
  return H(pk_seed, parent, lchild + rchild)

def fors_sign(
    message_digest: Bytes[FORS_DIGEST_SIZE],
    sk_seed: Bytes[16],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[FORS_SIGNATURE_SIZE]:
  """
  The FORS signing function. Produces a FORS signature on a `message_digest`, for the FORS keypair
  at `keypair_index` in the XMSS tree at `layer` and `tree_address`.

  - Inputs:
    - `message_digest`: a `FORS_DIGEST_SIZE`-byte message digest.
    - `sk_seed`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the FORS keypair.
  - Output:
    - a `FORS_SIGNATURE_SIZE`-byte signature.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 16[^slhdsa].
  """
  sig = b""
  index_set = base_2b(message_digest, SPHX_FORS_HEIGHT, SPHX_FORS_COUNT)
  for i in range(SPHX_FORS_COUNT):
    tree_index = i * 2**SPHX_FORS_HEIGHT + index_set[i]
    sig += fors_sk_gen(sk_seed, pk_seed, layer, tree_address, keypair_index, tree_index)
    for j in range(SPHX_FORS_HEIGHT):
      sibling_index = (tree_index >> j) ^ 1
      sig += fors_node(
        sk_seed, sibling_index, j, pk_seed, layer, tree_address, keypair_index
      )
  return sig

def fors_pubkey_from_sig(
    signature: Bytes[FORS_SIGNATURE_SIZE],
    message_digest: Bytes[FORS_DIGEST_SIZE],
    pk_seed: Bytes[16],
    layer: UInt8,
    tree_address: UInt64,
    keypair_index: UInt32,
) -> Bytes[16]:
  """
  The FORS verification function. Recovers a FORS public key from a `signature` on a
  `message_digest`, for the FORS keypair at `keypair_index` in the XMSS tree at
  `layer` and `tree_address`.

  - Inputs:
    - `signature`: a `FORS_SIGNATURE_SIZE`-byte signature.
    - `message_digest`: a `FORS_DIGEST_SIZE`-byte message digest.
    - `pk_seed`: a 16-byte public seed.
    - `layer`: an 8-bit unsigned integer, the hypertree layer of the XMSS tree.
    - `tree_address`: a 64-bit unsigned integer, the index of the XMSS tree in its layer.
    - `keypair_index`: a 32-bit unsigned integer, the index of the FORS keypair.
  - Output:
    - a 16-byte hash of the FORS public key.

  This function is only used in the stateless path, and by both the signer and the verifier.

  Corresponds to SLH-DSA Algorithm 17[^slhdsa].
  """
  index_set = base_2b(message_digest, SPHX_FORS_HEIGHT, SPHX_FORS_COUNT)

  roots = b""
  for i in range(SPHX_FORS_COUNT):
    signature_offset = i * 16 * (SPHX_FORS_HEIGHT + 1)
    preimage = signature[signature_offset : signature_offset+16]
    tree_index = i * 2**SPHX_FORS_HEIGHT + index_set[i]

    leaf = ForsTree(layer, tree_address, keypair_index, 0, tree_index)
    node = F(pk_seed, leaf, preimage)
    for j in range(SPHX_FORS_HEIGHT):
      parent = ForsTree(
        layer, tree_address, keypair_index, j + 1, tree_index >> (j + 1)
      )

      sibling_offset = signature_offset + 16 * (j + 1)
      sibling = signature[sibling_offset : sibling_offset+16]

      if (tree_index >> j) % 2 == 1:
        node = H(pk_seed, parent, sibling + node)
      else:
        node = H(pk_seed, parent, node + sibling)
    roots += node

  return T_k(pk_seed, ForsRoots(layer, tree_address, keypair_index), roots)


#  SLH-DSA algorithms

def slh_dsa_digest_message(
    R: Bytes[16], pk_seed: Bytes[16], sl_root: Bytes[16], message: bytes
) -> tuple[Bytes[FORS_DIGEST_SIZE], UInt64, UInt32]:
  """
  The SLH-DSA message hashing function. Derives the FORS message digest, bottom-layer XMSS tree
  index, and FORS keypair index from `message` under `H_msg_sl`.

  - Inputs:
    - `R`: a 16-byte randomizer.
    - `pk_seed`: a 16-byte public seed.
    - `sl_root`: the 16-byte root hash of the stateless root tree.
    - `message`: a variable-length message.
  - Outputs:
    - a `FORS_DIGEST_SIZE`-byte message digest, ready for use by FORS.
    - a 64-bit unsigned integer, a pseudorandomly selected index of a bottom-layer XMSS tree,
      in `[0, 2**SPHX_TREE_INDEX_BITS)`.
    - a 32-bit unsigned integer, a pseudorandomly selected index of a FORS key within an XMSS
      tree, in `[0, 2**SPHX_XMSS_HEIGHT)`.

  This function is only used in the stateless path, and by both the signer and the verifier.
  """
  digest = H_msg_sl(R, pk_seed, sl_root, message)

  fors_digest = digest[:FORS_DIGEST_SIZE]

  tree_index_digest = digest[FORS_DIGEST_SIZE : FORS_DIGEST_SIZE + SPHX_DIGEST_TREE_INDEX_SIZE]

  leaf_index_digest = digest[FORS_DIGEST_SIZE + SPHX_DIGEST_TREE_INDEX_SIZE : SPHX_DIGEST_PREFIX_SIZE]

  tree_index = int.from_bytes(tree_index_digest, "big") % (2**SPHX_TREE_INDEX_BITS)
  leaf_index = int.from_bytes(leaf_index_digest, "big") % (2**SPHX_XMSS_HEIGHT)
  return (fors_digest, tree_index, leaf_index)


def slh_dsa_sign(
    message: bytes,
    ctx: Bytes[:255],
    sk_seed: Bytes[16],
    sk_prf: Bytes[16],
    pk_seed: Bytes[16],
    sl_root: Bytes[16],
    opt_rand: Optional[Bytes[16]],
) -> Bytes[SPHX_SIGNATURE_SIZE]:
  """
  The SLH-DSA signing function. Signs `message` with `sk_seed`, prepending the context `ctx`;
  uses `pk_seed` as the public seed, derives the randomizer from `sk_prf`/`opt_rand`, and binds the
  signature to `sl_root`. Verifiers must use `slh_dsa_verify` with the same `ctx`.

  When `opt_rand` is `None`, the algorithm uses `pk_seed` in its place, resulting in the
  _deterministic variant_ of SLH-DSA.

  The resulting signature is composed of (1) a randomizer, (2) a FORS signature, and (3) a
  hypertree signature, all concatenated together.

  - Inputs:
    - `message`: a variable-length message.
    - `ctx`: a context of at most 255 bytes.
    - `sk_seed`: a 16-byte secret.
    - `sk_prf`: a 16-byte secret.
    - `pk_seed`: a 16-byte public seed.
    - `sl_root`: the 16-byte root hash of the stateless root tree.
    - `opt_rand`: 16 bytes of additional randomness, or `None` for deterministic signing.
  - Output:
    - a `SPHX_SIGNATURE_SIZE`-byte signature.

  This function is only used in the stateless path, and only by the signer.

  Corresponds to SLH-DSA Algorithm 22[^slhdsa].
  """
  contextualized_msg = (0).to_bytes(1, "big") + len(ctx).to_bytes(1, "big") + ctx + message

  if opt_rand is None:
    opt_rand = pk_seed # deterministic mode

  R = PRF_msg_sl(sk_prf, opt_rand, contextualized_msg)
  fors_digest, tree_index, leaf_index = slh_dsa_digest_message(R, pk_seed, sl_root, contextualized_msg)

  fors_signature = fors_sign(fors_digest, sk_seed, pk_seed, 0, tree_index, leaf_index)
  fors_pubkey = fors_pubkey_from_sig(
    fors_signature, fors_digest, pk_seed, 0, tree_index, leaf_index
  )
  hypertree_signature = hypertree_sign(fors_pubkey, sk_seed, pk_seed, tree_index, leaf_index)

  return R + fors_signature + hypertree_signature

def slh_dsa_verify(
    message: bytes,
    signature: bytes,
    ctx: Bytes[:255],
    pk_seed: Bytes[16],
    sl_root: Bytes[16],
) -> bool:
  """
  The SLH-DSA verification function. Recovers the root-tree root from a `signature` on `message`
  (with context `ctx`) and checks it against `sl_root`. Signatures must be produced via
  `slh_dsa_sign` with the same `ctx`.

  - Inputs:
    - `message`: a variable-length message.
    - `signature`: a candidate signature, of any length. Any length other than
      `SPHX_SIGNATURE_SIZE` is not a signature, and is rejected.
    - `ctx`: a context of at most 255 bytes.
    - `pk_seed`: a 16-byte public seed.
    - `sl_root`: the 16-byte root hash of the stateless root tree.
  - Output:
    - a boolean indicating if the signature is valid.

  This function is only used in the stateless path, and only by the verifier.

  Corresponds to SLH-DSA Algorithm 24[^slhdsa].
  """
  contextualized_msg = (0).to_bytes(1, "big") + len(ctx).to_bytes(1, "big") + ctx + message

  if len(signature) != SPHX_SIGNATURE_SIZE:
    return False

  R = signature[0:16]
  fors_signature = signature[16 : 16 + FORS_SIGNATURE_SIZE]
  hypertree_signature = signature[16 + FORS_SIGNATURE_SIZE : SPHX_SIGNATURE_SIZE]

  fors_digest, tree_index, leaf_index = slh_dsa_digest_message(R, pk_seed, sl_root, contextualized_msg)

  fors_pubkey = fors_pubkey_from_sig(
    fors_signature, fors_digest, pk_seed, 0, tree_index, leaf_index
  )
  return hypertree_verify(fors_pubkey, hypertree_signature, pk_seed, tree_index, leaf_index, sl_root)


#  SHRINCS algorithms

def shrincs_keygen(
    seed: Bytes[48], sf_structure: Bytes[2]
) -> Result[tuple[Bytes[82], Bytes[48]], InvalidFxmssStructure]:
  """
  The SHRINCS key generation function. Computes the secret and public keys from a 48-byte `seed`
  and the stateful tree `sf_structure`.

  - Inputs:
    - `seed`: a 48-byte random seed. Must be sampled from a CSRNG.
    - `sf_structure`: a 2-byte FXMSS structure, with a shape byte followed by a depth byte.
      See [Tree Shapes](#tree-shapes) for the supported shapes and depths.
  - Output:
    - a pair consisting of an 82-byte SHRINCS secret key and a 48-byte SHRINCS public key,
      or `Err(InvalidFxmssStructure())`.

  This function returns `Err(InvalidFxmssStructure())` for an unknown shape or a balanced depth above `BXMSS_MAX_DEPTH`.

  > [!WARNING]
  > The `sf_structure` argument, consisting of a shape byte followed by a depth byte `d`, must come
  > from a trusted source or else be validated. If an adversary can control it, they may cause
  > key-generation to fail, or hang consuming compute resources. Computing the root of a balanced tree
  > of depth `d` requires `2**d` WOTS+C public-key generations, so implementations should reject a
  > depth they cannot afford to compute.
  """
  tree_shape, tree_depth = sf_structure
  if tree_shape != FXMSS_SHAPE_UNBALANCED and tree_shape != FXMSS_SHAPE_BALANCED:
    return Err(InvalidFxmssStructure())

  tree_balanced = tree_shape == FXMSS_SHAPE_BALANCED
  if tree_balanced and tree_depth > BXMSS_MAX_DEPTH:
    return Err(InvalidFxmssStructure())

  sk_seed = seed[0:16]
  sk_prf  = seed[16:32]
  pk_seed = seed[32:48]

  sl_root = xmss_node(sk_seed, 0, SPHX_XMSS_HEIGHT, pk_seed, SPHX_LAYER_COUNT - 1, 0)
  sf_root = fxmss_node(sk_seed, 0, FXMSS_HEIGHT, pk_seed, tree_balanced, tree_depth)

  shrincs_seckey = sk_seed + sk_prf + pk_seed + sl_root + sf_structure + sf_root
  shrincs_pubkey = pk_seed + sl_root + sf_root
  return (shrincs_seckey, shrincs_pubkey)

def shrincs_pubkey_from_seckey(shrincs_seckey: Bytes[82]) -> Bytes[48]:
  """
  Extracts the public key from a serialized SHRINCS secret key by concatenating the stored
  `pk_seed`, `sl_root`, and `sf_root` fields in that order.

  - Inputs:
    - `shrincs_seckey`: an 82-byte serialized SHRINCS secret key.
  - Output:
    - the corresponding 48-byte SHRINCS public key.
  """
  return shrincs_seckey[32:64] + shrincs_seckey[66:82]

def shrincs_sf_leaf_select(
    sf_structure: Bytes[2], state_ctr: Optional[UInt64]
) -> Optional[tuple[UInt64, UInt8]]:
  """
  The SHRINCS stateful-path leaf-selection function. Computes the position `(index, height)` of the
  next WOTS+C leaf for the given `sf_structure` and `state_ctr`.

  - Inputs:
    - `sf_structure`: a valid 2-byte FXMSS structure, with a supported shape and depth.
    - `state_ctr`: a 64-bit unsigned integer, the number of stateful signatures the keypair has
      previously issued, or `None`.
  - Outputs:
    - a 64-bit unsigned integer, the left-to-right index of the next WOTS+C leaf in the FXMSS tree.
    - an 8-bit unsigned integer, equal to `FXMSS_HEIGHT` minus the depth of the next WOTS+C leaf.

  Returns `None` if `state_ctr` is `None`, or if it is at least the number of WOTS+C leaves in the
  FXMSS tree (as defined by its structure). A depth-zero tree has no usable leaf, so a depth-zero
  key signs only on the stateless path.

  This function is only used in the stateful path, and only by the signer.
  """
  assert sf_structure[0] == FXMSS_SHAPE_UNBALANCED or sf_structure[0] == FXMSS_SHAPE_BALANCED
  assert sf_structure[0] != FXMSS_SHAPE_BALANCED or sf_structure[1] <= BXMSS_MAX_DEPTH

  if state_ctr is None:
    return None

  tree_shape, tree_depth = sf_structure

  # A depth-zero tree holds no usable WOTS+C leaf.
  if tree_depth == 0:
    return None

  if tree_shape == FXMSS_SHAPE_UNBALANCED:
    if state_ctr == tree_depth:
      return (0, FXMSS_HEIGHT - tree_depth)
    elif state_ctr < tree_depth:
      return (1, FXMSS_HEIGHT - 1 - state_ctr)
  elif tree_shape == FXMSS_SHAPE_BALANCED:
    # At the index width, every counter selects a leaf and the leaf count would overflow.
    if tree_depth >= FXMSS_INDEX_BITS or state_ctr < 2**tree_depth:
      return (state_ctr, FXMSS_HEIGHT - tree_depth)

  # The counter is out of range for this tree.
  return None

def shrincs_sign(
    message: Bytes[:2**61 - 384],
    ctx: Bytes[:255],
    shrincs_seckey: Bytes[82],
    state_ctr: Optional[UInt64],
    opt_rand: Optional[Bytes[16]],
) -> Result[
    Union[Bytes[SHRINCS_SL_SIGNATURE_SIZE],
          Bytes[SHRINCS_SF_SIGNATURE_SIZE_MIN:SHRINCS_SF_SIGNATURE_SIZE_MAX]],
    Union[InvalidFxmssStructure, WotsCGrindExhausted],
]:
  """
  The SHRINCS signing function. Signs `message` and `ctx` with the serialized secret key
  `shrincs_seckey` on the stateful FXMSS path when `state_ctr` selects a usable leaf, or on the
  stateless SLH-DSA path otherwise.
  Verifiers must use `shrincs_verify` with the same `ctx`.

  - Inputs:
    - `message`: a message of at most `2**61 - 384` bytes.
    - `ctx`: a context of at most 255 bytes.
    - `shrincs_seckey`: an 82-byte SHRINCS secret key.
    - `state_ctr`: a 64-bit unsigned integer, the number of stateful signatures the keypair has
      previously issued, or `None` to sign statelessly.
    - `opt_rand`: 16 bytes of additional randomness, or `None` for deterministic SLH-DSA signing.
      The stateful path ignores this argument.
  - Output:
    - a `SHRINCS_SL_SIGNATURE_SIZE`-byte stateless signature, or a stateful signature of at least
      `SHRINCS_SF_SIGNATURE_SIZE_MIN` bytes and at most `SHRINCS_SF_SIGNATURE_SIZE_MAX` bytes,
      or `Err(InvalidFxmssStructure())` or `Err(WotsCGrindExhausted())`.

  This function is used only by the signer.

  > [!WARNING]
  > The two-byte FXMSS tree structure encoded in `shrincs_seckey`, consisting of a shape byte followed
  > by a depth byte `d`, must come from a trusted source or else be validated. If an adversary can
  > control it, they may cause signing to fail, or hang consuming compute resources. Computing the
  > authentication path for a balanced tree of depth `d` from scratch requires `(2**d) - 1` WOTS+C
  > public-key generations, so implementations should reject a depth they cannot afford to compute.

  > [!CAUTION]
  > Using the same key to sign different `(message, ctx)` pairs with the same `state_ctr` is
  > a security vulnerability. The caller must follow [On Managing State](#on-managing-state).
  > If incrementing the last usable counter would exceed the signer's supported counter range,
  > the caller must durably record exhaustion before signing with that counter and pass `None`
  > on subsequent calls.
  """
  sk_seed      = shrincs_seckey[0:16]
  sk_prf       = shrincs_seckey[16:32]
  pk_seed      = shrincs_seckey[32:48]
  sl_root      = shrincs_seckey[48:64]
  sf_structure = shrincs_seckey[64:66]
  sf_root      = shrincs_seckey[66:82]

  tree_shape, tree_depth = sf_structure
  if tree_shape != FXMSS_SHAPE_UNBALANCED and tree_shape != FXMSS_SHAPE_BALANCED:
    return Err(InvalidFxmssStructure())

  tree_balanced = tree_shape == FXMSS_SHAPE_BALANCED
  if tree_balanced and tree_depth > BXMSS_MAX_DEPTH:
    return Err(InvalidFxmssStructure())

  leaf_position = shrincs_sf_leaf_select(sf_structure, state_ctr)

  # Stateless signing path.
  if leaf_position is None:
    # Bind the stateless signature to the stateful keypair.
    return bytes([FXMSS_HEIGHT]) + slh_dsa_sign(sf_root + message, ctx, sk_seed, sk_prf, pk_seed, sl_root, opt_rand)

  # Stateful signing path.
  leaf_index, leaf_height = leaf_position

  # Bind the stateful signature to the stateless keypair and context in the
  # same manner as the stateless component.
  bound_message = (0).to_bytes(1, "big") + len(ctx).to_bytes(1, "big") + ctx + sl_root + message

  R = PRF_msg_sf(sk_prf, pk_seed, leaf_height, leaf_index, bound_message)

  # Bind the stateful signature to the stateless keypair.
  message_digest = H_msg_sf(
    R, pk_seed, sf_root, leaf_height, leaf_index, bound_message
  )
  fxmss_signature = fxmss_sign(
    message_digest, sk_seed, leaf_index, leaf_height, pk_seed, tree_balanced, tree_depth
  )
  if isinstance(fxmss_signature, Err):
    return fxmss_signature # practically impossible

  leaf_depth = FXMSS_HEIGHT - leaf_height
  # Encode the leaf index using the byte width of 2**min(leaf_depth, FXMSS_INDEX_BITS) - 1.
  leaf_index_bytes = leaf_index.to_bytes(ceildiv(min(leaf_depth, FXMSS_INDEX_BITS), 8), "big")

  return bytes([leaf_height]) + R + leaf_index_bytes + fxmss_signature

def shrincs_verify(
    message: Bytes[:2**61 - 384], signature: bytes, ctx: Bytes[:255], shrincs_pubkey: Bytes[48]
) -> bool:
  """
  The SHRINCS verification function. Returns true iff `signature` is a valid stateful or stateless
  SHRINCS signature on `message` under `shrincs_pubkey` and the same `ctx` used for signing.

  The first byte of `signature` is called the _indicator byte_ and it tells the verifier which signing
  component to use: Byte `b == FXMSS_HEIGHT` indicates a stateless signature, any other byte `b < FXMSS_HEIGHT`
  indicates a stateful signature using a WOTS+C leaf at height `b` (i.e. depth `FXMSS_HEIGHT - b`).

  The verifier recomputes `sl_root` on the stateless path and `sf_root` on the stateful path,
  and compares the result against the public key.

  This implementation validates the length of the entire signature against the indicator byte, but one
  could also stream the signature byte-by-byte during verification, allowing for signature validation
  in memory-constrained environments.

  - Inputs:
    - `message`: a message of at most `2**61 - 384` bytes.
    - `signature`: a candidate signature, of any length. The stateless path accepts exactly
      `SHRINCS_SL_SIGNATURE_SIZE` bytes. Stateful signature lengths range from
      `SHRINCS_SF_SIGNATURE_SIZE_MIN` to `SHRINCS_SF_SIGNATURE_SIZE_MAX`, and the indicator byte
      determines the exact accepted length. Every other length is rejected.
    - `ctx`: a context of at most 255 bytes.
    - `shrincs_pubkey`: a 48-byte SHRINCS public key.
  - Output:
    - a boolean indicating if the signature is valid.

  This function is used only by the verifier.
  """
  if len(shrincs_pubkey) != 48:
    return False

  pk_seed = shrincs_pubkey[0:16]
  sl_root = shrincs_pubkey[16:32]
  sf_root = shrincs_pubkey[32:48]

  if len(signature) == 0:
    return False

  indicator = signature[0]

  # Stateless verification path.
  if indicator == FXMSS_HEIGHT:
    # Stateless signatures must be bound to the stateful keypair.
    return slh_dsa_verify(sf_root + message, signature[1:], ctx, pk_seed, sl_root)

  # Stateful verification path. The size bounds are the FXMSS bounds plus a variable-size header.
  elif 0 <= indicator < FXMSS_HEIGHT:
    # Signature must have correct length.
    if not SHRINCS_SF_SIGNATURE_SIZE_MIN <= len(signature) <= SHRINCS_SF_SIGNATURE_SIZE_MAX:
      return False

    R = signature[1:17]
    leaf_height = indicator
    leaf_depth = FXMSS_HEIGHT - leaf_height
    leaf_index_size = ceildiv(min(leaf_depth, FXMSS_INDEX_BITS), 8)
    leaf_index = int.from_bytes(signature[17 : 17+leaf_index_size], "big")

    # At the index width or deeper, every encoded index fits and the bound would overflow.
    if leaf_depth < FXMSS_INDEX_BITS and leaf_index >= 2**leaf_depth:
      return False

    fxmss_signature = signature[17+leaf_index_size:]

    # The FXMSS part must be a WOTS+C signature plus leaf_depth merkle nodes.
    if len(fxmss_signature) != 2 + WOTS_C_CHAINS_SIZE + leaf_depth * 16:
      return False

    # Stateful signatures must be bound to the stateless keypair and context
    # in the same manner as the stateless component.
    bound_message = (0).to_bytes(1, "big") + len(ctx).to_bytes(1, "big") + ctx + sl_root + message

    message_digest = H_msg_sf(
      R, pk_seed, sf_root, leaf_height, leaf_index, bound_message
    )
    root = fxmss_pubkey_from_sig(leaf_index, leaf_height, fxmss_signature, message_digest, pk_seed)
    if root is None:
      return False

    return root == sf_root

  # Negative indicator, not a valid SHRINCS signature.
  else:
    return False

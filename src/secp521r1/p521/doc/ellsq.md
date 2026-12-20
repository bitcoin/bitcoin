# `secp521r1` ElligatorSquared Module (`ellsq`)

`p521/include/secp521r1_ellsq.h` implements **ElligatorSquared**
([Tibouchi 2014](https://eprint.iacr.org/2014/043)) over NIST P-521 (`secp521r1`),
providing 132-byte public-key encodings that are computationally
indistinguishable from uniformly random 132-byte strings (under a SHAKE256 PRF
assumption with fresh randomness), plus constant-time
x-only ECDH (`secp521r1_ellsq_xdh`).

## Why ElligatorSquared Instead of ElligatorSwift?

ElligatorSwift / SwiftEC requires $j$-invariant $0$ ($a = 0$, e.g. `secp256k1`, `bk383`, `bk511`).
NIST P-521 has $a = -3 \neq 0$ and $b \neq 0$, for which **RFC 9380 Section 8.4**
(method in Section 6.6.2) standardizes the **Simplified SWU** hash-to-curve map
$F: \mathbb{F}_p \to E(\mathbb{F}_p)$ with $Z = -4$.

## Specification

1. **Decoding (`ellsq_decode`):**
   - Split `ell132` into two 66-byte big-endian unsigned integers `(u_bytes, v_bytes)`.
   - Reduce both modulo $p = 2^{521} - 1$: $u = u_{\text{bytes}} \bmod p$, $v = v_{\text{bytes}} \bmod p$.
   - Compute $P = \text{SSWU}_{Z=-4}(u) + \text{SSWU}_{Z=-4}(v)$.
   - If $P = \mathcal{O}$ (probability $\approx 2^{-521}$), fall back deterministically to $G$.

2. **Encoding (`ellsq_encode` / `ellsq_create`):**
   - Derive a SHAKE256 stream (`libp521/v4` tag `"ellsq/encode"` or `"ellsq/create"`).
   - Repeat:
     1. Squeeze uniform `branch` $\in \{0, 1, 2, 3\}$, uniform `lift_k` $\in \{0, \dots, 127\}$,
        and uniform 66-byte `u_bytes`.
     2. Compute $Q = P - \text{SSWU}(u)$.
     3. Solve the quadratic for preimage branch `branch` of $\text{SSWU}(v) = Q$.
     4. If a valid $v \in \mathbb{F}_p$ is found with $\text{SSWU}(v) = Q$, serialize
        $v_{\text{bytes}} = v + \text{lift\_k} \cdot (2^{521} - 1)$ (guaranteed $< 2^{528}$)
        and return `(u_bytes, v_bytes)`.

3. **Indistinguishability & Constant-Time Guarantees:**
   - Under a SHAKE256 PRF assumption with fresh uniform 32-byte randomness, the
     132-byte encoding of a freshly generated (ephemeral) public key is
     computationally indistinguishable from uniform over $\{0, 1\}^{1056}$.
     (In the idealized Tibouchi 2014 sampler with independent uniform random
     coins rather than a 256-bit PRF seed, the statistical distance from uniform
     is $O(p^{-1/2})$.)
   - `secp521r1_ellsq_create` computes $P = dG$ and absorbs `(seckey66, auxrnd32)` into
     SHAKE256 in constant time, declassifying only the resulting public point $P$ and
     finalized PRF sponge state. Passing `auxrnd32 == NULL` produces a deterministic
     encoding for a given `seckey66`; callers relying on censorship resistance or
     unlinkability across sessions MUST pass fresh 32-byte randomness.
   - `secp521r1_ellsq_xdh` performs scalar multiplication in constant time via
     `p521_ecmult_const`.

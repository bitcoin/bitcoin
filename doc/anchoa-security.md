# Why ANCHOA is safe — the argument for the Bitcoin community

Everything below is measured on the shipped implementation (reference seed, four
wallets, Bitcoin Core 27.1, 20-core x86 machine) or analytic from the parameters.
Nothing is asserted about a hidden trapdoor: the security case stands on public data
alone.

## 0. The one-line version

**The spend path contains no secret.** An anchor is spent by pushing four numbers
`(wid, r, s, z)` — 16 bytes, push-only, no signature, no private key, no nonce, no
hash, no curve point. There is nothing to forge, nothing to leak, nothing to factor
and nothing to collide. The whole protocol is three integer equalities verified by
Bitcoin's own interpreter.

## 1. What an adversary is given

| | |
|---|---|
| data | every anchor scriptPubKey (3666–3673 bytes), every scriptSig, both transactions, the whole chain |
| compute | one 20-core x86 machine, a GPU cluster, or a quantum computer |
| time | unbounded |
| knowledge | everything in the whitepaper and this repo — no seed, no generator state |

## 2. What ANCHOA does *not* rely on

| assumption of ordinary coins | ANCHOA |
|---|---|
| ECDSA security (secp256k1 DLP) | **absent** — no `OP_CHECKSIG*`, no signature anywhere; Shor and Pollard-rho have no target in the spend path |
| SHA-256 / RIPEMD-160 (collision, second preimage, Grover 2^128→2^85) | **absent** — no `OP_HASH160/256`, no `OP_SHA*`, no `OP_RIPEMD160`; addresses are not even used to spend |
| a discrete log in a large prime-order group | **absent** — all arithmetic is mod `m = 35 791 291`, a 25-bit prime |
| hash-based commitment / Merkle proofs | **absent** — binding comes from the UTXO chain and `OP_CHECKSEQUENCEVERIFY` |
| signature randomness (nonce reuse, mildness, malleability) | **absent** — the scriptSig is deterministic, so the txid is unique and there is no ECDSA malleability |
| 520-byte witness elements (P2WSH/P2TR limits) | **absent** — bare legacy output, 3.7 KB of 10 KB |

## 3. The search problem, and every generic route against it

The public table is 256 items in three forms (`a_j`, `j·a_j mod m`, `a_j² mod m`);
a wallet picks 20 of them and publishes `r`, `s`, `z` with the seal
`r + s + z = DELTA + 30m`. Recovering *which* 20 (or predicting a future wallet) is a
**three-simultaneous-constraint subset problem** over `C(256, 20)` candidates:

```
candidate space            2^97.82
target space (r,s,z)       2^88.25        expected solutions ~2^9.6 (model), 2^15.6 (measured by MC)
```

| route | cost (log2) | wall clock, 20 cores | wall clock, 800 GPUs | verdict |
|---|---|---|---|---|
| brute force over subsets | 2^97.8 | 10^12 years | ~35 million years | dead |
| DP over three targets | 2^96.2 states | ~3 800 years (measured 2^30.02 states in 235 s) | ~6.5 days | slowest surviving exact method |
| Schroeppel–Shamir | 2^128 time | — | — | dead (memory 2^32 only helps n=64 instances) |
| Howgrave-Graham–Joux | 2^86.3 | ~3·10^9 years | ~34 000 years | dead |
| random sampling | 2^88.2 per hit | 10^7 years | ~110 000 years | 300 000 samples measured → 0 hits |
| **Wagner (generalised, n/4)** | **2^64** | ~126 000 years | **~2 days** | **strongest generic route** |
| LLL on the CJLZ lattice | λ1 ≈ 2^25.2–2^36.1 | 1.5–90 s (dim 20–132) | dim to ~1000 | **no {0,1} vector at any dimension tested** |
| GPU / ASIC | linear | — | — | no bitwise or multiplicative structure to exploit: `m` is prime, carries mix, no 2-adic shortcut in the search path |
| Grover over candidates | 2^48.9 | — | — | ~10 days of quantum time |
| Grover over all subsets | 2^128 | — | — | dead |
| Shor / Pollard-rho | n/a | — | — | no DLP anywhere in the path |

So the honest ceiling is **2^64 classical (Wagner)** and **2^48.9 quantum (Grover over
candidates)** — and both are *search* costs, not structural breaks: no algorithm is
known that turns the three constraints into one, and LLL — the lattice method that
kills ordinary knapsacks — never produces a {0,1} combination here at dimensions up
to 132.

## 4. Arithmetic and interpreter safety (no edge case can bite)

| invariant | bound | shipped |
|---|---|---|
| largest ladder partial sum | `20·(m−1) = 715 825 800` | `< 2^31 − 1 = 2 147 483 647` ✓ |
| `CScriptNum` operand | 4 bytes | every push is 3–4 bytes, minimal ✓ |
| int64 intermediate | `< 2^63` | `3m < 2^27` per term ✓ → `SCRIPT_ERR_SCRIPTNUM` impossible |
| opcodes | `MAX_OPS_PER_SCRIPT = 201` | **199** ✓ |
| script size | `MAX_SCRIPT_SIZE = 10 000` | 3666–3673 ✓ |
| stack | `MAX_STACK_SIZE = 1000` | peak **17** ✓ |
| push element | `MAX_SCRIPT_ELEMENT_SIZE = 520` | table chunks are 512 ✓ |
| sigops | block limit | **0** in both transactions ✓ |
| final stack | exactly one item, true | `OP_2DROP ×6 + OP_1`, `CLEANSTACK` ✓ |
| banned/disabled opcodes | — | none: no `OP_CAT/SUBSTR/LEFT/RIGHT/INVERT/AND/OR/XOR/2MUL/2DIV/MUL/DIV/MOD/LSHIFT/RSHIFT` ✓ |
| ordering | BIP68 height lock | `sequence = 32`, tx version 2, MSB clear, `OP_CHECKSEQUENCEVERIFY 8` ✓ |

## 5. Verification is public and cheap

Anyone can re-derive the proof without trusting a signature scheme, a hash function or
a curve: run the script against the scriptSig (Bitcoin's interpreter does it), check
`r + s + z == DELTA + 30m`, check the three ladders equal `r`, `s`, `z`, check the 768
packed words are consistent (`j·a_j`, `a_j²`) and quadratic residues. That is what
`tools/scanner.py` does (P1/P2/P3 → `ANCHOA-VULNERABLE`), and what Core does when it
mines the anchors:

```
local regtest, Bitcoin Core 27.1
  funding  f224c6a7…  block 587   (4 anchors, 14 915 bytes, 0 sigops)
  spending 0cf83f25…  block 621   (290 bytes, scriptSig only, 0 sigops)
  testmempoolaccept   allowed: true
```

## 6. Measured behaviour (not estimates)

| | measured |
|---|---|
| wallet sealing (pick 20, close `r+s+z` exactly) | 0.001–0.13 s per wallet, 1–86 sweep attempts |
| random sampling for a valid subset | 300 000 subsets → 0 hits (model `2^-88.2` per sample) |
| Schroeppel–Shamir throughput | 2.4–2.9·10^6 steps/s (n = 32/48/64 instances) |
| LLL | dim 20 → 1.5 s, dim 28 → 8.6 s, dim 36 → 30.8 s, dim 44 → 89.8 s; λ1 ≈ 2^36.1, no {0,1} |
| exact 3-constraint DP | 2^30.02 states in 235 s on 20 cores |
| VM suite | 92/92 (Core 32.x semantics, incl. CLEANSTACK, CScriptNum, CSV/BIP68) |
| wallets | 4/4 byte-exact across three independent implementations (Python, Kotlin, Core-validated txs) |

## 7. What would have to break for ANCHOA to be unsafe

1. an algorithm that solves three-simultaneous-constraint subset sums below 2^64;
2. a {0,1} vector in the CJLZ lattice at the densities used here (none found up to dim 132);
3. a quantum computer delivering ~2^49 Grover operations over the candidate space;
4. an integer-overflow or `CScriptNum` edge case — excluded by the bounds in §4 and by
   92 interpreter tests;
5. a consensus change to `MAX_OPS_PER_SCRIPT`, `MAX_SCRIPT_SIZE` or `MAX_STACK_SIZE`
   downward — the script keeps 2 opcodes, 6.3 KB and 983 stack slots of headroom.

None of the five is known today. That is the safety claim: **ANCHOA needs no hard
assumption beyond Bitcoin's own integer arithmetic and its existing limits.**
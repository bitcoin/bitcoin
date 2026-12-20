# p521: libsecp256k1 API & Security Parity for NIST P-521 (`secp521r1`)

This directory adapts `libsecp256k1` (the rest of this repository, based on
upstream `bitcoin-core/secp256k1` commit `813a75e`, unmodified; see
[UPSTREAM.md](UPSTREAM.md)) to **NIST P-521 (`secp521r1`)** ($p = 2^{521} - 1$,
$a = -3$, cofactor $1$) with **Roasbeef's `libp521/v4` `packed66` specification**
(`Roasbeef/libp521@848ce8e4`), full `(x, y)` public keys, SHAKE256/SHA-512 full
256-bit collision resistance, 2D Antipa Half-GCD verification, Meloni Co-Z odd
multiples, and `madd-2007-bl` mixed addition.

Every public API symbol is prefixed with `secp521r1_*` (and internal table data
symbols use `p521_*`) so `libsecp256k1` and `libsecp521r1` can be linked and
co-included together in the same C89 or C++ translation unit with zero symbol
or macro collisions.

> **Research / pre-audit code.** While validated against 542 Wycheproof P-521
> ECDSA SHA-512 vectors, 662 Wycheproof P-521 ECDH vectors, RFC 6979 Appendix
> A.2.7, all 57 Roasbeef `libp521/v4` `packed66` vectors, Valgrind constant-time
> checks, ASan/UBSan fuzzers, and true `EXHAUSTIVE_TEST_ORDER` (7, 17, 61)
> builds, this library has not yet undergone a formal external audit.

## `packed66` Full `(x, y)` Public Keys (6 Reserved Zero Bits)

Because $p = 2^{521} - 1 < 2^{521}$ fits in 521 bits (66 bytes = 528 bits, leaving
7 spare bits in byte 0), Roasbeef's `libp521/v4` `packed66` format encodes a full
`(x, y)` point in exactly **66 bytes**:

- Bit 7 of byte 0 (`0x80`): `y & 1` (parity of canonical `y`)
- Bits 6..1 of byte 0 (`0x7e`): **strictly 0** (6 reserved zero bits; any nonzero
  bit is rejected on parse)
- Bit 0 of byte 0 + bytes 1..65: canonical 521-bit big-endian `x < p`

Unlike `secp256k1` (where `x = 0` is not on the curve), `(0, ±sqrt(b))` **is** a
valid point on NIST P-521 (`0x00^66` and `0x80 || 0x00^65`), while `y = 0` is
never on the curve. All parsers, serializers, internal loaders, and modules
handle `x = 0` points faithfully and reject zero-initialized structs and
non-canonical encodings.

SEC1 67-byte compressed (`0x02`/`0x03`) and 133-byte uncompressed (`0x04`) /
hybrid (`0x06`/`0x07`) encodings are also supported for full interoperability
with Wycheproof, X.509, and RFC 6979.

## Public Headers & Modules

All 10 public C89/C++ headers live in `p521/include/`:

| Header | Contents |
|---|---|
| `secp521r1.h` | Contexts, callbacks, `selftest`, `packed66`/SEC1 keys & tweaks, RFC 6979 SHA-512 ECDSA (strict DER including long-form `0x30 0x81 <L>`, low-s), `sha512`, `tagged_shake256` |
| `secp521r1_preallocated.h` | Caller-managed context memory (`context_preallocated_*`) |
| `secp521r1_ecdh.h` | Constant-time ECDH (default SHAKE256, SHA-512, raw 66B X) |
| `secp521r1_recovery.h` | Recoverable ECDSA signatures (`recid` 0..3) |
| `secp521r1_extrakeys.h` | Full `(x, y)` keypairs & additive tweaking |
| `secp521r1_hd.h` | Roasbeef `libp521/v4` HD derivation (64B chaincode, 146B extended keys, `hd/id`; see [doc/hd.md](doc/hd.md)) |
| `secp521r1_schnorrsig.h` | Roasbeef `libp521/v4` `packed66` Schnorr (2D Antipa fast verify) & Adaptor signatures (`presign`/`preverify`/`adapt`/`extract`) |
| `secp521r1_musig.h` | Roasbeef `libp521/v4` MuSig2 (bound/preprocessed/early nonces with context binding, additive tweaking, optional adaptor, best-effort `secnonce` scrubbing — **NEVER copy**; see [doc/musig.md](doc/musig.md)) |
| `secp521r1_silentpayments.h` | BIP 352-style Silent Payments over full `(x, y)` `packed66` keys (see [doc/silentpayments.md](doc/silentpayments.md)) |
| `secp521r1_ellsq.h` | 132-byte computationally indistinguishable ElligatorSquared over RFC 9380 Simplified SWU ($Z = -4$) & constant-time `ellsq_xdh` (see [doc/ellsq.md](doc/ellsq.md)) |

## Security Highlights

- **Full 256-bit hash security:** Uses FIPS 202 **SHAKE256** (`libp521/v4`
  length-framed domain separation) and FIPS 180-4 **SHA-512** (ECDSA & RFC 6979),
  avoiding the 128-bit collision ceiling of SHA-256.
- **Constant-time secret paths:** `9×58` (`uint128`) and `21×25` (`uint64`)
  Mersenne fields, Bernstein–Yang `modinv64`/`modinv32` (`9×62` / `18×30`,
  with machine-checked `b = 521` termination bounds in
  [doc/safegcd_p521.md](doc/safegcd_p521.md)),
  constant-time scalar arithmetic, Brier–Joye unified $a = -3$ group addition,
  blinded signed-digit `11×6×8` comb (`ecmult_gen`), and Hamburg 5-bit signed-digit
  `ecmult_const`, verified under Valgrind `ctime_tests`.
- **Zero floating-point / strict C89:** Compiles cleanly with `-std=c89
  -pedantic-errors -mgeneral-regs-only -Wall -Wextra -Werror`.
- **Explicit stack scrubbing:** Secret temporaries and one-shot MuSig2
  `secnonce` structs are wiped via `secp256k1_memclear_explicit`.

## Build, Test & Benchmark

```sh
cd p521
make check                    # core, Wycheproof (542+662), RFC 6979, Roasbeef (57), exhaustive, link, exports
make check-exhaustive-orders  # true EXHAUSTIVE_TEST_ORDER={7,17,61} on genuine a=-3 curves over F_(2^521-1)
make check-fuzz               # standalone ASan/UBSan fuzzer (4000 inputs across all 8 harnesses)
make check-ctime              # Valgrind constant-time checks across core + all 8 modules
make bench                    # run tests, then apples-to-apples verify_bench & fe_bench vs libsecp256k1
bash ci/check_repro.sh        # verify SHA-256 vectors + bit-for-bit generator & table reproducibility
```

See [BENCHMARKING.md](BENCHMARKING.md) for performance details and
[doc/GCP_SETUP.md](doc/GCP_SETUP.md) for ephemeral GCP Spot CI setup.

## Embedded & Low-Stack Targets

`libsecp521r1` requires zero heap allocation across all cryptographic operations
(and zero heap allocation at context creation when using the
`secp521r1_context_preallocated_*` API).

The table below reports **per-function compiled stack frames** (`gcc -O2
-Wstack-usage` on x86-64) for both the 64-bit `9×58` and portable 32-bit
`21×25` (`-DUSE_FORCE_WIDEMUL_INT64`) field backends, alongside estimated
**peak call-chain stack depth** (including callees):

| Function / Call Chain | `9×58` (`W_A=6`) | `9×58` (`W_A=4`) | `21×25` (`W_A=6`) | `21×25` (`W_A=4`) |
|---|---:|---:|---:|---:|
| `p521_ecmult_verify_antipa` (frame) | `9.7 KB` | `4.9 KB`* | `10.9 KB` | `5.3 KB`* |
| `p521_ecmult` (frame) | `5.7 KB` | `3.0 KB` | `6.3 KB` | `3.2 KB` |
| `p521_ecmult_const` (frame) | `4.4 KB` | `4.4 KB` | `5.0 KB` | `5.0 KB` |
| `p521_ecmult_multi_simple_var` (frame) | `1.2 KB` | `1.2 KB` | `1.1 KB` | `1.1 KB` |
| **Peak chain: Schnorr verify** (`verify` → `antipa` → `coz`) | `~12.6 KB` | `~6.2 KB` | `~14.0 KB` | `~6.8 KB` |
| **Peak chain: MuSig2 keyagg** (`pubkey_agg` → `simple_var` → `ecmult`) | `~8.4 KB` | `~5.7 KB` | `~8.9 KB` | `~5.9 KB` |
| **Peak chain: ECDSA verify / recover** | `~7.3 KB` | `~4.6 KB` | `~8.1 KB` | `~5.0 KB` |

<sub>*At `-DP521_WINDOW_A=4`, GCC inlines `p521_ecmult_verify_antipa` into `p521_schnorr_verify_equation` (4.9 KB / 5.3 KB combined frame). `secp521r1_musig_pubkey_agg` passes `scratch = NULL` to `p521_ecmult_multi_var` (matching upstream `libsecp256k1`), using `p521_ecmult_multi_simple_var`. CI enforces `-Wframe-larger-than=6144` on `-DP521_WINDOW_A=4` (`9×58` and `21×25`) and `-Wframe-larger-than=5120` on `-DP521_WINDOW_A=2`.</sub>

For constrained MCUs and hardware wallets (e.g., 16 KB thread stacks and tight
flash budgets), compile with `-DP521_WINDOW_A=4` (valid range `2..6`; `2` cuts
`p521_ecmult` to `2.3 KB`). To also shrink the precomputed verification `G`
table in flash without modifying tracked sources, pass `ECMULT_WINDOW_SIZE`
directly to `make` (any non-default window automatically generates its matching
table into `$(B)/precomputed_ecmult.c`):

```sh
make -C p521 B=build-emb ECMULT_WINDOW_SIZE=4 CFLAGS="-O2 -DP521_WINDOW_A=4" check
```

> **Note:** `make precompute` regenerates the tracked `src/precomputed_ecmult*.c`
> only at the default `ECMULT_WINDOW_SIZE=13`; for non-default windows it writes
> only to `$(B)/precomputed_ecmult.c` so tracked sources remain untouched. When
> linking `precomputed_ecmult.o` manually outside `Makefile`, pass the same
> `-DECMULT_WINDOW_SIZE=<w>` to both `precompute_ecmult` and every translation
> unit (`./build/precompute_ecmult /path/to/table.c`).

## Credits & Acknowledgments

This library builds directly on the specifications, implementations, and research
of many contributors in the Bitcoin and cryptography communities:

- **Bitcoin Core `libsecp256k1` contributors ([`bitcoin-core/secp256k1`](https://github.com/bitcoin-core/secp256k1)):**
  Upstream library architecture, API design, constant-time testing framework,
  SafeGCD `modinv64`/`modinv32` (Pieter Wuille, Peter Dettman), signed-digit
  comb `ecmult_gen`, extrakeys/MuSig2/Silent Payments/ElligatorSwift modules,
  and verification infrastructure.
- **Olaoluwa Osuntokun (`Roasbeef`, [`Roasbeef/libp521`](https://github.com/Roasbeef/libp521)):**
  The `libp521/v4` `packed66` specification — 66-byte full-`(x, y)` public-key
  encoding with 6 reserved zero bits and `y`-parity, length-framed SHAKE256
  domain separation, HD derivation, Schnorr & Adaptor signatures, MuSig2
  protocol & nonce modes, and the 57 vendored cross-implementation test vectors
  (`Roasbeef/libp521@848ce8e4`).
- **Jeff Gardner (`erskingardner`, [`erskingardner/p521-schnorr`](https://github.com/erskingardner/p521-schnorr)):**
  P-521 Schnorr verification optimization techniques and benchmarking baselines
  we studied and adapted here — in particular combining 2D Antipa Half-GCD
  verification with `madd-2007-bl` mixed addition, Co-Z `DBLU`/`ZADDU`
  odd-multiples table construction, and single batched Montgomery inversion.
- **`rbitcoin-org/libbkcurves` ([`rbitcoin-org/libbkcurves`](https://github.com/rbitcoin-org/libbkcurves)):**
  Shared dual-tree fork architecture, `UPSTREAM.md` blob-hash synchronization
  enforcement, true `EXHAUSTIVE_TEST_ORDER` methodology, and ephemeral GCP Spot
  runner CI infrastructure.
- **Foundational cryptography, standards & test suites:**
  - Antipa, Brown, Gallant, Lambert, Struik, Vanstone (2005) — *Accelerated
    Verification of ECDSA Signatures* (2D Half-GCD verification)
  - Meloni (2007) — *New Point Addition Formulae for ECC Applications* (Co-Z
    `DBLU`/`ZADDU`)
  - Brier & Joye (2002) — *Weierstrass Elliptic Curves and Side-Channel
    Attacks* (unified $a = -3$ addition)
  - Bernstein & Yang (2019) — *Fast constant-time gcd computation and modular
    inversion* (SafeGCD); Pieter Wuille's [`sipa/safegcd-bounds`](https://github.com/sipa/safegcd-bounds)
    invariant convex-hull half-delta termination proof methodology
  - Mike Hamburg (2012) — signed-digit comb and constant-time scalar
    multiplication
  - Mehdi Tibouchi (2014) — *Elligator Squared* (`ePrint 2014/043`)
  - IETF RFC 6979, IETF RFC 9380 (§6.6.2 / §8.4 Simplified SWU for P-521),
    BIP 327 (MuSig2), BIP 352 (Silent Payments), BIP 324 (v2 P2P transport)
  - Google Project Wycheproof — P-521 ECDSA SHA-512 and ECDH test vectors

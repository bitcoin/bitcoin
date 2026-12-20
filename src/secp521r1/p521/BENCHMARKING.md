# Benchmarking libsecp521r1

This compares `secp521r1` (NIST P-521) Schnorr (`libp521/v4` `packed66`) and
ECDSA signature verification against BIP 340 verification in upstream
`libsecp256k1`. Both are built from this repository with the same compiler,
flags, and timing harness.

## What you need

- A C89 compiler: gcc, clang, or MSVC.
  - On 64-bit gcc/clang, `libsecp521r1` uses `__int128` (`9×58` Mersenne limbs
    for $p = 2^{521} - 1$).
  - On 64-bit MSVC (`x64`), it uses upstream's `SECP256K1_INT128_STRUCT`
    (`_umul128`).
  - On 32-bit targets (or when forced with `-DUSE_FORCE_WIDEMUL_INT64`), it
    falls back to the portable 32-bit path (`21×25` Mersenne limbs).
- GNU `make` (`gmake` on the BSDs) and `git` on Unix-like systems. Python is
  not needed for building or running benchmarks.

It is tested on Linux x86-64 (gcc + clang + Valgrind `ctime_tests`), Linux
ARM64, Apple Silicon macOS, Linux 32-bit fallback (`INT64`), and Windows MSVC
(x64 `INT128_STRUCT` and 32-bit `INT64`) by the `p521 bench` GitHub Actions
workflow.

## Run it

```sh
git clone https://github.com/rbitcoin-org/libsecp521r1.git
cd libsecp521r1/p521
./bench.sh
```

The script builds the library, runs the full C test suite (`make check-tests`,
aborting without printing timings if any check fails), runs `verify_bench` and
`fe_bench`, and prints a full report (CPU, OS, compiler, flags, commit, timings)
to stdout (pipe through `tee bench-results-$(hostname).txt` to save a copy).

## Reading the output

Representative `-O3` x86-64 result (`field_9x58` vs upstream `libsecp256k1`
with `USE_ASM_X86_64` and `ECMULT_WINDOW_SIZE=15`):

```
                        key parse     verify parse+verify    ratio   weight
secp256k1 (BIP 340)          3.56      23.32        27.23     1.00       50
secp521r1 (Schnorr)          9.47     120.83       132.58     4.87      243
secp521r1 (ECDSA)            9.40     159.73       169.88     6.24      312

field                                   mul      sqr    inv_var       sqrt   (ns)
secp256k1 upstream field_5x52         13.30    13.40      917.0     3384.5
secp521r1 field_9x58                  30.22    19.97     2167.4     9620.4
```

- **key parse**: decoding a `packed66` public key (includes a 519-squaring
  square root $a^{2^{519}} \bmod (2^{521}-1)$).
- **verify**: verifying a signature against a key that is already parsed.
- **parse+verify**: combined cost per signature check (microseconds).
- **ratio**: `parse+verify` relative to `secp256k1` BIP 340.
- **weight**: `50 × ratio` (equivalent Bitcoin script sigops weight).

## Key P-521 Optimizations

Several of the P-521 verification optimizations below (notably combining 2D
Antipa Half-GCD verification with Co-Z `DBLU`/`ZADDU` odd-multiples tables,
`madd-2007-bl` mixed addition, and single batched Montgomery inversion) were
inspired by and adapted from Jeff Gardner's
[`erskingardner/p521-schnorr`](https://github.com/erskingardner/p521-schnorr)
work alongside upstream `bitcoin-core/secp256k1` and Roasbeef's
[`Roasbeef/libp521`](https://github.com/Roasbeef/libp521) `packed66` format.

1. **Mersenne $p = 2^{521} - 1$ field arithmetic (`9×58` / `21×25`):**
   Wraparound reduction shifts by `1` bit (`2^522 ≡ 2 (mod p)`), making
   squaring `1.5×` faster than multiplication (`19.97 ns` vs `30.22 ns`) and
   square root purely 519 squarings with zero multiplications.
2. **2D Antipa Half-GCD verification (`p521_scalar_half_gcd`):**
   Rewrites $R + eP - sG = \mathcal{O}$ into $vR \pm uP + (-vs)G = \mathcal{O}$
   with $|u|, v < 2^{261}$, cutting Jacobian doublings from 521 to **≤ 261**.
3. **2-half precomputed generator tables (`p521_pre_g`, `p521_pre_g_261`):**
   Splits the 521-bit generator scalar $w = w_0 + 2^{261} w_1$ with default
   `ECMULT_WINDOW_SIZE=13` (`590 KB` `.rodata` — smaller than upstream
   `libsecp256k1`'s `1,050 KB` `W=15` table).
4. **Curve $a = -3$ Jacobian doubling (`3M + 5S`) + `madd-2007-bl` (`7M + 4S`)
   mixed addition:** Exploits P-521's $a = -3$ and $Z_2 = 1$ directly.
5. **Affine Co-Z `DBLU` (`3M + 3S`) + Meloni Co-Z `ZADDU` (`4M + 2S`) odd
   multiples tables + single batched Montgomery `fe_inv_var`:** Builds both
   `pre_R` and `pre_P` (`WINDOW_A = 6`, 16 odd multiples each) with a single
   field inversion per signature verification.

## Doing it by hand

```sh
make check                      # full test suite + header/export/sync checks
make check-exhaustive-orders    # true EXHAUSTIVE_TEST_ORDER=7, 17, 61 (-DVERIFY)
make check-fuzz                 # ASan/UBSan standalone fuzzing (8 harnesses)
make bench                      # tests, then verify_bench and fe_bench
make bench CC=clang CFLAGS=-O3  # alternate compiler/flags (run `make clean` first)
./build/verify_bench 100 9      # more iterations and rounds
```

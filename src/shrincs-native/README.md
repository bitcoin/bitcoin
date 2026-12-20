# shrincs-native

High-speed native x86-64 and ARM64 signature verifier for [SHRINCS](https://github.com/SHRINCS/shrincs-bip) (draft BIP PR #2407) with a zero-dependency C11 interface and runtime CPU dispatch.

Verifies a first stateful SHRINCS signature (548 B) in **1.73 us** (**~578k sig/s**) and a stateless fallback signature (5,777 B) in **11.98 us** (**~83.5k sig/s**) on a single quiet Zen 5 core with AVX-512 and SHA-NI (`make bench`, same signature repeated). On the same quiet core, `libsecp256k1` BIP-340 Schnorr takes **21.8 us** (45.9k sig/s) and `jonasnick/shrincs-bench` takes **8.12 us** stateful / **52.63 us** stateless (~4.7x / ~4.4x slower).

On this Zen 5 core, only the AVX-512 backend verifies stateless signatures faster than Schnorr. On an Apple M4, the ARM64 SHA-256 backend verifies a repeated first stateful signature in **3.54 us** (283k sig/s) and a repeated stateless fallback in **23.18 us** (43.1k sig/s); see [ARM64 benchmarks](BENCHMARKS.md#arm64-on-apple-m4) for details.

> Experimental research code targeting the `SHRINCS/shrincs-bip` draft specification. Unaudited; do not use in production.

## Benchmarks

Unless noted otherwise, all rows below were compiled from source and measured on the same pinned quiet **AMD Ryzen 9 9950X3D2 (Zen 5) Core 2** (`< 3.5%` host CPU busy, GCC 14.2.0, `CLOCK_MONOTONIC_RAW`, 200 samples per vector for `shrincs-native`). Multipliers (`vs avx512+shani`) show how many times faster `shrincs-native` (`avx512+shani`) is than each same-CPU row (`row / 11.98 us` stateless, `row / 1.73 us` stateful). See [BENCHMARKS.md](BENCHMARKS.md) for all counter sizes (`q=0..255`), Apple M4 tables, methodology, and optimization history.

### Stateless (5,777 B)

| Implementation | Backend | Latency (Throughput) | vs `avx512+shani` |
|---|---|---:|---:|
| **`shrincs-native` (`avx512+shani`)** | 16-way AVX-512 + SHA-NI ASM | **11.98 us** (83.5k/s) | **1.00x** |
| `bitcoin-core/secp256k1` (`ecdsa_verify`) [1] | x86-64 ASM (71-72 B) | 21.5 us (46.5k/s) | **1.80x** |
| `bitcoin-core/secp256k1` (`schnorrsig_verify`) [1] | x86-64 ASM (64 B) | 21.8 us (45.9k/s) | **1.82x** |
| **`shrincs-native` (`shani`)** | 2-way SHA-NI ASM (no AVX) | 28.50 us (35.1k/s) | 2.38x |
| [`jonasnick/shrincs-bench`](https://github.com/jonasnick/shrincs-bench) [2] | 8-lane C++ + SHA-NI | 52.63 us (19.0k/s) | **4.39x** |
| **`shrincs-native` (`avx2`)** | 8-way AVX2 ASM (no SHA-NI) | 54.70 us (18.3k/s) | 4.57x |
| [`jonasnick/shrincs-bench`](https://github.com/jonasnick/shrincs-bench) [2] | 1-way C++ + SHA-NI | 67.49 us (14.8k/s) | **5.64x** |
| [`21Fruits/shrincs-c`](https://github.com/21Fruits/shrincs-c) | Portable C (`-O3 -march=native`) | 254.92 us (3.9k/s) | **21.3x** |
| **`shrincs-native` (`scalar`)** | Portable C11 | 255.68 us (3.9k/s) | 21.3x |
| **`shrincs-native` (`arm-sha256`)** [3] | ARMv8 SHA-256 (Apple M4) | 23.18 us (43.1k/s) | -- |
| [`AppliedPQC/shrincs-rs`](https://github.com/AppliedPQC/shrincs-rs) [4] | Rust portable (Xeon vCPU) | ~1,100 us | -- |

### Stateful (`q=0`, 548 B)

| Implementation | Backend | Latency (Throughput) | vs `avx512+shani` |
|---|---|---:|---:|
| **`shrincs-native` (`avx512+shani`)** | 16-way AVX-512 + SHA-NI ASM | **1.73 us** (578k/s) | **1.00x** |
| **`shrincs-native` (`shani`)** | 2-way SHA-NI ASM (no AVX) | 4.30 us (233k/s) | 2.49x |
| **`shrincs-native` (`avx2`)** | 8-way AVX2 ASM (no SHA-NI) | 8.10 us (123k/s) | 4.69x |
| [`jonasnick/shrincs-bench`](https://github.com/jonasnick/shrincs-bench) [2] | 8-lane C++ + SHA-NI | 8.12 us (123k/s) | **4.70x** |
| [`jonasnick/shrincs-bench`](https://github.com/jonasnick/shrincs-bench) [2] | 1-way C++ + SHA-NI | 10.99 us (91k/s) | **6.36x** |
| `bitcoin-core/secp256k1` (`ecdsa_verify`) [1] | x86-64 ASM (71-72 B) | 21.5 us (46.5k/s) | **12.4x** |
| `bitcoin-core/secp256k1` (`schnorrsig_verify`) [1] | x86-64 ASM (64 B) | 21.8 us (45.9k/s) | **12.6x** |
| [`21Fruits/shrincs-c`](https://github.com/21Fruits/shrincs-c) | Portable C (`-O3 -march=native`) | 38.86 us (25.7k/s) | **22.5x** |
| **`shrincs-native` (`scalar`)** | Portable C11 | 39.12 us (25.6k/s) | 22.6x |
| [`SHRINCS/libshrincs`](https://github.com/SHRINCS/libshrincs) [5] | Rocq/VST verified C | 69.43 us (14.4k/s) | -- |
| **`shrincs-native` (`arm-sha256`)** [3] | ARMv8 SHA-256 (Apple M4) | 3.54 us (283k/s) | -- |
| [`AppliedPQC/shrincs-rs`](https://github.com/AppliedPQC/shrincs-rs) [4] | Rust portable (Xeon vCPU) | ~180 us | -- |

Notes:

1. `bitcoin-core/secp256k1` `bench`: raw verifications per second (SHRINCS signatures are 8.6x-90x larger than 64 B BIP-340 Schnorr), timed without x-only pubkey parsing (+1.2 us) and without batch verification.
2. `jonasnick/shrincs-bench` (`g++ -O2 -march=native`) rotates 16-64 distinct signatures from an earlier draft revision; all other Zen 5 rows repeat a single vector (`make bench` `p10`: 11.96 / 1.73 us; distinct signatures are ~5-10% slower).
3. Different CPU: Apple M4, unpinned macOS (M4 `scalar`: 243.3 us stateless / 35.5 us stateful). No cross-CPU multiplier shown.
4. Different CPU: reported in the `AppliedPQC/shrincs-rs` README on a shared Xeon vCPU.
5. `SHRINCS/libshrincs` (`-O3 -march=native`) verifies a WOTS+C leaf only, not a full SHRINCS signature (no stateless mode).

Stateful cost grows with the signature counter `q`: for `avx512+shani`, `sf_bxmss_d5` (612 B) takes **1.93 us** (519k/s), `sf_uxmss_q100` (2,155 B) takes **4.11 us** (243k/s), and `sf_uxmss_q255` (4,619 B) takes **7.82 us** (128k/s).

## Architecture

### ARM64

On ARM64, the build compiles [the shared C verifier](src/shrincs_generic.c) once with scalar SHA-256 and once with [Arm SHA-256 intrinsics](src/sha256_arm.h). The accelerated backend also uses [Arm assembly](src/asm/sha256_arm.S) for WOTS chains and the stateful FXMSS authentication path. It computes the first four SHA-256 rounds once per WOTS key and keeps the current FXMSS node in registers between levels. The scalar backend and CPU detection code remain independent of the SHA-2 extension.

On Linux, `auto` checks `HWCAP_SHA2`. On Apple Silicon it checks `hw.optional.arm.FEAT_SHA256`. If the OS cannot confirm support, `auto` uses `scalar`. Requesting an unavailable backend explicitly returns `-1` from `shrincs_verify_with_backend()`.

### x86-64

- **Zero-spill 32-ZMM 16-way SHA-256 with `AHEAD12` scheduling (`src/asm/sha256_avx512.S`):** All 8 state words and 16 message-schedule words stay register-resident, computing `W[r+12]` during round `r` so rounds `4..15` absorb `W[16..27]` in idle shift-pipe slots, rounds `52..63` run pure `RND`-only with zero schedule contention, and shared `.Lrounds20_63_avx512` keeps `sha256_avx512.o` at 15.2 KiB (100% L1i + Op-Cache resident).
- **Fused VBMI2 bucket sort + zero-GPR-crossing WOTS-LPT + fused `tail+T+XMSS/FXMSS` (`src/asm/sha256_shani.S`):** Sorts 32 (WOTS+C) or 35 (WOTS-TW) chains branchlessly via `vpcmpeqb` + `vpcompressb`, bulk-bswaps `sig_chains` and uses memory-broadcast table lookups (`vpbroadcastd {%k1}`) + `vphminposuw` for zero GPR-to-ZMM crossings on refills, and hands the final `<= 7` stragglers into a single uninterrupted SHA-NI call (`sha256_tail_T_and_xmss_shani` / `sha256_tail_T_and_fxmss_shani`) that keeps `T` state live in registers across `T||WOTS` overlap straight into the Merkle path.
- **Algebraic-split `sha256msg2` SHA-NI pipeline (`src/asm/sha256_shani.S`):** Exploits the exact linearity of `sha256msg2` in lane 3 (`((x3 + y0) + s1(res1)) == ((x3 + s1(res1)) + y0) mod 2^32`) to move `psrldq $4` off the critical path and defer lane-3 addition after `sha256msg2`, cutting single-stream chained SHA-NI latency by ~2.2 ns/block (-9%) on Zen 5.
- **Super-pipelined prologues & Merkle paths:** Overlaps `pk_seed` midstate with `H_msg` block 0, overlaps `outer block 0` rounds `0..7` (`R || pk_seed`) inside `inner`'s final block, overlaps next-level FXMSS/XMSS rounds `0..3` inside rounds `48..51`, and uses direct `st0/st1 -> MSG1..3` shuffles with branchless `pblendvb` traversal.
- **Zero-gather 10-way FORS verifier:** Evaluates all 14 FORS levels in one assembly call using in-lane 4x4 transposes, opmask (`%k1`) left/right swaps, and pruned `W14=0`/`W15=944` message schedules.
- **Runtime CPUID dispatch (`src/shrincs_dispatch.c`):** Automatically selects `avx512+shani` (AVX-512F/DQ/BW/VL/VBMI2 + SHA-NI), `shani`, `avx2`, or portable `scalar`.

## Build, Test & Benchmark

Build on Linux x86-64, Linux ARM64 or Apple Silicon macOS. The Makefile selects objects from the compiler target. Use a clean build when switching targets.

```sh
make all
make test    # 591 checks per supported backend, including auto
make bench   # latency and throughput with repeated signatures
```

On ARM64 with SHA-256, `make test` also compares the assembly with scalar C across 4,096 WOTS and 4,096 FXMSS cases. To check that automatic dispatch selected hardware SHA-256 and compare it with scalar C, run the commands below. On a CPU without SHA-256, use `scalar` as the expected backend and skip the accelerated benchmark.

```sh
./build/test_verify tests/vectors.bin arm-sha256
./build/bench_verify --backend arm-sha256 --samples 200
./build/bench_verify --backend scalar --samples 200
```

Linux tries to pin the benchmark to core 2 by default. The benchmark reports `Unpinned` on macOS or if affinity fails. Only x86-64 reports timestamp counter values. To select an x86-64 backend and core on Linux, run

```sh
./build/bench_verify --backend avx512 --core 2 --samples 200
./build/bench_verify --backend shani  --core 2 --samples 200
```

Test vectors (`tests/vectors.bin`) cover all 6 official `SHRINCS/shrincs-bip` vectors (fingerprint `d63891b6...`), edge cases (empty message, 255 B context, 4 KiB message, balanced trees, depth 255), and 570 negative tamper, truncation, oversize, and bounds tests. `make vectors` regenerates them from the reference implementation, which must first be cloned into `ref/shrincs-bip` and have its official vectors generated (`make vectors` in that directory).

The test binary checks that unsupported backends return `-1`. For additional x86-64 coverage under `qemu-user`, the non-AVX-512 paths pass under `-cpu Haswell` (`avx2`), `-cpu Denverton` (`shani` without AVX or BMI2) and `-cpu EPYC-Rome` (`shani`):

```sh
qemu-x86_64 -cpu Haswell ./build/test_verify tests/vectors.bin
```

Builds with GCC 13+ and Clang 18+. `EXTRA_CFLAGS` is appended to every compile, e.g. `make EXTRA_CFLAGS="-O1 -g -fsanitize=address,undefined" test`.

### Continuous integration

`.github/workflows/ci.yml` runs on every push to `master` and on pull requests:

| Job | What it checks |
|---|---|
| `build` | `make all`, `make test` and a benchmark smoke run with GCC 13, GCC 14 and Clang 18; non-executable stack |
| `asan+ubsan` | the test suite under AddressSanitizer and UBSan (GCC 14, Clang 18) |
| `qemu` | the test suite on emulated Nehalem (`scalar`), Haswell (`avx2`), Denverton and EPYC-Rome (`shani`), asserting the backend dispatch picks |
| `sde` | the test suite under Intel SDE on Ice Lake (`avx512+shani`) and Skylake-X (AVX-512 without VBMI2 or SHA-NI, must fall back to `avx2`) |
| `vectors` | `make vectors` against a pinned `SHRINCS/shrincs-bip` commit reproduces the committed `tests/vectors.bin` byte for byte |

Hosted runners do not all have AVX-512, so the `sde` job is what guarantees coverage of the fastest backend.

## C API

```c
#include "shrincs_verify.h"

int ok = shrincs_verify(
    msg, msg_len,
    sig, sig_len,
    ctx, ctx_len,
    pubkey, SHRINCS_PUBKEY_SIZE /* 48 bytes */
);
```

Link against `build/libshrincs_verify.a`. Explicit backend selection and introspection are available via `shrincs_verify_with_backend()`, `shrincs_active_backend()`, `shrincs_backend_supported()`, and `shrincs_backend_name()` in `include/shrincs_verify.h`.

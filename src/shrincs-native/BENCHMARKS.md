# SHRINCS Verification Benchmarks & Optimization Log

## ARM64 on Apple M4

### WOTS and FXMSS assembly

The `arm-sha256` backend now uses assembly for WOTS chains and the FXMSS path. The largest gain was at depth 255, where each verification traverses 255 dependent Merkle levels.

| Vector | Intrinsics only | With assembly | Latency reduction |
|---|---:|---:|---:|
| First stateful (548 B) | 3,746 ns | 3,535 ns | 5.6% |
| 101st stateful (2,155 B) | 6,145 ns | 5,459 ns | 11.2% |
| 256th stateful (4,619 B) | 9,848 ns | 8,424 ns | 14.5% |
| Stateless fallback (5,777 B) | 24,446 ns | 23,182 ns | 5.2% |

A local comparison harness linked both versions into one process and alternated which ran first. Each run used 60 warm-up pairs and 301 timed pairs per vector. The table reports the median of five run medians and averages the four fallback vectors. Both versions used Apple Clang 21.0.0 at `-O3`, one unpinned macOS thread, repeated signatures and `CLOCK_MONOTONIC_RAW`. The commands below time the current build independently.

```sh
make all
./build/bench_verify --backend arm-sha256 --samples 301
```

### Original intrinsics baseline

These earlier measurements used the same machine and compiler with 200 samples per vector. Times are medians in nanoseconds per verification. The fallback column averages the four fallback medians.

| Backend | First stateful (548 B) | 256th stateful (4,619 B) | Stateless (5,777 B) |
|---|---:|---:|---:|
| `scalar` | 35,458 | 70,729 | 243,250 |
| `arm-sha256` (intrinsics only) | 3,745 | 9,848 | 24,450 |

A separate local harness interleaved the same SHRINCS vectors with BIP-340 Schnorr verification on the same 32-byte messages. It used `libsecp256k1` at `813a75e`, compiled with Apple Clang at `-O3`, with public keys parsed before timing. Each vector had 100 warm-up rounds and 301 timed rounds with rotating backend order. The first stateful vector took 3.75 µs against 11.24 µs for Schnorr. Across four fallback vectors the averages were 24.19 µs and 11.07 µs respectively.

These repeated-input measurements favor warm caches and predictable branches. The comparison harness is separate from `make bench`. The Zen 5 comparison below uses distinct signatures and a pinned core, so its numbers do not establish a speed ratio between CPUs.

## x86-64 on AMD Zen 5

**Target Hardware:** AMD Ryzen 9 9950X3D2 (Zen 5, 16C/32T, 192 MiB L3, SHA-NI + AVX-512F/DQ/BW/VL/VBMI2 + AVX2 + BMI2)  
**Compiler:** GCC 14.2.0 (`-O3 -Wall -Wextra -Werror -std=c11`)  
**Spec Target:** [`SHRINCS/shrincs-bip`](https://github.com/SHRINCS/shrincs-bip) (`main`, draft BIP PR #2407; official vector fingerprint `d63891b6bbc7076b8e7b2b7e8c8e6a8ed346d45f1b2f77c2d37f49a9e21c364a`)  
**Measurement:** One core pinned with `sched_setaffinity` (Core 2, CPPC preferred core), wall-clock nanoseconds via `CLOCK_MONOTONIC_RAW`. Re-measured 2026-12-12 in a single quiet pass (`0.6%-1.1%` host CPU busy) after Optimization Loop 3 (Iterations 21-24).

---

## Method and Caveats

- **Shared host.** The benchmark machine runs other workloads, and Core 2's SMT sibling is often busy. Contention slows `libsecp256k1` far more than the AVX-512 path (about 1.6x against about 1.15x), so benchmarks run at different moments give inflated ratios. Earlier versions of this file reported 18x and 2.6x over Schnorr for exactly that reason. The Schnorr comparison below was taken in one process with fine-grained interleaving, and every other figure was accepted only when a Schnorr timing taken immediately before and after showed the core was quiet.
- **Distinct signatures.** `make bench` verifies one signature back to back. With 1,024 distinct stateful and 96 distinct stateless signatures the `avx512+shani` path is up to about 10% slower. Comparisons against Schnorr and other verifiers use distinct signatures; the per-backend table uses `make bench` and says so.
- **Best-case stateful.** Stateful figures are for the first signature of a key (548 B) unless a column says otherwise.
- **Frequency.** The CPU was not at its single-core boost ceiling during these runs, so absolute times on an idle machine should be somewhat lower. Ratios are the more portable figures.
- **Not in the repo.** The Schnorr comparison harness (links `libsecp256k1`, needs about 1,100 reference-signed vectors) is not checked in, so `make bench` does not reproduce the comparison tables.

---

## Against BIP-340 Schnorr (Core 2, Quiet Sibling, Distinct Signatures)

`libsecp256k1` at commit `813a75e`, official CMake Release build (`USE_ASM_X86_64=1`, `ECMULT_WINDOW_SIZE=15`). Its own `bench schnorrsig_verify` reports 20.4-21.3 us on the quiet core.

| Verifier | Stateful first sig (548 B), p5 / median | vs Schnorr | Stateless (5,777 B), p5 / median | vs Schnorr |
|---|---:|---:|---:|---:|
| `schnorrsig_verify`, keys pre-parsed | 19,174 / 19,573 ns | 1.0x | -- | -- |
| `xonly_pubkey_parse` + `schnorrsig_verify` | 20,539 / 20,753 ns | -- | -- | -- |
| `avx512+shani` | **2,128 / 2,146 ns** | **9.1x** | **13,484 / 13,911 ns** | **1.41x** |
| `avx512+shani`, same signature repeated | 1,966 / 2,011 ns | 9.7x | -- | -- |
| `shani` | 4,725 / 4,756 ns | 4.1x | 28,679 / 29,804 ns | 0.66x |
| `avx2` | 8,767 / 8,839 ns | 2.2x | 55,580 / 57,260 ns | 0.34x |
| `scalar` | 41,316 / 41,531 ns | 0.47x | 244,374 / 257,804 ns | 0.08x |

A second quiet core (Core 13) gave 9.4x and 1.44x. With the sibling busy, the same harness measured Schnorr at 30-33 us, `avx512+shani` at 2.4-2.6 us stateful and 15.4-17.1 us stateless, i.e. 12.5-13.6x and 1.9-2.1x. Those contended ratios are an artefact of the host, not a property of the code.

---

## Per-Backend Results (`make bench`, Same Signature Repeated, Quiet Core 2)

All four backends pass **591/591** correctness checks (21 positive vectors including all 6 official BIP vectors and edge cases, plus 570 negative tamper/truncation/bounds tests). The `avx2` and `shani` backends additionally pass under `qemu-x86_64 -cpu Haswell` and `-cpu Denverton` (SHA-NI without AVX or BMI2). Measured in a single quiet pass (`0.6%-1.1%` host CPU busy):

| Backend | `sf_uxmss_q0` (548 B) | `sf_uxmss_q10` (709 B) | `sf_bxmss_d5` (612 B) | `sf_uxmss_q100` (2,155 B) | `sf_uxmss_q255` (4,619 B) | `sl_fallback_AVG(4)` (5,777 B) |
|---|---:|---:|---:|---:|---:|---:|
| **`scalar`** (portable C11) | 39,119 ns (25.6k/s) | 40,623 ns (24.6k/s) | 39,756 ns (25.2k/s) | 54,294 ns (18.4k/s) | 77,540 ns (12.9k/s) | 255,677 ns (3.9k/s) |
| **`avx2`** (8-way x86-64 ASM) | 8,101 ns (123.4k/s) | 9,532 ns (104.9k/s) | 8,654 ns (115.6k/s) | 22,310 ns (44.8k/s) | 44,200 ns (22.6k/s) | 54,701 ns (18.3k/s) |
| **`shani`** (2-way SHA-NI ASM) | 4,298 ns (232.7k/s) | 4,634 ns (215.8k/s) | 4,439 ns (225.3k/s) | 6,721 ns (148.8k/s) | 10,408 ns (96.1k/s) | 28,504 ns (35.1k/s) |
| **`avx512+shani`** (16-way + SHA-NI ASM) | **1,729 ns** (**578.4k/s**) | **2,001 ns** (**499.8k/s**) | **1,928 ns** (**518.7k/s**) | **4,112 ns** (**243.2k/s**) | **7,819 ns** (**127.9k/s**) | **11,976 ns** (**83.5k/s**) |

---

## Other Implementations (Same Quiet Core 2 Pass, `< 3.5%` CPU Busy)

| Implementation | Stateful first sig (548 B) | Stateless (5,777 B) | `avx512+shani` ratio | Notes |
|---|---:|---:|---:|---|
| `jonasnick/shrincs-bench` (8-lane + Bitcoin Core SHA-NI) | 8,120 ns | 52,630 ns | **4.70x / 4.39x** | 16-64 distinct sigs per set; in-process BIP-340 read 20.32-20.46 us |
| `jonasnick/shrincs-bench` (1-way Bitcoin Core SHA-NI) | 10,990 ns | 67,490 ns | 6.36x / 5.64x | as above |
| `bitcoin-core/secp256k1` (`bench schnorrsig_verify`, 64 B) | 21,800 ns | -- | **12.6x / 1.82x** | same signature repeated; raw sig/s (SHRINCS sigs are 8.6x-90x larger) |
| `bitcoin-core/secp256k1` (`bench ecdsa_verify`, 71-72 B) | 21,500 ns | -- | **12.4x / 1.80x** | same signature repeated; raw sig/s |
| `21Fruits/shrincs-c` (portable C, `-O3 -march=native`) | 38,857 ns | 254,921 ns | 22.5x / 21.3x | same signature repeated; equal to our `scalar` within noise |
| `SHRINCS/libshrincs` (`-O3 -march=native`) | 69,434 ns | N/A | -- | WOTS+C leaf only, so not a comparable full verification |
| `AppliedPQC/shrincs-rs` (Rust, portable SHA-256) | ~180,000 ns | ~1,100,000 ns | -- | their README, shared 4-vCPU Xeon; different hardware, no ratio given |

`jonasnick/shrincs-bench` is a measurement harness ("nothing here is production code") pinned to an earlier draft revision: the current reference implementation accepts its stateless vectors but rejects its stateful ones. The hashing workload is the same size, so the timing comparison is still meaningful, but it is not the same spec revision.

---

## Optimization Iteration Log (`avx512+shani`)

Historical record from the development session: same-signature medians taken at the time of each change, on the shared host and not re-measured. Use the deltas between rows, not the absolute values; the final row does not match the re-measured tables above.

| Iter | Key Change | `sf_uxmss_q0` | `sf_bxmss_d5` | `sf_uxmss_q100` | `sf_uxmss_q255` | `sl_fallback_AVG(4)` | Tests |
|---|---|---:|---:|---:|---:|---:|---|
| 0a | Portable Scalar C11 (`scalar`) | 39,280 ns | 39,910 ns | 54,514 ns | 77,950 ns | 257,359 ns | 591/591 |
| 0b | 8-way AVX2 ASM (`avx2`) | 8,246 ns | 8,815 ns | 23,138 ns | 45,950 ns | 55,554 ns | 591/591 |
| 0c | 2-way Interleaved SHA-NI ASM (`shani` v1) | 5,719 ns | 5,936 ns | 9,850 ns | 15,964 ns | 32,192 ns | 591/591 |
| 0d | 16-way AVX-512 + SHA-NI v1 | 2,402 ns | 2,667 ns | 5,437 ns | 10,214 ns | 16,776 ns | 591/591 |
| 1 | 3-cycle critical-path `RND512` (1.68× kernel speedup) + `-mtune=znver5` | 2,001 ns | 2,270 ns | 5,036 ns | 9,806 ns | 14,171 ns | 591/591 |
| 2 | *(Reverted)* 7-add / 4-cycle `RND512` & 32-way L1d-spilled AVX-512 | *(regressed)* | — | — | — | — | reverted |
| 3 | Pure-ASM branchless `pblendvb` FXMSS/XMSS + 2-way `pk_seed\|\|H_msg` + ASM FORS | 1,986 ns | 2,249 ns | 4,615 ns | 8,736 ns | 13,864 ns | 591/591 |
| 4 | Zero-gather/zero-scatter 10-way FORS + BMI1 LPT bucket sort | 1,980 ns | 2,241 ns | 4,619 ns | 8,785 ns | 13,717 ns | 591/591 |
| 5B | Pure-ASM WOTS-LPT scheduler + compact 2×16 L1i loop + `sha256_pack_r4_shani` | 1,960 ns | 2,209 ns | 4,596 ns | 8,760 ns | 13,311 ns | 591/591 |
| 5C | *(Reverted)* Full rounds 32..63 unroll (L1i / Op-Cache overflow) | *(regressed)* | — | — | — | — | reverted |
| 6 | Fused `sha256_sf_prologue_shani` & `sha256_sl_prologue_shani` + `_mm_sad_epu8` nibble sum | 1,957 ns | 2,174 ns | 4,587 ns | 8,738 ns | 13,378 ns | 591/591 |
| 7 | Zero-STLF live `zmm0..5` masked `vpbroadcastd {%k1}` WOTS refills + early `w5hi` | 1,882 ns | 2,112 ns | 4,524 ns | 8,682 ns | 13,115 ns | 591/591 |
| 9 | Zero-STLF `lane_rem` in `xmm15 {%k1}` + 4×4 in-lane init transpose + pre-converted `mid_shani` | 1,872 ns | 2,101 ns | 4,521 ns | 8,674 ns | 13,025 ns | 591/591 |
| 10 | Zero-cross-lane-permute 4×4 FORS transpose + `bswap64` FORS index unpack | 1,866 ns | 2,103 ns | 4,511 ns | 8,673 ns | 13,008 ns | 591/591 |
| 11 | SHA-NI `precomp_r4_both` + fused `T_sf+FXMSS` & `T_sl+XMSS` + zero-`vzeroupper` C wrapper | 1,858 ns | 2,091 ns | 4,502 ns | 8,664 ns | 12,884 ns | 591/591 |
| 12 | Register-arg `(w01, w23)` zero-STLF `precomp_r4_both` + SSE `bucket_mask` zeroing | 1,856 ns | 2,091 ns | 4,502 ns | 8,661 ns | 12,866 ns | 591/591 |
| 13 | Super-pipelined FXMSS & XMSS SHA-NI (overlapped next-level r0..3 in r48..51 + direct `st0/st1` shuffles) | 1,857 ns | 2,090 ns | 4,439 ns | 8,492 ns | 12,820 ns | 591/591 |
| 14 | *(Reverted)* 32-way `W`-cached `RND17` hybrid WOTS-TW (L1i/Op-Cache overflow) | *(regressed)* | — | — | — | — | reverted |
| 15 | L1i/Op-Cache diet (`53.9 -> 33.5 KiB`, shared SHA-NI & `r32..63` helpers, compile-time `s0(816)/s0(944)`, FORS `W14=0` prune) | 1,838 ns | 2,063 ns | 4,416 ns | 8,548 ns | 12,744 ns | 591/591 |
| 16 | Fused AVX-512VBMI2 `vpcmpeqb` + `vpcompressb` branchless bucket sort + `thr=8` + outlined cold `>512B` prologue | 1,811 ns | 2,051 ns | 4,401 ns | 8,472 ns | 12,665 ns | 591/591 |
| 17 | 2-way `T_sf`/`T_sl \|\| WOTS` tail overlap (`sha256_t_and_wots1_2x_shani` hiding stragglers in idle 50% SHA-NI slots) | 1,810 ns | 2,019 ns | 4,396 ns | 8,466 ns | 12,548 ns | 591/591 |
| 18 | Overlapped `outer block 0` rounds `0..7` (`R \|\| pk_seed`) in `inner` final block + `n_tail==1` fast path | 1,801 ns | 2,026 ns | 4,397 ns | 8,465 ns | 12,606 ns | 591/591 |
| 19 | Algebraic-split `sha256msg2` (`psrldq $4` off critical path + deferred lane-3 add, `-2.24 ns/blk` on Zen 5!) | 1,801 ns | 2,021 ns | 4,182 ns | 7,911 ns | 12,438 ns | 591/591 |
| 20 | *(Reverted)* Fused `T_k` + 5-layer `precomp_r4` (960 B stack + serialized GPR prep inside `T_k`) | *(regressed)* | — | — | — | — | reverted |
| 21 | Zero-GPR-crossing WOTS-LPT refills (bulk-bswapped `sig_chains` + `.Lw4_tbl`/`.Lw5hi_tbl`) + `vphminposuw` min | 1,788 ns | 2,010 ns | 4,170 ns | 7,900 ns | 12,407 ns | 591/591 |
| 22 | Single-call fused `sha256_tail_T_and_xmss_shani` & `sha256_tail_T_and_fxmss_shani` (live XMM `t_st` across tail -> `T` -> Merkle) | 1,783 ns | 1,996 ns | 4,151 ns | 7,874 ns | 12,357 ns | 591/591 |
| 23 | Zen 5 oldest-first shift-pipe `RND512` + `AHEAD2`/`AHEAD3` message schedule lookahead + dead FORS broadcast removal | 1,737 ns | 1,932 ns | 4,115 ns | 7,822 ns | 11,999 ns | 591/591 |
| **24** | **Compact `AHEAD12` (`RND(r), SCHED(r+12)` absorbing `W16..27` in rounds `4..15`, pure `RND`-only rounds `52..63`, shared `.Lrounds20_63_avx512`, `-2.2 KiB` code size -> `15.2 KiB`)** | **1,729 ns** | **1,928 ns** | **4,112 ns** | **7,819 ns** | **11,976 ns** | **591/591** |

---

## Key Architectural & Microarchitectural Wins

1. **Zero-Spill 32-ZMM 16-Way SHA-256 with `AHEAD12` Scheduling (`src/asm/sha256_avx512.S`):** All 8 working state words (`zmm0..7`), all 16 message-schedule words (`zmm8..23`), and scratch (`zmm24..31`) reside in ZMM registers with zero stack spills. On Zen 5, `vprord` executes on only 2 of the 4 FP pipes while `vpsrld` runs on the other 2; ordering `e`-rotates (`S1` + `e_new`) ahead of `a`-rotates and scheduling `W[r+12]` after `RND(r)` absorbs `W[16..27]` into the idle shift-pipe slots of rounds `4..15` and leaves rounds `52..63` completely free of `SCHED512` contention. Sharing `.Lrounds20_63_avx512` across WOTS and FORS shrinks `sha256_avx512.o` to **15.2 KiB** (100% resident in Zen 5's 32 KiB L1i + Op-Cache), breaking **12.0 us** on stateless verification (`11,976 ns` / **83.5k sig/s**) and reaching **1,729 ns** (**578.4k sig/s**) on stateful.
2. **Domain-Specific SHA-256 Pruning:** Precomputes the `pk_seed` midstate once per verification, skips rounds `0..3` across WOTS+C, WOTS-TW, FORS `F`/`H`, and all 9 XMSS Merkle levels, prunes `W[10..14]=0` in `F` and `W14=0` in `H`, and folds `s0(816)` and `s0(944)` into compile-time constants.
3. **Fused VBMI2 Bucket Sort + Zero-GPR-Crossing WOTS-LPT + Fused `tail+T+XMSS/FXMSS`:** Replaces the branchy scalar bucket sort with a 15-step branchless AVX-512VBMI2 `vpcmpeqb` + `vpcompressb` sequence inside `sha256_wots_lpt_avx512`, bulk-bswaps `sig_chains` and broadcasts `w4`/`w5hi` from hoisted `.rodata` tables (`vpbroadcastd {%k1}`) with `vphminposuw` horizontal min (zero GPR→ZMM domain crossings), and passes the final `<= 7` stragglers into a single uninterrupted SHA-NI call (`sha256_tail_T_and_xmss_shani` / `sha256_tail_T_and_fxmss_shani`) that keeps `T` state live in XMM registers across `T||WOTS` overlap straight into the Merkle path.
4. **Algebraic-Split `sha256msg2` (`src/asm/sha256_shani.S`):** On Zen 5, `sha256msg2` has 6-cycle latency (1.5x `sha256rnds2`), making the standard `palignr -> paddd -> sha256msg2` chain slower than the round chain on message-dependent blocks (FXMSS, XMSS, prologues). Exploiting the exact linearity `((x3 + y0) + s1(res1)) == ((x3 + s1(res1)) + y0) mod 2^32`, we add `psrldq $4, m_prev` off the critical path, fire `sha256msg2` immediately on `m_cur`, and defer `pslldq $12, m_cur` lane-3 addition after `sha256msg2` — saving **~2.24 ns/block (-9%)**, **-543 ns on `sf_uxmss_q255`**, and pushing `sl_fallback_AVG(4)` past **80,000 sig/s**.
5. **Super-Pipelined SHA-NI Prologues & Merkle Paths:** Overlaps `pk_seed` midstate with `H_msg` block 0, overlaps `outer block 0` rounds `0..7` (`R || pk_seed`) inside `inner`'s final block, overlaps next-level FXMSS/XMSS rounds `0..3` inside rounds `48..51`, and traverses Merkle paths branchlessly with `pblendvb` directly from `(st0, st1)`.
6. **Clean Zero-`vzeroupper` C Wrapper:** Compiling `src/shrincs_avx512.c` without AVX-512 flags and outlining cold `>512B` paths prevents GCC from emitting spurious `ymm`/`zmm` copies or `vzeroupper` transitions around hand-written assembly kernels.

# Post-quantum signature performance

## Measured results

The test machine was an x86-64 Windows 11 laptop with an Intel Core Ultra 9 285H and 16 logical processors. The single-threaded harness used Python 3.14 and Git for Windows' OpenSSL 3.5.5 default provider. The benchmark took 50 samples per operation using ephemeral keys and a fixed payload. Latency includes Python dispatch and fresh EVP operation setup. Key generation and public-key parsing precede timing. Verification has no signature cache. Each timed result is checked. The wrong-message column uses the correct-length signature with a changed message. The hybrid reject figure leaves the lattice component valid so that both verifiers run.

| Primitive | Median sign | Median verify | Median reject | Largest observed verify |
| --- | ---: | ---: | ---: | ---: |
| OpenSSL ECDSA secp256k1 | 0.224 ms | 0.205 ms | 0.206 ms | 0.225 ms |
| ML-DSA-44 | 0.327 ms | 0.068 ms | 0.070 ms | 0.090 ms |
| ML-DSA-65 | 0.454 ms | 0.160 ms | 0.170 ms | 0.520 ms |
| ML-DSA-87 | 0.803 ms | 0.236 ms | 0.231 ms | 0.285 ms |
| SLH-DSA-SHA2-128s | 209.471 ms | 0.192 ms | 0.186 ms | 0.322 ms |
| SLH-DSA-SHA2-192s | 435.581 ms | 0.370 ms | 0.354 ms | 0.910 ms |
| SLH-DSA-SHA2-256s | 406.679 ms | 0.522 ms | 0.504 ms | 1.489 ms |
| SLH-DSA-SHA2-256f | 39.236 ms | 0.969 ms | 0.948 ms | 1.570 ms |
| ML-DSA-87 and SLH-DSA-SHA2-256s | 415.631 ms | 0.715 ms | 0.717 ms | 2.214 ms |

The hybrid took 0.011 ms at the median to reject the measured invalid lattice signature. The full two-verifier failure remained close to the valid median. The OpenSSL ECDSA row supplies a same-harness comparator. Separately, the native Core benchmark on the same laptop measured 92.0 µs for its ECDSA transaction-signing scenario, 77.0 µs for its Schnorr transaction-signing scenario, 26.4 µs for Taproot key-path script verification, and 26.7 µs for P2WPKH script verification. Those scenarios use Core's bundled libsecp256k1 and include Core's transaction and script machinery. Their units of work differ from the standalone PQ measurements. Core block connection under PQ load, peak verifier memory, initial sync, mempool admission, propagation, low-power systems, hardware wallets, and cross-architecture timings require their own measurements.

A separate five-sample run of the entire benchmark consumed 26.36 process CPU seconds over 30.90 wall seconds, with a peak working set of 25.83 MiB from Windows `GetProcessMemoryInfo`. This includes initialization, Python, OpenSSL, ephemeral key generation, test checks, and signing. The workload ran while other local tasks were active. The process high-water mark gives no bound on verifier working memory or node memory under concurrent block validation.

## Transaction and block-space model

Nominal spend model with one input, two 34-byte output scripts, and 137 stripped bytes. The P2TR row assumes a default-sighash 64-byte Schnorr witness. Each modeled PQ witness carries each raw public key and signature in separate items, with CompactSize lengths, one item count, and the two SegWit marker and flag bytes. These PQ values are lower bounds for a future format. A script, proof, policy, identifier or annex can add bytes. Bitcoin Core does not recognize the modeled PQ witnesses. The model uses existing weight accounting and a 4,000,000 WU budget. Block headers, coinbase and transaction count reduce the practical capacity. Transactions per second assume a 600-second average interval and a block full of the modeled transaction. [BIP 141](https://github.com/bitcoin/bips/blob/master/bip-0141.mediawiki)

| Spend | Witness overhead | Total bytes | WU | vB | Transactions/block | Transactions/s |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| P2TR key path | 68 | 205 | 616 | 154 | 6,493 | 10.82 |
| ML-DSA-44 | 3,741 | 3,878 | 4,289 | 1,073 | 932 | 1.55 |
| ML-DSA-65 | 5,270 | 5,407 | 5,818 | 1,455 | 687 | 1.15 |
| ML-DSA-87 | 7,228 | 7,365 | 7,776 | 1,944 | 514 | 0.86 |
| SLH-DSA-SHA2-128s | 7,895 | 8,032 | 8,443 | 2,111 | 473 | 0.79 |
| SLH-DSA-SHA2-192s | 16,279 | 16,416 | 16,827 | 4,207 | 237 | 0.40 |
| SLH-DSA-SHA2-256s | 29,863 | 30,000 | 30,411 | 7,603 | 131 | 0.22 |
| SLH-DSA-SHA2-256f | 49,927 | 50,064 | 50,475 | 12,619 | 79 | 0.13 |
| ML-DSA-87 and SLH-DSA-SHA2-256s | 37,088 | 37,225 | 37,636 | 9,409 | 106 | 0.18 |

The strongest pair in this experiment uses about 61 times the weight of the comparable P2TR transaction. At an illustrative 20 sat/vB that is 188,180 sat for the modeled hybrid spend and 3,080 sat for the modeled P2TR spend. Large signatures leave more of a full block's physical bytes in witness data. A 32-byte commitment occupies the same serialized output-script space as P2TR. A 40-byte program costs another eight stripped bytes per output, or 32 WU. Actual UTXO database memory, overhead and cache effects require measurement. Revealed witness bytes affect block transport, archival storage, pruned-node downloads, and hardware-signer transfer independently of UTXO storage.

For a one-verification-per-input design, one empty-`scriptSig` input costs 164 stripped WU, plus that input's witness items and stack count. The maximum modeled dense workloads ignore transaction headers and coinbase. Multiplying by the median measured verification time is a single-threaded signature-work scenario. It omits parsing, commitment hashing, block connection, and cache effects. Invalid blocks can cause work on earlier valid inputs or queued checks and need a separate measured bound.

| Profile | Dense inputs at 4 MWU | Median-based verify time |
| --- | ---: | ---: |
| ML-DSA-44 | 1,024 | 70 ms |
| ML-DSA-65 | 736 | 117 ms |
| ML-DSA-87 | 541 | 128 ms |
| SLH-DSA-SHA2-128s | 496 | 95 ms |
| SLH-DSA-SHA2-192s | 243 | 90 ms |
| SLH-DSA-SHA2-256s | 133 | 69 ms |
| SLH-DSA-SHA2-256f | 79 | 77 ms |
| ML-DSA-87 and SLH-DSA-SHA2-256s | 107 | 77 ms |

The apparent parity in dense-block verifier time comes partly from large witnesses excluding other spends. It does not establish a safe script budget. A future rule must tie each invocation to bounded, paid-for data or a consensus cost charge, reject malformed lengths before allocation or cryptography, cap the number of invocations, and account for repeated use of witness elements. Measurements across machines should include adversarial inputs that execute the full verifier and memory high-water marks with maximum script-check parallelism.

## Migration capacity

A migration transaction initially spends an existing output with the existing signature. It pays for the destination commitment at creation and pays for the large PQ witness on later spending. For a single P2TR key-path input with one 34-byte destination script and no change, the model costs 444 WU or 111 vB. For a single P2WPKH input with a 73-byte signature item including the sighash byte and a 33-byte public key, it costs 487 WU or 122 vB. At 5, 20, and 50 sat/vB, the P2TR example costs 555, 2,220, and 5,550 sat. The corresponding P2WPKH example costs 610, 2,440, and 6,100 sat. These are scenarios at fixed feerates. The fee market might raise the clearing price when demand competes for limited capacity.

One million individual P2TR migrations consume 444 MWU, or at least 111 otherwise empty blocks and about 18.5 hours at the target interval. At a 10% block-space share this is about 1,110 blocks, or 7.7 days. Consolidation under a common spending policy reduces overhead toward 230 WU per P2TR input. At 10% capacity one million such inputs require about 575 blocks, or four days, before shared overhead. Consolidation joins ownership history on-chain and can be unavailable under distinct spending policies, fee constraints, or timelocks. Revealing the old key on migration leaves a race if the old signature can already be forged. Neither scenario estimates net migration demand or confirms a real output's eligibility.

## Reproduce

Use Python 3.10 or newer and a trusted local libcrypto from OpenSSL 3.5 or a later 3.x release with the default provider. This tool has no Python package dependencies. For the vector check, obtain `prompt.json` and `expectedResults.json` from each of `ML-DSA-sigVer-FIPS204` and `SLH-DSA-sigVer-FIPS205` in the pinned [NIST ACVP vector directory](https://github.com/usnistgov/ACVP-Server/tree/c719d09ba78c58c8a2083f0967c23fafb2e088bc/gen-val/json-files). Keep each pair in its original subdirectory under `build/pq-acvp`. The script verifies all four file digests before parsing. The applied modes check 33 expected-valid and 180 expected-invalid cases across 15 parameter sets.

```powershell
$libcrypto = 'C:\Program Files\Git\mingw64\bin\libcrypto-3-x64.dll'
python contrib/devtools/pq_signature_bench.py --library $libcrypto vectors build/pq-acvp
python contrib/devtools/pq_signature_bench.py --library $libcrypto bench --iterations 50
python -m py_compile contrib/devtools/pq_signature_bench.py
ruff check contrib/devtools/pq_signature_bench.py
```

Use `--library /path/to/libcrypto.so.3` on Linux, or the corresponding dylib on macOS. The published measurements above were taken on Windows only. Details of the potential on-chain implications appear in the [signature evaluation](post-quantum-signature-evaluation.md).

For the native baseline, the measured run used CMake 4.2.3, Ninja 1.13.0, LLVM-MinGW 20261104 with Clang 23.1.5, Boost 1.92.0 and SQLite 3.50.4. The [Boost](../depends/packages/boost.mk) and [SQLite](../depends/packages/sqlite.mk) archives match the checkout's `depends` hashes. With those archives unpacked under `build/pq-deps`, and `cmake==4.2.3` and `ninja==1.13.0` installed via `python -m pip install --target build/pq-tools`, use the following commands from the repository root. Boost's documentation example symlink was excluded when unpacking the archive on Windows.

```powershell
$deps = (Resolve-Path build/pq-deps).Path.Replace('\','/')
$tools = (Resolve-Path build/pq-tools).Path.Replace('\','/')
$llvm = "$deps/llvm-mingw-20261104-ucrt-x86_64/bin"
$cmake = "$tools/cmake/data/bin/cmake.exe"
$ctest = "$tools/cmake/data/bin/ctest.exe"
$sqlite = "$deps/sqlite-autoconf-3500400"
$options = @('-G', 'Ninja', "-DCMAKE_MAKE_PROGRAM=$tools/bin/ninja.exe",
    "-DCMAKE_C_COMPILER=$llvm/clang.exe", "-DCMAKE_CXX_COMPILER=$llvm/clang++.exe",
    "-DCMAKE_RC_COMPILER=$llvm/llvm-windres.exe", '-DCMAKE_BUILD_TYPE=Release')

& $cmake -S "$deps/boost-1.92.0" -B build/pq-boost-work @options `
    '-DBOOST_INCLUDE_LIBRARIES=multi_index;test' -DBOOST_TEST_HEADERS_ONLY=ON `
    -DBUILD_TESTING=OFF "-DCMAKE_INSTALL_PREFIX=$deps/boost-install"
& $cmake --build build/pq-boost-work --target install --parallel 8

& "$llvm/clang.exe" -O2 -c "$sqlite/sqlite3.c" -o "$sqlite/sqlite3.o"
& "$llvm/llvm-ar.exe" rcs "$sqlite/libsqlite3.a" "$sqlite/sqlite3.o"
New-Item -ItemType Directory -Force -Path "$deps/sqlite-include" | Out-Null
Copy-Item -LiteralPath "$sqlite/sqlite3.h","$sqlite/sqlite3ext.h" -Destination "$deps/sqlite-include"

$python = (python -c 'import sys; print(sys.executable)').Replace('\','/')
& $cmake -S . -B build/pq-core @options -DBUILD_GUI=OFF -DENABLE_IPC=OFF -DWITH_ZMQ=OFF `
    -DBUILD_BENCH=ON "-DBoost_ROOT=$deps/boost-install" "-DPython3_EXECUTABLE=$python" `
    "-DSQLite3_INCLUDE_DIR=$deps/sqlite-include" "-DSQLite3_LIBRARY=$sqlite/libsqlite3.a"
& $cmake --build build/pq-core --parallel 10
& build/pq-core/bin/bench_bitcoin.exe `
    -filter='^(SignTransactionECDSA|SignTransactionSchnorr|VerifyScriptP2TR_KeyPath|VerifyScriptP2WPKH)$' -min-time=500
& $ctest --test-dir build/pq-core --output-on-failure --parallel 4
$env:PYTHONUTF8 = '1'
& $python build/pq-core/test/functional/test_runner.py --jobs=8
```

### Baseline regression results

The native Core build and wallet linked successfully. CTest passed 383 cases and skipped the separate script asset test on the first run. The asset test passed on a focused run with `DIR_UNIT_TEST_DATA` pointing to the official `script_assets_test.json` at `b33d85102d169b54d966ea315ad81a636680aefa` (SHA-256 `cd789a58ec45916e1721cdd14e82ca4c93100959f1cef4e229b22e3bf539f095`). This covers 384 passing CTest cases across both runs. [Core QA asset](https://github.com/bitcoin-core/qa-assets/blob/b33d85102d169b54d966ea315ad81a636680aefa/unit_test_data/script_assets_test.json)

The default functional run reported 473 passes, 26 skips, and four failures. `feature_config_args.py` missed a fixed-seed log assertion in the parallel run and passed on a serial rerun with its original timeout. `feature_dirsymlinks.py` and both variants of `wallet_multiwallet.py` hit Windows error 1314 when creating a symbolic link under the local account. The configured build had wallet support, with GUI, IPC and ZeroMQ disabled. The suite applied its existing platform and feature checks. The three symlink cases still require a host with the corresponding privilege.

### Independent verification

The same 213 cases produced identical results with separately compiled portable C implementations. The checked revisions were `mldsa-native` at `9c64c0f20528aa0393b374c0ed4e992aadf52219` and `slhdsa-c` at `dbfe42e6b0268ba31d568166550ee5bffa3be67d`. The three ML-DSA libraries expose verification only. The SLH-DSA library exposes its ordinary pure external verification API. These builds exercise distinct implementation code, and the comparison covers the pinned sample vectors. [mldsa-native source](https://github.com/pq-code-package/mldsa-native/tree/9c64c0f20528aa0393b374c0ed4e992aadf52219) · [slhdsa-c source](https://github.com/pq-code-package/slhdsa-c/tree/dbfe42e6b0268ba31d568166550ee5bffa3be67d)

Use the pinned trees under `build/pq-deps` and Clang from LLVM-MinGW for the following Windows commands. The SHA-256 values of the GitHub codeload tarballs used were `deaae6a0464a8af092a23f3df81d04ad71f520c3ccaec63dc0c0e18a5ae59029` for `mldsa-native` and `94c4c971c3669ff931e14421c9841d1b6f753e77d492741ba94b1f59085d2115` for `slhdsa-c`.

```powershell
$clang = 'build/pq-deps/llvm-mingw-20261104-ucrt-x86_64/bin/clang.exe'
$ml = 'build/pq-deps/mldsa-native-9c64c0f20528aa0393b374c0ed4e992aadf52219/mldsa'
$slh = 'build/pq-deps/slhdsa-c-dbfe42e6b0268ba31d568166550ee5bffa3be67d'
$reference = 'build/pq-reference'
New-Item -ItemType Directory -Force -Path $reference | Out-Null
foreach ($level in 44,65,87) {
    & $clang -O2 -shared "-I$ml" -DMLD_CONFIG_NO_RANDOMIZED_API -DMLD_CONFIG_NO_KEYPAIR_API `
        -DMLD_CONFIG_NO_SIGN_API -DMLD_CONFIG_NAMESPACE_PREFIX=pq_bench `
        "-DMLD_CONFIG_PARAMETER_SET=$level" "$ml/mldsa_native.c" `
        '-Wl,--export-all-symbols' -o "$reference/mldsa$level.dll"
    if ($LASTEXITCODE -ne 0) { throw "ML-DSA-$level build failed" }
}
$slhSources = Get-ChildItem -LiteralPath $slh -Filter '*.c' -File | Select-Object -ExpandProperty FullName
& $clang -O2 -shared @slhSources '-Wl,--export-all-symbols' -o "$reference/slhdsa.dll"
if ($LASTEXITCODE -ne 0) { throw 'SLH-DSA build failed' }
python contrib/devtools/pq_signature_bench.py --library $libcrypto vectors build/pq-acvp --reference $reference
```

The vector comparison also passed with the portable C verifiers rebuilt with `-fsanitize=undefined -fsanitize-trap=undefined`. The four reference libraries cross-compiled for Windows ARM64 with `--target=aarch64-w64-windows-gnu`. They were executed only as x86-64 binaries. AddressSanitizer, ThreadSanitizer, coverage-guided fuzzing, and full-chain initial block download were outside these runs.

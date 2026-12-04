# Experimental ML-DSA-65 authorization on regtest

## Design decision

Use one native witness program with one ML-DSA-65 verification and no script, recovery path, key version, or algorithm negotiation. FIPS 204 assigns ML-DSA-65 category 3. The phase-one measurements estimate 5,270 witness WU for this profile, versus 16,279 for SLH-DSA-SHA2-192s and 37,088 for the strongest tested pair. A mandatory pair could hedge a failure of one signature family at the cost of a much larger witness and more implementation code. An eventual second profile would have to commit to both keys and require both verifiers for every spend. SHRINCS and new tapscript leaf versions are active research with separate implementation and review needs. BIP 360's depth-zero and unknown-leaf behavior would also require careful wallet policy. A dedicated program leaves the existing script stack rules outside this experiment and uses a different program length from the 32-byte P2MR draft. This experiment proposes no network assignment. [FIPS 204](https://doi.org/10.6028/NIST.FIPS.204) · [BIP 360 draft](https://github.com/bitcoin/bips/blob/5fd96e901f0e92c94ed22d6f8e38222384fede09/bip-0360.mediawiki) · [Script stack discussion](https://delvingbitcoin.org/t/handling-pq-signatures-on-the-stack/3128) · [Benchmark](post-quantum-signature-performance.md)

## Wire format

`scriptPubKey` is exactly `52 28 || commitment`. The 40-byte commitment is the first 40 bytes of `SHA512(ASCII("BitcoinRegtestMLDSA65Key/v1") || 00 || pk)`. `pk` is the 1,952-byte FIPS 204 ML-DSA-65 public key. Encode a destination with the BIP 350 SegWit address algorithm, regtest HRP `bcrt`, and witness version 2. The existing base-script checks apply, including its truth test. The program is recognized only when native. P2SH wrapping gives no protection from these rules.

The witness is exactly two items `[signature, pk]` with lengths 3,309 and 1,952 bytes. Signature and key encodings are the raw FIPS 204 ML-DSA-65 encodings, with the verifier's normal canonical decoding. The input's scriptSig is empty under the existing native SegWit rule. There is no annex, sighash suffix, alternative leaf, or alternate authorization. Require the commitment to match before invoking the verifier.

The message is the 32 raw bytes of BIP 341 `hash_TapSighash(0x00 || SigMsg(0x00, 0))` for the spending input with no annex. The hash type is fixed to default and the extension flag is zero. The message commits to the transaction version and locktime, all input outpoints, amounts, prevout scripts and sequences, all outputs, and the input index. Use pure ML-DSA-65.Verify with the exact ASCII context `BitcoinRegtestMLDSA65Sig/v1`. This distinct FIPS context and the signed prevout scripts bind the experiment without adding an elliptic-curve dependency. The experiment has no separate cross-chain replay protection for identical transactions and UTXOs on cloned regtest chains. [BIP 341](https://github.com/bitcoin/bips/blob/master/bip-0341.mediawiki)

Verification also requires every `RejNTTPoly` call to finish within 894 SHAKE128 output bytes and `SampleInBall` to finish within 221 SHAKE256 output bytes, including the first eight bytes used for signs. These are the Appendix C FIPS 204 limits. Reject on exhaustion, incorrect witness shape, mismatching commitment, or signature failure. Match exact sizes before copying or invoking cryptography. No witness item can be reused by a script opcode. Each attempt requires 5,268 witness WU per input, plus at least 164 stripped WU per input. Accordingly a 4 MWU block permits at most 736 attempts, including a block containing invalid signatures. The existing script execution cache includes the verification flags. No new cache or witness discount is required.

## Activation and relay

`-regtestpqheight=H` is an opt-in regtest argument. `H` is a positive block height. Nodes enforce the rules from block `H` inclusive. All networks without the setting follow the existing rules for unknown witness programs. Older nodes can accept spends without executing the new check, so the experimental rule is a soft-fork restriction. No other networks accept the option. Nodes in the same experiment must use the same setting and their own regtest data.

For an opted-in node, use the next block's height for mempool admission. Before activation the mempool rejects transactions creating or spending these native witness programs. It also evicts these entries and their descendants after a reorg back below that boundary. Blocks before activation still use existing witness rules. After activation, normal mempool limits apply and native spends can pass standardness if the new verifier succeeds. Wallet transaction creation requires an already active tip before funding the program on an opted-in node. Regtest callers should also require an active tip before generating addresses. Bech32m encoding on its own carries no evidence that any consensus rule is active. A reorg can undo an activation boundary. Use a fresh datadir when changing the experimental height.

## Security assumptions

Authorization depends on FIPS 204 ML-DSA-65 unforgeability, secure key generation and isolation, binding of the 320-bit commitment, and the 256-bit hashes in the signed transaction transcript. Category 3 applies to the primitive. A fixed existing key commitment has a generic quantum preimage cost of approximately `2^160` queries in the ideal-hash model. The 256-bit transcript admits generic quantum collision search in approximately `2^85.3` queries in a model with substantial memory, while a fixed honest transcript ordinarily poses a second-preimage problem. Neither figure estimates physical cost. Transparent wallet or miner failures, legacy transactions, and a future failure of the lattice assumption remain outside this experiment's guarantees. Independent review is required before considering any deployment.

## Local evidence and limitations

The checked-in transaction fixture was produced with OpenSSL 3.5.5 and Bitcoin Core's separate Python BIP 341 reference code. It spends a synthetic native ML-DSA-65 prevout to a P2WPKH output. Its serialization is 5,352 bytes including witness, 5,598 WU and 1,400 vB. That shape permits up to 714 transactions in a 4 MWU budget before block overhead. At an illustrative 20 sat/vB this spend would pay 28,000 sat. These are serialization and fee calculations for an unmined fixture. The previous evaluation contains the legacy comparators and migration scenarios. [Fixture](../src/test/data/experimental_pq.json) · [Prior performance report](post-quantum-signature-performance.md)

On the x86-64 Windows laptop, 100 calls to the bounded verifier took a median of 212 µs for the fixture and 202 µs for a structurally valid signature with a changed message. The largest observed times were 284 µs and 274 µs respectively. A separate test signer process took a median of 11.8 ms over 15 runs, including process startup, key expansion, signing and pipe I/O. The signer produced an independently checked signature. Block validation latency, parallel verifier memory, hardware signers, and migration throughput on a running network remain unmeasured.

The exact bounded verifier agreed with OpenSSL and NIST on all 15 pure external ML-DSA-65 verification cases in the pinned Phase I ACVP set, including 12 expected failures. The UBSan build also rejected 512 deterministic bit mutations and five length cases derived from the fixture. The verifier cross-compiled for Windows ARM64 and was executed on x86-64. The checked-in C++ case exercises the actual transaction checker with the independent signature and checks witness edits, amount and output binding, and the inactive flag. The functional case covers funded wallet migration, watch-only backup and restore, seed re-derivation in a fresh test signer, broadcast, mining, and a reorg across the activation boundary.

Windows Application Control blocked the built `bitcoind.exe` and `test_bitcoin.exe` on startup with WinError 4551. There is no WSL distribution or container runtime on the test machine. The Phase II consensus unit case, multi-node lifecycle, and regression suite require an environment where the binaries can run. The previously reported Windows symlink cases also require appropriate permissions on that host. Results from the earlier baseline build do not exercise these new paths.

The Core wallet uses the existing raw watch-only descriptor and can construct an ordinary migration payment once the opted-in chain has an active tip. Private-key derivation and signing are confined to a test-only helper. A native PQ key store, native signing, PSBT integration, and a spendable PQ wallet backup format remain open. A signing wallet must validate a generated key against the sampling bounds and confirm it can produce a locally verified signature before receiving funds. Production recovery, operational key isolation, independently reviewed consensus and resource accounting, and cross-platform runtime checks are required before making this profile available beyond regtest.

## Reproduction

From a host that can run locally built Bitcoin Core, configure with the usual dependencies and run the following. The build needs wallet support and the test binary target. On Windows with Python before 3.15, enable `PYTHONUTF8=1` as described in the existing [test documentation](../test/README.md).

```sh
cmake -B build -DBUILD_TESTS=ON -DENABLE_WALLET=ON -DBUILD_GUI=OFF -DENABLE_IPC=OFF
cmake --build build --parallel
ctest --test-dir build --output-on-failure -R '^script_tests$'
python3 build/test/functional/test_runner.py feature_experimental_pq.py --jobs=1
ctest --test-dir build --output-on-failure
python3 build/test/functional/test_runner.py
```

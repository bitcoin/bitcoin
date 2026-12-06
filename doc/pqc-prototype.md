# P2PQ prototype: ML-DSA-65 witness v2

**Status: prototype. Not a BIP, not deployed, not for mainnet. Off by default.**

Bitcoin's spend authorization is elliptic-curve cryptography: ECDSA on secp256k1
for legacy and segwit v0 outputs, Schnorr (BIP340) for Taproot. Both fall to
Shor's algorithm. This document describes a small, opt-in patch that adds a
post-quantum spend path so the change can be built, tested and reviewed, and so
the integration cost (sizes, fees, policy, wallet work) is visible in code
rather than in a slide.

## What the patch does

A new witness program:

| | |
|---|---|
| Witness version | `2` (`WITNESS_V2_PQC`) |
| Program | 32 bytes: `SHA256(ML-DSA-65 public key)` |
| scriptPubKey | `OP_2 <32-byte program>` (34 bytes) |
| Witness stack | `[signature \|\| hashtype, public key]` |
| Signature | ML-DSA-65 (FIPS 204), 3309 bytes + 1 hashtype byte |
| Public key | ML-DSA-65, 1952 bytes |
| Sighash | BIP143 (segwit v0) with scriptCode `OP_2 PUSH32 <program>` |
| Address | bech32m, witness version 2 (already handled by `WitnessUnknown`) |

Verification:

1. The witness stack must be exactly two items with the expected sizes.
2. `SHA256(pubkey)` must equal the program. This binds the key to the output,
   so a signature cannot be replayed under a different program.
3. The signature hash commits to the program (through the scriptCode), the
   amount, the input index and the transaction, so it cannot be replayed into a
   different transaction or output.
4. `pqc::VerifyMLDSA65()` calls OpenSSL's ML-DSA implementation. No cryptography
   is implemented in this repository.

The node only verifies. Key generation and signing stay in the wallet or in an
external signer. The functional test generates keys and signs with
`pyca/cryptography`, which is also a FIPS 204 implementation, so the test also
checks interoperability between two independent implementations.

## Build

Requires OpenSSL 3.5 or newer (ML-DSA is in the default provider).

```bash
cmake -B build -DENABLE_PQC_PROTOTYPE=ON
cmake --build build -j "$(nproc)"
```

Without `-DENABLE_PQC_PROTOTYPE=ON` the patch is inert: the interpreter takes
the pre-existing "unknown witness version" path and consensus rules are
unchanged.

```bash
build/test/functional/test_runner.py feature_pqc_witness.py
```

## What the test proves

`test/functional/feature_pqc_witness.py`:

1. The wallet sends to a witness v2 address and the node round-trips the
   address (`validateaddress`), so encoding, decoding and output standardness
   work.
2. A spend signed with ML-DSA-65 is accepted into the mempool and confirmed in
   a block.
3. A tampered signature is rejected with
   `Invalid post-quantum (ML-DSA-65) signature`.
4. A valid signature under a different public key is rejected with
   `Witness program hash mismatch`.

## Cost

| Item | Size |
|---|---|
| Output (scriptPubKey) | 34 bytes |
| Witness per input | 5,269 bytes (1 + 3 + 3310 + 3 + 1952) |
| Weight per input | 5,433 WU (164 base + 5,269 witness) |
| Typical 1-in-2-out transaction | ~5.4 KB, ~5,700 WU |

A P2WPKH input weighs about 272 WU, so a P2PQ input is about 20× heavier and a
whole transaction about 10×. At the 400,000 WU standard transaction limit, a
transaction can carry roughly 73 such inputs. Fees, not the block weight limit,
are the binding constraint.

## Limitations and open questions

- **Consensus change.** Today witness v2 is "anyone can spend" (unknown witness
  versions are forward-compatible). Turning it into a verified spend is a
  consensus change and needs the usual BIP, review and activation process. This
  patch does not propose an activation mechanism.
- **No wallet support.** There is no ML-DSA key generation, descriptor,
  address book entry, signing provider or backup format. The test signs
  externally. A real deployment has to solve key management and backups first;
  that is the larger half of the work.
- **No key exchange.** This patch only covers signatures. BIP324's ECDH and
  silent payments' ECDH are untouched; they need a hybrid KEM (for example
  X25519MLKEM768) and their own protocol changes.
- **No migration for existing outputs.** Coins in ECDSA or Schnorr outputs stay
  quantum-vulnerable until they are moved. A new output type does not protect
  them; a sunset for classical spends is a separate, harder decision.
- **Signature size and verification cost.** ML-DSA-65 verification is heavier
  than ECDSA. The block weight limit bounds the worst case, but fee policy and
  block construction should be measured before any deployment.
- **Dependency.** OpenSSL becomes a consensus dependency in this build, which
  Bitcoin Core has avoided historically. A production design would likely
  prefer a small, audited, consensus-safe implementation with a stable API.
- **Related work.** BIP-360 ("Pay to Quantum Resistant Hash", P2QRH) is the
  active proposal in this space. This prototype is deliberately simpler and is
  not that proposal; it exists to exercise the integration.

## Files

| File | Change |
|---|---|
| `src/pqc/mldsa.h`, `src/pqc/mldsa.cpp` | ML-DSA-65 verification wrapper over OpenSSL |
| `src/script/interpreter.h` | Witness v2 constants, `CheckPQCSignature` |
| `src/script/interpreter.cpp` | P2PQ witness verification and sighash |
| `src/script/script_error.{h,cpp}` | `SCRIPT_ERR_PQC_SIG` |
| `src/policy/policy.cpp` | Accept witness v2 spends as standard (prototype builds only) |
| `CMakeLists.txt`, `src/CMakeLists.txt` | `ENABLE_PQC_PROTOTYPE`, OpenSSL 3.5 |
| `test/functional/feature_pqc_witness.py` | End-to-end test |

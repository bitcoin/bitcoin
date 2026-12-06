# Quantum-safe status

_Last updated: 2026-12-06 · Mode: migration of an existing codebase (prototype scope)_

## Summary

- **Signatures (consensus):** unchanged for existing outputs. ECDSA (secp256k1)
  and Schnorr (BIP340) remain the only verifiers for value on chain. A new
  opt-in witness v2 path verifies **ML-DSA-65 (FIPS 204)** and is proof that the
  integration works end to end; it does not protect existing coins.
- **Key exchange:** unchanged. BIP324's v2 transport uses ephemeral secp256k1
  ECDH (`src/bip324.cpp:41`); silent payments use the secp256k1
  silentpayments module (`src/common/bip352.cpp:479`). Both need a hybrid KEM
  and a protocol change.
- **Data at rest:** not affected. Wallet encryption is AES-256-CBC with
  PBKDF2-HMAC-SHA512 (`src/wallet/crypter.cpp:85`); AES-256 is not broken by a
  quantum computer.
- **Hashes:** not the weak link. HASH160 keeps ~80 bits under Grover; the key
  behind the address is the target, not the hash.
- **Agility:** the new path is behind a compile-time option
  (`-DENABLE_PQC_PROTOTYPE=ON`), defaults to off, and adds no runtime
  configuration.

**Not claimed:** Bitcoin Core is not quantum-safe after this patch. Coins in
ECDSA and Schnorr outputs remain spendable by a quantum attacker, and there is
no key exchange migration. The patch adds one reviewed, tested prototype path.

## Inventory

Severity follows the `migrate-post-quantum` bands. Full records, evidence and
the generated CBOM are in `../pqc-audit-bitcoin/` (kept outside the repository
because an inventory is a map of where the cryptography is weakest).

| # | Location | What | Category | Lifetime | Exposure | Severity | Decision | Status |
|---|---|---|---|---|---|---|---|---|
| 1 | `src/script/interpreter.cpp:1707`, `src/pubkey.cpp:283` | ECDSA secp256k1 consensus verification | signature | long | public | high | add PQ alongside, sunset later | open |
| 2 | `src/pubkey.cpp:236`, `src/script/interpreter.cpp:1731` | Schnorr BIP340 (Taproot) | signature | long | public | high | add PQ alongside, sunset later | prototype path added |
| 3 | `src/bip324.cpp:41`, `src/key.cpp:329` | ECDH secp256k1 for v2 P2P transport | key exchange | ephemeral | public | medium | hybrid KEM, new BIP | open |
| 4 | `src/common/bip352.cpp:479` | ECDH for silent payments scanning | key exchange | long | public | medium | hybrid KEM, BIP352 revision | open |
| 5 | `src/key.cpp:210`, `src/key.cpp:274` | Wallet secp256k1 generation and signing | signature (producer) | long | local | medium | ML-DSA keys, descriptors | open |
| 6 | `src/common/signmessage.cpp:60` | `signmessage` ECDSA proofs | signature | short | public | low | new PQ message format | open |
| 7 | `contrib/verify-commits/gpg.sh:9` | GPG release and commit signatures | signature | long | public | medium | dual-sign with ML-DSA/SLH-DSA | outside binary |
| 8 | `src/script/solver.cpp:36` | HASH160 in P2PKH/P2SH/P2WPKH | hash | long | public | informational | no change | accepted |
| 9 | `src/wallet/crypter.cpp:85` | AES-256-CBC wallet encryption | encryption at rest | long | local | informational | no change for quantum reasons | accepted |

## What changed

| Change | Where | Notes / rollback |
|---|---|---|
| ML-DSA-65 verification wrapper over OpenSSL 3.5 | `src/pqc/mldsa.cpp`, `src/pqc/mldsa.h` | Verification only, no keygen or signing. Returns false on any error; clears the OpenSSL error queue. |
| Witness v2 constants and checker hook | `src/script/interpreter.h:242` | `WITNESS_V2_PQC = 2`, `WITNESS_V2_PQC_SIZE = 32`, `CheckPQCSignature`. |
| P2PQ verification and sighash | `src/script/interpreter.cpp:1950` | Stack is `[sig‖hashtype, pubkey]`; `SHA256(pubkey)` must equal the program; BIP143 sighash over `OP_2 PUSH32 <program>`. |
| New script error | `src/script/script_error.cpp:106` | `SCRIPT_ERR_PQC_SIG` → "Invalid post-quantum (ML-DSA-65) signature". |
| Standardness for v2 spends | `src/policy/policy.cpp:235` | Only in prototype builds; otherwise witness v2 spends stay non-standard. |
| Build option and dependency | `CMakeLists.txt:151`, `src/CMakeLists.txt:94` | `ENABLE_PQC_PROTOTYPE`, OpenSSL 3.5 `Crypto`. Off by default. |
| End-to-end test | `test/functional/feature_pqc_witness.py` | Wallet funds a P2PQ output; external ML-DSA spend is accepted; tampered signature and wrong key are rejected. |
| Design note | `doc/pqc-prototype.md` | Sizes, cost, limits, why it is not a BIP. |

Tests: the prototype build passes `script_tests` (26 cases),
`script_standard_tests` (7), `script_p2sh_tests` (6), `transaction_tests` (16)
and `sigopcount_tests` (2), and `feature_pqc_witness.py` passes end to end.
No existing test was modified or weakened. A separate flag-off build was not
re-run; the `#else` paths are the upstream code unchanged.

## Still classical, and why

| What | Where | Why | Unblocked by |
|---|---|---|---|
| ECDSA and Schnorr verification | `src/script/interpreter.cpp` | Existing outputs cannot be migrated without a consensus change and for users to move their coins | A BIP (for example BIP-360 P2QRH), review, activation, and wallet support |
| ECDSA/Schnorr signing and key derivation | `src/key.cpp` | No ML-DSA key management, descriptors or backups exist | Wallet work: key generation, descriptor, backup format, hardware wallet support |
| BIP324 key exchange | `src/bip324.cpp` | Needs a hybrid KEM and a P2P protocol change | BIP324 revision with X25519MLKEM768 or similar |
| Silent payments ECDH | `src/common/bip352.cpp` | Needs a new address version and wallet coordination | BIP352 revision |
| Release signing | `contrib/verify-commits/` | OpenPGP tooling has little ML-DSA support today | PQ OpenPGP keys, dual-signing process |

There are no `TODO(pqc)` markers in the changed code: the prototype path is
complete for what it claims, and the classical paths are documented here rather
than annotated at every call site.

## Outside the repo

| System | Current | Needed | Owner | How to check |
|---|---|---|---|---|
| Public p2p network | Classical ECDSA/Schnorr | Consensus change + user migration | Protocol devs, node operators, miners | BIP status; `getblockchaininfo` softfork status once deployed |
| Hardware and software wallets | secp256k1 only | ML-DSA key generation, signing, backups | Wallet vendors | Vendor roadmaps and device firmware release notes |
| Release infrastructure | GPG signatures (RSA/EdDSA) | Dual-signed PQ release signatures | Maintainers | `contrib/verify-commits` output; release notes |
| Build reproducibility | OpenSSL 3.5 only in prototype builds | A consensus-safe ML-DSA implementation | Maintainers | Review of the dependency; reproducible builds |

## Key rotation steps

No keys are created or rotated by this patch. For a real P2PQ deployment, the
rotation is a **user** action, not an operator one:

1. Generate an ML-DSA-65 key pair in a wallet that supports it, and back it up
   in the same way as the seed (the key is 32 bytes of seed material in most
   implementations; the public key is 1952 bytes).
2. Move funds to the new P2PQ output in a transaction signed by the old key.
3. Keep the old key until the old output is spent and confirmed.
4. Do not reuse a P2PQ key across many outputs without a derivation scheme;
   one key per output is the safe default until a standard exists.

## Next steps

1. Decide whether to pursue a BIP. Read BIP-360 P2QRH and compare its
   commitment structure and signature encoding with this prototype.
2. Measure verification cost and block construction with ML-DSA-65 at the
   standard weight limit; publish numbers before proposing parameters.
3. Add wallet support: ML-DSA key generation, a descriptor, address book
   entries and backup/restore. Without it, users cannot receive or spend.
4. Design the migration for existing UTXOs: who must move, by when, and what
   happens to unspent classical outputs after a sunset.
5. Replace OpenSSL with a consensus-appropriate implementation, or pin and
   review it as a consensus dependency.
6. Add a fuzz target for the witness parser and the signature verifier.

## References

- FIPS 204 (ML-DSA), August 2024.
- NIST IR 8547 (final, 2026): deprecate quantum-vulnerable public-key
  algorithms after 2030, disallow after 2035.
- BIP340 (Schnorr), BIP341/342 (Taproot), BIP324 (v2 transport), BIP352
  (silent payments).
- BIP-360, Pay to Quantum Resistant Hash (P2QRH), for the proposal closest to
  this design space.
- OpenSSL 3.5 release notes: ML-DSA, ML-KEM and SLH-DSA in the default
  provider.

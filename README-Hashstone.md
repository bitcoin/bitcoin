# Hashstone

Hashstone is a proposed post-quantum upgrade for Bitcoin. It prepares the
scripting system for a possible break of elliptic-curve cryptography by adding
hash-based signature verification and an additional curve, while keeping the
existing secp256k1 rules unchanged and available.

The proposal combines three changes:

- Pay-to-Merkle-Root (P2MR) outputs, specified in BIP 360.
- SHRINCS hash-based signature verification, specified by the draft SHRINCS
  BIP (363) and the draft `OP_CHECKSHRINCS*` BIP.
- Schnorr signature verification over secp521r1 ("P-521") in tapscript,
  specified by the draft P-521 BIP.

This tree also raises the block weight limit from 4,000,000 to 16,000,000
weight units and builds an accelerated SHRINCS verifier on supported
platforms.

## Status

Experimental research code, not for production use. The BIPs are drafts, the
SHRINCS security analysis is a work in progress, and both libsecp521r1 and
shrincs-native are unaudited. Nothing here has been deployed on a public
network.

## Changes

### P2MR (BIP 360)

Witness version 2 outputs with a 32-byte program are interpreted as the Merkle
root of a script tree, exactly as in Taproot (BIP 341) but without a key path:
there is no internal key, and every spend reveals a script leaf and its control
block. The control block is `[leaf version | 1]` followed by the Merkle path,
so its parity bit is always 1, and the leaf version is masked with 0xfe.
Spending is the same as a Taproot script-path spend: leaf version 0xc0 executes
as tapscript, other leaf versions are upgradable. Addresses are bech32m with
witness version 2 (`bc1z...`). Because there is no key path, the top-level key
is covered by a hash.

### SHRINCS verification (BIP 363)

Three tapscript opcodes are added:

| opcode | value | stack |
| --- | --- | --- |
| `OP_CHECKSHRINCS` | 0xd2 | `(sig pubkey -- bool)` |
| `OP_CHECKSHRINCSVERIFY` | 0xd3 | `(sig pubkey -- )` |
| `OP_CHECKSHRINCSADD` | 0xd4 | `(sig num pubkey -- num or num+1)` |

The public key is 48 bytes (`pk_seed || sl_root || sf_root`). The signature is
either a stateful FXMSS signature (548 to 4619 bytes) or a stateless SLH-DSA
variant signature (5777 bytes), optionally followed by a one-byte hash type.
The message is the BIP342 tapscript sighash of the input with key version
0x03, and signatures are verified with the context `bitcoin/tapscript`.

### P-521 tapscript

`OP_CHECKSIG`, `OP_CHECKSIGVERIFY` and `OP_CHECKSIGADD` accept 66-byte public
keys as secp521r1 keys when the P-521 deployment is active. The signature is
132 bytes, optionally followed by a one-byte hash type (SIGHASH_DEFAULT is not
allowed in the explicit form). The sighash uses key version 0x04. 32-byte keys
keep their existing tapscript (Schnorr/secp256k1) behavior, so the existing
rules and functionality are preserved.

### Block weight

`MAX_BLOCK_WEIGHT` and `MAX_BLOCK_SERIALIZED_SIZE` are 16,000,000 and
`MAX_BLOCK_SIGOPS_COST` is 320,000, keeping the historical ratio of one sigop
per 50 weight units. `MAX_PROTOCOL_MESSAGE_LENGTH` is 16,000,000 so full blocks
fit in one P2P message. This is a consensus relaxation and therefore a hard
fork; unlike the script changes it is not gated by a deployment.

## Script semantics

- A leaf may combine any of secp256k1, P-521 and SHRINCS, for example
  `<k1> CHECKSIGVERIFY <521r> CHECKSIGVERIFY <shrincs> CHECKSHRINCS`. A hybrid
  requires every signature to verify.
- Tapscripts containing `OP_CHECKSHRINCS*` allow witness elements and pushes
  up to 6,000 bytes instead of 520.
- Signature checks charge validation weight: 50 for secp256k1, 201 for P-521,
  75 for a stateful SHRINCS signature and 750 for a stateless one. P2MR spends
  start with the serialized witness size plus 50.

## Deployments

`p2mr` and `p521` are buried deployments.

| network | p2mr | p521 |
| --- | --- | --- |
| regtest | height 1 | height 0 |
| others | not active by default | not active by default |

`-testactivationheight=p2mr@H` and `-testactivationheight=p521@H` override the
height on testing networks, and `getdeploymentinfo` reports both. The p2mr
deployment activates both P2MR and `OP_CHECKSHRINCS*` (`SCRIPT_VERIFY_P2MR`,
`SCRIPT_VERIFY_CHECKSHRINCS`); p521 activates `SCRIPT_VERIFY_P521`. Before
activation, witness version 2 outputs remain anyone-can-spend upgradable
outputs and 66-byte keys remain upgradable key types, as before.

## Standardness

- A tapscript with `OP_CHECKSHRINCS*` allows standard witness items up to
  5778 bytes (the largest signature plus hash type).
- A 66-byte key followed by `OP_CHECKSIG*` allows up to 133 bytes.
- Other tapscript items are limited to 80 bytes.
- P2MR spends without an annex are standard witness version 2 programs;
  witness v2 programs are subject to the taproot relay rules even before the
  deployment activates, mirroring taproot before its activation.

## Building

Bitcoin Core builds as usual (see `doc/build-*.md`). The Hashstone additions
have two build aspects:

- `-DWITH_SHRINCS_NATIVE=ON` (default where supported) builds the vendored
  accelerated SHRINCS verifier. It is enabled on UNIX with GCC or Clang for
  arm64/aarch64 and for x86-64 outside macOS, and selects SHA-256 extensions at
  runtime. The portable C++ verifier is always built and is used as a
  cross-check in the tests.
- The secp521r1 subtree in `src/secp521r1` is built as part of the tree; no
  separate installation is required.

## Testing

- Unit tests: `shrincs_tests`, `p521_tests`, `script_tests`, `transaction_tests`,
  `pmt_tests`, `miner_tests`, `net_tests`.
- Functional tests: `feature_p2mr.py`, `feature_checkshrincs.py`,
  `feature_p521_tapscript.py`, plus the block-weight coverage in
  `feature_block.py`, `feature_segwit.py`, `feature_taproot.py`,
  `mining_basic.py`, `p2p_segwit.py`, `feature_fee_estimation.py`,
  `mining_prioritisetransaction.py` and `mempool_accept.py`.

## Security considerations

- SHRINCS stateful signing is state-based: reusing a state counter enables
  forgeries. An implementation that is unsure of its state must refuse to sign
  statefully and use the stateless path instead. This tree verifies SHRINCS
  signatures but does not sign them in the wallet.
- The block weight increase is a hard fork. Nodes running the previous limit
  reject blocks above 4,000,000 weight.
- The vendored libraries are unaudited research code. `src/shrincs-native` has
  no upstream license file; see its README.
- Wallet signing for P2MR is not implemented; P2MR outputs are not recognized
  as spendable by the wallet.

## References

- BIP 360: Pay-to-Merkle-Root (P2MR)
- SHRINCS BIP (draft, 363) and `OP_CHECKSHRINCS*` BIP (draft)
- P-521 tapscript BIP (draft)
- https://hashstone.org/ and https://hashcover.org/
- https://github.com/bitcoin-hashcover/bitcoin
- https://github.com/bitcoin-hashcover/bips
- https://github.com/bitcoin-hashcover/shrincs-native
- https://github.com/SHRINCS/shrincs-bip
- https://github.com/rbitcoin-org/rbitcoin
- https://github.com/rbitcoin-org/libsecp521r1

## License

Bitcoin Core code is MIT licensed. Vendored subtrees keep their own licenses:
`src/secp256k1` (MIT), `src/secp521r1` (see its COPYING), and
`src/shrincs-native` (no license file upstream; it is from
bitcoin-hashcover/shrincs-native).

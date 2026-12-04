# Ed448 witness program

Unnumbered draft for technical review.

## Motivation

This proposal defines an opt-in Ed448 spending rule for a native witness output. The purpose is to review and test a possible response to a classical cryptanalytic advance while there is time for ordinary technical review. The NSA's December 2, 2026 statement reports private disclosures affecting some deployed cryptography. The public statement leaves the technical results unspecified.

Mainnet activation would be considered separately and only if independently reviewable evidence establishes a classical asymptotic improvement in solving the elliptic-curve discrete logarithm problem that materially reduces the estimated cost of recovering secp256k1 private keys. The same analysis would need to show that Ed448 retains an adequate margin under the identified attack. Any activation proposal would need its own review.

## Activation

On regtest, `-ed448activationheight=<height>` sets the height of the first block that enforces the Ed448 witness rules. Earlier blocks follow the rules for an unassigned witness program. Regtest requires an explicit height to enable the rules.

A future mainnet deployment proposal would specify the activation mechanism and its parameters, including how to determine the first enforcing block. A versionbits deployment, for example, would specify the signaling bit, start and timeout, signaling period and threshold, and any minimum activation height. The evidence condition above governs consideration of that proposal. It is a review criterion outside the consensus rules.

## Witness program

The experimental regtest encoding uses native witness version 16 and a 32-byte program. The version and program length for a future BIP are subject to review. The program is the SHA256 digest of the 57-byte RFC 8032 Ed448 public key. As with other native witness programs the `scriptSig` must be empty.

When the rule is active, the witness consists of exactly two stack items, a 114-byte signature followed by the 57-byte public key. The SHA256 digest of the public key must equal the program. The Ed448 verification rule below must succeed. This output executes no script and has one spending rule. A P2SH-wrapped program follows the existing rules for unassigned witness programs.

## Signature message

Let `TaggedHash(tag, data)` be `SHA256(SHA256(tag) || SHA256(tag) || data)`. The Ed448 message is `TaggedHash("Ed448SigHash", data)`, where `data` is the concatenation of the following fields in order:

| Field | Encoding |
| --- | --- |
| Epoch | One zero byte |
| Transaction version | Four bytes, little endian |
| Transaction locktime | Four bytes, little endian |
| Previous outpoints | SHA256 of the concatenation of the serialized outpoints of all inputs |
| Previous output amounts | SHA256 of the concatenation of the eight-byte little-endian amounts of all spent outputs, in input order |
| Previous output scripts | SHA256 of the concatenation of the serialized `scriptPubKey` fields of all spent outputs, in input order, each including its CompactSize length |
| Input sequences | SHA256 of the concatenation of the four-byte little-endian sequences of all inputs |
| Outputs | SHA256 of the concatenation of the serialized outputs |
| Input index | Four bytes, little endian, starting at zero |

This construction uses the same transaction-wide component hashes as BIP 341 with its default hash type, under a different tag. The signature encoding is fixed and has no optional sighash byte.

## Verification

Use pure Ed448 with the empty context as defined in RFC 8032, sections 5.2.2 through 5.2.7. Decode the public key `A` and the first 57 bytes of the signature `R` using the canonical point decoding in section 5.2.3. Decode the final 57 bytes as the unsigned little-endian scalar `S`, requiring `S < L`, where `L` is the base-point order.

Reject a public key `A` for which `[4]A` is the identity. Compute the challenge `k` as specified in section 5.2.7 and require the cofactored equation `[4][S]B = [4]R + [4][k]A`. The exact equation and encoding rules are part of consensus, including when a library accepts a wider set of encodings or uses the alternative equation in RFC 8032.

The regtest verifier uses fixed-width field arithmetic and Bitcoin Core's existing Keccak permutation. It adds no cryptographic library or multiprecision dependency to consensus validation. The field unit test uses Boost multiprecision as an independent arithmetic oracle.

## Compatibility and validation cost

Nodes that enforce the rule accept a subset of the spends accepted by nodes that treat the witness program as unassigned. The prototype is for regtest. After activation it charges 1,000 units per native Ed448 input against the existing 80,000-unit block sigop limit. This provisional charge bounds the work of the reference verifier, including in blocks with existing signature types. A future BIP would need an independently reviewed verifier and cold-cache block benchmarks before fixing the deployment cost limit.

Build the prototype with `-DENABLE_EXPERIMENTAL_ED448=ON`. Set `-ed448activationheight=<height>` on regtest to test the consensus transition. Standard relay policy continues to reject spends of this experimental format. Use `-acceptnonstdtxn=1` on an isolated regtest node to exercise the mempool validation path.

## References

- [NSA joint statement of December 2, 2026](https://www.nsa.gov/Press-Room/Press-Releases-Statements/Press-Release-View/article/4662453/joint-statement-from-oncd-nsa-and-cisa-on-recent-advances-in-cryptographic-and/)
- [BIP 141](https://bips.dev/141/)
- [BIP 341](https://bips.dev/341/)
- [RFC 8032](https://www.rfc-editor.org/rfc/rfc8032)

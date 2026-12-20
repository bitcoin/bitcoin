# `secp521r1` Hierarchical Deterministic (HD) Key Module (`libp521/v4`)

`p521/include/secp521r1_hd.h` implements Roasbeef's `libp521/v4` HD key derivation
scheme over NIST P-521 (validated bit-for-bit against vendored `hd.txt` vectors).

## Specification

- **Master derivation (`hd/master`):**
  - `I = D(130, "hd/master", [seed])` (requires `32 <= seed_len <= 64`).
  - `sk = int(I[0..65]) mod n` (rejects `sk == 0`), `chaincode = I[66..129]` (64 bytes).
- **Hardened child derivation (`hd/hardened`, `index >= 0x80000000`):**
  - `I = D(130, "hd/hardened", [chaincode64, sk66, be32(index)])`.
  - `il = int(I[0..65]) mod n`, `child_sk = (sk + il) mod n` (`il == 0` is permitted per `libp521/v4`; only `child_sk == 0` is rejected).
  - `child_cc = I[66..129]`.
- **Normal (non-hardened) child derivation (`hd/normal`, `index < 0x80000000`):**
  - `I = D(130, "hd/normal", [chaincode64, packed66(pk), be32(index)])`.
  - `il = int(I[0..65]) mod n`, `child_pk = pk + il * G` (and `child_sk = (sk + il) mod n`; `il == 0` is permitted, rejecting only `child_sk == 0` / infinity).
- **Key identifier (`hd/id`):**
  - `id32 = D(32, "hd/id", [packed66(pk)])`.
  - Parent fingerprint = first 4 bytes of `id32`.
- **Extended key binary encoding (146 bytes):**
  - `[magic: 4 ("P521")][version: 1 (0x04)][codec: 1 (0x01 packed66)][kind: 1 (0x00 priv / 0x01 pub)][depth: 1]`
  - `[parent_fp: 4][child_index: 4 BE][chaincode: 64][key: 66 (sk66 or packed66(pk))]`
  - Total: `4 + 1 + 1 + 1 + 1 + 4 + 4 + 64 + 66 = 146` bytes.

# `secp521r1` Silent Payments Module

`p521/include/secp521r1_silentpayments.h` implements BIP 352-style Silent Payments
over NIST P-521 (`secp521r1`) using full `(x, y)` `packed66` public keys and
Roasbeef `libp521/v4` length-framed SHAKE256 domain separation.

## Domain-Separated Hashes

All Silent Payments scalar hashes use `libp521/v4` SHAKE256 `D(66, tag, ...)`
with top 7 bits masked (`h[0] &= 0x01`) and strict rejection if `0` or `>= n`
(rejection probability $(2^{521} - n) / 2^{521} < 2^{-260}$):

- **Input hash (`"sp/inputs"`):** `[outpoint_smallest36, packed66(A_sum)]`
- **Output tweak (`"sp/sharedsecret"`):** `[packed66(ecdh_shared_point), be32(k)]`
- **Label tweak (`"sp/label"`):** `[scan_key66, be32(m)]`

## P-521 Security Notes

- Full `(x, y)` keys eliminate taproot even-`y` negation ambiguity: every transaction
  output produces a single label candidate (`tx_output - unlabeled_output`), batched
  8 at a time with Montgomery's trick (`p521_ge_set_all_gej_var`).
- Because `(0, ±sqrt(b))` IS a valid point on NIST P-521 (whereas `y == 0` is never
  on curve), `prevouts_summary` and `label` validation check both coordinate range
  `< p`, `!fe_is_zero(&y)`, and `ge_is_valid_var` on untrusted bytes.
- `secp521r1_silentpayments_recipient_scan_outputs` validates `prevouts_summary` as
  untrusted data (returning `0` on corruption rather than aborting) and scrubs all
  secret intermediates (`scan_key_scalar`, `shared_secret`, per-iteration tweaks and
  label buffers) via `secp256k1_memclear_explicit`.
- **Constant-time scope (upstream parity):** Computing the ECDH shared secret
  (`p521_sp_create_shared_secret`) runs in constant time in `scan_key66` / sender
  secret keys via `p521_ecmult_const` and constant-time `ge_set_gej`. Matching
  upstream `libsecp256k1`'s Silent Payments module, the per-output tweak scalar `t_k`
  is explicitly declassified before `eckey_pubkey_tweak_add` (variable-time `ecmult`)
  because matching outputs are already branched on by the scanner; deployments that
  require hiding `t_k` from a local timing observer should treat scanning as sensitive.

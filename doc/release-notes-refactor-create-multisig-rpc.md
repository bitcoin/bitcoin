Updated RPCs
------------

- `createmultisig` now also accepts key expressions with origin
  (`[fingerprint/path]xpub`). With `address_type` `bech32` or `bech32m`, it
  returns a ranged, multipath `wsh(sortedmulti(...))` or
  `tr(musig(...),sortedmulti_a(...))` descriptor, with the keys sorted so the
  result does not depend on their order. Only the `descriptor` field is
  returned for key expressions; `address` and `redeemScript` are only returned
  for hex-encoded public keys, whose behavior is unchanged.

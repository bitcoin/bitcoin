Wallet
------

- Descriptors are no longer inferred for scripts containing public keys that
  are not on the curve, as the resulting descriptors could not be parsed. Such
  scripts are now reported as `raw()` or `addr()`. As a result, funding a
  transaction with a preselected multisig input that contains such a key now
  requires specifying the weight of the input, e.g. with `input_weights` in
  `fundrawtransaction`. Wallets that imported such a script with `raw()` now
  report its outputs as not solvable. (#37018)

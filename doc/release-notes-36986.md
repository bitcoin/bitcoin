Updated RPCs
------------

- The `walletprocesspsbt` RPC now accepts an `options` object as its second
  argument, with `sign`, `sighashtype`, `bip32derivs`, and `finalize`. Existing
  calls with positional or named arguments continue to work. (#36986)

Wallet
------

- Transactions not spending any inputs from the wallet are no longer
  rebroadcast, and are no longer re-added to the mempool on startup, unless
  the wallet has created an unconfirmed transaction that depends on them. It
  is now the sole responsibility of the sender to rebroadcast as necessary.
  Incoming transactions can be rebroadcast manually with the
  `rebroadcastwallettx` RPC. (#36398)

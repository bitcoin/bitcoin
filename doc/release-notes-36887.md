Wallet
------

- Loading a SQLite wallet that is missing its FLAGS record now fails with an
  error instead of aborting the node. `loadwallet` returns an error and the
  node keeps running. If the wallet is set to load at startup, initialization
  fails with a wallet loading error. (#36887)

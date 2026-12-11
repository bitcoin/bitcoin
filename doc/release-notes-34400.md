Wallet
------

- A new `-walletpar=<n>` option sets the number of threads the wallet uses
  when rescanning with block filters (`-blockfilterindex`). Block filters are
  then checked in parallel, which speeds up rescans. As with `-par`, `0`
  (the default) uses all available cores, a negative value leaves that many
  cores free, and at most 16 threads are used. Set `-walletpar=1` to rescan
  on a single thread. Rescans during initial block download always use a
  single thread. (#34400)

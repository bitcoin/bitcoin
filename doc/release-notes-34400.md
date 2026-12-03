Wallet
------

- Wallet rescans that use block filters (`-blockfilterindex=1`) now check the
  filters in parallel, which speeds up rescans. By default, every such rescan
  uses all available cores, up to 16 threads. Short rescans may use fewer
  threads, and rescans during initial block download use a single thread.

  The new `-walletpar=<n>` option changes the number of threads. As with
  `-par`, `0` (the default) uses all available cores and a negative value
  leaves that many cores free. Set `-walletpar=1` to rescan on a single thread.

  The limit applies to each wallet separately. Every wallet starts its own
  threads when it rescans, so rescanning several wallets at the same time can
  use up to `-walletpar` threads per wallet. (#34400)

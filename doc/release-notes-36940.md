Mining
------

- The IPC mining interface now rejects negative and NaN timeouts passed to
  `waitTipChanged` and `waitNext`. Previously, a negative or NaN timeout
  aborted debug builds in `waitTipChanged`, and release builds clamped
  negative values to zero and passed NaN through to the wait deadline. (#36940)

Command-line interface
----------------------

- `bitcoin-cli -generate` now reports an error returned by `generatetoaddress`
  and exits with a nonzero status, instead of printing `"blocks": null` and
  exiting successfully. (#36753)

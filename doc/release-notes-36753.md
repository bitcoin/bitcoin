RPC
---

- Single requests refused by `-rpcwhitelist` now get a JSON-RPC error with the
  new `RPC_METHOD_NOT_PERMITTED` (-38) code instead of an empty HTTP 403
  response. Legacy 1.x requests still get HTTP 403, now with the error in the
  body, JSON-RPC 2.0 requests get HTTP 200, and refused 2.0 notifications get
  HTTP 204 and no body, like other notifications. HTTP clients that check for a
  403 status after sending JSON-RPC 2.0 requests should check the error code
  instead. (#36753)

- A malformed single request from a user refused all methods by
  `-rpcwhitelistdefault=1` now gets the usual error instead of an empty HTTP
  403 response. (#36753)

Command-line interface
----------------------

- `bitcoin-cli` now prints the permission error when `-rpcwhitelist` refuses a
  call, over HTTP and over `-ipcconnect`, and exits with status 38, instead of
  exiting with status 1 after "server returned HTTP error 403" or an unrelated
  JSON error. See the RPC notes above. (#36753)

- `bitcoin-cli -generate` now reports an error returned by `generatetoaddress`
  and exits with a nonzero status, instead of printing `"blocks": null` and
  exiting successfully. (#36753)

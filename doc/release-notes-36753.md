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

- A batch containing a request refused by `-rpcwhitelist` still runs none of
  its requests, and now gets HTTP 200 with an error for each request instead of
  an empty HTTP 403 response: -38 for the refused requests, and the new
  `RPC_REQUEST_NOT_EXECUTED` (-39) for the others. (#36753)

- A batch containing a malformed request is now handled the same way for users
  listed in `-rpcwhitelist` as for other users: the malformed request gets its
  own error, and the other requests in the batch run. Previously, for listed
  users, a malformed request made the whole batch fail with an HTTP 400 or 500
  error, and none of its requests ran. (#36753)

Command-line interface
----------------------

- `bitcoin-cli` now prints the permission error when `-rpcwhitelist` refuses a
  call, over HTTP and over `-ipcconnect`, and exits with status 38, instead of
  exiting with status 1 after "server returned HTTP error 403" or an unrelated
  JSON error. See the RPC notes above. (#36753)

- `bitcoin-cli` commands that send batches, like `-getinfo`, now print the
  permission error when a request is refused, and exit with status 38, or 39
  when they report a request held back by a refused one. Previously they
  exited with status 1 after "server returned HTTP error 403", or "Batch must
  be an array" over `-ipcconnect`. (#36753)

- `bitcoin-cli -generate` now reports an error returned by `generatetoaddress`
  and exits with a nonzero status, instead of printing `"blocks": null` and
  exiting successfully. (#36753)

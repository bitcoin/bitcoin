RPC
---

The `getrawtransaction` (verbosity=2), `getblock` (verbosity=2 and verbosity=3), and the REST endpoint `/rest/block/` (with transaction details) now include two new optional fields in each transaction input when block undo data is available.

- `redeemScript`: the decoded redeem script for P2SH, P2SH-P2WPKH and P2SH-P2WSH inputs.
- `witnessScript`: the decoded witness script for P2WSH and P2SH-P2WSH inputs. (#31252)

Updated RPCs
------------

- `listreceivedbyaddress` now returns an `outpoints` array for each address.
  Each entry gives the `txid` and `vout` of an output included in the amount
  received, even if that output has since been spent. The `txids` array still
  contains one transaction ID per received output. (#37209)

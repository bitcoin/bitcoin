Updated RPCs
------------

- The `getrawtransaction` and `gettxoutproof` RPCs now return an internal error
  when block files cannot be read or are corrupt, or when a readable
  transaction index entry refers to missing or mismatched data.
  Previously, they reported the transaction as missing. (#35728)

- Similarly, the `utxoupdatepsbt` and `descriptorprocesspsbt` RPCs now return
  an internal error in this case, instead of silently continuing without the
  transaction data. (#35728)

Updated REST APIs
-----------------

- The `/rest/tx/<TX-HASH>` endpoint now returns an internal error when block
  files cannot be read or are corrupt, or when a readable transaction index
  entry refers to missing or mismatched data.
  Previously, it reported the transaction as not found. (#35728)

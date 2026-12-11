Updated RPCs
------------
Signalling for RBF is not necessary for replacing transactions due
to nodes being fullrbf and the wallet doesn't need to opt into it
by default.

Therefore, the `replaceable` argument in several RPC requests has
been marked deprecated and passing a value will not be possible in
the next major release. For now, the `-deprecatedrpc=bip125` startup
option can be used to pass a replaceable value. Affected RPCs are
`createrawtransaction`, `fundrawtransaction`, `createpsbt`,
`walletcreatefundedpsbt`, `send`, `sendtoaddress`, `sendmany`,
`sendall`, `bumpfee`, and `psbtbumpfee`. (#35433)


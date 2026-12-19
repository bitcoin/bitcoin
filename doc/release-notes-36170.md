P2P and network changes
-----------------------

With `-listenonion` enabled, nodes configured with normal `-bind` options (but no dedicated onion bind) now skip automatic onion service creation instead of forwarding Tor connections to the normal `-bind`.
These nodes start with their configured listeners and keep Tor control available for outbound proxy discovery, logging a warning after authenticating with Tor.
This avoids accepting both clearnet and incoming Tor connections on the same address and port, which could misclassify incoming Tor connections and grant them unintended IP-based whitelist permissions.
If you use only normal `-bind` options and want to accept incoming Tor connections, add an explicit `-bind=<addr>:<port>=onion` reachable from the Tor daemon.
Nodes without `-bind` options (including those using only `-whitebind`) retain the default dedicated onion listener.
When `-listenonion` is enabled, wildcard onion binds are rejected, so use a specific address such as `-bind=127.0.0.1:<port>=onion` instead.
With `-listenonion=0`, wildcard onion binds are still accepted, but incoming connections to them are not identified as Tor connections. (#36170)

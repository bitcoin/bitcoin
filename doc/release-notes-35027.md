P2P and network changes
-----------------------

- A new `-outboundbind=<addr>` option binds outgoing clearnet connections to
  the given local source address. One IPv4 and one IPv6 address can be
  configured independently. The address must be assigned to a local
  interface. Connections over Tor, I2P and CJDNS are not affected. If
  `-proxy` is configured for an address family, `-outboundbind` has no
  effect on that family, and a warning is logged at startup. Existing
  `-bind` semantics are unchanged. (#35027)

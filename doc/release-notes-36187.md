RPC
---

- Rather than only requiring one successful listen port binding, we now switch
  back to by default requiring *all* binds to succeed. The only exceptions are:
  * If binding the default IPv4 port succeeds, IPv6 becomes optional.
  * If binding the default IPv4 port fails *and* the IPv4 stack is unusable, we
    tolerate only using the default IPv6 port.

  This brings us closer to the behavior before Bitcoin Core v0.12 where the
  switch from Boost.Asio to libevent subtly changed behavior from requiring IPv4
  with IPv6 being optional into requiring either IPv4 *or* IPv6. The latter
  behavior was slightly unsafe as other processes could hijack the IPv4 port
  ahead of bitcoind and thereby be handed the credentials from bitcoin-cli or
  similar clients. (#36187)

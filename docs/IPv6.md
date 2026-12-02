# IPv6

Native IPv6 needs a build with `ENABLE_IPV6`, which is on by default (see
[INSTALL.md](INSTALL.md)). A build with `-DENABLE_IPV6=NO` uses IPv4 only. The server side, advertising our
address at login and receiving IPv6 sources, is in
[IPv6_Server_Sources.md](IPv6_Server_Sources.md).

## Listener and outbound dials

`AddressFamilies` selects the ed2k TCP listener: `1`, the default, is a dual-stack listener, and
`0` is IPv4 only. It is in the Connection preferences tab (aMule, amulegui and the Web UI), in
amuleapi as `connection.ip_versions`, or in `amule.conf`, and it takes effect only after a
restart. When the host cannot open an IPv6 socket, the listener falls back to IPv4 and the log
says so.

With `1`, aMule also dials native IPv6 peers. That includes Kad sources that are firewalled on
IPv4 and publish an IPv6 address (eMuleAI's `ip6` tag), when we are firewalled too.

"Bind local address to IP" (`Address` in `amule.conf`) set to an IPv4 address keeps aMule on IPv4
whatever `AddressFamilies` says: the listener stays on that address, and aMule neither dials IPv6
peers nor takes IPv6-only sources.

## Advertising our address to peers

`AdvertiseIPv6Mode`, in the same tab (amuleapi: `connection.ipv6_advertising`), tells peers our
stable IPv6 address. It applies at once:

| Value | Meaning |
| --- | --- |
| `0` | When verified (the default) |
| `1` | Always |
| `2` | Never |

`1` is what the old `AdvertiseIPv6=1` meant. Choose it only if the ed2k TCP port accepts inbound
IPv6 connections, because eMuleAI peers then dial only that address.

On a host with several interfaces, such as Ethernet and Wi-Fi on one LAN, the address comes from
the interface that IPv6 traffic leaves through, when that interface has a stable address. The
"Bind to network interface" setting overrides this.

In every mode, advertising stops for up to a day when several unrelated peers see us arriving from
a prefix this host does not hold (IPv6 NAT) and none has confirmed ours.

aMule, amulegui and the Web UI show a peer's IPv6 address when it has no IPv4 one, in the client
details and in the address column of the client lists. amuleapi has the peer's IPv6 address in the
`ipv6` field of the client objects.

Connecting to a server over an IPv6 transport is out of scope.

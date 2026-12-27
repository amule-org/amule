# IPv6

Native IPv6 needs a build with `ENABLE_IPV6`, which is on by default (see
[INSTALL.md](INSTALL.md)). A build with `-DENABLE_IPV6=NO` uses IPv4 only. The server side, advertising our
address at login and receiving IPv6 sources, is in
[IPv6_Server_Sources.md](IPv6_Server_Sources.md).

## Listener and outbound dials

`AddressFamilies` selects the ed2k TCP listener and the client UDP socket: `1`, the default, makes
both dual-stack, and `0` keeps them on IPv4. It is in the Connection preferences tab (aMule,
amulegui and the Web UI), in amuleapi as `connection.ip_versions`, or in `amule.conf`, and it takes
effect only after a restart. When the host cannot open an IPv6 socket, both fall back to IPv4: the
log says so for the listener, and the network summary shows the address each socket is bound to.
The client UDP socket carries ed2k client UDP to IPv6 peers too, so a source reached over IPv6 is
reasked without a new TCP connection. That includes a source known by its IPv4 that said hello
over IPv6: a LowID's NAT usually drops a reask to the IPv4, and a HighID last met over IPv6 may
know us by our IPv6 alone, so the reask goes to that IPv6. When a reask goes unanswered, the next
one goes to the other address. No reask leaves from an address of ours that changed since our last
hello with the source, since the uploader matches a reask by the address of that hello. An
OP_QUEUEFULL counts as an answer only when our last ask found the queue full too: to a source that
has us queued it means the reask was not matched. While we are LowID on IPv4 and Kad is firewalled
or off, no direct reask goes to a source's IPv4: at a shared address the uploader may not tell us
from another user. A source's IPv6 is still reasked while we advertise a global IPv6, which is
ours alone and which our TCP connections leave from too. A LowID source we know over IPv6 gets no
reask through its Kad buddy: it could not match one. Uploading, aMule also matches a reask
from the IPv6 that a peer known by its IPv4 last said hello from. It matches one from an IPv6 that a
peer only advertised too, if the peer itself did so (one from a source record does not count), the
UDP port is the peer's, and no other waiting peer advertised it. A peer that said hello from the
address comes first. Obfuscation keys an IPv6 peer with
eMuleQt's 35-byte layout, which takes the sender's IPv6. A NAT-T datagram to an IPv6 peer leaves
from our advertised IPv6 or, with none, from the local IPv6 aMule chose, obfuscated when we have the
peer's hash. Any other obfuscated datagram to an IPv6 peer leaves from our advertised IPv6 or is not
sent. When we advertise a global IPv6, every IPv6 datagram leaves from it, plain ones too, as TCP
does. With no advertised IPv6 a datagram that is not NAT-T goes plain from the system's choice,
unless obfuscation is required: then a reask or a reply to one that cannot be obfuscated is not
sent, for IPv4 peers too. A destination we could not key (unique-local, link-local, documentation or
scoped) is not sent to. No datagram goes to an IPv6 peer while a proxy is in use, since the proxy
carries IPv4 only. Kad stays on IPv4. uTP accepts a stream from an IPv6 peer a rendezvous named,
and dials one in the usual transport order. In a build with QUIC, the
QUIC frames also take an IPv6 peer. An empty `OP_HOLEPUNCH` from an IPv6 endpoint an ed2k-server
or eNode-go `0x61` named is accepted, and the requester of a `0x61` with only an IPv6 endpoint dials
it, which needs the hash the `0x61` carries, in the usual transport order (the preferred
transport first, unless the peer is known to lack it); with "require obfuscation" it sends no
datagram it cannot key. When the `0x61` also
names an IPv4 endpoint, the requester dials that one first and the IPv6 one only when no stream to
the peer is up 2 s later. A served node also
sends one NAT-T frame over IPv6: the `0x11` handoff to the IPv6 endpoint a forwarded Kad rendezvous
named, repeating every 2 s until the requester's link, QUIC or uTP, comes up or the punch window
ends, never dialing it ([NAT_T_Protocol.md](NAT_T_Protocol.md)). It also tells its Kad buddy its own
IPv6 endpoint, also with "Advertise IPv6" set to "Never": the buddy passes it only to a requester that
named its own, which then punches it, so firewalls on both sides open. That is an extra way beside the
IPv4 punches and dials, which it neither replaces nor delays. As a requester that serves a
transport that runs over IPv6, aMule names its IPv6 endpoint in its own Kad rendezvous (the
`0x01` element), reads a `0x11` only while that rendezvous is pending and names the target's
hash, and dials the frame's source over a transport the frame's list names, or in the usual
order when the frame has no list. It names its IPv6 endpoint in neither place while a proxy is in use:
the proxy carries IPv4 only, and the endpoint would show the address behind it. Every other
NAT-T frame stays on IPv4. The server UDP socket stays on IPv4, with two exceptions. It is bound
dual-stack, and once per ping round to the connected server, in the obfuscated branch and in the
plain one, it also sends one status request to the IPv6 the server announced (`ST_IPV6`): plain
(`0x96`) at its UDP port (TCP port + 4) or, when the server announces bit `0x02` of `ST_NATT_IPV6`,
and the server UDP crypt layer is enabled, the raw crypt ping (a nonzero random 4-byte challenge
plus up to 15 random bytes, not encrypted) at its obfuscation port (TCP port + 12). The reply to the
crypt ping comes from TCP port + 12, encrypted with the ping's challenge as base key; it is taken
only if it decrypts to `0xE3 0x97` echoing that challenge. The plain and the obfuscated challenge
are kept apart. When the crypt ping has no answer after 20 s, one plain request goes to TCP port + 4
(checked every 5 s); requests stay plain until a plain answer re-arms the crypt route. Under
"require obfuscation", while an obfuscated keepalive over IPv6 waits for the /64 key or the port
(below), the same request also goes at once after a login and then at most every 20 min. It leaves
from the source NAT-T datagrams use (`NatTSourceIPv6()`: our advertised IPv6, else the local one
aMule chose). Only that server's `0x97` answer, from that address and the port of its route, is
taken. It writes users, files, ping, maximum users, soft and hard file limits and LowID users, and,
apart from the IPv4 fields, the /64 key and the UDP obfuscation port; it does not write the IPv4 UDP
key, flags, IPv4 obfuscation ports, failure counter or description, which stay with the IPv4
exchange. A receive error without an IPv4 address is ignored. The other exception is a server we are
not logged in to: when one of its sources needs a cross-server NAT callback over IPv6, the raw crypt
ping goes to the IPv6 it describes, and its answer brings only the /64 key and the port
([NAT_T_Protocol.md](NAT_T_Protocol.md#cross-server-nat-callback-over-ipv6-ed2k-server-0992)).
Searches and source requests stay on IPv4. The ping to the connected server needs no NAT-T. It is
not sent for an address the server IP filter refuses or without a usable IPv6 of our own; with a
proxy the datagram is discarded on the way out (`CMuleUDPSocket::SendTo`), so it does not leave.
One datagram also goes to a server over IPv6: when the server announces that it takes the NAT-T
keepalive over IPv6, and its own IPv6 address, a LowID client in a build with IPv6 and NAT traversal
also sends its proof keepalive there from the client UDP socket, so the server can pass our IPv6
UDP endpoint to peers.
The same `0x97` answer carries the /64 key and the UDP obfuscation port an obfuscated keepalive over
IPv6 needs under "require obfuscation"; aMule keeps them apart from the IPv4 server key and drops
the key when our /64 changes ([NAT_T_Protocol.md](NAT_T_Protocol.md)).
Nothing is sent over IPv6 without a usable IPv6 source, to a server address the IP filter refuses,
or while obfuscation is required and the keepalive cannot be obfuscated.

With `1`, aMule also dials native IPv6 peers. That includes Kad sources that are firewalled on
IPv4 and publish an IPv6 address (eMuleAI's `ip6` tag), when we are firewalled too.

"Bind local address to IP" (`Address` in `amule.conf`) set to an IPv4 address keeps aMule on IPv4
whatever `AddressFamilies` says: the listener and the UDP sockets stay on that address, and aMule
neither dials IPv6 peers nor takes IPv6-only sources. While an address is set, the IPv6 choices in
the Connection tab and the Web UI are disabled under a note that says why, and the log says so at
startup. The setting takes an IPv4 address or a host name: the preferences and amuleapi refuse an
IPv6 address. One set in `amule.conf` is ignored, and aMule listens on all IPv4 addresses without
IPv6. To keep IPv6 and still pin aMule to one network, such as a VPN, use "Bind to network
interface" instead.

## Opening the router's IPv6 firewall

With "Open ports on the router (UPnP, PCP)" on (`UPnPEnabled` in `amule.conf`), aMule asks the
router to open its IPv6 firewall for the ed2k TCP port and the client UDP port. Each pinhole names
the address chosen as described below, and opens only while its socket accepts IPv6. The client UDP
port needs UDP to be on. The server UDP port gets no pinhole: its only IPv6 datagram is the
answer to a request we sent.

aMule asks with PCP first. If PCP fails, for example on a router that refuses PCP over IPv6, it
asks with UPnP IGD2 (`WANIPv6FirewallControl`). The router keeps a separate entry for each pinhole,
and aMule gives each to PCP or to IGD2, not to both. aMule asks for a one-hour lease, renews it,
moves the pinholes when a port or the address changes, and closes them when it exits.

## Advertising our address to peers

`AdvertiseIPv6Mode`, in the same tab (amuleapi: `connection.ipv6_advertising`), tells peers our
stable IPv6 address. It applies at once:

| Value | Meaning |
| --- | --- |
| `0` | When verified (the default) |
| `1` | Always |
| `2` | Never |

With `2`, a Kad rendezvous still names our IPv6 endpoint, to our own buddy and to the other side.

`1` is what the old `AdvertiseIPv6=1` meant. Choose it only if the ed2k TCP port accepts inbound
IPv6 connections, because eMuleAI peers then dial only that address.

On a host with several interfaces, such as Ethernet and Wi-Fi on one LAN, the address comes from
the interface that IPv6 traffic leaves through, when that interface has a stable address. The
"Bind to network interface" setting overrides this.

In every mode, advertising stops for up to a day when several unrelated peers see us arriving from
a prefix this host does not hold (IPv6 NAT) and none has confirmed ours.

## Checking the advertising state

"When verified" advertises the address once one of these has proved it:

- An ed2k server that announces the dial-back probe connects to the address and reports that it
  reached it.
- A peer outside our /48 connects to the address. This proof lasts 24 h. A peer can only learn
  the address once we advertise it, so in practice this follows a server probe or "Always".

A failed server probe stops advertising until the server probes again. Kad does not check the
address. It only publishes the address that we advertise.

The "ED2K Info" tab below the server list in aMule and amulegui shows the chosen address and the
state, also while ed2k is disconnected. amulecmd shows them in `status`, the Web UI in the ED2K info
panel, and amuleapi in the `ipv6` object of `GET /api/v1/status`. The states, in the order aMule
checks them:

| State | Advertised | Meaning |
| --- | --- | --- |
| Off: IPv4 only | No | `AddressFamilies` is `0`. |
| Off: a proxy is in use | No | The proxy carries IPv4 only. |
| Off: the listener does not accept IPv6 | No | "Bind local address to IP" is an IPv4 address, or the host could not open an IPv6 socket. |
| No global IPv6 address | No | No interface has a global IPv6 address. |
| Not advertised: set to Never | No | `AdvertiseIPv6Mode` is `2`. |
| Not advertised: peers see us from another prefix | No | The IPv6 NAT check above stopped advertising. |
| Advertised (Always), but the server could not reach it | Yes | `AdvertiseIPv6Mode` is `1`, and the server's probe failed. Open the ed2k TCP port for IPv6. |
| Advertised: set to Always | Yes | `AdvertiseIPv6Mode` is `1`. |
| Not advertised: the server could not reach this address | No | The server's probe failed. Open the ed2k TCP port for IPv6. |
| Advertised: verified by the server | Yes | The server's probe reached the address. |
| Advertised: verified by an incoming connection | Yes | A peer outside our /48 connected in the last 24 h. |
| Waiting for the server's probe | No | The server announces the probe and has not answered yet. |
| Not advertised: not verified yet | No | No server that probes is connected, and no peer has connected over IPv6. |

aMule, amulegui and the Web UI show a peer's IPv6 address when it has no IPv4 one, in the client
details and in the address column of the client lists. amuleapi has the peer's IPv6 address in the
`ipv6` field of the client objects.

Connecting to a server over an IPv6 transport is out of scope.

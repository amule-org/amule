# NAT-T UDP EAQC CAPS/CAPS_ACK

This document specifies aMule's capability exchange for the eMuleAI NAT-T UDP
path. A QUIC build answers a valid CAPS with a CAPS_ACK,
subject to the rate limit below. It sends CAPS itself, and dials QUIC, only on a
NAT-T rendezvous (an ed2k-server hole punch, a NAT callback or a Kad rendezvous;
see the sections below), where QUIC and uTP are each other's fallback
([Sender behavior](#sender-behavior)). On eMuleAI's own direct NAT-T path,
eMuleAI dials aMule's inbound QUIC endpoint when it is the downloader, and
aMule dials a type 6 eMuleAI as it dials any type 6 source
([Direct NAT-T path](#direct-nat-t-path-kad-type-6)). The exchange does not
change the normal eD2k handshake. The QUIC dial has been tested live against
aMule, eMuleQt and eMuleAI 1.6.

## Wire values

Every value on the wire that this document uses, with its name in the source. One value can mean
different things in different fields (`0x100000` is three different flags below), so always read it
with its field.

| Value | Name | Field or transport | Use |
| --- | --- | --- | --- |
| `0xC5` | `OP_EMULEPROT` | Client UDP and TCP protocol byte | Carries the client opcodes below |
| `0xA1` | `OP_HOLEPUNCH` | Client UDP opcode under `0xC5` | Empty peer punch ([Punch schedule](#punch-schedule-and-port-sweep)) |
| `0xAB` | `OP_NATT_SOURCE_ECHO` | Client UDP opcode under `0xC5` | The source a punched peer's undecodable datagram came from ([Split TCP and UDP exit](#split-tcp-and-udp-exit)) |
| `0xAA` | `OP_NATT_ENDPOINT_HINT` | Client UDP opcode under `0xC5` | A buddy tells a requester the served node's endpoint ([Kad buddy rendezvous](#kad-buddy-rendezvous)) |
| `0x95` | `OP_DIRECTCALLBACKREQ` | Client UDP opcode under `0xC5` | Direct callback request to a type 6 source ([Direct NAT-T path](#direct-nat-t-path-kad-type-6)) |
| `0x94` | `OP_REASKCALLBACKUDP` | Client UDP opcode under `0xC5` | A reask through the source's buddy; carries a `0xA0` |
| `0x9A` | `OP_REASKCALLBACKTCP` | Client TCP opcode under `0xC5` | The buddy relays a `0x94` to the served node |
| `0xFFFFFFFF` | none | IPv4 field of a `0x9A` | An IPv6 requester follows: 16 address bytes and the port |
| `0xA0` | `OP_RENDEZVOUS` | Control opcode inside a `0x94` or `0x9A` | NAT-T rendezvous request |
| `0xAD` | `OP_KADCALLBACK_CRYPT` | Control opcode inside a `0x94` or `0x9A` | A Kad callback requester's crypt fields ([Obfuscated Kad buddy callbacks](#obfuscated-kad-buddy-callbacks)) |
| `0x52` | `KADEMLIA_CALLBACK_REQ` | Kad UDP opcode | A requester asks a source's buddy for a callback; 55 bytes with the crypt fields |
| `0x99` | `OP_CALLBACK` | Client TCP opcode under `0xC5` | The buddy relays a `0x52` to the served node |
| `0x01` | `kExtRequesterUdp6` | Element type in the extension block after a `0xA0` | The requester's IPv6 UDP endpoint |
| `0x02` | `kExtServedUdp6` | Element type in the served node's block, after a refresh (`0x51`) and a `0xAA` | The served node's IPv6 UDP endpoint |
| `0x03` | `kExtReadsHintBlock` | Element type in the extension block after a `0xA0` | Empty: the requester reads a block after a `0xAA` |
| `0xB2` | `OP_UDPRESERVEDPROT2` | Client UDP protocol byte | NAT-T frames; the next byte is the frame type ([Datagram envelope](#datagram-envelope)) |
| `0x00` | `OP_NATT_FRAME_UTP` | Frame type after `0xB2` | uTP datagram |
| `0x01` | `OP_NATT_FRAME_QUIC` | Frame type after `0xB2` | QUIC datagram |
| `0x02` | `OP_NATT_FRAME_CAPS` | Frame type after `0xB2` | Capability request |
| `0x03` | `OP_NATT_FRAME_CAPS_ACK` | Frame type after `0xB2` | Capability answer |
| `0x04` | `OP_NATT_FRAME_FAILED` | Frame type after `0xB2` | A NAT-T request that will not be served ([Failure frame](#failure-frame)) |
| `0xFF` | `OP_NATT_FRAME_KEY` | Frame type after `0xB2` | Key frame ([Key frame](#key-frame-quic-and-utp-datagram-obfuscation)) |
| `0x11` | `OP_NATT_FRAME_IPV6HANDOFF` (eMuleQt) | Frame type after `0xB2` | The IPv6 handoff a served node sends to a requester whose forwarded `0xA0` carried its IPv6 endpoint ([Kad buddy rendezvous](#kad-buddy-rendezvous)); aMule sends it, and as a requester reads it and dials its source, only while the rendezvous it sent is pending |
| `0x08` | `EAQC_CAP_DIRECT_CALLBACK` | CAPS options bit | Direct UDP callback ([Options](#options)) |
| `0x40` | `EAQC_CAP_QUIC` | CAPS options bit | QUIC NAT-T |
| `0x80` | `EAQC_CAP_UTP` | CAPS options bit | uTP NAT-T |
| `0x0B` | `INVALID_TOKEN` | QUIC CONNECTION_CLOSE error code | An expired or foreign Retry token ([Inbound QUIC admission](#inbound-quic-admission)) |
| `0x51` | `KADEMLIA_FINDBUDDY_REQ` | Kad UDP | Buddy request; its connect options declare NAT-T |
| `0x5A` | `KADEMLIA_FINDBUDDY_RES` | Kad UDP | Buddy offer |
| `0x60` | `KADEMLIA2_PING` | Kad UDP | Keeps our NAT mapping open ([Requester](#requester)) |
| `0x61` | `KADEMLIA2_PONG` | Kad UDP | Names our UDP port as the contact saw it |
| `0x08` | `CONNECT_OPT_DIRECT_UDP_CALLBACK` (eMuleAI) | Connect options bit | Direct UDP callback |
| `0x20` | `CONNECT_OPT_NATT_ENDPOINT_HINT` (eMuleAI) | Connect options bit of a `0xA0` | Asks the buddy for an endpoint hint |
| `0x40` | `CONNECT_OPT_NAT_TRAVERSAL_QUIC` (eMuleAI) | Connect options bit | QUIC NAT-T ([Availability and discovery](#availability-and-discovery)) |
| `0x80` | `CONNECT_OPT_NAT_TRAVERSAL_UTP` (eMuleAI) | Connect options bit | uTP NAT-T |
| `0x60` | `OP_LOWID_HOLEPUNCH_REQUEST` | Server TCP, client to server | Ask for a punch to a LowID ([ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch)) |
| `0x61` | `OP_LOWID_HOLEPUNCH_INFO` | Server TCP, server to client | The other side's endpoint; 25, 29, 30, 36 or 54 bytes |
| `0x62` | `OP_LOWID_HOLEPUNCH_FAIL` | Server TCP, server to client | The server can't punch |
| `0x1C` | `OP_CALLBACKREQUEST` | Server TCP, client to server | Stock server callback request |
| `0x36` | `OP_CALLBACK_FAIL` | Server TCP, server to client | The server refuses a callback |
| `0x9A` | `OP_GLOBGETSOURCES` | Server UDP, client to server | Source request ([Missing server UDP key](#missing-server-udp-key)) |
| `0x9B` | `OP_GLOBFOUNDSOURCES` | Server UDP, server to client | Source answer |
| `0x9F` | `OP_NATT_KEEPALIVE` | Server UDP, client UDP socket to server | Tells the server our UDP endpoint; user hash alone or proof |
| `0x37` | `OP_NAT_CALLBACKREQUESTED` | Server TCP, server to client | Callback or wake ([NAT callback](#nat-callback-eserver-1715)) |
| `0xA6` | `OP_NAT_CALLBACKREQUEST` | Server UDP, client to server | Callback request, same server or [cross-server](#cross-server-nat-callback-ed2k-server-0986) |
| `0xA7` | `OP_NAT_CALLBACKREQUESTED_UDP` | Server UDP, server to client | Callback or cross-server answer |
| `0xF9` | `CT_EMULE_UDPPORTS` | Login tag | Our UDP ports, so a `0x60` can name us |
| `0x20` | `CT_SERVER_FLAGS` | Login tag | Bits below; bits 9-11 are our crypt options |
| `0x1000` | `SRVCAP_NAT_CALLBACK` | `CT_SERVER_FLAGS` bit | NAT callback opt-in |
| `0x100000` | `SRVCAP_WAKE_KEEPALIVE` | `CT_SERVER_FLAGS` bit | We answer a wake with a `0x9F` burst (hole-punch extension opt-in) |
| `0x1000` | `SRV_TCPFLG_NAT_CALLBACK` | `OP_IDCHANGE` TCP flag | NAT callback support |
| `0x20000` | `SRV_TCPFLG_LOWID_HOLEPUNCH` | `OP_IDCHANGE` TCP flag | ed2k-server hole punch support |
| `0x100000` | `SRV_TCPFLG_PUNCH_WAKE` | `OP_IDCHANGE` TCP flag | A `0x60` wakes the target first and waits for its `0x9F` (hole-punch extension) |
| `0x100000` | `SRV_UDPFLG_FOREIGN_NAT_CALLBACK` | Server status UDP flag | Takes a cross-server `0xA6`; its wake waits for the target's `0x9F`. ed2k-server sets it only with the TCP bit |
| `0xAC` | `ST_NATT_TOKEN` | `OP_SERVERIDENT` tag | Session token, new at every login; never on UDP |
| `0xA7` | `ST_NATT_IPV6` | `OP_SERVERIDENT` tag; also in `0xA3` (`OP_SERVER_DESC_RES`), to clients of other servers | u8 bit mask. `0x01`: the server takes the proof `0x9F` over IPv6 into a separate slot and appends the peer's IPv6 endpoint to `0x61`. `0x02`: IPv6 obfuscated UDP, which ed2k-server 0.9.91 announces once both of its IPv6 listeners bind. aMule uses `0x01` for the plain proof `0x9F` over IPv6 and `0x02` for the obfuscated one under "require obfuscation". `0x04`: the [cross-server NAT callback over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992) |
| `0xAE` | `ST_IPV6` | `OP_SERVERIDENT` tag; also in `0xA3` (`OP_SERVER_DESC_RES`), to clients of other servers | hash16, the server's own IPv6 in 16 network-order bytes. aMule uses it only when it is a global unicast address with no scope. The same id is `CT_MOD_IP_V6` in a client hello |
| `0xA9` | `ST_NATT_PROOF` | `OP_SERVERIDENT` tag | u32 = 1: the server takes a proof `0x9F` |
| `0x92` | `ST_UDPFLAGS` | `OP_SERVERIDENT` tag | The server's UDP flags, the same word as in its status answer |
| `0xAA` | `CT_MOD_MISCOPTIONS` | Hello tag | Bit 1 (`0x02`, `MOD_MISCOPT_NAT_TRAVERSAL`) uTP NAT-T, bit 4 (`0x10`, `MOD_MISCOPT_NAT_TRAVERSAL_QUIC`) QUIC NAT-T, bit 12 (`0x1000`, `MOD_MISCOPT_KADCALLBACK_CRYPT`) a buddy that relays a Kad callback's crypt fields |

aMule names the server flags after what they do. The servers' own sources use other names:

| Value | Field | aMule | ed2k-server | eNode-go |
| --- | --- | --- | --- | --- |
| `0x1000` | `CT_SERVER_FLAGS` bit | `SRVCAP_NAT_CALLBACK` | `SRVCAP_NATTRAVERSAL` | `SrvCapNatTraversal` |
| `0x1000` | `OP_IDCHANGE` TCP flag | `SRV_TCPFLG_NAT_CALLBACK` | `SRVCAP_NATTRAVERSAL` | `FlagNatCallback` |
| `0x20000` | `OP_IDCHANGE` TCP flag | `SRV_TCPFLG_LOWID_HOLEPUNCH` | `SRVFLG_LOWID_HOLEPUNCH` | `FlagHolePunch` |
| `0x100000` | `CT_SERVER_FLAGS` bit | `SRVCAP_WAKE_KEEPALIVE` | `SRVFLG_HOLEPUNCH_EXT` | `SrvCapHolePunchExt` |
| `0x100000` | `OP_IDCHANGE` TCP flag | `SRV_TCPFLG_PUNCH_WAKE` | `SRVFLG_HOLEPUNCH_EXT` | `FlagHolePunchExt` |
| `0x100000` | Server status UDP flag | `SRV_UDPFLG_FOREIGN_NAT_CALLBACK` | `SRVFLG_HOLEPUNCH_EXT` | `FlagForeignCallback` |

The server takes a plain `0x9F` at its TCP port + 4, and the server-way obfuscated datagrams at
the obfuscation UDP port it advertises.

## Availability and discovery

The exchange is compile-time gated by `ENABLE_QUIC`, on by default, which defines
`AMULE_QUIC_TRANSPORT` for the core targets. A QUIC build has no runtime switch
for it. A build without QUIC support drops CAPS without
responding and logs the throttled unsupported-frame event. The outbound CAPS and
QUIC dial also need `ENABLE_NAT_TRAVERSAL`, which provides the rendezvous they
run on.

While we are firewalled, the hello's `CT_MOD_MISCOPTIONS` declares the
transports we serve: bit 4 (`0x10`, `MOD_MISCOPT_NAT_TRAVERSAL_QUIC`) for QUIC
and bit 1 (`0x02`, `MOD_MISCOPT_NAT_TRAVERSAL`) for uTP, the same transports
that the Kad `0x51` (`KADEMLIA_FINDBUDDY_REQ`) declares (see
[Kad buddy rendezvous](#kad-buddy-rendezvous)).
eMuleAI needs them: once a uTP or QUIC stream connects it forgets the
`CAPS_ACK`, and it asks for a file only when the peer's hello declares the
stream's transport. Without the bit it closes the stream and dials again. A
HighID sends neither bit: a peer reaches it over TCP, and eMuleAI's callback to
a peer whose hello declared a transport tries that transport before TCP.

A source we have not met declares its transports elsewhere. eMuleAI sets
`0x80` (uTP) and `0x40` (QUIC) in the connect options of its Kad source records
(`TAG_ENCRYPTION`), and in a source-exchange answer to a peer whose hello
declares NAT-T. eMuleQt sets `0x40` in the connect options of its Kad records
like eMuleAI, and also adds a Kad tag `nat` (uint8, bit 0 for QUIC) that aMule
does not need. aMule keeps what a record or an answer declares for each source,
apart from the hello's bits, and each copy of the source adds its own. It is
another node's word: a path may use it to pick what to try, never as proof.

aMule declares its own in the same place: while firewalled, the
`TAG_ENCRYPTION` of its type 3, 5 and 6 file records carries `0x80` and `0x40`
for the transports it serves, the same ones its hello and its `0x51` declare.
A HighID record (types 1 and 4) does not, since a peer reaches it over TCP, nor
does a type 7, which names no IPv4 route, nor the Kad pointer record, which
gives only the buddy route (eMuleQt's has no `0x40` either). aMule publishes no
`nat` tag: it says nothing `0x40` does not, and eMuleQt reads `0x40` too since
ModderMule/emule-qt#280. With these bits a firewalled eMuleAI dials a type 6
aMule over uTP or QUIC directly. A firewalled eMuleQt keeps a type 6 aMule that
declares `0x40`, and aMule serves its direct path: an `OP_DIRECTCALLBACKREQ`
(`0x95`) carrying a NAT-T bit it serves gets a punch, not a TCP dial-back (see
[Direct NAT-T path](#direct-nat-t-path-kad-type-6)).

## Datagram envelope

A CAPS or CAPS_ACK datagram is:

```text
0xB2 (OP_UDPRESERVEDPROT2) | type | EAQC payload (54 bytes)
```

The type byte is `0x02` (`OP_NATT_FRAME_CAPS`) for CAPS and `0x03`
(`OP_NATT_FRAME_CAPS_ACK`) for CAPS_ACK. aMule sends exactly 54 bytes; a
receiver reads the first 54 and ignores the rest, as eMuleAI and eMuleQt do.
CAPS is obfuscated with the dialled peer's hash and CAPS_ACK with the sender
hash from CAPS, when the sender has a key IP toward the peer (see
[Split TCP and UDP exit](#split-tcp-and-udp-exit)), UDP obfuscation is enabled
and that hash is not all zero. Otherwise it goes plain, except under "require
obfuscation", where it is not sent.
`0xB2` is a reserved UDP protocol byte, not an eD2k opcode; the type byte
selects the frame. The constants are defined in
[`src/include/protocol/Protocols.h`](../src/include/protocol/Protocols.h).

A uTP frame (`0x00`, `OP_NATT_FRAME_UTP`) or QUIC frame (`0x01`, `OP_NATT_FRAME_QUIC`) carries
at most 1222 bytes. With the envelope and the 8-byte obfuscation header, the UDP payload then
fits the IPv6 minimum link, 1232 bytes. aMule asks its QUIC peer for the same with the
`max_udp_payload_size` transport parameter. aMule's UDP socket sets no DF, so Path MTU Discovery
would accept a larger size whose packets pass only by fragmenting, and a path that drops some
fragments, as some mobile networks do, would then lose that share of every packet.

## EAQC payload layout

All offsets below are relative to the first byte after the type byte. Integers
are little-endian where an integer encoding is shown; hashes are copied as
16-byte values.

| Offset | Size | Field | Encoding/value |
| ---: | ---: | --- | --- |
| 0 | 4 | Magic | ASCII `EAQC`; little-endian `uint32` `0x43514145` (`45 41 51 43`) |
| 4 | 1 | Version | `1` |
| 5 | 1 | Options | Capability bits; see below |
| 6 | 16 | Sender hash | Sender user hash |
| 22 | 16 | Expected peer hash | Recipient hash, or all zeroes as a wildcard; otherwise it must match the recipient |
| 38 | 16 | File hash | File hash; aMule echoes the request value in its ACK |

The encoder and decoder for this layout are in
[`src/QuicNattProtocol.h`](../src/QuicNattProtocol.h).

### Options

The CAPS and CAPS_ACK frames aMule sends use these bits:

| Bit | Name | Meaning |
| ---: | --- | --- |
| `0x40` | QUIC | QUIC NAT-T is available in this build |
| `0x08` | DIRECT_UDP_CALLBACK | Set only when `Kademlia::CPrefs::GetMyConnectOptions(false, true)` permits it |
| `0x80` | uTP | Set only when the build includes uTP transport |

The ACK sender hash is aMule's hash, its expected peer hash is the request's
sender hash, and its file hash is the request's file hash. A CAPS sent by aMule
carries aMule's hash, the peer's hash and an all-zero file hash, since every
dial that sends CAPS is a temporary rendezvous client with no requested file.

## Receiver behavior

For CAPS, the receiver:

1. requires at least 54 bytes and ignores what follows;
2. validates the `EAQC` magic and version `1`;
3. accepts an all-zero expected peer hash or requires an exact recipient-hash match;
4. requires the source to be a peer that a rendezvous announced in the last 30 seconds (a NAT may have moved its port), and not blocked by the IP filter, because the ACK carries aMule's user hash;
5. rate-limits an otherwise valid response by the observed source-address scope;
6. sends one 54-byte CAPS_ACK when admitted.

The response limiter uses a three-second window and tracks at most 256 scopes.
A no-QUIC build logs and drops CAPS without sending an unsupported response.

A CAPS_ACK is never answered. It is accepted only when it decodes as above,
names a nonzero sender hash and nonzero options, and matches an unexpired CAPS
that aMule sent to the same peer hash, IP and UDP port; any other CAPS_ACK is
dropped. An accepted ACK records the peer as QUIC-compatible when the `0x40`
(QUIC) bit is set, and as incompatible otherwise, for 29 minutes.

The receive and response path is in
[`src/ClientUDPSocket.cpp`](../src/ClientUDPSocket.cpp), with the limiter policy
in [`src/NatRendezvousPolicy.h`](../src/NatRendezvousPolicy.h).

## Sender behavior

A rendezvous dial tries one transport, and the other one when the first fails; each at most
once. The `amule.conf` key `/eMule/NatTPreferredTransport` (NAT-T builds only) gives the order:
0, the default, tries QUIC first, 1 tries uTP first. It is "Preferred transport" in the NAT
traversal box of the Connection preferences in aMule and aMuleGUI, and
`connection.natt_preferred_transport` in amuleapi; a transport the core cannot dial is shown
disabled there (`EC_TAG_GENERAL_NATT_UTP_AVAILABLE`, `EC_TAG_GENERAL_NATT_QUIC_AVAILABLE`).
What aMule knows of the peer can swap the two, but never drops one, since it can be stale: the
NAT-T bits any client with the peer's hash declared, `0x80` (eMuleAI's
`CONNECT_OPT_NAT_TRAVERSAL_UTP`) and `0x40` (eMuleAI's `CONNECT_OPT_NAT_TRAVERSAL_QUIC`), then
a cached CAPS answer, which is newer. A peer known to lack the preferred transport, and not the
other, gets the other one first (`NatTTransport::NextTransport()` in
[`src/NatTTransportPolicy.h`](../src/NatTTransportPolicy.h)).

**QUIC first.** When a dial is about to use QUIC for a peer with a known user hash and UDP
endpoint, aMule looks the peer up in its capability cache:

1. **Compatible:** dial QUIC at once.
2. **Incompatible or cooling down:** dial uTP if a uTP dial is left, else the
   dial ends.
3. **Unknown:** send CAPS and hold the dial for the answer. CAPS is sent at
   most three times, 500 ms apart. A compatible answer dials QUIC, and an
   incompatible one goes on as in step 2. With no answer within 1.5 s, the
   dial goes on over uTP or, when no uTP dial is left, over QUIC anyway, as
   eMuleQt does. A CAPS that cannot be sent, for example under "require
   obfuscation" with no key IP toward the peer, holds nothing: the dial goes
   on as in step 2 at once (`HoldsDialForCapsAnswer()`).

If a QUIC dial cannot start, or ends before its stream opens (the handshake gives up after
10 s), the peer gets a 30-second cooldown, and the dial goes on over uTP if a uTP dial is left,
else it ends.

A uTP dial is left when uTP is not tried yet and the uTP dial would start
(`CUpDownClient::CanStartNatTUtpDial()`): uTP is built and available, the peer has an IPv4
endpoint that the LAN filter passes or a globally routable IPv6 one (`IsRoutableUtpPeer()`), no
proxy is set, the frames can be obfuscated when either side requires it, and the client may be
redialled (`IsRedialAllowed()`). The transport order, the CAPS wait and the dial itself all ask
this one question. A native IPv6 peer is treated like an IPv4 one: the dial reads the same
declared transports and CAPS answer, and after a `0x11` only the transports its list names. A
uTP dial over IPv6 only goes to a peer that gave us an IPv6 NAT-T endpoint. The CAPS watch
during a uTP dial takes the whole peer address, so it ends the wait early over IPv6 too.

uTP still accepts over IPv6. An IPv6 source may deliver the uTP frame (`0x00`) and the key frame;
the SYN-only reflection rule is unchanged. A native IPv6 uTP datagram goes out whole through the
socket the QUIC frames use, and the IPv4-only punch schedule holds nothing for it, as for QUIC.

**uTP first.** aMule dials uTP and, when the peer's QUIC support is unknown, sends CAPS on the
same schedule while the SYN is out. An answer that names QUIC but not uTP shows a peer that will
never answer the SYN, such as eMuleQt: aMule drops the unanswered uTP dial, and only then dials
QUIC, so one dial at a time is in flight. A uTP stream that connected keeps the dial. Otherwise
the dial goes on over QUIC only once libutp gives up on the SYN, after about 21 s (resends at 3 s
and 9 s); `CClientTCPSocket::Disconnect()` hands such a dial on instead of ending it.

A dial with no transport left ends, and a NAT callback dial records its failure then.

Each side writes its EAQN1 proof and then its eD2k data on a stream it opens,
and reads the first stream the peer sends on, as eMuleAI and eMuleQt do. So a
dial lets the peer open one bidirectional stream, and an accepted connection
opens its own once the handshake completes. A dialler that lets the peer open
none, as aMule 3.2.0 does, gets its answer on its own stream. Both sides send
their proof first and then check the peer's, so neither waits for the other.
A dial names the peer it called in its proof and takes only that peer's proof.
An accepted connection does the same with the user hash a rendezvous gave for
that endpoint in the last 30 s (an ed2k server's `0x61`
(`OP_LOWID_HOLEPUNCH_INFO`), a `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) answer,
a Kad rendezvous or a NAT callback; never a key frame's), as eMuleQt does.
With none, it leaves that hash zero, which every implementation accepts, and
takes any sender's proof. Two rendezvous that vouched different peers for one
endpoint refuse the connection.

The TLS handshake is TLS 1.3 with the ALPN `ed2k-ai-natt-quic-v1`. A dial sends
the server name `amule`; no implementation checks it, and eMuleAI and eMuleQt
send `emuleai-natt`. Neither side uses TLS 1.3 compatibility mode,
which RFC 9001 section 8.4 forbids in QUIC, so the ClientHello's
`legacy_session_id` is empty. aMule's congestion control is BBR, as in eMuleAI
and eMuleQt.

A dial sends its last handshake datagram again every 250 ms, as eMuleAI and
eMuleQt do, and up to 12 times after each one the QUIC library writes, as
eMuleAI does. As in eMuleQt, it stops at the first datagram from the peer. Its first Initial can
reach the peer's NAT before the peer's punch opens it, and QUIC's own
retransmit waits about 1 s. When aMule ends its stream, it sends a FIN and
closes the connection as soon as the peer has acknowledged all it sent, or
10 s later at most: eMuleAI never answers a FIN, and eMuleQt ends its own side
the same way, without one. A FIN from the peer closes the connection at once.

Only a dial with a known peer hash can use QUIC. On the ed2k-server punch every
dial has one, because each `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) carries it: to the
requester's dial, and to the target's dial and dial-back, which `OP_HOLEPUNCH`
triggers but takes the hash from the `0x61` that announced the endpoint. The cross-server `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) answer
carries the target's hash, and a NAT callback forward may carry the user hash. A
dial without one uses uTP.

The first CAPS to a peer endpoint is recorded for 30 seconds; the first
matching ACK consumes it. The request ledger and the capability cache each
hold at most 256 entries. The file hash is informational: it is echoed and
recorded, but it does not choose roles.

The dial path is `CUpDownClient::TryNatTDial()` in
[`src/BaseClient.cpp`](../src/BaseClient.cpp), with the cache and hold-off
policy in [`src/QuicCapabilityCache.h`](../src/QuicCapabilityCache.h) and the
ledger in [`src/QuicCapsRequestLedger.h`](../src/QuicCapsRequestLedger.h).

## Who may open a uTP or QUIC stream

uTP and QUIC exist here only for NAT traversal: a HighID peer is dialled over TCP, by
aMule, eMuleQt and eMuleAI alike. So an inbound uTP SYN or QUIC Initial is taken only from
a peer we expect:

- an IP a rendezvous named in the last 3 minutes, from any port. Every path records its peer
  with `ExpectNatTPeer()`: the `0x61` (`OP_LOWID_HOLEPUNCH_INFO`), the cross-server `0xA7`
  (`OP_NAT_CALLBACKREQUESTED_UDP`) answer, the forwarded NAT callback, the Kad buddy
  rendezvous on both sides, and the `0x95` (`OP_DIRECTCALLBACKREQ`) of a direct request. Any
  port, because the peer's NAT may give it another one toward us, and several peers may
  share a carrier NAT's address; the hello still decides who the peer is. Three minutes,
  because eMuleAI gives up on QUIC after 45 s, then dials uTP about every 21 s, and QUIC
  again after about 165 s;
- anyone, for 30 s after each NAT callback request, `0xA6` (`OP_NAT_CALLBACKREQUEST`), we
  send a server: its target dials us before we are told who it is, since the server tells
  only the target and we learn of it from the target's reverse request, or not at all,
  from a cross-server target that speaks only the Lugdunum callback. Each copy starts the
  30 s again: a request to our own server goes up to five times, 5 s apart, so it keeps
  the window open up to 50 s. A LowID node that keeps asking for NAT callbacks takes any
  dial while it does; a HighID node asks only cross-server;
- anyone, while we are type 6 with NAT-T transports, and while a type 6 record we sent
  with them may still be stored (`InvitesDirectNatTDial()` in
  [`src/KadPublishPolicy.h`](../src/KadPublishPolicy.h)): a firewalled eMuleAI dials such
  a source directly, with no `0x95` (`OP_DIRECTCALLBACKREQ`) first. The nodes that store
  the record keep it 5 h (`KADEMLIAREPUBLISHTIMES`), whatever we become, so the invitation
  lasts up to 5 h after we leave type 6: after we turn HighID, or after Kad stops or our
  UDP check expires while UDP is still open. A restart forgets the records sent before it,
  so after one we take these dials only while we are type 6.

These three are for IPv4. A native IPv6 peer is taken only from an endpoint a rendezvous named in
the last 30 s, at that port, or at another port when its address has one live entry.

Anything else is dropped without an answer: no uTP reset, which eMuleAI would answer with
another dial at once, and no QUIC Retry. Each SYN or Initial is judged on its own, so a
resend that arrives after the rendezvous's notice is taken.

Past that gate, TCP, uTP and QUIC streams meet the same limits, in one decision
(`DecideStreamAdmission()` in [`src/StreamAdmission.h`](../src/StreamAdmission.h), with its
facts gathered by `CListenSocket::AdmitInbound()`): the connection limit and the new
connections per five seconds (a stream a rendezvous asked for is held to the first only),
an address the transport can carry, the IP filter and the ban list. Each transport adds
what its handshake needs: TCP's kernel backlog, at most 8 uTP streams that have not sent data yet, those a rendezvous announced aside (a SYN proves no address), and QUIC's address proof and limits below.

## Inbound QUIC admission

aMule proves the address of a QUIC dialler before it keeps any state for the
connection (RFC 9000 section 8.1.2). An Initial without a token gets a Retry
packet. The Retry token binds the sender's address and port, and it is valid
for 10 seconds in the aMule process that made it. The dialler sends its
Initial again with the token, and only that Initial opens a connection. So
every inbound connection costs one more round trip. An Initial with an expired
or foreign Retry token gets a CONNECTION_CLOSE with `0x0b` (`INVALID_TOKEN`),
so that dial fails at once and not at its handshake timeout.

When the address is proven, these limits apply:

- 256 connections in all;
- 16 connections per scope: one IPv4 address, or one IPv6 /64 (see
  `RateLimitScope()` in [`src/PeerAddressing.h`](../src/PeerAddressing.h));
- one new connection per scope per second.

aMule drops an Initial over a limit without an answer, and the dialler's next
retransmission of it tries again. A full table or scope sends no Retry, because
the connection could not open. A connection closes when its handshake takes
more than 10 seconds, when it has no stream with a valid EAQN1 proof 20 seconds
after its first datagram, or after 60 seconds of silence.

The admission policy is in [`src/QuicContext.cpp`](../src/QuicContext.cpp),
and the Retry in [`src/QuicNgtcp2Adapter.cpp`](../src/QuicNgtcp2Adapter.cpp).

## A QUIC connection follows its peer to a new port

A NAT may give a peer a new port in the middle of a connection, for example once
a quiet mapping has expired. ngtcp2 never sees a peer address here (every read
passes it a zero path), so `CQuicContext` decides, as the uTP adapter does for a
uTP stream:

- A short-header datagram that matches no connection at its endpoint goes to the
  connection on another port of the same IP that issued its destination
  connection ID. That connection reads it whether or not it moves, and sends
  what the read releases only once it has: its reply then reaches the new port.
- The connection moves to the new port only when the datagram proves itself
  (`DecideQuicMove()` in [`src/QuicContext.h`](../src/QuicContext.h)): it
  carried new stream data or acknowledged new data, which ngtcp2 reports only
  for a packet it did not drop as a duplicate; or it decrypted and the old port
  has been silent for 3 seconds. A datagram that only decrypts may be a replay:
  ngtcp2 decrypts a packet before it drops a duplicate.
- At most one move every 10 seconds, so a late datagram from the port the peer
  left does not move it back: the limit uTP streams have too
  (`CNatPortMoveLimiter` in [`src/NatPortMove.h`](../src/NatPortMove.h)).
- Never to another IP: an on-path sender could then aim our traffic at a third
  party. A peer whose NAT changes its public IP loses the connection.
- The move takes the peer's obfuscation key to the new port
  (`CKeyFrameService::FollowPeer()`), so our datagrams there stay obfuscated.

Each connection sends a PING after 15 seconds with nothing sent or received. It
keeps a quiet path's NAT mapping alive, and a downloader whose NAT moved, and
which so hears nothing, tells the uploader where it went.

Only the side that follows needs this: aMule follows a peer of any kind whose
NAT moves. When our own NAT moves, the peer must follow us; eMuleAI does not.
Each move is logged and counted in `natt_quic_connection_moves`.

## Key frame (QUIC and uTP datagram obfuscation)

A key frame tells the receiver which user hash to obfuscate its datagrams to the sender with:

```text
0xB2 (OP_UDPRESERVEDPROT2) | 0xFF (OP_NATT_FRAME_KEY) | user hash (16 bytes)
```

The wire format is eMuleAI's. A receiver accepts a payload of at least 16 bytes, ignores any surplus and
rejects an all-zero hash. The type is `OP_NATT_FRAME_KEY` in
[`src/include/protocol/Protocols.h`](../src/include/protocol/Protocols.h).

What aMule does with it, in QUIC builds:

- **Sending.** Every QUIC datagram is obfuscated with the peer's hash when it is known: the identity aMule
  dialled, or the hash a key frame announced. Obfuscation requires `ClientCryptLayerSupported` and a
  key IP toward the peer (see [Split TCP and UDP exit](#split-tcp-and-udp-exit)); where the peer
  sees a different source IP, its sender-IP check may reject the datagram. A QUIC long-header
  packet is preceded by aMule's own key frame, at most one per endpoint every 10 s. aMule sends its
  key frame only where it can itself be obfuscated; eMuleAI
  also sends it in the clear when it has no key, which exposes the sender's user hash to anyone on the
  path. With either prerequisite unavailable, datagrams go plain and no key frame is sent. Under
  "require obfuscation", a datagram that cannot be obfuscated is dropped instead, never sent plain.
- **Receiving.** A key frame is honoured only from an endpoint a rendezvous announced (any path of [Who may open a uTP or QUIC stream](#who-may-open-a-utp-or-quic-stream)) in the last 30 s, and only when that rendezvous did not provide a peer hash.
  The server-vouched hash remains authoritative when present. An accepted key frame can replace an
  earlier announced hash but never the identity aMule dialled; nothing authenticates the frame. A
  learned hash (including a server-vouched hash) expires after 120 s without outbound use; active
  datagrams refresh it. The 30 s expected-endpoint window controls only admission of unauthenticated
  key frames, not the lifetime of a vouched key for an active exchange. Distinct live server-vouched
  hashes for one endpoint are ambiguous: QUIC datagrams and key frames to that endpoint are dropped
  until the conflicting expectation expires, 30 s after the last voucher for it, never downgraded to
  plaintext. The table holds at most 256 endpoints. Nothing is persisted: the hash selects an
  obfuscation key for one live exchange and is not an identity, which the `OP_HELLO` still
  establishes.

The datagram's own TLS 1.3 protection does not depend on this layer. It only hides the Initial and its
ALPN from the path. eMuleAI does not require it: its QUIC receiver drops a frame only when no session
matches. CAPS and CAPS_ACK are obfuscated with the recipient hash under the same prerequisites (see
[Datagram envelope](#datagram-envelope)).

In uTP builds, key frames shorten the plaintext start of a uTP stream. A stream used to send its SYN,
SYN-ACK, hello and early STATEs in the clear, because its crypt parameters were set only at the hello.
The same prerequisites apply, and aMule's own key frame never leaves in the clear:

- **Dialling.** A dial that is obfuscated (the peer's hash and crypt support are known) sends aMule's key
  frame, obfuscated with the peer's hash, immediately before the SYN, at most once per endpoint every
  10 s. A plain dial sends no key frame. With no key IP toward the peer, a dial that either side
  only requests to be obfuscated goes plain, since the stream handshake never runs over a transport;
  one that either side requires is not made (`UtpDialObfuscationSatisfied()`).
- **Accepting.** A key frame from any endpoint is held for 5 s (at most 256 endpoints) for the next SYN
  from that endpoint. At the endpoint a rendezvous named, a live server-vouched hash outranks it, and
  conflicting vouchers key nothing. A NAT may have moved the dialler's port, so a SYN from another port
  of an address with one expected entry takes that entry's hash, or its conflict, but only when no key
  frame came from that port: another dialler behind the same NAT may have sent it. With a key, the
  SYN-ACK (which libutp sends before the stream is accepted) and every frame until the hello are
  obfuscated with it. A key never makes the stream count as obfuscated for "require obfuscation": that
  still depends on how the peer's SYN arrived. Under "require obfuscation" a stream whose SYN arrived
  plain is refused at its hello, as a plain TCP connection is.
- **Answering.** A plain SYN with a key, from an endpoint a rendezvous announced or another port of an
  address with one expected entry, is preceded by aMule's key frame (once per endpoint every 10 s), so
  a dialler that did not know aMule's hash can switch.
- **Switching.** A key frame from the peer of a plain dial still in its handshake keys that dial's later
  frames, with the server-vouched hash when there is one, else with the announced hash, but only from an
  endpoint a rendezvous announced in the last 30 s. This covers a server punch whose `0x61` has no `peer_crypt` (25 or 29 bytes): the dial is plain, but each side has the other's hash.

In every case the hello replaces the key-frame hash with the crypt parameters it establishes.

A key frame is queued only while it can be obfuscated, and it is dropped rather than sent plain if
obfuscation lapses before it leaves (the key IP lost in between).
Ordinary client UDP falls back to plain, except a reask and its reply to a known sender: under
"require obfuscation" these are refused instead.

The decisions are in [`src/NatKeyFrame.h`](../src/NatKeyFrame.h), driven from
[`src/ClientUDPSocket.cpp`](../src/ClientUDPSocket.cpp) and
[`src/UtpLibraryAdapter.cpp`](../src/UtpLibraryAdapter.cpp).

## HighID peers use TCP

aMule dials a HighID peer over TCP, also when the peer sets the NAT traversal bit of
`CT_MOD_MISCOPTIONS`. A HighID peer accepts TCP, and on the same path TCP is much faster than uTP.
aMule dials uTP and QUIC only for a LowID rendezvous: a server-vouched dial or a callback.
It takes an incoming uTP or QUIC stream only from a peer it expects (see
[Who may open a uTP or QUIC stream](#who-may-open-a-utp-or-quic-stream)).

eMuleAI dials a HighID peer over TCP, bit or not, except when it answers a Kad callback
(`OP_CALLBACK`) for a peer it already knows: then it tries the transport that peer's hello declared
before TCP. aMule sets the bits only while firewalled (`LocalAdvertisedModMiscOptions()`), so a
HighID aMule is called back over TCP.

## Scope and interoperability status

The CAPS exchange only negotiates capability. It does not by itself establish
a QUIC connection: aMule dials QUIC only after a rendezvous (a server hole
punch or NAT callback, a [Kad buddy rendezvous](#kad-buddy-rendezvous), or a
direct NAT-T request to a [type 6 source](#direct-nat-t-path-kad-type-6)),
after a compatible answer, or with no answer when no uTP dial is left.

The Kad buddy rendezvous is tested live: eMuleAI 1.6.0 and eMuleQt 0.7.41, as
requesters on a mobile network, download from a firewalled aMule behind a home
NAT over QUIC, and eMuleAI also over uTP. Both follow aMule's QUIC Retry.

The direct path is tested live between aMule nodes (December 2026): a firewalled requester reached
a type 6 source by `0x95` (`OP_DIRECTCALLBACKREQ`) with the NAT-T transports, a punch and a dial,
and an open requester by a plain direct callback. It is not tested live against eMuleAI or eMuleQt
yet, in either direction. Both directions are described in
[Direct NAT-T path](#direct-nat-t-path-kad-type-6).

The [ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch) is tested live (December 2026).
On public eNode-go v0.5.41 servers it ran over QUIC and uTP, over QUIC with "require obfuscation" on
both peers, and with the IPv6 extension: the source's 54-byte `0x61` (`OP_LOWID_HOLEPUNCH_INFO`)
named the requester's IPv6 endpoint, and the requester's IPv6 punches reached it. On the public ed2k-rust server its IPv6 extension ran with the plain and the obfuscated proof `0x9F` (`OP_NATT_KEEPALIVE`).

The [cross-server NAT callback over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992) is tested live (December 2026) on
a public ed2k-server and a public eNode-go server: over QUIC, over uTP, and with "require
obfuscation" on both peers.

## Live check of the direct path

Each direction needs a firewalled requester and a firewalled source whose UDP
check has passed, with Kad running, so that the source publishes a type 6
record and has no Kad buddy, and no server path between them.

1. **eMuleAI requests, aMule is the type 6 source.** eMuleAI sends no `0x95`
   (`OP_DIRECTCALLBACKREQ`): it sends a CAPS, which aMule leaves unanswered
   because no rendezvous announced eMuleAI (see
   [Receiver behavior](#receiver-behavior)), and then dials over QUIC when the
   record declares it, else over uTP. aMule takes the dial while its record
   invites it (see
   [Who may open a uTP or QUIC stream](#who-may-open-a-utp-or-quic-stream)).
   Pass: aMule logs `Accepted QUIC stream from` (or uTP) for eMuleAI's address,
   the hello completes, and the download finishes.
2. **aMule requests, eMuleAI or eMuleQt is the type 6 source.** aMule sends
   `0x95` (`OP_DIRECTCALLBACKREQ`) with the NAT-T transports both sides share
   and dials the endpoint the source punches from. Pass:
   `natt.direct.requested` counts the attempt as `connected`, the source list
   shows the `direct_natt` step, and the download finishes.

eMuleAI's defaults are `EnableNatTraversal=1` and `NatTraversalProtocolMode=0`
(QUIC first); `LogNatTraversalEvents=1` logs its NAT-T events. Record both
peers' UDP endpoints, timestamps and a packet capture with each result.

## Lab check of the contact routes

Every route `TryToContact()` takes ran in the lab on master `087a7233c` (December 2026), each with
its failure path, in builds with `ENABLE_COVERAGE`:

- in Docker with ed2k-server, behind port-restricted, full cone and symmetric NATs, against aMule
  master, aMule 3.2.0 and eMuleQt 0.8.9: the dial, the server callback and `0x36`
  (`OP_CALLBACK_FAIL`), the IPv6 callback and its refusal, the hole punch and `0x62`
  (`OP_LOWID_HOLEPUNCH_FAIL`), the NAT callback with its copies and its wait for the server's UDP
  key, and the cross-server NAT callback;
- on Kad, with an aMule buddy, a LowID source, a type 6 source, and open and firewalled requesters:
  the buddy callback (also through a buddy that no longer serves the source), the direct callback
  (also unanswered), the Kad buddy rendezvous (also refused by the buddy with `0x04`
  (`OP_NATT_FRAME_FAILED`)) and the direct NAT-T request (also unanswered);
- against fake servers, peers and Kad nodes that send what no real peer sends on demand: the 54-byte
  `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) with the peer's IPv6 endpoint, stray and malformed frames,
  type 7 records for the Kad pointer route, more requests than the rate limits and the NAT callback
  pacer let through, and a source known by two routes, which falls back to the second.

Two lab-only builds shortened a wait: one asks a source again after 2 min instead of 15, one gives a
source up at its first Kad pointer miss (`KAD_POINTER_MAX_MISSES` 0). A build without NAT traversal
ran the paths only it has.

Each line of these functions that no run reached is a branch an earlier check always decides
first, debug code that only an `#if 0` block turns on, a guard for a client already deleted, or a
continuation line that gcov marks although its call ran.

A direct callback waits 45 s, but the socket opened for it times out after 40 s
(`CONNECTION_TIMEOUT`) and usually ends the wait first, as in eMule 0.70b. A chat with that peer
doubles that socket's timeout, and then the 45 s expiry ends the wait.

## Lab check of the NAT-T dial

The NAT-T dial ran in the lab on master `e07d120df` and on the real network on `753eedaa0`, in
builds with `ENABLE_COVERAGE`: the punches, the uTP and QUIC dials, the key frames, the CAPS
exchange, the port moves, and the served side of each rendezvous.

- in Docker with ed2k-server, behind port-restricted, port-changing and symmetric NATs, between
  aMule master nodes: each route over QUIC and over uTP, in builds without QUIC and without uTP,
  and with a side whose address moves during a transfer;
- on a Kad of aMule nodes in Docker, with a buddy, a LowID source, a type 6 source, and open and
  firewalled requesters: the Kad buddy rendezvous and the direct NAT-T request, also with
  obfuscation required and with uTP first;
- against fake servers and peers that send what no real peer sends on demand: the 30-byte and
  54-byte `0x61` (`OP_LOWID_HOLEPUNCH_INFO`), stray, malformed and conflicting frames, and more
  requests than the limits let through;
- on the real network, with a requester behind a home router and behind a phone's carrier NAT, and
  sources on a public host: the Kad buddy rendezvous, the direct NAT-T request and the hole punch
  of a public ed2k server, each over QUIC and over uTP. The carrier NAT changed the requester's
  UDP port, and every route that found its source connected.

Lab-only builds made a small Kad work and shortened waits: one asks a source again after 2 min
instead of 15, one looks for a Kad buddy 30 s after start instead of 5 min, one counts its Kad UDP
check as passed (in a Kad of a few nodes every node knows every other, so the check never
verifies), and one turns Kad's LAN mode off (the Docker networks are private). The unit, slow and
integration suites ran with coverage too.

Each line or branch direction that no run reached is a path that cannot happen (for example
`UTP_ECONNREFUSED`: the vendored libutp sets `CS_RESET` before it tests `CS_SYN_SENT`), a
defensive check that only an allocation or library failure fails, an operand of a decision that
went both ways, or a real path that needs a crafted peer, such as a QUIC peer whose stack
misbehaves or a router that sends from a second public IP.

When our own address changes during a transfer, neither stream follows it. Each ended 75 s after
the move: the QUIC connection by its idle timeout, the uTP stream by the silent-stream rule under
[NAT callback](#nat-callback-eserver-1715). Both ended while the client still counted as
downloading, so it dialled the source again and the transfer went on.

Behind a stateful firewall that admits only an endpoint it sent to first, the IPv6 punch got
through one way only. The served node punches first, and the requester's firewall drops those
punches. The served node stops at the requester's first punch, just when that firewall would let
its punches in, so the requester gets none.

## ed2k-server LowID hole punch

ed2k-server coordinates a hole punch between two LowID clients with `0x60`
(`OP_LOWID_HOLEPUNCH_REQUEST`), `0x61` (`OP_LOWID_HOLEPUNCH_INFO`), `0x62`
(`OP_LOWID_HOLEPUNCH_FAIL`) and the UDP keepalive `0x9F` (`OP_NATT_KEEPALIVE`) (eMule wiki "NatT
protocol"; ed2k-server README "Implementing a compatible client", 0.9.84 `39b9d85`). Since 0.9.84 it
announces support with `OP_IDCHANGE` TCP flag `0x20000` (`SRV_TCPFLG_LOWID_HOLEPUNCH`), and always
sets it.

eNode-go runs the same exchange from v0.5.41 (`0a04922`), with its option
`natTraversal.holePunch`, on by default: the same flags, frame sizes, failure reasons, wake and
resend timing, and the IPv6 endpoint of the 54-byte `0x61` when it announces its own IPv6. It
differs in three details: it has no per-address port fallback, it sends a `0x62`
(`OP_LOWID_HOLEPUNCH_FAIL`) once, and it takes a HighID target ID as connected when any connection comes from that address. From v0.5.45 it also runs the [cross-server NAT callback over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992).

aMule implements this only when `ENABLE_NAT_TRAVERSAL` is built, as it is by default. It has no
runtime switch. Configure refuses
`ENABLE_NAT_TRAVERSAL` without `ENABLE_UTP` or `ENABLE_QUIC`, since every rendezvous ends in a uTP
or QUIC dial. A build with QUIC alone reaches only peers with QUIC: eMuleQt, and eMuleAI and aMule
built with it. A peer with uTP alone shares no transport with it, and its uTP frames are logged and
dropped:

- what it runs, with UDP on (`NatServerHolePunch::OffersNatTraversal()`): the `0xF9` login tag,
  the `0x9F` keepalive, sending `0x60` and keeping LowID sources. ed2k-server also runs the NAT callback (`lugdunum_natt`, on by default since 0.9.85),
  so one server can offer both. For a declined LowID-to-LowID contact, `TryToContact()` sends one request per round: the
  cross-server `0xA6` when the source is on another server that takes it, else `0x60` when
  `NatServerHolePunch::ShouldRequestLowIdHolePunch()` allows it, else the NAT callback request.
  A round starts with the source's TCP ask. While no round reaches the source, the download
  queue's `DS_LOWTOLOWIP` pass starts the next one after the reask time, doubled for each further
  round, up to 4 hours (`SourceRetryPolicy::LowToLowRoundDelay()`), once no step is awaited. A
  connection resets the count. The IPv6 callback has its own retry from that wait, once per
  reask ([IPv6_Server_Sources.md](IPv6_Server_Sources.md)); when it fails while a round is due, it
  stands for the round's IPv6 step, and the NAT-T steps follow at once;
- login opt-in: `0xF9` (`CT_EMULE_UDPPORTS`), value `(kadUDPPort << 16) | clientUDPPort`
  (`ServerConnect.cpp`). aMule shares one UDP socket for Kad and the client protocol, so both
  halves carry `thePrefs::GetEffectiveUDPPort()`. Sent even when we never send `0x60`
  ourselves: it is what lets another LowID client's `0x60` name us as its target
  (ed2k-server refuses a target with no known UDP port);
- capability flag: `CServer::SupportsLowIdHolePunch()` reads `OP_IDCHANGE`'s TCP flags
  (`NatServerHolePunch::ServerAcceptsHolePunchRequest()`), read directly off `cur_server` --
  unlike the NAT callback's UDP-only fields, the TCP flags are already live there, so no server-list
  copy is needed;
- keepalive `0x9F` (`OP_NATT_KEEPALIVE`): sent once as soon as the connection reaches
  `CS_CONNECTED` (`CServerConnect::ConnectionEstablished()`), and then roughly every 60 s from
  `CamuleApp::OnCoreTimer`, no new thread. `CServerConnect::TrySendLowIdHolePunchKeepalive()`
  sends our 16-byte user hash from the client UDP socket (`theApp->clientudp`, not the server
  link) to the server's IP at TCP port + 4, plain, or obfuscated to its obfuscation UDP port on an
  extension server (see below), only to a server that sets `0x20000` (`SRV_TCPFLG_LOWID_HOLEPUNCH`)
  or runs the extension with us, and only while we are LowID and `thePrefs::GetEffectiveUDPPort()`
  is nonzero (`NatServerHolePunch::ShouldSendKeepalive()`)
  -- ed2k-server refuses a HighID target (`FAIL_TARGET_IS_HIGHID`), and a disabled UDP port has
  no socket to send from;
- keepalive proof: ed2k-server sends a session token, `0xAC` (`ST_NATT_TOKEN`, 16 bytes), in
  `OP_SERVERIDENT`, new at every login, to a session that announced a UDP port in `0xF9` or set
  `0x1000` or `0x100000` in `CT_SERVER_FLAGS`. From 0.9.88 the same ident also carries `0xA9`
  (`ST_NATT_PROOF`, u32 = 1): the `0x9F` is then `<user hash 16><counter u32 LE><mac 16>`, the mac
  being the first 16 bytes of HMAC-SHA256 keyed with the token over the hash and counter
  (`NatServerHolePunch::BuildKeepaliveProof()`). The counter starts at 1 and rises with each `0x9F`
  of the login; the server takes only a counter above the last it accepted, from any address, so a
  client whose UDP leaves from another public IP still works. The token never goes on UDP: a proof
  `0x9F` is plain to TCP port + 4 and needs no server UDP key, except under "require obfuscation"
  (see [Hole-punch extension](#hole-punch-extension-ed2k-server-0985)). Without the proof tag the
  `0x9F` is the user hash alone, which the server takes only from the session's own address. 0.9.87
  also took `<user hash 16><token 16>` from any address; aMule does not send that form, because
  anyone on the path can read the token and move the session's endpoint for the whole login;
- keepalive over IPv6: in a build with IPv6 and NAT traversal, `CServerConnect` sends one more proof
  `0x9F`, a few seconds after a regular IPv4 one, to
  `[ST_IPV6]` at the server's TCP port + 4 from the client UDP socket. ed2k-server stores the
  datagram's source, address and port, as our IPv6 endpoint (a fresh `natt_udp6` slot, 600 s) and
  gives it to peers in the 54-byte `0x61`, so the source is the one the punches use,
  `PeerAddressing::NatTSourceIPv6()`. The decision is
  `NatServerHolePunch::ShouldSendIPv6Keepalive()`, taken when it is sent: the IPv4 `0x9F` is due
  and carries a proof; the server announced bit `0x01` of `ST_NATT_IPV6`; `ST_IPV6` is a global
  unicast address with no scope that the server IP filter does not refuse; we have such a source;
  and obfuscation is not required. An `OP_SERVERIDENT` that withdraws the bit or the address stops
  it, even if one is pending. If the chosen source changes, the server keeps the old endpoint until
  the next `0x9F`, at most 60 s.
  The server keeps one monotonic counter per user hash for both families and rejects a proof whose
  counter is not above the last accepted one. Two `0x9F` sent together can cross on their different
  routes: if the IPv6 one arrived first, the server would reject the IPv4 one as a replay, and the
  IPv4 port it hands to peers would go stale. So the IPv6 one takes its counter when it is sent, and
  leaves only once `kIPv6KeepaliveGapMs` (3 s) has passed since the last IPv4 `0x9F` and no burst
  `0x9F` is due within that gap
  (`NatServerHolePunch::ShouldSendPendingIPv6Keepalive()`). It goes only with the regular
  keepalive (login, the 60 s tick, an `OP_SERVERIDENT` that changes the proof or the key): the
  server's IPv6 slot lasts 600 s, so the wake burst after a `0x60` needs no IPv6 copy. The pending
  mark is cleared at every login and on disconnect;
- obfuscated keepalive over IPv6: under "require obfuscation" the plain route sends nothing, as the
  IPv4 proof does not go plain either, so no IPv6 slot would change at all. When the server also
  announces bit `0x02` of `ST_NATT_IPV6`, the same proof `0x9F` goes obfuscated instead
  (`NatServerHolePunch::ShouldSendObfuscatedIPv6Keepalive()`), on the plain route's own conditions
  and the same 3 s gap. It is encrypted with the /64 key of the server's IPv6 `0x97` answer and sent
  to the UDP obfuscation port that answer carried, never to TCP port + 4, so a zero port sends
  nothing. That key is aMule's own and stays apart from the IPv4 server key: the `0x97` answer gives
  it, the port and the /64 of the source our IPv6 datagrams pin to at arrival to
  `CServer::SetServerKeyUDP64()`, and `CServer::GetServerKeyUDP64()` returns it only while that /64
  is still the current one, so a changed /64 drops it. While the obfuscated `0x9F` is due but for
  the key or the port, aMule asks the server for its IPv6 status
  (`NatServerHolePunch::ShouldReaskIPv6ServerStatus()`): at once after a login, then at most once
  per `UDPSERVSTATMINREASKTIME` (20 min). That request leaves from the source the `0x9F` leaves
  from, so the answer's key is keyed to its /64. It goes by the route of every IPv6 status ping
  (`ServerUDPIPv6::ChooseStatusRoute()`): with bit `0x02` and the server UDP crypt layer enabled,
  the raw crypt ping to TCP port + 12 (a nonzero 4-byte challenge plus 0 to 15 random bytes,
  unencrypted), whose `0xE3 0x97` reply comes from TCP port + 12 encrypted with that challenge as
  base key (the IPv4 server key and `EncryptSendServer`/`DecryptReceivedServer` are unchanged);
  otherwise the plain `0x96` to TCP port + 4, as before. The two challenges have a slot each. When
  the crypt ping has no answer after 20 s, one plain request goes to TCP port + 4 (checked every
  5 s); requests stay plain until a plain answer re-arms the crypt route. A reply is applied, key
  and port included, only when it is from the announced address and port of its route, decrypts, and
  echoes the challenge. The key is never written to a server.met and never expires on its own;
- sending `0x60`: where a LowID-to-LowID contact is declined in `TryToContact()`, next to
  `TrySendNatCallbackRequest()`, `CUpDownClient::TrySendLowIdHolePunchRequest()` sends
  `<target_id 4><our_udp_port 2>` over the server TCP link
  (`NatServerHolePunch::ShouldRequestLowIdHolePunch()`), at most once per round, and only when
  `thePrefs::GetEffectiveUDPPort()` is nonzero. Up to 8 requests may be pending per server, one
  per target ID; each expires after 30 s or is released by a `0x62` for its target ID. A source
  whose request found no room is asked again from the download queue's `DS_LOWTOLOWIP` pass. A
  source we still hold a connected stream to is asked over that stream and gets no `0x60`, whose
  `0x61` would be dropped as a duplicate within 10 s of the last;
- keeping LowID sources: since 0.9.86 ed2k-server sends LowID sources only to a LowID requester with
  NAT traversal (a UDP port in `0xF9`, or `0x1000` or `0x100000` in `CT_SERVER_FLAGS`), and only
  sources that have it too. aMule qualifies through the `0xF9` it sends at login.
  `CPartFile::AddSources()` keeps such a source from our current, hole-punch-announcing server
  (`NatServerHolePunch::ShouldKeepLowIdServerSource()`), independently of the NAT callback check
  on the same call;
- receiving `0x61` on the server TCP link (`ServerSocket.cpp`): after validating the advertised IP
  against LAN, IP-filter and ban policies, register its peer endpoint as expected for 30 s, then
  punch it, see [Punch schedule and port sweep](#punch-schedule-and-port-sweep). The `peer_id` of a
  29-byte or longer `0x61` (ed2k-server 0.9.84 and later; read only when the payload is 29 bytes or
  more) is the server ID of the peer described. When it names a target of one of our pending `0x60`
  requests, this side is the **requester** and dials: QUIC or uTP, chosen as in
  [Sender behavior](#sender-behavior), which may hold a QUIC dial up to 1.5 s for a CAPS answer.
  Any other `0x61`, including a 25-byte one, leaves this side the
  **target**: it punches and waits. A 30-byte `0x61` ends with `peer_crypt`, the peer's
  `(CT_SERVER_FLAGS >> 9) & 7`. ed2k-server 0.9.85 sent it only between two clients using the
  hole-punch extension; since 0.9.86 every `0x61` is 30 bytes. From 0.9.88 a 36-byte `0x61` then
  carries `<own_ip 4><own_udp_port 2 LE>`, our own UDP endpoint as the server saw it in our last
  accepted `0x9F` (see [Split TCP and UDP exit](#split-tcp-and-udp-exit)). The port is a second
  observer of our UDP port beside Kad: when it differs from Kad's verified port, or Kad's own nodes
  saw different ports, our NAT maps a port per destination, and the debug log says so. It also feeds
  the uTP simultaneous-open tie-break (incoming-SYN arbitration in
  [NAT callback](#nat-callback-eserver-1715)). A 54-byte `0x61` appends
  `<peer_ip6 16, network order><peer_udp6 2 LE>` at offset 36, when the server has a fresh IPv6
  slot for both peers; bytes 30..35 are always written before it, six zero bytes when absent. When
  the pair has no IPv4, bytes 0..3 are zero. aMule parses the endpoint (a global unicast address
  with no scope and a nonzero port, else absent) and, in a build with IPv6 and NAT traversal, registers it
  as an expected NAT-T peer (`ExpectNatTPeer`, 30 s) beside the IPv4 one, so the NAT-T datagram
  that arrives from it is recognised. A `0x61` with such an IPv6 and no usable IPv4 (zero address,
  or a zero UDP or TCP port, as the server writes for an IPv6-only pair) is no longer dropped; one
  without a valid IPv6 is dropped on a zero port as before.
  The same limiters apply (10 s duplicates, server actions), and an IPv6 that is banned or filtered
  by the IP filter is refused: it is neither expected nor punched, and with a valid IPv4 the frame
  goes on with that alone. In a build with IPv6 and NAT traversal, the client sends a short burst of
  `OP_HOLEPUNCH` to the IPv6 endpoint (one every 100 ms for 0.5 s, 5 in all; no port sweep, since
  IPv6 has no port remapping), only when it can key and pin the datagrams (and obfuscate them, when
  it requires that), and accepts an empty `OP_HOLEPUNCH` from that endpoint alone, which ends the
  burst. A second `0x61` for the same endpoint replaces the burst, at most 8 bursts run (the oldest
  is dropped), and a new server session drops the server paths' bursts. The requester of a `0x61` with only an
  IPv6 endpoint dials it right after the burst's first punch, with no TCP port needed,
  only when it can key its UDP, the peer passes the IP filter and ban list, a NAT-T transport that
  runs over IPv6 is served (QUIC or uTP), the listen socket has room and the `0x61` gave a valid
  hash.
  The requester of a `0x61` with both a usable IPv4 and such an IPv6 dials the IPv4 endpoint at
  once, as before, and the IPv6 one under the same rules 2 s later, unless the IPv4 dial's stream
  said hello by then (from that IPv4, with the vouched hash) or a client with the vouched hash is
  connected over either family. So a pair whose IPv4 punch never opens, behind carrier NAT or
  DS-Lite, still connects. With no IPv4 dial started, it dials the
  IPv6 one at once. It does not wait for the peer's IPv6 punch: a target whose `0x61` came first
  punches before our firewall opens, and stops its burst at our first punch, so none may reach us.
  A new server session drops these dials. The dial goes through `TryNatTDial()` like the IPv4
  one, so it follows the same transport order ([Sender behavior](#sender-behavior)): the
  preferred transport first, unless the peer is known to lack it (`NextTransport()`). A peer we
  know nothing about, such as the target of a `0x61` whose hash we have never seen, gets the
  preferred transport first too; when that is uTP, the CAPS watch moves the dial to QUIC if the
  answer names QUIC only. With "require
  obfuscation", the QUIC transport sends no datagram
  it cannot key (the datagram sink passes `IsClientCryptLayerRequired()`). The IPv4 handling is
  unchanged, and the IPv6 is read from each `0x61` alone, never carried over from an earlier one. Every dial a `0x61` leads to, the
  requester's at once and the target's when the punch arrives, carries its hash and, when present,
  these crypt options (`CUpDownClient::SetConnectOptions()`), so a peer that requires obfuscation
  accepts it and the uTP dial is obfuscated from its SYN. Never write the `0x61` hash or address
  into a download source. The peer's `OP_HELLO` (or, for a dial of ours, its `OP_HELLOANSWER`)
  establishes identity, and the existing client-list matching attaches the stream to the LowID
  source. Repeated `0x61` for the same hash are ignored for 10 s. A `0x61` we did not ask for spends
  one of the 20 server-directed actions a minute (`ActionRateLimiter`). An answer to one of our own
  `0x60` spends none: our `0x60` spend a budget of their own as they go out, 60 a minute for every
  file and the upload queue together (`kMaxRequestsPerWindow`,
  `CServerConnect::LowIdHolePunchRequestLimiter()`), and a request held back there only waits for a
  later pass. A server that answers at once gets the next `0x60` at once, so this budget, not the 8
  requests in flight (`kMaxPendingRequests`), bounds what its answers make us punch and dial. The
  dropped `0x61` and the held tries of a `0x60` are logged at most once a minute, each line with the
  count since the line before; the last ones of a burst are counted in a line written with the next
  one let through;
- receiving `OP_HOLEPUNCH` from a recently expected endpoint: accept it only once. The punch is
  matched by IP and UDP port, since a carrier NAT can put two peers behind one IP. A punch from
  another port is the peer's NAT moving the port, and matches only an IP with one expected
  endpoint. A peer we already dialled needs nothing more when the punch comes from the port we
  dialled, and a dial to its **source** UDP port when it comes from another, which is the NAT's
  real mapping. A peer we did not dial is dialled back after 5 s, only if that peer has not
  connected by then, which normally leaves a single connection. The 5 s waits out the peer's
  resend of a first packet our NAT dropped before our punch opened it: a uTP SYN at 3 s, a QUIC
  Initial every 250 ms. The dial-back and that check go by the hash the `0x61` vouched
  for, since two peers behind one IP can also share a TCP port, so a newer punch from the same
  peer replaces its dial-back. The ordinary uTP or QUIC connection and `OP_HELLO` perform the rest;
  `ShouldKeepFoundStream()` remains the collision backstop. The stream it gives up is not closed at
  once: the peer may still hold its source on it, and a close that reached the peer before the
  hello on the kept stream would make it drop that source as dead. So the stream is detached from
  its client, ignores what still arrives, and closes after `kTieBreakLoserGraceMs` (5 s). When
  the swap moves a source, a transfer on the stream given up ends, as after a reconnect (our
  upload slot to that peer too), and the file request is sent again on the kept stream from
  `DS_CONNECTED` and `DS_ONQUEUE`. The hash order decides only between two connected streams: a
  dial still in its handshake loses to the stream that brought the `OP_HELLO`, since the peer may
  never answer it (eMuleQt has no uTP). Whichever stream brings it, that hello ends the dial, as
  an `OP_HELLOANSWER` on our own stream does: the client is an ordinary one from then on, and a NAT
  callback's rendezvous is complete. The `OP_HELLOANSWER` of one rendezvous dial also ends our other
  dial to that hash while it has no stream, over either family, as a `0x61` with an IPv4 and an
  IPv6 endpoint can start both; its client goes, so its dead path stores no QUIC cooldown. No TCP
  fallback is available between two LowID peers;
- a failed punch: ed2k-server also runs the NAT callback, which can work where the punch does
  not, since the source dials us. So a source moves on to the
  [NAT callback](#nat-callback-eserver-1715) once per punch
  (`NatServerHolePunch::HolePunchFallback`): at once on a `0x62`, else when it is still not
  connected 60 s (`kHolePunchFallbackMs`) after its `0x60`, because no `0x61` came or the dial never completed its uTP or QUIC handshake. A NAT callback request held for the server's UDP key counts as
  sent. One that cannot go out, for example when the server runs no NAT callback, does not use up
  the fallback: it is tried again 60 s later. When neither reaches a source with a Kad buddy, it is
  asked through that buddy ([Kad buddy rendezvous](#kad-buddy-rendezvous), "Retry");
- receiving `0x62` (`OP_LOWID_HOLEPUNCH_FAIL`), `<target_id 4><reason 1>`: log it. Only a `0x62`
  that matches a pending `0x60` counts, and it takes that request. ed2k-server repeats its answer at
  +1.2 and +3 s (eNode-go sends it once), and a `0x62` after a `0x61` leaves the dial that `0x61`
  started to its own timeout. The source with that ID then moves on at once, if it is a source of
  our current server that still waits on this punch: `DS_LOWTOLOWIP`, with the hole punch as its
  last step (`CUpDownClient::LowIdHolePunchRefused()`). An upload callback that sent the `0x60`
  frees its in-flight place, as a refused `0x36` (`OP_CALLBACK_FAIL`) does; the peer stays spent.
  The reason does not change this. Each of ed2k-server's reasons, which eNode-go shares (1 the
  target is not connected or its session is dead, 2 the target is HighID, 3 a bad request, 4 the
  target has no UDP port, 5 a session is not over IPv4) means that the punch will not happen, and an
  unknown reason has the same effect. No reason counts as a success.

### Punch schedule and port sweep

Every punch a path sends goes out more than once, to the endpoint it was given: every 100 ms for
the first 0.5 s, so the peer's first punch, about one round trip after ours, meets an open mapping.
It applies to the `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) above, to the cross-server `0xA7`
(`OP_NAT_CALLBACKREQUESTED_UDP`) answer, to the extension wake, and to both sides of a
[NAT callback](#nat-callback-eserver-1715) and of a
[Kad buddy rendezvous](#kad-buddy-rendezvous). The wire format is unchanged: an empty `0xA1`
(`OP_HOLEPUNCH`) under `0xC5` (`OP_EMULEPROT`) to the given UDP port.
`CClientUDPSocket::StartPunchSchedule()` sends the first; `SendDuePunches()` sends
the rest from the core timer and from a punch timer (`ID_PUNCH_TIMER_EVENT`, every 25 ms). The punch
timer runs only while a punch is owed sooner than the next core tick (`CFineTick`, as QUIC's fine
tick), so an idle schedule costs no wakeups.

A punch is obfuscated as any client UDP packet is, with the peer's user hash, when the rendezvous
names the peer, its crypt options say it supports obfuscation (`0x01`), and aMule has a key IP toward
it (see [Split TCP and UDP exit](#split-tcp-and-udp-exit)). The crypt options come from the `0x61`,
the cross-server `0xA7` answer, the forwarded NAT callback, the `0xA0` a buddy forwards, the `0x95`
(`OP_DIRECTCALLBACKREQ`) of a direct request, or the Kad source we ask for. Otherwise the punch goes
plain. Under "require obfuscation", no schedule starts for a peer that does not support obfuscation,
or while aMule has no key IP toward it (`NatPunch::IPv4PunchRefusalOf()`), as no punch of it could be
sent and the address's sweep budget would be spent for nothing; a punch that cannot be obfuscated is
dropped. eMuleAI and eMuleQt decrypt a datagram before they read its opcode, so both take an
obfuscated punch.

- one schedule per peer address and port: a second `0x61` for the same address and port restarts it
  rather than adding another. A `0x61` that replaces a schedule at that endpoint after its sweep was
  admitted, usually an extension wake's when the first `0x9F` (`OP_NATT_KEEPALIVE`) was lost, sweeps
  on that admission, once (`PunchScheduleSet::TransferableSweep()`): the server releases the
  requester's `0x61` only after our `0x9F`, so the wake swept before the requester could punch, and
  a second `0x61` restarts both sides together. A NAT callback dial, on a Lugdunum server and
  on an ed2k-server that runs the NAT callback, starts its schedule just before it dials. When an
  extension wake falls back to the NAT callback dial after 5 s, the dial's schedule replaces the wake's
  for that endpoint, so the two never run for one peer. When the wake had its sweep admitted, the
  dial's schedule sweeps on that admission, once (`PunchScheduleSet::TransferableSweep()`): the
  requester learns our endpoint only from the reverse this dial sends, so the earlier sweep ran
  before it could punch. A dial after the earlier schedule ended asks the sweep budget below, which
  refuses a second sweep of the address within five minutes. The NAT callback rendezvous also sends a
  keepalive punch to the endpoint every 3 s for 60 s (`CCallbackRendezvous`), since the peer's dial
  can come later than the schedule lasts. It skips a keepalive while the endpoint's schedule runs
  (`PunchScheduleSet::Runs()`): every step punches the endpoint already, and a keepalive in the
  middle of a step would make the endpoint, not the step's port, the last one sent to;
- stop early: a schedule is dropped when a punch arrives from its address and port, or from any
  port of an address that has only this schedule (`CClientUDPSocket::HandleHolePunch()`). A
  uTP stream we accept, a QUIC CAPS request we answer or a QUIC handshake packet ends it when it
  comes from the schedule's endpoint, one of its known ports, its current step's port or the one
  open before it (`PunchScheduleSet::CancelDialIn()`): the peer may have come through a swept
  port, which a later step would close, and we may read its packet only after the punch timer
  sent the next steps. From any other port of the address it ends nothing, unlike a punch: an
  incoming stream is much more often another user behind the same address.
  It is also dropped when the peer's hello arrives on a uTP or QUIC stream
  (`NoteRendezvousHello()`), which ends the schedules that vouched for the hello's hash, or else a
  lone schedule of that address that vouched for none. Last, it expires with the expected endpoint
  it was derived from, 30 s (`NatPunch::kExpectedEndpointTtlMs`) after the `0x61`.
  Dropping it changes nothing about what the peer may make us do: a punch from another port still
  redials there, as above;
- one port at a time: some mobile NATs keep one port per remote address, the last one sent to, and
  drop what the peer sends from any other. A live check behind one got none of 20 replies from a
  port once one packet had gone to the next port, and all 20 once the first port was sent to
  again. So from 0.5 s, with nothing yet arrived from that address, the schedule tries one port per
  step of 175 ms (`kPortSweepStepMs`): it punches the given endpoint, then the step's port, last, so
  that port is the open one until the next step. The given endpoint's punch in each step keeps us
  reachable for a peer that sweeps us the same way. A punch from the step's port ends the schedule,
  and that port is dialled, as above. The schedule's last punch goes to the given endpoint, so its
  port is the one left open after it;
- hold: each datagram we send to a schedule's endpoint, or to one of its known ports, holds every
  schedule at that address for 1 s (`kPunchHoldMs`): none sends to another port until then, so the
  port we sent to stays the open one while its answer comes back. The steady punches of the
  schedule whose endpoint it is go on, since they go to the same port; the others' wait too. This
  covers each packet of a punch dial, retransmits included, such as libutp's SYN retransmit 3 s
  after the SYN: each CAPS, QUIC datagram and uTP datagram (`SendQuicCapsRequest()`,
  `SendQuicFrame()`, `SendUtpDatagram()`). A datagram to a port no schedule there names holds
  nothing. When our Kad rendezvous asks the source's buddy again (at 5 and 10 s), the schedule
  punches the given endpoint and holds the same way, so the source's next punch finds that endpoint
  open;
- known ports first: ports of the same address that earlier Kad records of the source named
  (`SKadRendezvousTarget::FormerPortsAtAddress()`) are the first steps, newest first, and spend no
  sweep budget: they are not a scan. Endpoints at another address keep a schedule of their own. An
  endpoint hint that moves the source drops the schedules of its earlier ports at that address
  and starts the hinted endpoint's with them. When one of those is still running and had its sweep
  admitted, the hinted schedule sweeps on that admission, once, so more hints buy no more sweeps of
  one address. A hint after the earlier schedule ended asks the budget, which refuses a second sweep
  of the address within five minutes;
- sweep: then each port in `given - 16` to `given + 16`, nearest first (`given + 1`, `given - 1`,
  `given + 2`, ...), without the given port and the known ones, clipped to 1024-65535
  (`NatPunch::SweptPorts()`). 16 is eMuleAI's window: it covers a NAT that maps the port
  statically a few ports up, while a NAT that picks a random port per destination cannot be reached
  by scanning at all. The whole window takes 5.6 s; the same live check found a port 3 away in about
  1 s and one 8 away in 2.4 s. It happens once per schedule;
- sweep budget (`NatPunch::SweepBudget`): one sweep per destination address every five
  minutes, since a scan aims at one address and that is what stops it, plus ten a minute overall. The server paths, the served Kad buddy side and our own Kad rendezvous each have their own. It is asked once when the sweep starts, before any of its ports leaves
  (`PunchScheduleSet::TakeDue()`). A refused sweep spends neither budget, and the schedule then
  punches only the given endpoint, once a step. Schedules start under each path's own limit: the
  server paths, the NAT callback among them, under the 20 actions a minute they share
  (`ActionRateLimiter`; a `0x61` that answers our own `0x60` comes under the 60 a minute those
  requests spend as they go out), the Kad buddy's under `CServedRendezvousGate`, and our own
  rendezvous under `CKadRendezvousRequests` (one attempt per source, then its cooldown). One
  schedule is at most about 80 datagrams, the holds only making it last longer, so the whole feature
  stays bounded whatever a server or a buddy says;
- with `ENABLE_NAT_TRAVERSAL` off, none of this runs and every path behaves exactly as it
  did before.

### Hole-punch extension (ed2k-server 0.9.85)

aMule calls this the wake keepalive (`SRVCAP_WAKE_KEEPALIVE`, `SRV_TCPFLG_PUNCH_WAKE`), after what
it does: a woken target sends a fresh `0x9F` (`OP_NATT_KEEPALIVE`), and the server waits for it.
The extension (andrey23127/ed2k-server#39) lets the server hand out the UDP port from a fresh `0x9F`
(`OP_NATT_KEEPALIVE`) at punch time, not from the last standing keepalive. It applies only between
two clients that announced it to a server that sets `0x100000` (`SRV_TCPFLG_PUNCH_WAKE`) in
its `OP_IDCHANGE` TCP flags; every other pair gets the punch above unchanged. eNode-go up to
v0.5.40 sets `0x100000` (`SRV_UDPFLG_FOREIGN_NAT_CALLBACK`) only in its UDP flags and runs no `0x60`
(`OP_LOWID_HOLEPUNCH_REQUEST`), but it also waits for the woken target's `0x9F` (`OP_NATT_KEEPALIVE`),
so aMule takes the bit from either word
(`NatServerHolePunch::ServerWaitsForWakeKeepalive()`). From v0.5.41 eNode-go also sets it in
its TCP flags while its NAT callback is on, as ed2k-server does. The connection's copy of the server
(`cur_server`) is taken before the login, and a status answer updates only the server-list entry,
so aMule also reads the UDP word from `0x92` (`ST_UDPFLAGS`) in `OP_SERVERIDENT`, which
ed2k-server and eNode-go send.

- announcing: `CT_SERVER_FLAGS` carries `0x100000` (`SRVCAP_WAKE_KEEPALIVE`), always with the NAT
  callback's `0x1000` (`SRVCAP_NAT_CALLBACK`), when NAT traversal is built and UDP is on. The
  server wakes such a target with the NAT callback's `0x37` (`OP_NAT_CALLBACKREQUESTED`), which
  only the NAT callback path serves. The session uses the extension when the server also set
  `0x100000` in either word (`SRV_TCPFLG_PUNCH_WAKE` or `SRV_UDPFLG_FOREIGN_NAT_CALLBACK`) and
  answered our `0x1000` (`SRVCAP_NAT_CALLBACK`) opt-in
  (`CServerConnect::IsWakeKeepaliveActive()`);
- `0x9F`: on such a server every `0x9F`, the standing keepalive included, is obfuscated the
  server way once its UDP key is known, and sent to its obfuscation UDP port from the client UDP
  socket. The server ignores a session's plain `0x9F` after its first obfuscated one, unless it
  carries a valid proof. Without the key it stays plain, a proof `0x9F` is plain, and an
  older server always gets it plain
  (`NatServerHolePunch::ShouldObfuscateKeepalive()`); the key is then recovered and the `0x9F`
  sent again, obfuscated, when it arrives (see [Missing server UDP key](#missing-server-udp-key)).
  Under "require obfuscation" no `0x9F` goes plain: a proof is obfuscated too once the key is
  known, and one that cannot be obfuscated is not sent. One that waits only for the key goes when
  it arrives; an older server, or one without UDP obfuscation, gets none. The server keys by the
  address our status ping leaves from (the server UDP socket), and the `0x9F` leaves from the
  client UDP socket. So a split TCP and UDP exit still decodes, as long as both UDP sockets leave
  from one address. Where they do not, the proof is unreadable, the server drops it, and nothing
  replaces it. One `0x9F` goes with each `0x60`;
- woken by `0x37`: send `0x9F` at 0, 0.5 and 1 s and `OP_HOLEPUNCH` to the requester's endpoint on
  the [schedule above](#punch-schedule-and-port-sweep), with no dial and no reverse callback. The
  `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) that follows (30 bytes, with `peer_crypt`) decides who dials,
  as above. A `0x37` can also come from a NAT callback `0xA6` (`OP_NAT_CALLBACKREQUEST`), which no
  `0x61` follows: if none names the requester within 5 s (the server waits 3 s, then resends at
  +1.2 s and +3 s), aMule dials the NAT callback way, as it would on any Lugdunum server. Only a server
  that sets `0x20000` (`SRV_TCPFLG_LOWID_HOLEPUNCH`) runs `0x60` (`OP_LOWID_HOLEPUNCH_REQUEST`), so
  on any other server, eNode-go v0.5.40 and older included, a `0x37` (`OP_NAT_CALLBACKREQUESTED`)
  with a requester ID is a NAT callback and is dialled at once
  (`NatServerHolePunch::ShouldAnswerWakeWithKeepalive()`). Any `0x61` that
  names the requester answers the wake, even one the action limit or the duplicate window keeps us
  from acting on. At most 16 wakes wait at once (`NatServerHolePunch::PendingWakeSet`). A second
  wake for a requester whose wake still waits sends the `0x9F` burst again, since the `0x9F`
  releases the `0x61`, but no punch, so it uses nothing from the action limit. A UDP `0xA7`
  (`OP_NAT_CALLBACKREQUESTED_UDP`) from our own server answers a NAT callback `0xA6` of ours and is
  dialled at once, except a cross-server wake (requester ID 0, below), which the server sends by UDP
  when we asked for a callback ourselves less than 20 s before. Both channels ask the same
  `ShouldAnswerWakeWithKeepalive()`, told which one the callback came on.

### Cross-server NAT callback (ed2k-server 0.9.86)

Two LowIDs on different servers meet through the target's own server, without a registry
(andrey23127/ed2k-server#40). The source's server address and LowID come with the source, from
source exchange or a server's source answer. Everything below needs the hole-punch extension's
announce condition (NAT traversal built, UDP on); without it, or without
`ENABLE_NAT_TRAVERSAL`, nothing changes.

- which server: only one that is in our own server list, sets `0x100000`
  (`SRV_UDPFLG_FOREIGN_NAT_CALLBACK`) in the UDP flags of its status reply and gave us its UDP key
  for our address (`NatCallback::ServerTakesForeignCallback()`,
  `CServerConnect::ForeignCallbackServer()`). A server address learnt from a peer is never asked;
- keeping sources: while we are firewalled, a LowID source of such a server survives
  `CPartFile::CanAddSource()`, from source exchange or from another server's answer
  (`NatServerHolePunch::ShouldKeepLowIdServerSource()`), whether or not we are logged in to a
  server. A source of a listed `0x100000` server that lacks only its UDP key is dropped, and that
  server's key is recovered (see [Missing server UDP key](#missing-server-udp-key)), so later
  sources of it are kept;
- requester: where a LowID-to-LowID contact is declined in `TryToContact()`, an odd LowID source
  on such a server gets `0xA6` (`OP_NAT_CALLBACKREQUEST`) `<target_id 4><0 4><crypt 1>[<hash 16>]`,
  server-key obfuscated, from the client UDP socket to that server's obfuscation UDP port. Requester
  ID 0 marks it foreign; `crypt` is our `(CT_SERVER_FLAGS >> 9) & 7`. Our user hash follows when we
  support the crypt layer: a server that forwards it in the wake lets a target that requires
  obfuscation key its punches (proposed in andrey23127/ed2k-server#68, ModderMule/eNode-go#4 and
  dagga/JEmuleServer#154). Servers that do not read it ignore it. The server answers the address the
  request came from, so we need no session of our own, only its UDP key for our current IP, and
  none is sent to a server we are still logging in to. Per server we send a burst of 5, then one
  every 2 s, and at most 30 different targets in 10 minutes, below the server's own
  limits. A request waits 30 s for its answer; a target that never answers is not asked again for
  10 minutes (`NatCallback::ForeignCallbackRequests`). When we can take a callback
  (`CanDoCallback()`: a HighID, or an open Kad), `TryToContact()` sends it too, once no Kad buddy
  route is left (`NextSourceRoute()`);
- requester, answer: the server's `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) is accepted only from that
  server's IP, decrypted with its key, exactly 27 bytes (`<target_ip 4><target_udp_port 2><target_id
  4><crypt 1><hash 16>`) with a target UDP port other than 0, for a pending target, and with the
  hash source exchange gave us for the source when it did. Only the first copy is used; the server
  resends it at +1.2 s and +3 s. The target endpoint is a foreign server's word, so it is checked
  against the LAN, IP-filter and ban policies first: a target that fails them gets no punch and no
  dial, and its request expires unanswered. The requester punches (on the [schedule
  above](#punch-schedule-and-port-sweep)) and dials, as on the server punch: the preferred transport
  first, the other one as the fallback, keyed with the target's hash and crypt options;
- target: on a `0x100000` server, a `0x37` (`OP_NAT_CALLBACKREQUESTED`) with requester ID 0, or a
  `0xA7` with requester ID 0 when we sent an `0xA6` ourselves less than 20 s before, comes from a
  client logged in elsewhere. No `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) follows it: the target punches
  the requester's endpoint, sends its `0x9F` (`OP_NATT_KEEPALIVE`) burst and waits to be dialled,
  with no fallback dial of its own. The punches are keyed with the requester's hash when the wake
  carries one, as a same-server forward does; without it they go plain, and none go under
  "require". On a server without `0x100000`, requester ID 0 keeps its
  NAT callback meaning, a reverse callback;
- not sent: when one side requires the crypt layer and the other does not support it (the source's
  side by its crypt options from source exchange), since the server answers nothing then, and
  without the server's UDP key for our current IP (`CServer::GetServerKeyUDP()` is 0 once our public
  IP changed). Such a server's key is then recovered (see [Missing server UDP
  key](#missing-server-udp-key)), and the request goes after the key arrives: from the retry below
  when we cannot take a callback, else at the source's next reask, which keeps the source
  meanwhile;
- unknown crypt options: a server's UDP source answer (`0x9B`, `OP_GLOBFOUNDSOURCES`) gives no
  crypt options and no user hash. Under "require obfuscation" such a LowID source is kept as long as
  this request can reach it (`CUpDownClient::AwaitsCryptFromCrossServerAnswer()`), also while that
  server's UDP key is missing: it waits for the key, as above. The request is then sent: the server
  answers only if the source can obfuscate, and its `0xA7` brings the crypt options and the hash the
  dial is keyed with. Any other source without them is still dropped;
- retries: a request the rate cap or a cooldown held back is asked again from the download
  queue's `DS_LOWTOLOWIP` pass, at most once per 30 s per source. A target whose answer was taken
  also cools down for 10 minutes, so a dial that fails is not asked again at once. An answer the
  action limit refuses is not taken, so the server's resend can still be used.

The upload side sends this request too, when a slot frees for a queued LowID peer
(`CUploadQueue::TryStartUploadCallback()`). It tries the direct `0x95` (`OP_DIRECTCALLBACKREQ`)
and the `0x1C` (`OP_CALLBACKREQUEST`) server callback first. A peer we also download from, whose
Kad buddy we know from that file's sources, then gets `0x52` (`KADEMLIA_CALLBACK_REQ`) through the
buddy, once per upload request and never within eMule's 65-second flood interval for that buddy. A
peer on another server then gets the `0xA6` (`OP_NAT_CALLBACKREQUEST`), before the `0x60`
(`OP_LOWID_HOLEPUNCH_REQUEST`) and the NAT callback. The peer's server address and ID come from
its `OP_HELLO`, and the server is chosen as above. The upload side adds a new target only while that
server has fewer than 15 of its 30 targets, so the download side keeps at least half.

### Cross-server NAT callback over IPv6 (ed2k-server 0.9.92)

The same request goes over IPv6 when the IPv4 one brings no stream (andrey23127/ed2k-server#70). ed2k-server runs it from 0.9.92 and eNode-go from v0.5.45; eNode-go gives no answer to a requester whose hash is logged in there. A
carrier NAT that maps a port per destination defeats the IPv4 punch, while native IPv6 has only
firewalls to open. It belongs to the same contact step, whose 60 s answer window starts again when it
goes out, so the next step, a Kad rendezvous, waits that much longer.

- offer: a server names its IPv6 (`0xAE`, `ST_IPV6`) and sets bit `0x04` of `0xA7`
  (`ST_NATT_IPV6`) in its `0xA3` (`OP_SERVER_DESC_RES`), the only answer that names it to clients
  that are not logged in. aMule keeps both until the next description, not in `server.met`, and
  needs bit `0x02` too, as the request is obfuscated. A description follows a status answer, which
  after a restart can be hours away, so when a source needs one that has not come yet, aMule asks
  for it at once, at most every 10 minutes (`ServerUDPIPv6::NextDescriptionStep()`);
- key: the server keys the request to our /64. aMule has no such key for a server it is not logged
  in to, so it sends the obfuscated status request to that server's IPv6 at TCP port + 12, pinned to
  the source its NAT-T datagrams use, and takes the UDP key and the obfuscation port from the
  answer. It asks when it sends the IPv4 request, so only when a source needs it. The server chooses
  that address, so it must be a global one that the IP filter lets through, and after 3 unanswered
  requests aMule waits 10 minutes (`ServerUDPIPv6::ForeignKeyPings`). A key is asked for again after
  4.5 hours, when our /64 changes, or when the server describes another address;
- requester: 6 s after the IPv4 request (the server's 3 s wait for the target, then the IPv4 dial),
  if the source is still not connected, `0xA6` (`OP_NAT_CALLBACKREQUEST`) goes from the client UDP
  socket to the server's IPv6 obfuscation port. It has the same bytes, always with our user hash:
  the server refuses it without. While the key is missing, or the request limits hold it back, it is
  tried again every 5 s inside the step's 60 s. The limits are those of the IPv4 request, counted
  apart, as the server does;
- target: its server wakes it with a 54-byte `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) that names the
  requester's IPv6 endpoint and hash, no IPv4 one, and peer ID `0xFFFFFFFF`
  (`NatServerHolePunch::kForeignWakePeerId`), which no client has. The target punches and waits, as
  for any `0x61` it did not ask for. Its server needs a fresh IPv6 endpoint of it, from the proof
  `0x9F` (`OP_NATT_KEEPALIVE`) over IPv6, and answers nothing without. The target counts and shows it
  as a cross-server NAT callback, as it does the IPv4 wake;
- answer: `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) from the server's IPv6, 45 bytes: `<0 4><0 2>
  <target_id 4><crypt 1><hash 16><target_ip6 16, network order><target_udp6 2>`. The checks are those
  of the IPv4 answer. The requester then punches and dials that endpoint, unless a stream to the
  source is up by then.

Only a LowID-to-LowID contact of a download uses it. A HighID requester, which the target reaches
over IPv4, and the upload side send the IPv4 request alone.

The wake also carries our own IPv4 UDP endpoint when the server has a fresh one. An IPv6-only `0x61` with zeros there leaves the one we know alone: it says nothing about our IPv4. One that names an IPv4 peer without our endpoint still makes aMule forget it, as the
server then has no fresh view.

### LowID sources in source exchange

A source-exchange answer normally offers a LowID only in the extended format, with a Kad buddy
route, or with the direct callback to a peer that skips unknown tags. A peer whose hello declares a
NAT-T transport (`CT_MOD_MISCOPTIONS` bit 1 or bit 4) also gets a LowID that has an IPv4 server,
since it reaches that source through the server paths above. The extended format carries it, and
the classic one from version 3, whose hybrid IDs keep a LowID apart from an IP. For that peer each
source's connect options also carry the NAT-T transports the source's hello declared (`0x80` uTP,
`0x40` QUIC), as eMuleAI writes them. Every other peer gets the answer as before. A firewalled
aMule declares the bits, and keeps such a source while a server path can reach it (see above).

## NAT callback (eserver 17.15+)

Lugdunum servers relay a NAT callback between two LowID clients on the same
server (eMule wiki, "NatT protocol", section "eServer (Lugdunum)"). A client
opts in with `CT_SERVER_FLAGS` bit `0x1000` (`SRVCAP_NAT_CALLBACK`); the
server then assigns an odd LowID and appends a "your port" field to
`OP_IDCHANGE`. The server announces support with TCP flag `0x1000`
(`SRV_TCPFLG_NAT_CALLBACK`). That bit alone is not proof: another server uses
`0x1000`/`0x2000` unofficially in its flags, so the 24-byte `OP_IDCHANGE`
answering an opt-in is the stronger signal. The wiki also lists a UDP flag,
`0x00010000`, but public Lugdunum servers do not set it (they report `0x17FB`),
and eNode uses that bit for meta search; aMule does not define it.

| Opcode | Value | Direction | Payload |
| --- | --- | --- | --- |
| `OP_NAT_CALLBACKREQUEST` | `0xA6` | client UDP socket to server UDP | `<target ID 4><requester ID 4>` |
| `OP_NAT_CALLBACKREQUEST`, cross-server (ed2k-server 0.9.86) | `0xA6` | client UDP socket to the source's server UDP | `<target ID 4><0 4><crypt 1>[<user hash 16>]` |
| `OP_NAT_CALLBACKREQUEST`, cross-server over IPv6 (ed2k-server 0.9.92) | `0xA6` | client UDP socket to the source's server, IPv6 UDP | `<target ID 4><0 4><crypt 1><user hash 16>` |
| `OP_NAT_CALLBACKREQUESTED_UDP` | `0xA7` | server UDP to client UDP socket | `<seen IP 4><seen UDP port 2><requester ID 4>[<obfuscation settings 1><user hash 16>]` |
| `OP_NAT_CALLBACKREQUESTED_UDP`, cross-server answer (ed2k-server 0.9.86) | `0xA7` | the source's server UDP to client UDP socket | `<target IP 4><target UDP port 2><target ID 4><crypt 1><user hash 16>`, exactly 27 bytes |
| `OP_NAT_CALLBACKREQUESTED_UDP`, cross-server answer over IPv6 (ed2k-server 0.9.92) | `0xA7` | the source's server, IPv6 UDP, to client UDP socket | `<0 4><0 2><target ID 4><crypt 1><user hash 16><target IPv6 16><target UDP port 2>`, exactly 45 bytes |
| `OP_NAT_CALLBACKREQUESTED` | `0x37` | server TCP to client | as `0xA7` |

`OP_IDCHANGE` with the extra field is
`<ID 4><flags 4><server TCP port 4><reported IP 4><obfuscation TCP port 4><your port 4>`.
For a LowID, "your port" is our TCP port as the server sees it, after any NAT.

The NAT callback is gated by `ENABLE_NAT_TRAVERSAL`, on by default, which needs `ENABLE_UTP` or `ENABLE_QUIC`
(`AMULE_NAT_TRAVERSAL` in the `amule` and `amuled` targets) to dial a forwarded callback. It has
no runtime switch:

- what it runs, with UDP on: the login opt-in, sending `OP_NAT_CALLBACKREQUEST` and keeping LowID
  sources.
  `0x37` only arrives after opting in. A server-way `0xA7` is decrypted only when the current server's callback is active and the datagram comes from that server, or when it comes from a server with a pending cross-server request of ours;
- login opt-in: `CT_SERVER_FLAGS` ORs in `SRVCAP_NAT_CALLBACK` (`ServerConnect.cpp`);
- callback-active state for the session: `CServer::IsNatCallbackActive()`, set only
  when one `OP_IDCHANGE` both comes in the 24-byte form and carries the `0x1000` TCP flag
  (`NatCallback::IsNatCallbackActive()`). `CServer::AnnouncesNatCallback()`
  still reports the flag alone, which proves nothing by itself (see above);
- keeping LowID sources from a callback-active server: `CPartFile::AddSources()` passes
  `keepLowIdSource` to `CanAddSource()`, which otherwise drops every LowID source while we are
  LowID. As in NeoMule (`CanLow2Low()`), an opted-in server sends only LowID sources it can
  call back, and source records carry no NatT flag of their own
  (`NatCallback::ShouldKeepLowIdServerSource()`);
- sending `0xA6` (`OP_NAT_CALLBACKREQUEST`): when we are LowID, the source we want is an odd
  LowID on our current, callback-active server (both server families give callback-capable
  clients odd LowIDs, so an even one cannot answer; the reverse callback follows the same rule),
  and the server-way UDP crypto preconditions hold
  (`thePrefs::IsServerCryptLayerUDPEnabled() && GetServerKeyUDP() != 0 &&
  SupportsObfuscationUDP()`), `BaseClient.cpp` sends one request from the client UDP socket,
  encrypted "the server way" (`CEncryptedDatagramSocket::EncryptSendServer`), to the server's
  `GetObfuscationPortUDP()`. It is hooked at the LowID-to-LowID decline in `TryToContact()`, so
  it is sent once per round (see [ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch)),
  apart from the copies of a lost request below. A request held back only by the missing server
  UDP key: the source is marked, the key recovered (see [Missing server UDP
  key](#missing-server-udp-key)), and the download queue's `DS_LOWTOLOWIP` pass, checking at most
  once per 30 s per source, sends that request once when the key arrives;
- pacing: every `0xA6` (`OP_NAT_CALLBACKREQUEST`) to our server shares one pacer, reset at each
  login (`CServerConnect::NatCallbackRequestPacer()`, `NatCallback::MakeNatCallbackRequestPacer()`:
  a burst of 9, then one a second): our requests, their copies below, and the reverse callbacks we
  send as a target. A server counts every `0xA6` a client sends, across all its targets, and drops
  the ones over its limit with no answer: ed2k-server and JEmuleServer take a burst of 10, then one
  a second, eNode-go a burst of 60, then one a second. JEmuleServer also forwards a burst of 20,
  then one a second, to one target. eserver 17.15 showed no limit: it forwarded 40 at once, 5 a
  second for 30 s, and 2 a second to one target for a minute. The burst is one below the smallest,
  for jitter. Our own requests leave the last slot to a reverse callback
  (`kNatCallbackReverseReserve`), since a requester's short UDP window waits on it. Copies leave one
  more (`kNatCallbackResendReserve`), so a request held back for a source not asked yet goes first. A
  request the pacer holds back counts as the contact's NAT callback step and goes from the
  `DS_LOWTOLOWIP` pass with the next free slot; a reverse it holds back goes from the rendezvous
  tick. Either asks the pacer first, so it looks no server up while it waits;
- resending a lost request: Lugdunum answers a request with no failure, unlike ed2k-server's `0x62`
  (`OP_LOWID_HOLEPUNCH_FAIL`), and the request is a single UDP datagram. So a request that brought
  neither the source's hello nor its reverse forward 5 s after it went out is taken as lost, and the
  download queue's `DS_LOWTOLOWIP` pass sends it again, every 5 s, at most four times
  (`NatCallback::PendingCallbackRequest`,
  `CUpDownClient::ResendNatCallbackRequest()`). eMuleQt resends the same way, every 5 s,
  until the reverse forward comes. The copies also keep the server's quick path open: a server
  forwards the target's reverse to us as a UDP `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) only while
  our last `0xA6` (`OP_NAT_CALLBACKREQUEST`) is recent (20 s on ed2k-server and JEmuleServer, 19 s
  on eNode-go; eNode-go's notes measured 15 to 23 s on eserver 17.15), and otherwise as a TCP `0x37`
  (`OP_NAT_CALLBACKREQUESTED`). eserver sends each client its queued TCP packets together, every 13
  to 16 s, so its `0x37` reaches the target up to 16 s after the request. An aMule target drops a
  copy that comes within 10 s of the one it acted on (its duplicate window, below). For a later one
  it sends its reverse again, and dials only when its rendezvous with us no longer runs. A reverse
  forward we dial proves the request arrived, so it ends the copies whether or not that dial works
  (`RequestedCallbackTargets::Awaits()`). The copies count no new attempt, and each restarts the
  step's 60 s answer window. A target whose dial to us failed still sends its reverse again while
  that rendezvous runs; after it, the target's 10-minute failure cooldown below drops the copies;
- receiving `0xA7` server-way on the client UDP socket: `ClientUDPSocket.cpp` tries a pending crypt-ping challenge first and then the established server key (`ServerUdpReceiveKeys()` in `UdpObfuscationPolicy.h`, which `CServerUDPSocket::OnPacketReceived` uses too), and dispatches only after successful decryption; `0x37` on the server TCP link uses the same callback action. Either opcode starts a temporary dial to the observed IP/UDP port, except on a server where the hole-punch extension is active: there a `0x37`, and a `0xA7` with requester ID 0, are a wake (see [Hole-punch extension](#hole-punch-extension-ed2k-server-0985)). The dial uses QUIC when the forward carries a user hash and [Sender behavior](#sender-behavior) allows it, otherwise uTP; a build with QUIC alone cannot dial a forward without a hash. The requester ID is a routing hint; a forwarded hash is the expected identity for CAPS/QUIC, while `OP_HELLO` still decides which source the stream attaches to. A zero requester ID still permits this dial but forbids another callback request after failure;
- reverse callback: right after that dial goes out, the target sends its own `0xA6`
  (`OP_NAT_CALLBACKREQUEST`) naming the requester, so the server forwards the target's endpoint to
  the requester, which then dials it too. The dial goes first, so the target's NAT already maps
  towards the requester when the requester's dial comes. Behind most NATs the target's first dial
  cannot get in, so a wait before the request (3 s in earlier versions) only loses time. No reverse
  is asked for a forward with requester ID 0, or for a forward that answers our own request
  (`NatCallback::RequestedCallbackTargets`). Every forward from that target within 60 s of
  our latest request does, since a target may send its reverse again: eMuleQt does every 5 s, and an
  aMule target does on a copy of our request. Its requester is the target we asked about, which has
  our endpoint, so a reverse of the reverse would only make it dial again
  (`NatCallback::ShouldRequestReverseCallback()`). A dial that fails asks for the reverse
  by the same rule: at once when it cannot start, which also starts the rendezvous, and otherwise
  only when its rendezvous no longer runs. Every reverse goes through the pacer above, ahead of our
  own requests (`CClientUDPSocket::SendNatCallbackRequest()`);
- punches: just before either side dials, it punches the forwarded endpoint on the
  [punch schedule](#punch-schedule-and-port-sweep) (`RendezvousPath::NatCallback`, with the
  forwarded hash when the forward carries one): every 100 ms for 0.5 s, then the port sweep under
  the server paths' sweep budget. Both sides punch, the target on the forward and the requester on
  the reverse forward, as on the ed2k-server punch. The rendezvous
  (`NatCallback::CCallbackRendezvous`) then keeps the mapping open for the peer's dial with
  an empty `0xA1` (`OP_HOLEPUNCH`) every 3 s, until the peer's hello or for 60 s, skipped while the
  schedule still runs;
- after the stream's `OP_HELLO` identifies a known source, `ClientList.cpp` attaches the temporary socket to that verified peer. A SYN-time winner token is one-shot and authorizes the incoming socket only for the peer whose outgoing attempt it matched;
- incoming-SYN arbitration in `UtpStreamAcceptor.cpp`: a SYN that matches an outgoing dial but not as one clear candidate (ambiguous, without a client token, for a peer already connected, or with no outgoing transport) is rejected and the outgoing connection kept. Without an external UDP port, a configured port does not prove the NAT's mapping (`CanRejectIncomingUtpSynForSimultaneousOpen()`), so only the addresses can order: when our address is known and differs from the peer's, the smaller address keeps its outgoing connection, as a peer that knows its port orders by address first (`DecideUtpSynTieBreak()`). When the addresses are equal, or ours is unknown, the incoming socket is accepted with no winner token and `OP_HELLO` decides by the hash order. Two pairings still depend on that order: a side that does not know its own address against one that orders at the SYN, and two sides at one address where only one knows its port. Our address is the one `NatSourceEcho::LocalUdpIP()` gives, the same the port rule uses; requiring the peer's echo would not help, since an echo equal to our login address keeps no key IP. The external port is Kad's verified one, else the one our server saw in a 36-byte `0x61` in the last 5 minutes; the next login forgets it. eMuleAI's `GetBestExternalUdpPort()` falls back the same way, to the port its eServer buddy saw. The server's port is not used when our NAT maps a port per destination; Kad's still is. Otherwise the observed remote IPv4/port is compared with the local public IPv4 and that port: the smaller endpoint tuple keeps its outgoing connection and rejects the incoming socket; the larger tuple keeps incoming. If endpoints are unavailable or equal, compare hashes only when both are valid; otherwise keep outgoing. Over IPv6 the address and port order nothing: the hashes decide at the SYN when we know our external port, else `OP_HELLO` does. A local outgoing-client token identifies the candidate through the dial and adapter but is never peer identity. The accepted winner carries that token until verified `OP_HELLO`; only then is the matching outgoing attempt retired, outside the libutp callback. If HELLO cannot be matched to the candidate, retain the outgoing attempt and apply the ordinary fail-closed source-socket policy. A stream a tie-break gives up, at the SYN token or at the hello, stays open and deaf for `kTieBreakLoserGraceMs` (5 s) before it closes, since the peer may still hold its source on it. When an incoming winner replaces a connected download socket, a transfer on the replaced stream ends, and the lost file request is sent again once after connection establishment, from `DS_CONNECTED` or `DS_ONQUEUE`;
- callback actions share a guard across TCP `0x37` and UDP `0xA7`: an identical routing tuple is suppressed for 10 seconds (up to 256 entries, `RecentDuplicates`), and each dial spends one of the 20 actions a minute that every server-ordered punch and dial shares, except a `0x61` that answers our own `0x60` (`ActionRateLimiter`, `CServerConnect::RendezvousActionLimiter()`). Failed callback dials are separately remembered for 10 minutes by server, requester (endpoint-only for requester ID zero), and observed endpoint. A forward for a tuple whose rendezvous still runs starts no dial, cooldown or not: a second dial to one endpoint makes the requester's SYN ambiguous, which the incoming-SYN arbitration above refuses. It sends the reverse callback again instead, under the request pacer, and spends no action (`NatCallback::ChooseForwardedCallbackAction()`). A changed endpoint can retry immediately after the duplicate window, and a successful verified HELLO clears the matching failure record; the source remains eligible for a later callback after cooldown;
- NAT source-port remapping is limited to one live expected outgoing callback/punch peer on the same address, IPv4 or IPv6, and within ±512 ports, with the existing 30-second expectation lifetime. The adapter gives upstream libutp the original handshake tuple and redirects that socket's sends to the observed source port; it updates adapter transport state only after the frame is claimed. Incoming SYNs keep normal admission so the tie-break still runs. For a handshake remap the reply must also acknowledge the SYN that candidate sent: `utp_process_udp()` answers 1 for every non-SYN frame it is given -- processed, stale or unmatched alike -- so its return value is not evidence. Established traffic is therefore not bound to its exact tuple: the only connected stream on that address, whether we dialled it or the peer opened it, may follow a source-port change within ±512 ports of the port we hold, once per ten seconds, keeping the socket's original tuple translated both ways for the socket's life so that its sends follow the move. Because libutp cannot re-key a live socket and answers 1 regardless, the adapter decides before handing the frame over, from the header alone: the peer's own `connection_id` (learned from frames on that socket's tuple), an `ack_nr` from one below the peer's last acknowledgement - a keepalive sends exactly that - up to the last sequence number that socket sent, a `seq_nr` within 1024 of the peer's last one in either direction, and never a reset or a SYN. Zero apart is admitted on purpose: an ack-only `ST_STATE` carries the number the peer's next data frame will use, so a stream that only downloads never advances its `seq_nr`, and a keepalive repeats both numbers. Behind is admitted as well, because the frame that recovers a stalled bulk transfer is exactly the peer's resend of its OLDEST unacked packet, which sits behind the highest number we have seen; libutp measures the same distance against the packet it expects next and accepts it (`utp_internal.cpp:1894-1907`). Both ranges are compared modulo 2^16, so a stream can still move while its numbers wrap. What stops a replay from dragging a stream back to a port it left is the abandoned-port refusal - itself limited to the same ten seconds - and the one-move-per-stream limit, not the sequence window. A frame that a candidate could own but that does not prove itself is dropped rather than passed on, because libutp would answer an unmatched non-SYN with an RST to that source, which is the reflection the ingress gate exists to prevent; that includes a reply the gate admitted because a handshake expected it, which then fails to acknowledge our SYN. The new pair is installed before the frame is handed to libutp, as the handshake path does, because libutp sends frames of its own while it handles that frame and without the pair they leave for the port the peer has already abandoned; a move libutp still refuses restores the previous pair, so a stream is never left without one. A quiet stream would otherwise never move at all: a receiver whose NAT dropped the incoming data has nothing to acknowledge, so it stays silent until its 29 s keepalive while the sender gives up around 16.5 s. So when a connected stream received `ST_DATA` within the last 15 s but not in the last 3 s, has not sent `ST_DATA` in the last 3 s (the uploader keeps its own mapping alive and stays quiet), and has not been probed in the last 3 s, `CheckTimeouts()` grows its receive buffer by one and calls `utp_read_drained()`: a larger window makes libutp schedule an ack (`utp_internal.cpp:3232-3239`) that `utp_issue_deferred_acks()` then sends through the new mapping. That ack is what tells the peer where the stream went. The last sequence number recorded for a socket only ever advances, since a resend carries an older number and an ack above it must still be admitted. `UTP_SENDTO` carries no socket, so the adapter takes it from the overhead statistics libutp reports just before each send; two sockets to one peer, as a simultaneous open leaves, number their frames from unrelated starts. The client UDP socket admits such a frame only when exactly one connected stream on that address is in range and the frame is not a SYN. Two or more connected streams in range on that address, a change outside the window, an unproven peer header, or a refused rate limit still lose the stream;
- a connected stream that hears nothing from its peer for 75 s, keep-alives included, is ended as a timeout (`kUtpSilentStreamMs`, checked in `CheckTimeouts()`). libutp times out only on its own unacknowledged sends, so a downloader whose path died, for example because our address changed, would otherwise keep the stream to the 100 s download timeout. When the reask is due then, the file request goes over the dead stream, and the source is lost. libutp sends a keep-alive after 29 s without sending, so a live peer stays under 75 s even with one keep-alive lost. The stream ends while the client still downloads, so the source is kept and the reask dials it again, as after a QUIC connection's idle timeout;
- a `ST_RESET` reaches libutp only if it names one of our sockets on its source endpoint, by the connection id libutp looks it up with, and its `ack_nr` is less than 1024 behind the last sequence number that socket sent (`kUtpResetAckSpan`). libutp ends a stream on any reset that carries its connection id, so the ack makes a blind forgery guess the send position too. libutp's own reset echoes the `seq_nr` of the frame it could not match;
- pure callback codecs and shared failure policy live in `src/NatCallback.h`; endpoint and candidate decisions live in `src/UtpDialPolicy.h`; tie-break and attachment decisions live in `src/HelloTieBreak.h`.

`ENABLE_NAT_TRAVERSAL` is on by default. The policy and the adapter have deterministic test coverage.

**Live validation** (PR #2002, got3nks): on eMule Sunrise (`17.15 (lugdunum)`), an opted-in
LowID sharing a file and an opted-in LowID requester on the same server, both behind one public
IP, completed the opt-in and the server handed the requester a `DS_LOWTOLOWIP` source -- a
NatT-capable LowID source is only handed to a NatT-capable LowID requester, matching the wiki.
The requester's `OP_NAT_CALLBACKREQUEST` then reached the sharer: the forwarded callback arrived
as **`0x37` (`OP_NAT_CALLBACKREQUESTED`) over the TCP link**, not `0xA7` over UDP. This historical
observation confirms the relay delivery path; it does not validate the current uTP implementation.

## Split TCP and UDP exit

This section is about IPv4. An IPv6 datagram is keyed on one IPv6 of ours and leaves from that
address: the advertised one ([IPv6.md](IPv6.md)), or, for a NAT-T datagram when we advertise none,
the stable local IPv6 aMule chose. So the problem below does not arise.

The ed2k client UDP key is MD5 over the receiver's user hash, a 32-bit IPv4, `MAGICVALUE_UDP` and
two random bytes. The sender puts in its own public IPv4, which aMule takes from the server login;
the receiver puts in the datagram's source. Behind a NAT that sends UDP from another public IPv4
than TCP, the two differ, so the peer cannot decode our obfuscated datagrams, while ours from it
still decode. Secure ident has the same problem: a LowID peer signs the IPv4 it sees us at, which on
a uTP or QUIC stream is our UDP address.

aMule keeps a **key IP** per peer IPv4: the address that peer sees our UDP at, kept only when it
differs from our login address (`NatSourceEcho::CKeyIps`, at most 256, each until an hour without
use, or until our login address changes). `CClientUDPSocket::ClientCryptKeyIP()` gives it to every
ed2k-keyed datagram queued to that peer, punches, uTP and QUIC alike, and the uTP simultaneous-open
tie-break orders by it, else by Kad's view of our address. Whether anything toward that peer is
obfuscated at all is decided with the same key IP, else our public IP, else a verified stream's
(`CMuleUDPSocket::ClientKeyIP()`). The key IP needs a login address, so while our public IP is
unknown only a verified stream's key IP keeps traffic to its peer obfuscated. `VerifyIdent()`
does not use it: it checks a `CRYPT_CIP_REMOTECLIENT` signature on a uTP or QUIC stream against
the server field below while logged in, else Kad's view (`NatSourceEcho::IdentUdpIP()`). The echo
is the peer's own word, and a peer that relays another's signature would echo its own IP. Two
sources fill the key IP:

- **The server field.** The `own_ip` of a `0x61` of 36 bytes or more (`OP_LOWID_HOLEPUNCH_INFO`) is the key IP
  toward every peer punched in that login (`ExpectNatTPeer()`). A `0x61` without it, except an IPv6-only one, means the server has no fresh view, so it clears the value, and so does a new login. It covers
  both peers split, where neither can decode the other's echo, and a peer that never sends an echo.
- **The source echo.** When a datagram from an endpoint punched in the last 30 s fails every key,
  the receiver answers with `0xAB` (`OP_NATT_SOURCE_ECHO`) under `0xC5`, payload
  `<ip 4><port 2 LE>`: the source it saw, the IPv4 in the byte order of `0x61`. The echo is
  obfuscated with the hash the rendezvous vouched for, and is not sent without one. The split side
  takes it only obfuscated, only from the exact endpoint it punched in the last 30 s, and only a
  public IPv4, as the key IP toward that peer alone, never as its own public IP. An echo wins over
  the server field, as it names the address this peer sees. It covers punches without the field:
  other servers, older ed2k-server and the NAT callback.

The receiver matches a failed datagram against the punched endpoints by IP and port, or by IP alone
when that IP has only one live punch, since a NAT may move the source port
(`NatSourceEcho::CPunchedPeers`). It echoes at most once per 30 s to each punched endpoint, and once
for all the other ports of its IP, which a moved port matches. The split side takes no echo from a
moved port: the echo sets the key IP for the whole IP, which a neighbour behind the same carrier NAT
must not be able to do. So when the echoing side's NAT moves its port, the echo is lost and only
the server field can help. A client that does not know `0xAB` drops it, so a mixed pair works as
before. eMuleAI 1.6 is one: it keys with its own public IPv4, which without a server is Kad's, and
after a move to another network Kad can still hold the old one. A served node therefore keeps the
IPv4 a requester names for itself in the tail of a forwarded `0xA0` (`OP_RENDEZVOUS`) when it
differs from the requester's source (`NatSourceEcho::CSenderKeyIps`, at most 256, each until an
hour without a datagram it decoded). A datagram from that source that fails every key is tried once
more with the ed2k key, with the named IPv4 as the sender's. A NAT that gives each
destination another public IPv4 is not covered: the punch is matched by IP, so it fails before
obfuscation matters.

## Missing server UDP key

Every server-way datagram above needs the server's UDP key for our current public IP. The key comes
from the answer to the server's status ping, which `CServerList::ServerStats()` sends every 3.5 to
4.5 hours: obfuscated first, then plain when the obfuscated one is not answered within 20 s. The
obfuscated answer always carries the key; the plain one does on ed2k-server but not on Lugdunum. So
a lost obfuscated ping to Lugdunum, or a round where both pings are lost, leaves no key for hours,
and the NAT callback request and the cross-server `0xA6` (`OP_NAT_CALLBACKREQUEST`) to that server are held back meanwhile. So is the extension `0x9F` (`OP_NATT_KEEPALIVE`) under "require obfuscation"; otherwise it goes plain, and one without a proof is sent again, obfuscated, once the key arrives.

When one of them waits only for the key (`NatCallbackAwaitsServerKey()`,
`KeepaliveAwaitsServerKey()`, `ForeignCallbackServerAwaitsKey()`, the last also from the LowID
source check, which drops such a server's sources until the key exists),
`CServerList::RecoverServerKeyUDP()` brings that server's next status ping forward to now, or to 20
minutes after its last one (`UDPSERVSTATMINREASKTIME`), as `CheckForExpiredUDPKeys()` does after a
public IP change (`ServerKeyRecovery::RecoveryLastPingedTime()`). The ping goes out as an ordinary
status ping, obfuscated first, so no other packet is sent and nothing is queued: the waiting sources
are the queue, and their own retries send once the key exists. It never pushes a ping later, and
does nothing while an obfuscated ping is still waiting for its answer, when the server does not
support UDP obfuscation, when our public IP is unknown (the ping would go plain), or when the server
crypt layer is off.

A server with no status answer yet, one just added or from a `server.met` with no UDP flags, gets no
`0x9A` (`OP_GLOBGETSOURCES`) while its status ping is due, and for at most 30 s after its last ping
(`AwaitsFirstServerStatus()`). Asked earlier, it answers with LowID sources that the check above
drops, and is asked about them again only after `UDPSERVERREASKTIME`, about 22 minutes. A server
whose next ping is hours away, as saved in `server.met`, is asked without waiting. A NAT callback
request for a LowID source found in that time counts as held back by the missing key, since the same
answer brings the key and the flag that the server takes it.

An unanswered plain ping counts as a failure, and `ServerStats()` removes a server after
`DeadServerRetry` failures. In a round that recovery brought forward it does not
(`CServer::IsKeyRecoveryPing()`), so only the regular rounds count, and recovery never brings a
server that answers no UDP closer to removal. A server that still gives no key is asked again 20
minutes later, while something still needs its key. A waiting NAT callback source or keepalive checks
for the key at most once per 30 s, since each check looks the server up in the list.

## Statistics

The statistics tree shows, per session, how often the server-coordinated paths start a
LowID-to-LowID session and how much data such sessions carry. The nodes travel in the
tree like any other, so amulegui and amuleapi show them without new EC tags; each has a
stable `key`.

- **NAT Traversal (Session)** (`nat_traversal`, under Diagnostics, English only), in builds with
  uTP, QUIC or NAT traversal. With `ENABLE_NAT_TRAVERSAL` it holds attempts and successes for the
  ed2k-server punch (`natt_server_punch_attempts`, `natt_server_punch_successes`) and the NAT
  callback (`natt_callback_attempts`, `natt_callback_successes`). An attempt is each rendezvous
  we act on, counted once per peer: a `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) we punch for, or a NAT callback we dial for a peer's request. For our own NAT callback request the attempt is the request. The extension counts under the ed2k-server punch, and its 5 s fallback dial
  under the NAT callback, as does a cross-server request: on the requester the attempt is the
  request, one over IPv6 being its own, and the success that source's hello, on the target the wake
  and the requester's hello.
  A success is a stream to or from that peer, on either side, whose hello is processed within 60
  s (`NatPunch::RendezvousOutcomes`, at most 64 pending). A stream over IPv6 has no IPv4 to match,
  so it completes the rendezvous that named its hash. It also holds the direct NAT-T counters (`natt_direct_served_*`, `natt_direct_requested_*`). In every uTP build it holds `natt_utp_stream_moves`: connected uTP streams that followed their peer to a new source port,
  counted once per move libutp accepted. A refused or rate-limited move, and the port a handshake
  settles on, are not counted. In every QUIC build it holds `natt_quic_connection_moves`: QUIC
  connections that followed their peer to a new source port (see
  [A QUIC connection follows its peer to a new port](#a-quic-connection-follows-its-peer-to-a-new-port)),
  once per move.
- **LowID to LowID Data (Session)** (`upload_lowid_to_lowid_data`,
  `download_lowid_to_lowid_data`), in builds with `ENABLE_NAT_TRAVERSAL`:
  payload exchanged with a LowID peer while we are LowID on a server, which only NAT traversal
  or an IPv6 connection links.
- **NAT Traversal Data (Session)** (`upload_nat_traversal_data`,
  `download_nat_traversal_data`), in builds with `ENABLE_NAT_TRAVERSAL`: payload exchanged over a
  connection that NAT traversal made, whatever the two IDs: its
  [connection route](EC_Protocol.md#connection-route-of-a-client) is a foreign-server NAT callback,
  a server hole punch, a NAT callback, a NAT callback we answered, or a Kad buddy rendezvous
  either way, or a direct UDP callback over uTP or QUIC. A HighID peer that wakes our LowID through
  a cross-server callback counts here, not as LowID to LowID.
- **IPv6 Data (Session)** (`upload_ipv6_data`, `download_ipv6_data`), in `ENABLE_IPV6` builds:
  payload exchanged with a peer connected over IPv6.
- **IPv6 (Session)** (`ipv6`, under Diagnostics, English only), in `ENABLE_IPV6` builds:
  `ipv6_dials` counts TCP dials to a peer's IPv6 address, and `ipv6_dials_answered` and
  `ipv6_dials_unanswered` how they ended: the hellos completed, or the connection closed first.
  The two may sum to less than the dials while some are in flight. `ipv6_inbound_hellos` counts
  inbound hellos over IPv6 from outside our /48, the proof that we are reachable.
  `ipv6_hellos_with_address` counts hellos whose `CT_MOD_IP_V6` tag aMule kept.
  `ipv6_server_sources_accepted` and `ipv6_server_sources_ignored` count the IPv6 sentinel source
  records from servers that aMule tried, or dropped as unusable or IP-filtered.

A session is classified when its hello is processed, on the main thread; the upload disk I/O
thread only reads the result.

## Kad buddy rendezvous

A firewalled node's Kad buddy forwards the requester's `0xA0` (rendezvous),
carried in `OP_REASKCALLBACKUDP` (`0x94`), to the node it serves.

- **Declared transports.** A node declares its NAT-T transports in the 35th
  byte of its `0x51` (`KADEMLIA_FINDBUDDY_REQ`): connect options with `0x80`
  for uTP and `0x40` for QUIC. aMule sends it with the transports it can use:
  uTP and QUIC when built in. The requester declares
  its own in the connect options of the `0xA0`, or names one in the last byte
  of its 7-byte tail: `1` uTP, `2` QUIC. eMuleAI sets the bits; eMuleQt sets
  none and names QUIC in the tail. Up to v0.7.41 it sends the tail only when it
  knows its public IPv4; without it the request declares no transport, and the
  served node drops it. Since ModderMule/emule-qt#265 (for v0.7.42) it always
  sends the full tail, with zeros while it does not know its IPv4. A 34-byte
  `0x51` declares none.
- **Check.** The buddy drops the `0xA0` only when both peers declared
  transports and share none, and counts the drop in its relay summary. If
  either peer declared none, it forwards as before. The check needs no CAPS
  exchange: the `0x02` and `0x03` frames under `0xB2` are sent between the two
  endpoints, never through the buddy.
- **Rebuilt.** The buddy writes each forwarded `0xA0` from the fields it parsed,
  after the requester's observed endpoint. It copies received bytes only for
  extension elements of a type it does not know.
  A tail whose address it cannot use goes out with a zero address and port, so
  its transport byte still reaches the served node; eMuleAI reads that byte
  whatever the address.
- **Extension block.** eMuleQt appends `<type 1><len 1><value>` elements after
  the tail (ModderMule/emule-qt#265). The buddy carries a `0x01`
  (`kExtRequesterUdp6`), the requester's IPv6 UDP endpoint
  (`<ipv6 16><udp port 2>`), only when the address is globally routable and
  the port is not zero. It reads the first such element, writes it as 18 bytes,
  and writes the tail before it. Elements of any other type follow as received,
  so a new one needs no buddy upgrade; the served node must check them. A block
  over 256 bytes (`kMaxForwardedExtensionSize`) loses them but keeps its `0x01`.
  An element that runs past the end, or a lone byte at the end, voids the whole
  block. eMuleAI reads up to the tail, so it ignores the block. A `0x03`
  (`kExtReadsHintBlock`) is for the buddy and goes no further.
- **Served node's block.** The same elements go the other way, from the served
  node to a requester. The node appends them to its refresh, after the 35 bytes,
  and never to the `0x51` of a buddy search, which goes to strangers. Behind a
  proxy, which carries no IPv6, it names no IPv6 endpoint, here or as `0x01` in
  its own `0xA0`: that would only show the address the proxy hides. The buddy
  keeps the block of the last refresh and appends it to a `0xAA`, after the 56
  bytes, only for a requester whose `0xA0` had a `0x03`: a reader of exactly 56
  bytes would drop the whole hint. It checks a `0x02` (`kExtServedUdp6`), the
  node's IPv6 UDP endpoint, as it does a `0x01`, writes it first, and leaves it
  out for a requester that sent no `0x01` of its own. Elements of any other type
  follow as received, to every requester that reads a block, so a new one needs
  no buddy upgrade. The requester must check them, and a node must put nothing
  there that not every requester may see. The whole block, `0x02` included, may
  take 128 bytes (`kMaxServedBlockSize`); a longer one loses the elements the
  buddy does not know. That is less than towards the served node, since a hint
  goes over UDP to an address nobody verified.
- **Endpoint hint.** A requester asks for one with `0x20`
  (`CONNECT_OPT_NATT_ENDPOINT_HINT`) in the connect options of its `0xA0`. Once
  the `0xA0` is forwarded, the buddy sends the requester `OP_NATT_ENDPOINT_HINT`
  (`0xAA`, 56 bytes: `<version 1><target hash 16><buddy ID 16><file hash 16>
  <IPv4 4><UDP port 2><connect options 1>`) and one `OP_HOLEPUNCH` (`0xA1`).
  Both are obfuscated with the requester's hash when its `0xA0` connect options
  have `0x01` and aMule has a key IP toward it; otherwise they go plain, as
  eMuleAI and eMuleQt send theirs, and under "require obfuscation" they are not
  sent. The endpoint is the served node's IPv4 with the UDP port its `0x51` or
  its last refresh came from: a NAT keeps that outside port for every
  destination, and the hello's Kad port is the inside one, so it is only the
  fallback. The options are the node's crypt bits and the transports its `0x51`
  declared. No hint goes out without a file hash, when the forward was over
  budget, to a requester a rendezvous may not punch
  (`IsRendezvousPeerAllowed()`), or without a public address: eMuleAI drops any
  other. A LAN address goes out only where LAN IPs are not filtered, as a
  rendezvous peer is taken. aMule's buddy sends it in every build. As a
  requester aMule sets `0x20` and takes a hint only from the buddy it sent the
  `0xA0` to, naming the buddy ID it sent, the target and the file, with an
  endpoint it could punch. The hinted endpoint is punched at once and becomes
  the first fallback dial; the record's endpoint stays punched and comes next
  (see Dial below). A hint that names another endpoint moves it again. Once the
  target has punched, a hint changes nothing.
- **Refresh.** A served node repeats its `0x51`, followed by its block, keyed
  with the buddy's receiver key (ModderMule/emule-qt#281). Buddies that know no
  block read only the 35 bytes. When the repeat comes from a
  node we serve, with its user hash and from its IP, the buddy takes it as a
  refresh: it updates the port, checks no slot or firewall rule, sends no `0x5A`
  (`KADEMLIA_FINDBUDDY_RES`), and does not count it as a request. When a refresh
  moves the port or changes the served node's block within 3 s of a hint, the
  buddy sends that requester a second `0xAA` with both. A later refresh moves the port for the next hint, so
  the requester's repeated `0xA0` gets it. Any other repeat takes the normal
  request path, so an unkeyed one from a node we serve is refused as an address
  we already serve. aMule as a served node sends a refresh with every
  `OP_BUDDYPING` (every 10 min) and when its buddy relays an `0xA0` it acts on,
  but never within 45 s of its last `0x51`, counting the one that found the
  buddy. A buddy drops a third `0x51` from an address within a minute and counts
  the dropped one too, so one every 30 s, the rate its count drains at, leaves
  no margin. eMuleQt sends one on the same two triggers, with the same 45 s gap
  since ModderMule/emule-qt@e9ecf3fb (after v0.7.46). aMule keys its refresh
  with the key the buddy's `0x5A` carried, and sends none without one; eMuleQt
  takes that key first, then the one its routing table holds for the buddy.
  Stock eMule, eMuleAI and aMule before this refuse a repeat from a node they
  serve and do not answer, so a refresh to them changes nothing.
- **Slots.** A third of the buddy slots is kept for nodes that declared a
  transport, so a node that serves buddies keeps room for NAT-T nodes.
- **Interop.** An eMuleAI buddy forwards without this check. A drop on our side only ends a rendezvous that would fail anyway: the requester gets a [failure frame](#failure-frame) from our buddy or, behind an eMuleAI buddy, from the served node.
- **Under "require obfuscation".** Stock eMule, and aMule before, look for no
  buddy then: a classic callback (`OP_CALLBACK`) from an older client carries the caller's address but not its user hash, so only a plain dial can answer it. aMule looks for one
  while it serves a NAT-T transport (`Kademlia::MaySearchBuddy()`): the `0xA0`
  names the requester's user hash and crypt options, so the punch, the CAPS and
  the stream go obfuscated. Any buddy forwards it, since stock eMule and aMule
  2.3.3 copy a `0x94` (`OP_REASKCALLBACKUDP`) after the buddy ID unchanged. A classic callback stays refused (`CryptSettingsForbidDial()`), unless its [crypt fields](#obfuscated-kad-buddy-callbacks) came or the caller is a client we already know at that address with its crypt support.
  An offer from a node we could reach only plain is not taken; the next offer
  is.

### Served node

The buddy forwards the `0xA0` in `OP_REASKCALLBACKTCP` (`0x9A`): the
requester's observed IPv4 and UDP port, then 16 zero bytes where a reask has
its file hash, then the `0xA0` and its request. aMule takes it only from its
own Kad buddy; a forward from any other peer, and an IPv6 requester
(`0xFFFFFFFF`, 16 address bytes and the port, then the payload), are ignored as
before. A rendezvous for an IPv6 requester counts only in `received`, not as a
reask.

- **No reask.** A forwarded control payload is not answered as a reask, so the
  requester gets no `OP_FILENOTFOUND`. `0xA0` and `0xAD` ([Obfuscated Kad buddy callbacks](#obfuscated-kad-buddy-callbacks)) are handled. A `0xA0` that does not parse, or an unusable endpoint, is dropped as malformed. Any other opcode is logged and dropped, with no `OP_FILENOTFOUND` and no count.
- **Who dials.** The requester. The served node waits: it does not choose a
  transport, it arms every one both sides declared and lets the requester pick.
  With none in common it drops the `0xA0`, even after the buddy's check,
  because an eMuleAI buddy forwards without it. An eMuleQt requester names only
  QUIC, so only a QUIC build serves it. The `0x51` (`KADEMLIA_FINDBUDDY_REQ`)
  and the hello declare exactly the transports this handler arms, from one
  helper (`ServedNatTTransports()`): with `ENABLE_NAT_TRAVERSAL`, uTP while it
  is available, and QUIC when it is built.
- **Endpoint.** It punches only the endpoint the buddy saw. When the source an
  eMuleAI buddy saw is not public, that buddy writes the requester's
  self-reported endpoint in its place (the `forwardIP` fallback in eMuleAI's
  `ClientUDPSocket.cpp`), and that is the one punched. The requester's hint is
  parsed but never punched: it would help only a requester on the buddy's own
  network. A requester whose address is banned, filtered by the IP filter, or
  on the LAN while LAN addresses are filtered (the default) is ignored too, and
  counted only in `received`.
- **IPv6 handoff.** The `0x01` (`kExtRequesterUdp6`) element after the 7-byte
  tail, the requester's IPv6 UDP endpoint, is a second endpoint the request
  named. In a build with IPv6 and NAT traversal, when
  `IPv6HandoffRefusalOf()` lets the handoff through (a nonzero port, a global
  unscoped address, the peer allowed, an IPv6 of our own to name, a transport that
  runs over IPv6 in the transports both sides declared, and keyable when we require obfuscation),
  aMule expects the endpoint and punches it as the IPv4 handling does, and hands
  it our own IPv6 endpoint with the `0x11` (`OP_NATT_FRAME_IPV6HANDOFF`) frame
  below under `0xB2` (`OP_UDPRESERVEDPROT2`) from its IPv6 socket. It never
  dials it. The requester keeps the source of that frame as the target's IPv6
  endpoint and dials it, so the requester dials there too. The frame
  names the transports we serve that run over IPv6, QUIC and uTP. We send our own `0x01`
  handoff request when we serve a transport that runs over IPv6, and a received `0x11`
  is read only while the rendezvous we sent with it is pending and names that
  target's hash: the reader parses it strictly, admits the source once per
  window, expects the peer, and dials the source of the frame. An attempt
  binds only its first handoff source: a frame from any other source is
  dropped, as eMuleQt binds its attempt to its first handoff. We read handoffs
  with or without the caps flag (eMuleQt up to 0.8.9 sends them without). With
  it, the options byte's NAT-T bits are the target's transport list: what it
  runs over IPv6. The dial to the source takes only those
  (`IPv6HandoffTransports()`, `PeerNamesTransport()`), and a list with none we
  run over IPv6, an empty one too, stops it before its client exists
  (`IPv6DialRefusal::PeerNamesNoTransport`). A frame without the flag carries no
  transport list, and the declared transports and a CAPS answer decide, as for
  any dial. The byte's crypt bits are the target's crypt options.

  The payload, as eMuleQt's `sendHandoff` writes it:

  | Offset | Size | Field |
  | --- | --- | --- |
  | 0 | 1 | Version: `1` |
  | 1 | 1 | Flags: `0x04` caps, `0x02` answer, `0x01` HasIPv6 |
  | 2 | 4 | Our client id, little-endian |
  | 6 | 16 | Our user hash: the hash names the sender, and eMuleQt matches it |
  | 22 | 1 | Connect options: our crypt bits (`0x01` supported, `0x02` requested, `0x04` required) and the served transports that run over IPv6 (uTP `0x80`, QUIC `0x40`) |
  | 23 | 2 | Our TCP listen port, little-endian |
  | 25 | 16 | Our public IPv6, only with the HasIPv6 flag |

  The answer flag is always set in what we send: eMuleQt reads a `0x11`
  as an answer. We read one only for a rendezvous we sent, with the flag on
  or off (eMuleQt sends its own handoffs off), and we send our own `0x01`
  request only when we serve a transport that runs over IPv6, so every frame
  we send is an answer. The HasIPv6 flag is set only with our IPv6, the same
  `NatTSourceIPv6()` source the datagrams pin to, and the rule above requires
  one before the handoff goes ahead. The options byte carries our crypt bits,
  as eMuleQt's does, since an aMule requester reads them as ours
  (`IPv6HandoffOptions()`). Of the transports it carries the bits we serve that run over IPv6,
  `0x80` uTP and `0x40` QUIC; eMuleQt reads only the QUIC bit, and only with the
  caps flag.

  The first frame goes with the punch, then one every 2 s until the requester's
  verified hello ends it, the punch window ends (`kExpectedEndpointTtlMs`,
  30 s), or a second forwarded `0xA0` for the endpoint, or for another endpoint
  in its /64, replaces it. The endpoint's first punch brings a frame at once,
  since its firewall can have dropped the ones before; later punches bring none,
  as forged ones would aim our frames at an endpoint the requester chose. At most 8 endpoints are owed frames; the oldest is dropped for a
  new one.
  Each frame is keyed with the requester's hash when the request's crypt options
  take it, plain otherwise. When obfuscation is required and the request gave no
  key, the handoff is refused up front, with a log, as both punch schedules
  refuse it: the endpoint is not expected, punched or counted, and no frame is
  owed that could only be dropped at send time.
- **Action.** It records the requester with `ExpectNatTPeer()` first, so it
  answers the requester's CAPS, then starts the punch schedule and port sweep
  of the server paths on the Kad buddy path. A server login does not end that
  schedule. The user hash in the `0xA0` is passed as the server paths pass
  theirs, but no server vouches for it: the requester's hello decides which
  client the stream is.
- **Limits.** A repeat to the same endpoint within 20 s joins the attempt in
  flight; eMuleQt sends the request up to three times, 5 s apart. A requester
  address may start one attempt every 5 s, and all requesters together 20 a
  minute, a budget apart from the server paths' 20 actions a minute. Its port
  sweeps spend a budget of their own too, apart from the ten a minute the server
  paths share. The source a buddy relays can be forged, so the per-address limit
  alone would not stop a sender that forges a new one each time.
- **Statistics.** `buddy.own.rendezvous` counts what the buddy forwarded:
  `received`, `malformed`, `no_shared_transport`, `accepted`, and `connected`
  when the requester's verified hello completes it. The statistics tree alone also has `kad_buddies_own_rendezvous_ipv6_endpoint`, the forwarded `0xA0` whose `0x01` endpoint went ahead, and `kad_buddies_own_rendezvous_handoffs_sent`, each `0x11` frame sent. The Kad buddy path counts apart from the ed2k-server punch
  and the NAT callback. Each outcome is logged under Kad buddy.
- **Build.** The action needs `ENABLE_NAT_TRAVERSAL`, as the punch schedule
  does. Without it the `0xA0` is still recognised and counted, and dropped as
  having no shared transport. The IPv6 handoff needs `ENABLE_IPV6` too
  (`AMULE_NAT_IPV6_PUNCH`); a build without it neither punches, expects nor
  sends the `0x11`, and the `0x01` element stays parsed but unused.

### Requester

A firewalled aMule with Kad connected asks for a rendezvous when a source is a
LowID Kad source with a buddy (type 3 or 5, with the buddy's ID, IPv4 and
port), and nothing else reaches it: it is tried last in `TryToContact()`, after
the cross-server callback, the ed2k-server hole punch and the NAT callback.
A server confirms who both sides are; a buddy only relays what the requester
says. Before this, a firewalled aMule did not try such a source at all.

- **Expect, then punch.** It records the source's Kad endpoint (the IP the
  storer recorded and the source's Kad UDP port) and user hash with
  `ExpectNatTPeer()`, so it answers the source's CAPS, then punches that
  endpoint with the punch schedule and port sweep. Its sweeps spend a budget of
  their own, apart from the server paths' and from the served side's, whose
  forwarded rendezvous can be forged. A Kad result for a source we already know
  gives its Kad endpoint whenever it names the buddy we use: a new address taken
  for a source that had none, or the address we already have, as a source from
  extended source exchange arrives with. A result naming another buddy is kept
  as the candidate with its Kad endpoint, and a switch to it takes both.
- **Former endpoints.** A source that restarts publishes a new port, while
  nodes still hand out its older records for hours, in any order. So the
  endpoint taken last can be a stale one, and a punch from the source's real
  port is then dropped by our NAT. The source keeps up to three endpoints that
  earlier records named. A rendezvous expects and punches each of them as well,
  and a punch from any of them is the source's. Those at the source's address
  are steps of its own punch schedule, not schedules of their own (see
  [Punch schedule and port sweep](#punch-schedule-and-port-sweep)).
- **Buddy ID.** The request carries the buddy ID as eMule's requester sends
  it: `TAG_BUDDYHASH` read into a `CUInt128` and written as its
  `ToByteArray()`, the form eMule, eMuleAI and eMuleQt buddies compare with, and
  the one our plain reask through a buddy sends. It is never converted: every
  source that speaks the rendezvous publishes the eMule layout. Our own buddy
  matches either layout.
- **Send.** An `OP_REASKCALLBACKUDP` (`0x94`) to the source's buddy, plain, as a
  reask through a buddy is:
  `<buddy id 16><zero 16><0xA0 1><our hash 16><opts 1><file hash 16><our ip 4><udp port 2><hint 1>`.
  When we serve a transport that runs over IPv6 the envelope carries the optional
  `0x01` element `<0x01 1><size 1><our IPv6 16><udp port 2 LE>` naming our bound
  port, as IPv6 is not translated; the tail keeps the IPv4 outside port. An
  empty `0x03` (`kExtReadsHintBlock`) follows it always.
  The options are our Kad connect options plus the NAT-T transports we serve
  (`0x80` uTP, `0x40` QUIC), and `0x20` (`CONNECT_OPT_NATT_ENDPOINT_HINT`),
  which asks the buddy for an endpoint hint. The tail is always written, with
  our public IPv4 or zeros while we do not know it, so the extension block of
  ModderMule/emule-qt#265 can follow it; the hint is 2 (QUIC) when we serve
  QUIC, else 1 (uTP). The UDP port is the one peers see us from
  (`ExternalUdpPortForPeers()`: Kad's verified port, else our server's view),
  else the configured one. While Kad uses an outside port, it sends a `0x60`
  (`KADEMLIA2_PING`) to a random contact every minute: that holds the mapping
  of a NAT that drops a quiet one after 2 minutes, and the `0x61`
  (`KADEMLIA2_PONG`) names the port the contact saw. Another port starts a new
  measurement, and Kad's port counts only for 5 minutes after the last answer
  that confirmed it. When Kad's nodes saw different ports, our NAT maps
  a port per destination and we name the configured one, even if our server
  saw a port. eMuleAI punches and sweeps the endpoint we name as well as the
  one its buddy saw: a configured port our NAT does not use makes it send last
  to the wrong port, which shuts us out behind a NAT that admits only the last
  port it sent to
  ([Punch schedule and port sweep](#punch-schedule-and-port-sweep)). It is
  sent up to three times, 5 s apart, until the source punches back. It stays
  plain under "require obfuscation" too: the Kad record names the buddy's ID,
  not the user hash that would key it.
- **IPv6 punch.** The `0x02` (`kExtServedUdp6`) of a hint is the source's IPv6
  endpoint. The requester expects it and punches it at once: that opens a
  firewall on its own side, which has dropped the source's `0x11` until then, and
  the next one gets in. The dial stays the one the `0x11` starts. It punches at
  most two hinted endpoints per attempt, the second after the source moved, and
  none once a `0x11` or an IPv4 punch came.
- **Dial.** On the source's first punch it dials the endpoint the punch came
  from, through the dial the server paths use (QUIC when CAPS confirms it, else
  uTP). Without a punch within 3 s it dials the source's endpoints itself, as
  eMuleAI dials the Kad endpoint at once: the hinted endpoint first, then the
  record's, then the ones earlier records named, newest first, one every 5 s,
  each once, until a punch comes or the attempt ends. A hint that arrives after
  the first of these dials moves the hinted endpoint to the front, dialled at
  once. A punch from an endpoint one of these dials reached is not dialled
  again; one from another endpoint is. Every dial carries the source's hash and
  the crypt options of its Kad record, as the punches do
  (`SKadRendezvousTarget::Peer()`), so a source that requires obfuscation
  accepts it and the uTP dial is obfuscated from its SYN.
- **End.** A verified hello from the source ends the attempt. Otherwise it ends
  after 45 s, and that source is not asked this way again for 10 minutes. One
  attempt per source is in flight, and at most 32 at once.
- **Retry.** A source left `DS_LOWTOLOWIP` is asked again from the download
  queue's tick, like the server paths' retries, once its cooldown is over or the
  cap leaves room, and only while no server path works on it. A server step works
  on it until nothing can answer it any more: a callback request until its answer
  or timeout, and the hole punch, the NAT callback or a cross-server
  callback until its 60 s answer window passes (`kNatStepAnswerWindowMs`), or at
  once when the server refuses the punch with a `0x62` (`OP_LOWID_HOLEPUNCH_FAIL`).
  A NAT callback request held for the server's UDP key counts from when it is held,
  since the key can take up to 20 minutes; the held request still goes out when
  the key arrives. The server steps go first: a `0x60`
  (`OP_LOWID_HOLEPUNCH_REQUEST`) the request limits held back keeps the
  rendezvous waiting until it has gone out. So a source of our own server that
  the hole punch and the NAT callback did not reach is still asked through
  its buddy.
- **No rendezvous.** A source that does not speak the rendezvous (stock eMule,
  and aMule before the served side) reads the `0xA0` as a reask for a zero file
  hash and answers `OP_FILENOTFOUND`. During an attempt that answer ends the
  attempt and is not taken as a dead source: the source is kept, and never
  asked for a rendezvous again in this session. A known source at exactly that
  endpoint is the target only when it has the attempt's user hash, as a source
  that connected to us before does; any other one, behind the same shared
  address, answers its own reask and is handled as before.
- **Statistics.** `buddy.own.requested_rendezvous` counts `started`, `sent`
  (each `0x94`), `punched`, `fallback_dials` (each dial without a punch, usually up to five per attempt; each further hint that moves the endpoint adds one), and how attempts end: `connected`, `timed_out`,
  `no_rendezvous` or `failed` (a [failure frame](#failure-frame)). Each step is
  logged under client UDP.
- **Build.** As the served side: `ENABLE_NAT_TRAVERSAL`, and a node that serves
  no NAT-T transport does not ask.

## Obfuscated Kad buddy callbacks

The classic Kad buddy callback carries the requester's address but not its user hash or crypt
options, so the target could not open its connection obfuscated, and a peer that requires
obfuscation could not use it. These fields are optional and appended, so every mix of old and new
requesters, buddies and targets still makes the classic callback.

```
Requester -> Buddy   KADEMLIA_CALLBACK_REQ 0x52 (UDP): <BuddyID 16><FileHash 16><TCPPort 2><zero 4><CryptOptions 1><UserHash 16><tail>
Buddy -> Target      OP_CALLBACK 0x99 (TCP):           <BuddyID 16><FileHash 16><RequesterIP 4><TCPPort 2><CryptOptions 1><UserHash 16><tail>
Requester -> Buddy   OP_REASKCALLBACKUDP 0x94 (UDP):   <BuddyID 16><zero 16><0xAD 1><UserHash 16><CryptOptions 1><FileHash 16><zero 4><TCPPort 2><tail>
Buddy -> Target      OP_REASKCALLBACKTCP 0x9A (TCP):   <RequesterIP 4><UDPPort 2><zero 16><0xAD 1><UserHash 16><CryptOptions 1><FileHash 16><zero 4><TCPPort 2><tail>
```

- **Fields.** The user hash is the raw 16-byte MD4 hash, not in Kad's word order, and the crypt
  options are the bits `OP_CALLBACKREQUESTED` carries. The 4-byte slot is written as zero and
  skipped on read: an installed eMuleAI buddy reads it as an IP hint. In the `0xAD` message the file
  hash is raw too, as in any reask, and the zero slot falls on the bytes eMuleAI's buddy reads as an
  IP and ignores when zero. The TCP port is little-endian.
- **Tail.** `<type 1><length 1><value>` elements, at most 256 bytes. No element is defined yet, so we
  send none, and a target never reads one in place of a fixed field.
- **Requester.** It sends the 55-byte `0x52` to a source's buddy. The Kad search for a buddy whose
  address we do not know (`CSearch::FINDSOURCE`) still sends the legacy 34-byte `0x52`, to up to 20
  nodes near the buddy ID: most are not the buddy and need no user hash. When we or the target (by
  its Kad record's crypt options) require obfuscation, it first sends the `0xAD` reask to the same
  buddy, so through a buddy that rebuilds the `0x52` without the fields they usually reach the target
  before the `0x99`. An `OP_FILENOTFOUND` from the target's IPv4 (its Kad record's address until its
  hello) in the next 30 s answers that reask, from a target without the extension, and keeps the
  source (`KadCallbackCrypt::SentReasks`).
- **Buddy.** Every hello sets bit 12 of `CT_MOD_MISCOPTIONS` (`MOD_MISCOPT_KADCALLBACK_CRYPT`). From
  a `0x52` of 55 bytes or more it builds the extended `0x99` and copies the tail unread; a tail over
  256 bytes is dropped and the fields are kept. A shorter `0x52`, a partial extension too, gives the
  legacy 38-byte `0x99`. The relay budget counts the real size. A `0xAD` reask goes on as any
  zero-hash control message does.
- **Target.** A `0x99` with the fields, or one whose fields a `0xAD` from the same requester (its
  IPv4 and TCP port as the buddy saw them) brought in the last 10 s, is dialled with that hash and
  those crypt options, through the same guards as a server callback (`CClientList::AnswerCallback()`):
  a client known by that hash at that endpoint first, and a known client with another hash is not
  trusted with the crypt options. Without them it is dialled plain, as before, and again with the
  hash if a `0xAD` arrives in the next 10 s and the plain dial did not connect. A requester we
  already know at that endpoint with a valid hash, and can dial under our crypt settings (an older
  one in our queue, for example), is dialled as before with that hash. When we require obfuscation
  and know no such client, a target waits up to 3 s for the `0xAD`, and with no hash it does not
  dial; behind a buddy with bit 12 it does not wait, as that buddy would have relayed the fields. A
  `0xAD` alone dials nothing, and one for a file we neither share nor download is dropped
  (`KadCallbackCrypt::Pending`).
- **Control messages.** A `0x9A` with a zero file hash carries a control message: the target reads
  the opcode after the zero hash (`HandleForwardedControl()`): `0xA0` a [rendezvous](#kad-buddy-rendezvous),
  `0xAD` these fields. Any other is logged and dropped.

## Direct NAT-T path (Kad type 6)

A firewalled node whose UDP check has passed publishes a type 6 Kad source record (`DirectCallback`):
a requester that finds it asks for a direct UDP callback with `OP_DIRECTCALLBACKREQ` (`0x95`,
`<tcp port 2><user hash 16><connect options 1>`) sent to the source's Kad endpoint. Stock eMule answers
with a TCP dial-back to the requester, which a firewalled requester cannot accept. eMuleQt
(`docs/protocol/natt-rendezvous.md`, "Direct UDP") sets a NAT-T bit in the options byte, `0x40` (QUIC), to
say "punch and take my NAT-T stream instead"; `0x80` (uTP) is read the same way. These are the bits our
records declare in `TAG_ENCRYPTION` (see [Availability and discovery](#availability-and-discovery)).
eMuleAI sets no NAT-T bit in this request: a firewalled eMuleAI dials a type 6 source directly, over QUIC
when the record declares it, else over uTP on its next attempt after its CAPS goes unanswered.

### Served node

- **Decision.** The request is handled as a direct NAT-T request when we are firewalled with Kad running and
  its options byte shares a NAT-T bit with `ServedNatTTransports()` (with `ENABLE_NAT_TRAVERSAL`, uTP while
  it is available, and QUIC when it is built). `DecideDirectCallback()` in
  [`src/DirectNatTPolicy.h`](../src/DirectNatTPolicy.h) takes the options byte and the served transports; it
  is asked only while we take direct callbacks at all. A request with no NAT-T bit, one whose bits we do not
  serve, or one that arrives while we are not firewalled is handled byte for byte as before: the TCP
  dial-back, or ignored.
- **Limits.** The stock limit comes first: one request per IP every 3 minutes
  (`CClientList::AllowCallbackRequest()`), which also stops a requester's repeats. The sender must then be
  allowed as a rendezvous peer: not banned, not filtered by the IP filter, not on a filtered LAN. Last, all
  senders together may start 20 punch schedules a minute.
- **Action.** No TCP dial-back. It records the sender with `ExpectNatTPeer()` first, so we answer its CAPS and
  admit its stream, then starts the punch schedule on `RendezvousPath::DirectUdp`. The request came straight
  from the sender, so its source port is already the mapping the sender dials us from: the schedule punches
  that endpoint and sweeps no port (`SweepsPorts()`), so a forged request costs its victim only those punches.
  A server login does not end that schedule. The user hash in the request is the sender's claim and is passed
  as the Kad buddy path passes the requester's; its hello decides which client the stream is. The sender
  dials: eMuleQt over QUIC 1 s after it has our endpoint, with or without a CAPS_ACK.
- **CAPS.** Unchanged: a CAPS is answered only from a peer a rendezvous announced, here the sender this path
  expects (see [Receiver behavior](#receiver-behavior)).
- **Connection route.** The sender's stream is reported as `answered_direct_udp_callback` (route `11`), with
  its uTP or QUIC transport, unless a NAT-T step of ours to the same peer is out: that step names it.
- **Statistics.** `natt.direct.served` counts `received` (a request that passed the stock limit and declared a
  NAT-T bit while we are firewalled), which ends as `no_shared_transport`, `accepted`, or ignored (a sender
  that is not allowed, or held back by the 20-a-minute limit), and `connected` when the sender's verified
  hello completes an accepted one. The counters are reported in every build, and read zero without the
  transports built in. They travel in the Kad buddy EC tag (`EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_*`), in
  `GET /api/v1/kad` as `natt.direct.served`, and in `/metrics` as `amule_natt_direct_served_total`.
- **Build.** The action needs `ENABLE_NAT_TRAVERSAL`, as the punch schedule does; the QUIC parts
  also `AMULE_QUIC_TRANSPORT`. Without them a request that declares NAT-T bits is counted and
  handled as before.

### Requester

- **Keeping the source.** While we are firewalled, a type 6 record was dropped: the stock direct callback
  makes the source dial our TCP, which nothing reaches. It is now kept when it has the direct callback flag
  (`0x08`) and its connect options declare a NAT-T transport we serve (`KeepsType6WhileFirewalled()` in
  [`src/DirectNatTPolicy.h`](../src/DirectNatTPolicy.h)); without one it is dropped as before.
- **When.** Last in the LowID-to-LowID steps of `StartLowToLowContact()`, after the server paths and the Kad
  buddy rendezvous, and again from the `DS_LOWTOLOWIP` retry under the same `MayRetryKadRendezvous()` rule,
  where `DirectNatT` is a step like `KadBuddy`. A type 6 source has no buddy, so the two never apply to one
  source.
- **Request.** `OP_DIRECTCALLBACKREQ` (`0x95`) in its stock layout, `<tcp port 2><our user hash 16><connect
  options 1>`, to the source's Kad endpoint, obfuscated when the source takes obfuscated UDP. The options
  byte is our crypt bits and only the NAT-T transports both sides share (`DirectRequestOptions()`), so the
  source arms exactly what it reads there. Up to three requests 2 s apart, as eMuleQt sends them.
- **Punch and dial.** Before the first request the source is expected as a NAT-T peer and punched at its Kad
  endpoint and the endpoints earlier records named, as for the buddy rendezvous. Its first punch is what we
  dial; without one, its Kad endpoint is dialled after 1 s, then the earlier endpoints 5 s apart. The dial
  follows the [sender behavior](#sender-behavior): the preferred transport first, the other one if it fails.
  It carries the source's hash and crypt options, as the buddy rendezvous dial does.
- **Attempts.** The attempt is tracked with the buddy rendezvous requests (`CKadRendezvousRequests`): the
  same 32 slots, the 45 s attempt, the 10-minute cooldown after one times out, and the verified hello that
  completes it. Only the sends, which go to the source rather than a buddy, and the 2 s and 1 s timings differ.
- **Route.** The source list reports the step as `EContactRouteReport::DirectNatT` ("a direct NAT-T
  request"; `direct_natt` in amuleapi). The connection it leads to has no route of its own: as on the
  served side, it reads as `DirectUdpCallback`, and its uTP or QUIC transport tells it from the stock TCP
  dial-back.
- **Statistics.** `natt.direct.requested` counts `started`, which ends as `connected`, `timed_out` or `failed`
  (a [failure frame](#failure-frame)), `sent`
  (each request), `punched` (the attempts the source punched back, counted on the first punch even when
  the 1 s dial already went to that endpoint) and `fallback_dials`. They travel in the Kad buddy EC tag
  (`EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_*`), in `GET /api/v1/kad` as `natt.direct.requested`, and in
  `/metrics` as `amule_natt_direct_requested_total` and `amule_natt_direct_requests_sent_total`.
- **A source that does not serve the request.** A stock eMule or an older aMule is never asked: its type 6
  record declares no NAT-T bit, so it is dropped. eMuleAI 1.6 is: its type 6 records declare its NAT-T
  bits, but its `OP_DIRECTCALLBACKREQ` handler does not act on them and dials our TCP port, which fails
  while we are firewalled. Our dial to its open UDP port after 1 s is what reaches it.

## Failure frame

`0x04` (`OP_NATT_FRAME_FAILED`) under `0xB2` (`OP_UDPRESERVEDPROT2`) tells a requester that its NAT-T request
will not be served, so it stops waiting instead of running out its 45 s attempt. The type is aMule's. We
asked eMuleAI and eMuleQt to reserve `0x04` for it in the shared frame namespace (eMuleAI/eMuleAI#191,
ModderMule/emule-qt#313).

- **Payload.** `<ID 16><reason 1>` (`BuildNatTFailure()` in
  [`src/NatRendezvousProtocol.h`](../src/NatRendezvousProtocol.h)). The ID is the serving buddy ID in a
  buddy's frame, and the sender's own user hash in the others. Surplus bytes are read past, so the payload
  can grow; a shorter one or a zero ID is dropped.
- **Reasons.** `1` no shared NAT-T transport, `2` refused for now (a limit held the request back), `3` the
  buddy serves no node with that ID now. A requester ends the attempt for any reason but `2`, one it does not
  know too.
- **Sending.** Keyed with the requester's user hash when its connect options take obfuscation
  (`SendNatTFailure()`). A request's source can be forged, so at most one frame goes to an address every 3 s.
  The frame is 19 bytes, 27 obfuscated: smaller than a rendezvous request. A direct request gets one at most
  every 3 minutes per address, under the stock limit. A frame goes only to an address a rendezvous may
  punch (`IsRendezvousPeerAllowed()`): the IP filter and the ban list pass it, and it is not loopback, nor
  LAN while LAN IPs are filtered. For a served node, its buddy named that address, and nothing from it has
  reached us; a buddy checks the source of the request it drops.

| Sender | When | Reason | ID |
| --- | --- | --- | --- |
| Buddy | A `0xA0` names a buddy ID we serve no node for, or whose node has no socket | `3` | Buddy ID |
| Buddy | The served node declared no transport the requester did | `1` | Buddy ID |
| Buddy | The relay budget is spent | `2` | Buddy ID |
| Served node | A forwarded `0xA0` shares no transport with us | `1` | Our user hash |
| Served node | The per-requester or global rendezvous limit holds it back | `2` | Our user hash |
| Type 6 source | A direct request over the global limit | `2` | Our user hash |

A request dropped for another reason (a filtered address, a malformed request, a resend that joins the
rendezvous in flight) gets no frame.

- **Taking.** `CKadRendezvousRequests::TakeFailure()` matches an attempt that is still waiting: not punched,
  and within its 45 s. The frame must come from the buddy we sent the `0xA0` to, naming the buddy ID we sent,
  or from the target's address, naming its user hash. The attempt ends as `failed`, its punches stop, and
  the target cools down for 10 minutes, as after a timeout. Any other failure frame is dropped, with one log
  line a minute.
- **Refused for now.** The limits behind reason `2` free up as their windows move: one new rendezvous per
  requester address every 5 s, 20 a minute in all, and the buddy's relay budget. So a buddy-path attempt
  goes on after a `2` until its last request has gone out, and each request can try again. A direct attempt
  ends at once, since the stock limit drops its resends.
- **Delivery.** A buddy's or a type 6 source's frame goes to an endpoint the requester has just sent to, so
  the requester's NAT lets it in. A served node's frame can arrive before the requester's punches open its
  NAT and be lost; the attempt then times out as before.
- **Build.** Every build sends it as a buddy and as a served node. A build with no NAT-T transport answers
  each forwarded `0xA0` (`OP_RENDEZVOUS`) with reason `1`. Only a build with `ENABLE_NAT_TRAVERSAL` acts on
  one.
- **Compatibility.** eMuleAI 1.6, eMuleQt and older aMule drop a frame type they do not know (here
  `RP2_UNKNOWN_TYPE`), and only peers in a NAT-T request get one.

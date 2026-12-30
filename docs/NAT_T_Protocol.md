# NAT traversal protocol

How aMule connects two firewalled clients over UDP, and what each message looks like on the wire.
aMule, eMuleAI and eMuleQt speak it with each other, with the help of an ed2k server or of Kad.

## Summary

A LowID client takes no TCP connection from outside, so two of them cannot connect the normal way.
NAT traversal (NAT-T) connects them in four steps:

1. **Rendezvous.** A server, a Kad buddy or the peer itself tells each side the other's UDP
   endpoint.
2. **Punch.** Both sides send small UDP packets to that endpoint, so that their NATs and firewalls
   let the peer in ([Punch schedule and port sweep](#punch-schedule-and-port-sweep)).
3. **Dial.** One side opens a QUIC or uTP stream ([Sender behavior](#sender-behavior)). The other
   side takes a stream only from a peer it expects
   ([Who may open a uTP or QUIC stream](#who-may-open-a-utp-or-quic-stream)).
4. **Hello.** The normal eD2k handshake runs on the stream. It decides who the peer is, whatever the
   rendezvous said.

For a LowID source, aMule tries these paths in this order, one at a time:

| Path | Used when | Coordinator | Who dials |
| --- | --- | --- | --- |
| [Cross-server NAT callback](#cross-server-nat-callback-ed2k-server-0986) | The source is on another server, which supports it | The source's server | The requester |
| [Cross-server NAT callback over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992) | The same request over IPv4 brought no stream | The source's server | The requester |
| [ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch) | Both are on one server, ed2k-server or eNode-go | The server | The requester; the target dials back if that fails |
| [NAT callback](#nat-callback-eserver-1715) | Both are on one server with Lugdunum's NAT callback | The server | The target, then the requester too |
| [Kad buddy rendezvous](#kad-buddy-rendezvous) | The source is a Kad source with a buddy (type 3 or 5) | The source's Kad buddy | The requester |
| [Direct NAT-T path](#direct-nat-t-path-kad-type-6) | The source is a Kad source with open UDP (type 6) | None | The requester |

**Build and settings.** NAT-T needs `ENABLE_NAT_TRAVERSAL`, with `ENABLE_UTP`, `ENABLE_QUIC` or
both; all three are on by default, and configure refuses `ENABLE_NAT_TRAVERSAL` without a transport.
It defines `AMULE_NAT_TRAVERSAL` in the `amule` and `amuled` targets, which guards most of the code.
NAT-T over IPv6 also needs `ENABLE_IPV6`. There is no switch at run time: it runs while UDP is on.
The user can only choose the preferred transport.

**Terms used below:**

- **Requester:** the client that wants the connection, usually to download.
- **Target:** the client it wants to reach. On a Kad path it is also the **source** or the **served
  node** (the node that a Kad buddy serves).
- **Endpoint:** an IP address and a UDP port.
- **Expected peer:** an endpoint that a rendezvous named (`ExpectNatTPeer()`).
- **Vouched hash:** the user hash that a rendezvous gave for an endpoint.
- **Key IP:** the address of ours that a peer sees, which keys obfuscated UDP
  ([Split TCP and UDP exit](#split-tcp-and-udp-exit)).
- **"Require obfuscation":** the preference that forbids plain traffic with other clients.

## Contents

- [Wire values](#wire-values)
  - [How to read them](#how-to-read-them)
  - [Client opcodes](#client-opcodes)
  - [NAT-T frames](#nat-t-frames)
  - [Options and extension elements](#options-and-extension-elements)
  - [Kad opcodes](#kad-opcodes)
  - [Server opcodes](#server-opcodes)
  - [Server flags and tags](#server-flags-and-tags)
- [Availability and discovery](#availability-and-discovery)
- [Datagram envelope](#datagram-envelope)
- [EAQC payload layout](#eaqc-payload-layout)
  - [Options](#options)
- [Receiver behavior](#receiver-behavior)
- [Sender behavior](#sender-behavior)
  - [Transport order](#transport-order)
  - [QUIC first](#quic-first)
  - [uTP first](#utp-first)
  - [When a uTP dial is left](#when-a-utp-dial-is-left)
  - [Dials over IPv6](#dials-over-ipv6)
  - [QUIC streams and handshake](#quic-streams-and-handshake)
  - [Limits of the CAPS state](#limits-of-the-caps-state)
- [Who may open a uTP or QUIC stream](#who-may-open-a-utp-or-quic-stream)
- [Inbound QUIC admission](#inbound-quic-admission)
- [A QUIC connection follows its peer to a new port](#a-quic-connection-follows-its-peer-to-a-new-port)
- [uTP streams](#utp-streams)
  - [When both sides dial](#when-both-sides-dial)
  - [A lost SYN-ACK](#a-lost-syn-ack)
  - [The stream that loses](#the-stream-that-loses)
  - [A uTP stream follows its peer to a new port](#a-utp-stream-follows-its-peer-to-a-new-port)
  - [Silent streams](#silent-streams)
  - [Resets](#resets)
- [Key frame (QUIC and uTP datagram obfuscation)](#key-frame-quic-and-utp-datagram-obfuscation)
  - [Key frames for QUIC](#key-frames-for-quic)
  - [Key frames for uTP](#key-frames-for-utp)
- [Punch schedule and port sweep](#punch-schedule-and-port-sweep)
  - [Order of the steps](#order-of-the-steps)
  - [Obfuscated punches](#obfuscated-punches)
  - [One schedule per endpoint](#one-schedule-per-endpoint)
  - [When a schedule stops](#when-a-schedule-stops)
  - [Hold](#hold)
  - [Budgets](#budgets)
- [Split TCP and UDP exit](#split-tcp-and-udp-exit)
- [HighID peers use TCP](#highid-peers-use-tcp)
- [LowID-to-LowID rounds](#lowid-to-lowid-rounds)
- [ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch)
  - [Login and LowID sources](#login-and-lowid-sources)
  - [Keepalive `0x9F`](#keepalive-0x9f)
  - [Keepalive over IPv6](#keepalive-over-ipv6)
  - [The server's /64 key](#the-servers-64-key)
  - [Sending `0x60`](#sending-0x60)
  - [Receiving `0x61`](#receiving-0x61)
  - [The IPv6 endpoint of a `0x61`](#the-ipv6-endpoint-of-a-0x61)
  - [Receiving a punch](#receiving-a-punch)
  - [When the punch fails](#when-the-punch-fails)
  - [Hole-punch extension (ed2k-server 0.9.85)](#hole-punch-extension-ed2k-server-0985)
  - [LowID sources in source exchange](#lowid-sources-in-source-exchange)
- [NAT callback (eserver 17.15+)](#nat-callback-eserver-1715)
  - [Opt-in and support](#opt-in-and-support)
  - [Sending the request](#sending-the-request)
  - [Receiving a callback](#receiving-a-callback)
- [Cross-server NAT callback (ed2k-server 0.9.86)](#cross-server-nat-callback-ed2k-server-0986)
  - [Asking for a cross-server callback](#asking-for-a-cross-server-callback)
  - [Woken by a cross-server request](#woken-by-a-cross-server-request)
  - [From the upload side](#from-the-upload-side)
- [Cross-server NAT callback over IPv6 (ed2k-server 0.9.92)](#cross-server-nat-callback-over-ipv6-ed2k-server-0992)
- [Missing server UDP key](#missing-server-udp-key)
- [Kad buddy rendezvous](#kad-buddy-rendezvous)
  - [Declared transports](#declared-transports)
  - [What the buddy does](#what-the-buddy-does)
  - [Extension block](#extension-block)
  - [Endpoint hint](#endpoint-hint)
  - [Refresh](#refresh)
  - [Under "require obfuscation"](#under-require-obfuscation)
  - [Served node](#served-node)
  - [IPv6 handoff](#ipv6-handoff)
  - [Requester](#requester)
  - [Requester: punch and dial](#requester-punch-and-dial)
- [Direct NAT-T path (Kad type 6)](#direct-nat-t-path-kad-type-6)
  - [Serving a direct request](#serving-a-direct-request)
  - [Sending a direct request](#sending-a-direct-request)
- [Obfuscated Kad buddy callbacks](#obfuscated-kad-buddy-callbacks)
- [Failure frame](#failure-frame)
- [Statistics](#statistics)
- [Interoperability and tests](#interoperability-and-tests)
  - [Tested live](#tested-live)
  - [Lab coverage](#lab-coverage)
  - [What the runs showed](#what-the-runs-showed)

## Wire values

The values on the wire that aMule uses for NAT traversal, with their names in the source.

### How to read them

| Kind | Size | Meaning |
| --- | --- | --- |
| Opcode, frame type, element type | 1 byte | The whole number says which message, frame or element this is |
| Tag ID | 1 byte | The whole number says which field of a hello, a login, an `OP_SERVERIDENT` or an `OP_SERVER_DESC_RES` this is |
| Flag | 1 bit of a field of 1 or 4 bytes | A yes or no of its own. Flags add up: `0x41` is `0x40` and `0x01` |

A flag is written as its hex value, not as a bit number: `0x10` is the fifth bit.

**One number can have several meanings.** `0xAA` is an opcode and a tag ID, `0x60` is a server
opcode and a Kad opcode, and `0x100000` is a flag in three fields. So read an opcode with the
protocol byte before it, and a tag ID or a flag with the message or field it is in. On UDP the
opcode is the byte after the protocol byte. On TCP a 4-byte length comes between them.

**A tag** is a type, a name and a value. In these messages the name is one byte, the tag ID; a Kad
tag can have a longer name, such as `nat`. The type says what the value is: `0x03` a 32-bit integer,
little-endian, `0x09` an 8-bit integer, and `0x01` a hash16, 16 bytes. Two tags of a hello, the
first with flags and the second without:

```text
<type 1><name length 2><tag ID 1><value>

03 01 00 AA 33 10 00 00      CT_MOD_MISCOPTIONS = 0x1033: 0x1000, 0x20, 0x10, 0x02 and 0x01
01 01 00 AE <16 bytes>       CT_MOD_IP_V6, an IPv6 address
```

A shorter form adds `0x80` to the type and leaves out the name length. aMule reads both.

### Client opcodes

Client UDP and TCP, after the protocol byte `0xC5` (`OP_EMULEPROT`). `0xA0` and `0xAD` are the
exception: they come inside a `0x94` or `0x9A`, after a zero file hash.

| Value | Name | Transport | Use |
| --- | --- | --- | --- |
| `0xA1` | `OP_HOLEPUNCH` | UDP | Empty peer punch ([Punch schedule](#punch-schedule-and-port-sweep)) |
| `0xAB` | `OP_NATT_SOURCE_ECHO` | UDP | The source a punched peer's undecodable datagram came from ([Split TCP and UDP exit](#split-tcp-and-udp-exit)) |
| `0xAA` | `OP_NATT_ENDPOINT_HINT` | UDP | A buddy tells a requester the served node's endpoint ([Kad buddy rendezvous](#kad-buddy-rendezvous)) |
| `0x95` | `OP_DIRECTCALLBACKREQ` | UDP | Direct callback request to a type 6 source ([Direct NAT-T path](#direct-nat-t-path-kad-type-6)) |
| `0x94` | `OP_REASKCALLBACKUDP` | UDP | A reask through the source's buddy; carries a control opcode |
| `0x9A` | `OP_REASKCALLBACKTCP` | TCP | The buddy relays a `0x94` to the served node |
| `0x99` | `OP_CALLBACK` | TCP | The buddy relays a Kad callback request to the served node |
| `0xA0` | `OP_RENDEZVOUS` | Control opcode inside a `0x94` or `0x9A` | NAT-T rendezvous request |
| `0xAD` | `OP_KADCALLBACK_CRYPT` | Control opcode inside a `0x94` or `0x9A` | A Kad callback requester's crypt fields ([Obfuscated Kad buddy callbacks](#obfuscated-kad-buddy-callbacks)) |

`0xFFFFFFFF` in the IPv4 field of a `0x9A` says that an IPv6 requester follows: 16 address bytes and
the port. aMule ignores this form.

### NAT-T frames

Client UDP, after the protocol byte `0xB2` (`OP_UDPRESERVEDPROT2`). The next byte is the frame type
([Datagram envelope](#datagram-envelope)).

| Value | Name | Use |
| --- | --- | --- |
| `0x00` | `OP_NATT_FRAME_UTP` | uTP datagram |
| `0x01` | `OP_NATT_FRAME_QUIC` | QUIC datagram |
| `0x02` | `OP_NATT_FRAME_CAPS` | Capability request |
| `0x03` | `OP_NATT_FRAME_CAPS_ACK` | Capability answer |
| `0x04` | `OP_NATT_FRAME_FAILED` | A NAT-T request that will not be served ([Failure frame](#failure-frame)) |
| `0x11` | `OP_NATT_FRAME_IPV6HANDOFF` (eMuleQt) | The served node's IPv6 handoff to a requester whose `0xA0` carried its IPv6 endpoint ([IPv6 handoff](#ipv6-handoff)). aMule sends it, and as a requester reads it and dials its source while the rendezvous it sent is pending |
| `0xFF` | `OP_NATT_FRAME_KEY` | [Key frame](#key-frame-quic-and-utp-datagram-obfuscation) |

QUIC's own `0x0B` (`INVALID_TOKEN`), a CONNECTION_CLOSE error code, answers an expired or foreign
Retry token ([Inbound QUIC admission](#inbound-quic-admission)).

### Options and extension elements

**Connect options,** one byte of flags. Among others, a Kad source record (`TAG_ENCRYPTION`), a
source-exchange answer, `KADEMLIA_FINDBUDDY_REQ`, `OP_DIRECTCALLBACKREQ`, `OP_RENDEZVOUS` and
`OP_NATT_ENDPOINT_HINT` carry it. The names are eMuleAI's:

| Flag | Name | Use |
| --- | --- | --- |
| `0x01` | `CONNECT_OPT_CRYPT_SUPPORTED` | Supports obfuscation |
| `0x02` | `CONNECT_OPT_CRYPT_REQUESTED` | Requests obfuscation |
| `0x04` | `CONNECT_OPT_CRYPT_REQUIRED` | Requires obfuscation |
| `0x08` | `CONNECT_OPT_DIRECT_UDP_CALLBACK` | Direct UDP callback |
| `0x20` | `CONNECT_OPT_NATT_ENDPOINT_HINT` | Only in a `0xA0`: asks the buddy for an [endpoint hint](#endpoint-hint) |
| `0x40` | `CONNECT_OPT_NAT_TRAVERSAL_QUIC` | QUIC NAT-T ([Availability and discovery](#availability-and-discovery)) |
| `0x80` | `CONNECT_OPT_NAT_TRAVERSAL_UTP` | uTP NAT-T |

- **In a server's source answer** over TCP (`OP_FOUNDSOURCES_OBFU`), `0x80` says that the source's
  user hash follows. In the crypt byte of a server's `0x37` or `0xA7`, it says to use obfuscation
  with the hash after that byte. aMule reads no NAT-T transport from either.
- **The CAPS options** byte uses `0x08`, `0x40` and `0x80` in the same way. aMule names them
  `EAQC_CAP_DIRECT_CALLBACK`, `EAQC_CAP_QUIC` and `EAQC_CAP_UTP` ([Options](#options)).

**Hello flags** in `CT_MOD_MISCOPTIONS` (tag `0xAA`), 32 bits. Those for NAT traversal are:

| Flag | Name | Use |
| --- | --- | --- |
| `0x02` | `MOD_MISCOPT_NAT_TRAVERSAL` | uTP NAT-T |
| `0x10` | `MOD_MISCOPT_NAT_TRAVERSAL_QUIC` | QUIC NAT-T |
| `0x1000` | `MOD_MISCOPT_KADCALLBACK_CRYPT` | A buddy that relays a Kad callback's crypt fields |

aMule also always sets `0x01` and `0x20`, which are about source exchange.

**Element types** in an [extension block](#extension-block):

| Value | Name | After | Use |
| --- | --- | --- | --- |
| `0x01` | `kExtRequesterUdp6` | A `0xA0` | The requester's IPv6 UDP endpoint |
| `0x02` | `kExtServedUdp6` | A refresh (`0x51`) and a `0xAA` | The served node's IPv6 UDP endpoint |
| `0x03` | `kExtReadsHintBlock` | A `0xA0` | Empty: the requester reads a block after a `0xAA` |

### Kad opcodes

Kad UDP, after the protocol byte `0xE4` (`OP_KADEMLIAHEADER`).

| Value | Name | Use |
| --- | --- | --- |
| `0x51` | `KADEMLIA_FINDBUDDY_REQ` | Buddy request; its connect options declare NAT-T |
| `0x5A` | `KADEMLIA_FINDBUDDY_RES` | Buddy offer |
| `0x52` | `KADEMLIA_CALLBACK_REQ` | A requester asks a source's buddy for a callback; 55 bytes with the crypt fields |
| `0x60` | `KADEMLIA2_PING` | Keeps our NAT mapping open ([Requester](#requester)) |
| `0x61` | `KADEMLIA2_PONG` | Names our UDP port as the contact saw it |

### Server opcodes

Server TCP and UDP, after the protocol byte `0xE3` (`OP_EDONKEYPROT`).

| Value | Name | Transport and direction | Use |
| --- | --- | --- | --- |
| `0x40` | `OP_IDCHANGE` | TCP, server to client | Login answer: our ID and the server's TCP flags ([layout](#opt-in-and-support)) |
| `0x41` | `OP_SERVERIDENT` | TCP, server to client | The server's tags, below |
| `0x44` | `OP_FOUNDSOURCES_OBFU` | TCP, server to client | Source answer with a connect options byte for each source |
| `0x60` | `OP_LOWID_HOLEPUNCH_REQUEST` | TCP, client to server | Ask for a punch to a LowID ([ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch)) |
| `0x61` | `OP_LOWID_HOLEPUNCH_INFO` | TCP, server to client | The other side's endpoint; 25, 29, 30, 36 or 54 bytes ([layout](#receiving-0x61)) |
| `0x62` | `OP_LOWID_HOLEPUNCH_FAIL` | TCP, server to client | The server cannot punch |
| `0x1C` | `OP_CALLBACKREQUEST` | TCP, client to server | Stock server callback request |
| `0x36` | `OP_CALLBACK_FAIL` | TCP, server to client | The server refuses a callback |
| `0x37` | `OP_NAT_CALLBACKREQUESTED` | TCP, server to client | Callback or wake ([NAT callback](#nat-callback-eserver-1715)) |
| `0xA6` | `OP_NAT_CALLBACKREQUEST` | UDP, client to server | Callback request, same server or [cross-server](#cross-server-nat-callback-ed2k-server-0986) |
| `0xA7` | `OP_NAT_CALLBACKREQUESTED_UDP` | UDP, server to client | Callback or cross-server answer |
| `0x9F` | `OP_NATT_KEEPALIVE` | UDP, client UDP socket to server | Tells the server our UDP endpoint; user hash alone or proof ([Keepalive](#keepalive-0x9f)) |
| `0x9A` | `OP_GLOBGETSOURCES` | UDP, client to server | Source request ([Missing server UDP key](#missing-server-udp-key)) |
| `0x9B` | `OP_GLOBFOUNDSOURCES` | UDP, server to client | Source answer |
| `0x96` | `OP_GLOBSERVSTATREQ` | UDP, client to server | Status request |
| `0x97` | `OP_GLOBSERVSTATRES` | UDP, server to client | Status answer: the UDP flags, the server's UDP key and its obfuscation ports |
| `0xA3` | `OP_SERVER_DESC_RES` | UDP, server to client | Server description; can carry the tags `ST_IPV6` and `ST_NATT_IPV6` |

The server takes a plain `0x9F` at its TCP port + 4, and the server-way obfuscated datagrams at the
obfuscation UDP port it advertises.

### Server flags and tags

**Tags:**

| Tag ID | Name | In | Use |
| --- | --- | --- | --- |
| `0xF9` | `CT_EMULE_UDPPORTS` | Login | Our UDP ports, so a `0x60` can name us |
| `0x20` | `CT_SERVER_FLAGS` | Login | Our capabilities, 32 bits of flags, below |
| `0x92` | `ST_UDPFLAGS` | `OP_SERVERIDENT` | The server's UDP flags, the same word as in its status answer |
| `0xAC` | `ST_NATT_TOKEN` | `OP_SERVERIDENT` | Session token, new at every login; never on UDP |
| `0xA9` | `ST_NATT_PROOF` | `OP_SERVERIDENT` | u32 = 1: the server takes a proof `0x9F` |
| `0xAE` | `ST_IPV6` | `OP_SERVERIDENT`; also `OP_SERVER_DESC_RES`, to clients of other servers | hash16, the server's own IPv6 in network order. aMule uses it only when it is a global unicast address with no scope. The same ID is `CT_MOD_IP_V6` in a client hello |
| `0xA7` | `ST_NATT_IPV6` | As `ST_IPV6` | 1 byte of flags, below |

**Server flags.** The login's `CT_SERVER_FLAGS`, the TCP flags in `OP_IDCHANGE` and the UDP flags in
the status answer are three separate fields of 32 bits:

| Flag | Name | Field | Use |
| --- | --- | --- | --- |
| `0x200`, `0x400`, `0x800` | `SRVCAP_SUPPORTCRYPT`, `SRVCAP_REQUESTCRYPT`, `SRVCAP_REQUIRECRYPT` | `CT_SERVER_FLAGS` | Our crypt options: `0x01`, `0x02` and `0x04` of the connect options, shifted left by 9 bits |
| `0x1000` | `SRVCAP_NAT_CALLBACK` | `CT_SERVER_FLAGS` | NAT callback opt-in |
| `0x100000` | `SRVCAP_WAKE_KEEPALIVE` | `CT_SERVER_FLAGS` | We answer a wake with a `0x9F` burst (hole-punch extension opt-in) |
| `0x1000` | `SRV_TCPFLG_NAT_CALLBACK` | TCP flags | NAT callback support |
| `0x20000` | `SRV_TCPFLG_LOWID_HOLEPUNCH` | TCP flags | ed2k-server hole punch support |
| `0x100000` | `SRV_TCPFLG_PUNCH_WAKE` | TCP flags | A `0x60` wakes the target first and waits for its `0x9F` (hole-punch extension) |
| `0x100000` | `SRV_UDPFLG_FOREIGN_NAT_CALLBACK` | UDP flags | Takes a cross-server `0xA6`; its wake waits for the target's `0x9F`. ed2k-server sets it only with the TCP flag |

The flags of `ST_NATT_IPV6`:

| Flag | The server | aMule uses it for |
| --- | --- | --- |
| `0x01` | takes the proof `0x9F` over IPv6 into a separate slot, and appends the peer's IPv6 endpoint to `0x61` | the plain proof `0x9F` over IPv6 |
| `0x02` | takes obfuscated UDP over IPv6; ed2k-server 0.9.91 announces it once both of its IPv6 listeners bind | the obfuscated proof `0x9F` over IPv6 under "require obfuscation", the crypt status ping, and, with `0x04`, the cross-server request |
| `0x04` | takes the cross-server request over IPv6 | the [cross-server NAT callback over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992) |

aMule names the server flags after what they do. The servers' own sources use other names:

| Flag | Field | aMule | ed2k-server | eNode-go |
| --- | --- | --- | --- | --- |
| `0x1000` | `CT_SERVER_FLAGS` | `SRVCAP_NAT_CALLBACK` | `SRVCAP_NATTRAVERSAL` | `SrvCapNatTraversal` |
| `0x1000` | TCP flags | `SRV_TCPFLG_NAT_CALLBACK` | `SRVCAP_NATTRAVERSAL` | `FlagNatCallback` |
| `0x20000` | TCP flags | `SRV_TCPFLG_LOWID_HOLEPUNCH` | `SRVFLG_LOWID_HOLEPUNCH` | `FlagHolePunch` |
| `0x100000` | `CT_SERVER_FLAGS` | `SRVCAP_WAKE_KEEPALIVE` | `SRVFLG_HOLEPUNCH_EXT` | `SrvCapHolePunchExt` |
| `0x100000` | TCP flags | `SRV_TCPFLG_PUNCH_WAKE` | `SRVFLG_HOLEPUNCH_EXT` | `FlagHolePunchExt` |
| `0x100000` | UDP flags | `SRV_UDPFLG_FOREIGN_NAT_CALLBACK` | `SRVFLG_HOLEPUNCH_EXT` | `FlagForeignCallback` |

## Availability and discovery

`ENABLE_QUIC` defines `AMULE_QUIC_TRANSPORT` for the core targets and gates the capability exchange
(CAPS). A build without QUIC drops CAPS with no answer and logs a throttled line. Sending CAPS and
dialling QUIC also need `ENABLE_NAT_TRAVERSAL`, which provides the rendezvous they run on.

**In the hello.** While we are firewalled, `CT_MOD_MISCOPTIONS` declares the transports we serve:
`0x10` (`MOD_MISCOPT_NAT_TRAVERSAL_QUIC`) and `0x02` (`MOD_MISCOPT_NAT_TRAVERSAL`, uTP). They are
the same ones our `0x51` (`KADEMLIA_FINDBUDDY_REQ`) declares. eMuleAI needs them: once a stream
connects it forgets the CAPS_ACK, and it asks for a file only when the peer's hello declares the
stream's transport. Without the bit it closes the stream and dials again. A HighID sends neither bit
([HighID peers use TCP](#highid-peers-use-tcp)).

**In Kad records and source exchange.** A source we have not met declares its transports elsewhere:

- eMuleAI sets `0x80` (uTP) and `0x40` (QUIC) in the connect options of its Kad source records
  (`TAG_ENCRYPTION`), and in a source-exchange answer to a peer whose hello declares NAT-T.
- eMuleQt sets `0x40` in its Kad records too. It also adds a Kad tag `nat` (uint8, `0x01` for QUIC),
  which aMule does not need.
- aMule sets `0x80` and `0x40` in the `TAG_ENCRYPTION` of its type 3, 5 and 6 file records while
  firewalled, for the transports it serves. It publishes no `nat` tag, since eMuleQt reads `0x40`
  too from ModderMule/emule-qt#280 on. These records do not declare them: types 1 and 4 (HighID,
  reached over TCP), type 7 (names no IPv4 route) and the Kad pointer record (gives only the buddy
  route; eMuleQt's has no `0x40` either).

aMule keeps what a record or an answer declares for each source, apart from the hello's bits, and
each copy of the source adds its own. It is another node's word: a path may use it to pick what to
try, never as proof.

With these bits a firewalled eMuleAI dials a type 6 aMule directly over uTP or QUIC. A firewalled
eMuleQt keeps a type 6 aMule that declares `0x40`, and aMule answers its `0x95`
(`OP_DIRECTCALLBACKREQ`) with a punch, not a TCP dial-back
([Direct NAT-T path](#direct-nat-t-path-kad-type-6)).

## Datagram envelope

```text
0xB2 (OP_UDPRESERVEDPROT2) | type | payload
```

`0xB2` is a reserved UDP protocol byte, not an eD2k opcode. The type byte selects the frame
([NAT-T frames](#nat-t-frames)). The constants are in
[`src/include/protocol/Protocols.h`](../src/include/protocol/Protocols.h).

- **CAPS and CAPS_ACK** carry the 54-byte EAQC payload below. aMule sends exactly 54 bytes; a
  receiver reads the first 54 and ignores the rest, as eMuleAI and eMuleQt do. CAPS is obfuscated
  with the dialled peer's hash, and CAPS_ACK with the sender hash from CAPS. That needs a
  [key IP](#split-tcp-and-udp-exit) toward the peer, UDP obfuscation enabled and a hash that is not
  all zero. Otherwise the frame goes plain, or is not sent under "require obfuscation".
- **uTP and QUIC frames** carry at most 1222 bytes. With the envelope and the 8-byte obfuscation
  header, the UDP payload then fits the IPv6 minimum link, 1232 bytes. aMule asks its QUIC peer for
  the same with the `max_udp_payload_size` transport parameter. aMule's UDP socket sets no DF, so
  Path MTU Discovery would accept a larger size that passes only in fragments. A path that drops
  some fragments, as some mobile networks do, would then lose that share of every packet.

## EAQC payload layout

Offsets are relative to the first byte after the type byte. Integers are little-endian; hashes are
copied as 16-byte values. The encoder and decoder are in
[`src/QuicNattProtocol.h`](../src/QuicNattProtocol.h).

| Offset | Size | Field | Encoding/value |
| ---: | ---: | --- | --- |
| 0 | 4 | Magic | ASCII `EAQC`; little-endian `uint32` `0x43514145` (`45 41 51 43`) |
| 4 | 1 | Version | `1` |
| 5 | 1 | Options | Capability bits, below |
| 6 | 16 | Sender hash | Sender user hash |
| 22 | 16 | Expected peer hash | Recipient hash, or all zeroes as a wildcard; otherwise it must match the recipient |
| 38 | 16 | File hash | File hash; aMule echoes the request value in its ACK |

### Options

| Bit | Name | aMule sets it when |
| ---: | --- | --- |
| `0x40` | QUIC | the build includes QUIC |
| `0x80` | uTP | the build includes uTP |
| `0x08` | DIRECT_UDP_CALLBACK | `Kademlia::CPrefs::GetMyConnectOptions(false, true)` permits it |

- **A CAPS from aMule** carries our hash, the peer's hash and an all-zero file hash, since every
  dial that sends CAPS is a temporary rendezvous client with no requested file.
- **An ACK from aMule** carries our hash, the request's sender hash as the expected peer, and the
  request's file hash.

The file hash is informational: it is echoed and recorded, but it does not choose roles.

## Receiver behavior

A CAPS is answered with one 54-byte CAPS_ACK when all of this holds:

1. it has at least 54 bytes; what follows them is ignored;
2. the magic is `EAQC` and the version is `1`;
3. the expected peer hash is all zero, or exactly ours;
4. a rendezvous announced the source in the last 30 s (a NAT may have moved its port), and the IP
   filter does not block it. The ACK carries our user hash, so nobody else gets one;
5. the response limiter admits it: one answer per source-address scope in three seconds. It tracks
   at most 256 scopes.

A CAPS_ACK is never answered. It is accepted only when it decodes as above, names a nonzero sender
hash and nonzero options, and matches an unexpired CAPS that aMule sent to the same peer hash, IP
and UDP port. It records the peer as QUIC-compatible when it has the `0x40` bit, else as
incompatible, for 29 minutes.

The code is in [`src/ClientUDPSocket.cpp`](../src/ClientUDPSocket.cpp), with the limiter policy in
[`src/NatRendezvousPolicy.h`](../src/NatRendezvousPolicy.h).

## Sender behavior

A rendezvous dial tries one transport, and the other one when the first fails, each at most once.
With no transport left the dial ends, and a NAT callback dial records its failure then. The dial
path is `CUpDownClient::TryNatTDial()` in [`src/BaseClient.cpp`](../src/BaseClient.cpp).

### Transport order

`/eMule/NatTPreferredTransport` in `amule.conf` (NAT-T builds only) gives the order: 0, the default,
tries QUIC first; 1 tries uTP first. It is "Preferred transport" in the NAT traversal box of the
Connection preferences in aMule and aMuleGUI, and `connection.natt_preferred_transport` in amuleapi.
A transport the core cannot dial is shown disabled there (`EC_TAG_GENERAL_NATT_UTP_AVAILABLE`,
`EC_TAG_GENERAL_NATT_QUIC_AVAILABLE`).

What aMule knows of the peer can swap the two but never drops one, since it can be stale. A peer
known to lack the preferred transport, and not the other, gets the other one first
(`NatTTransport::NextTransport()` in [`src/NatTTransportPolicy.h`](../src/NatTTransportPolicy.h)).
aMule takes this from the NAT-T bits that any client with the peer's hash declared (`0x80` uTP,
`0x40` QUIC), then from a cached CAPS answer, which is newer.

Only a dial with a known peer hash can use QUIC; one without it uses uTP. Every rendezvous gives the
hash, except a NAT callback forward that carries none.

### QUIC first

When a dial is about to use QUIC for a peer with a known hash and endpoint, aMule looks the peer up
in its capability cache:

1. **Compatible:** dial QUIC at once.
2. **Incompatible or cooling down:** dial uTP if a uTP dial is left, else the dial ends.
3. **Unknown:** send CAPS and hold the dial for the answer. CAPS is sent at most three times, 500 ms
   apart.
   - A compatible answer dials QUIC; an incompatible one goes on as in step 2.
   - With no answer within 1.5 s, the dial goes on over uTP or, when no uTP dial is left, over QUIC
     anyway, as eMuleQt does.
   - A CAPS that cannot be sent, for example under "require obfuscation" with no key IP toward the
     peer, holds nothing: the dial goes on as in step 2 at once (`HoldsDialForCapsAnswer()`).

If a QUIC dial cannot start, or ends before its stream opens (the handshake gives up after 10 s),
the peer gets a 30-second cooldown. The dial goes on over uTP if a uTP dial is left, else it ends.

### uTP first

aMule dials uTP and, when the peer's QUIC support is unknown, sends CAPS on the same schedule while
the SYN is out. An answer that names QUIC but not uTP shows a peer that will never answer the SYN,
such as eMuleQt: aMule drops the unanswered uTP dial and only then dials QUIC, so one dial at a time
is in flight. A uTP stream that connected keeps the dial.

Otherwise the dial goes on over QUIC once libutp gives up on the SYN, after about 21 s (resends at
3 s and 9 s), or at once when the peer resets the stream before it sent a packet. eMuleAI does that
when it has prepared QUIC for us. `CClientTCPSocket::Disconnect()` hands such a dial on instead of
ending it, unless another stream to the peer's address is up.

### When a uTP dial is left

The transport order, the CAPS wait and the dial itself all ask
`CUpDownClient::CanStartNatTUtpDial()`. A uTP dial is left when uTP is not tried yet and all of this
holds:

- uTP is built and available, and no proxy is set;
- the peer has an IPv4 endpoint that the LAN filter passes, or a globally routable IPv6 one
  (`IsRoutableUtpPeer()`);
- the frames can be obfuscated when either side requires it;
- the client may be redialled (`IsRedialAllowed()`).

### Dials over IPv6

A native IPv6 peer is treated like an IPv4 one: the dial reads the same declared transports and CAPS
answer, and the CAPS watch during a uTP dial works over IPv6 too. After a `0x11`
(`OP_NATT_FRAME_IPV6HANDOFF`) only the transports its list names are dialled. aMule dials uTP over
IPv6 only to a peer that gave us an IPv6 NAT-T endpoint.

An IPv6 source may deliver the uTP frame (`0x00`) and the key frame, under the same SYN-only
reflection rule as IPv4. A native IPv6 uTP datagram goes out whole through the socket the QUIC
frames use. The punch schedule is IPv4-only, so it holds nothing for a native IPv6 datagram, uTP or
QUIC.

### QUIC streams and handshake

**Streams.** Each side writes its EAQN1 proof and then its eD2k data on a stream it opens, and reads
the first stream the peer sends on, as eMuleAI and eMuleQt do. So a dial lets the peer open one
bidirectional stream, and an accepted connection opens its own once the handshake completes. A
dialler that lets the peer open none, as aMule 3.2.0 does, gets its answer on its own stream. Both
sides send their proof first and then check the peer's, so neither waits for the other.

**Proof.** A dial names the peer it called in its proof and takes only that peer's proof. An
accepted connection does the same with the vouched hash of that endpoint from the last 30 s, never a
key frame's, as eMuleQt does. With none, it leaves that hash zero, which every implementation
accepts, and takes any sender's proof. Two rendezvous that vouched different peers for one endpoint
refuse the connection.

**TLS.** TLS 1.3 with the ALPN `ed2k-ai-natt-quic-v1`. A dial sends the server name `amule`; no
implementation checks it, and eMuleAI and eMuleQt send `emuleai-natt`. Neither side uses TLS 1.3
compatibility mode, which RFC 9001 section 8.4 forbids in QUIC, so the ClientHello's
`legacy_session_id` is empty.

**Congestion control.** BBR, as in eMuleAI and eMuleQt.

**First flight.** A dial sends its last handshake datagram again every 250 ms, up to 12 times after
each one the QUIC library writes, and stops at the first datagram from the peer. Its first Initial
can reach the peer's NAT before the peer's punch opens it, and QUIC's own retransmit waits about 1
s. eMuleAI and eMuleQt also resend every 250 ms; the limit of 12 is eMuleAI's, the stop at the first
datagram eMuleQt's.

**Close.** When aMule ends its stream, it sends a FIN and closes the connection as soon as the peer
has acknowledged all it sent, or 10 s later at most: eMuleAI never answers a FIN, and eMuleQt also
ends its side once its data is acknowledged, without waiting for one. A FIN from the peer closes the
connection at once.

### Limits of the CAPS state

The first CAPS to a peer endpoint is recorded for 30 s, and the first matching ACK consumes it. The
request ledger ([`src/QuicCapsRequestLedger.h`](../src/QuicCapsRequestLedger.h)) and the capability
cache with its hold-off policy ([`src/QuicCapabilityCache.h`](../src/QuicCapabilityCache.h)) each
hold at most 256 entries.

## Who may open a uTP or QUIC stream

uTP and QUIC exist here only for NAT-T. So an inbound uTP SYN or QUIC Initial over IPv4 is taken
only from:

- **an IP that a rendezvous named in the last 3 minutes**, from any port. Every path records its
  peer with `ExpectNatTPeer()`. Any port, because the peer's NAT may give it another one toward us,
  and several peers may share a carrier NAT's address; the hello still decides who the peer is.
  Three minutes, because eMuleAI gives up on QUIC after 45 s, then dials uTP about every 21 s, and
  QUIC again after about 165 s;
- **anyone, for 30 s after each NAT callback request** `0xA6` (`OP_NAT_CALLBACKREQUEST`) that we
  send. Its target dials us before we are told who it is, and a cross-server target that speaks only
  the Lugdunum callback never tells us. Each copy starts the 30 s again, so a request to our own
  server, sent up to five times 5 s apart, keeps the window open up to 50 s. A LowID node that keeps
  asking takes any dial while it does; a HighID node asks only cross-server;
- **anyone, while a type 6 record of ours with NAT-T transports may be stored**
  (`InvitesDirectNatTDial()` in [`src/KadPublishPolicy.h`](../src/KadPublishPolicy.h)): a firewalled
  eMuleAI dials such a source with no `0x95` first. That is while we are type 6, and up to 5 h after
  we leave it (`KADEMLIAREPUBLISHTIMES`), for example after we turn HighID, or after Kad stops or
  our UDP check expires while UDP is still open. A restart forgets the records sent before it.

A native IPv6 peer is taken only from an endpoint a rendezvous named in the last 30 s, at that port,
or at another port when its address has one live entry.

Anything else is dropped without an answer: no uTP reset, which eMuleAI would answer with another
dial at once, and no QUIC Retry. Each SYN or Initial is judged on its own, so a resend that arrives
after the rendezvous's notice is taken.

**Limits.** Past that gate, TCP, uTP and QUIC streams meet the same limits in one decision
(`DecideStreamAdmission()` in [`src/StreamAdmission.h`](../src/StreamAdmission.h), with its facts
from `CListenSocket::AdmitInbound()`):

- the connection limit, and the new connections per five seconds; a stream a rendezvous asked for is
  held to the first only;
- an address the transport can carry, the IP filter and the ban list;
- what each handshake needs: TCP's kernel backlog, QUIC's address proof and limits below, and for
  uTP at most 8 streams that have not sent data yet, since a SYN proves no address. A peer a
  rendezvous announced is not held to it.

## Inbound QUIC admission

aMule proves the address of a QUIC dialler before it keeps any state for the connection (RFC 9000
section 8.1.2). An Initial without a token gets a Retry packet. The token binds the sender's address
and port and is valid for 10 s in the aMule process that made it. Only the Initial that comes back
with the token opens a connection, so every inbound connection costs one more round trip. An Initial
with an expired or foreign token gets a CONNECTION_CLOSE with `0x0B` (`INVALID_TOKEN`), so that dial
fails at once and not at its handshake timeout.

When the address is proven, these limits apply:

- 256 connections in all;
- 16 connections per scope: one IPv4 address, or one IPv6 /64 (`RateLimitScope()` in
  [`src/PeerAddressing.h`](../src/PeerAddressing.h));
- one new connection per scope per second.

aMule drops an Initial over a limit without an answer, and the dialler's next retransmission tries
again. A full table or scope sends no Retry, because the connection could not open.

A connection closes when its handshake takes more than 10 s, when it has no stream with a valid
EAQN1 proof 20 s after its first datagram, or after 60 s of silence.

The admission policy is in [`src/QuicContext.cpp`](../src/QuicContext.cpp), and the Retry in
[`src/QuicNgtcp2Adapter.cpp`](../src/QuicNgtcp2Adapter.cpp).

## A QUIC connection follows its peer to a new port

A NAT may give a peer a new port in the middle of a connection, for example once a quiet mapping has
expired. ngtcp2 never sees a peer address here (every read passes it a zero path), so `CQuicContext`
decides:

- **Finding the connection.** A short-header datagram that matches no connection at its endpoint
  goes to the connection on another port of the same IP that issued its destination connection ID.
  That connection reads it whether or not it moves, and sends what the read releases only once it
  has moved, so its reply reaches the new port.
- **Proof.** The connection moves only when the datagram proves itself (`DecideQuicMove()` in
  [`src/QuicContext.h`](../src/QuicContext.h)): it carried new stream data or acknowledged new data,
  which ngtcp2 reports only for a packet it did not drop as a duplicate; or it decrypted and the old
  port has been silent for 3 s. A datagram that only decrypts may be a replay, since ngtcp2 decrypts
  a packet before it drops a duplicate.
- **Rate.** At most one move every 10 s, so a late datagram from the port the peer left does not
  move it back (`CNatPortMoveLimiter` in [`src/NatPortMove.h`](../src/NatPortMove.h), shared with
  uTP).
- **Never to another IP.** An on-path sender could then aim our traffic at a third party. A peer
  whose NAT changes its public IP loses the connection.
- **Obfuscation.** The move takes the peer's key to the new port (`CKeyFrameService::FollowPeer()`),
  so our datagrams there stay obfuscated.

Each connection sends a PING after 15 s with nothing sent or received. It keeps a quiet path's NAT
mapping alive, and a downloader whose NAT moved, and which so hears nothing, tells the uploader
where it went.

Only the side that follows needs this: aMule follows a peer of any kind whose NAT moves. When our
own NAT moves, the peer must follow us; eMuleAI does not. Each move is logged and counted in
`natt_quic_connection_moves`.

## uTP streams

The decisions below are in [`src/UtpDialPolicy.h`](../src/UtpDialPolicy.h) and
[`src/HelloTieBreak.h`](../src/HelloTieBreak.h), driven from
[`src/UtpStreamAcceptor.cpp`](../src/UtpStreamAcceptor.cpp) and
[`src/UtpLibraryAdapter.cpp`](../src/UtpLibraryAdapter.cpp).

### When both sides dial

Both sides of a rendezvous may dial, so a SYN can arrive while our own dial to that peer is out.

- **No clear match.** A SYN that matches an outgoing dial but not as one clear candidate is
  rejected, and the outgoing connection kept: it is ambiguous, has no client token, comes for a peer
  already connected, or finds no outgoing transport.
- **We know our external UDP port.** The two endpoints order, by address and then by port. The
  smaller one keeps its outgoing connection and refuses the incoming SYN; the larger one keeps the
  incoming. If endpoints are unavailable or equal, the user hashes order them when both are
  valid; otherwise the outgoing connection is kept.
- **We do not know it.** A configured port does not prove the NAT's mapping
  (`CanRejectIncomingUtpSynForSimultaneousOpen()`), so only the addresses can order: when ours is
  known and differs from the peer's, the smaller one keeps its outgoing connection
  (`DecideUtpSynTieBreak()`). When they are equal, or ours is unknown, the incoming socket is
  accepted with no winner token and `OP_HELLO` decides by the hash order.
- **Over IPv6** the address and port order nothing: the hashes decide at the SYN when we know our
  external port, else `OP_HELLO` does.
- **When our dial wins,** the peer's SYN gets no answer, so its dial stays pending and its own
  tie-break accepts ours. Our SYN goes again at once, at most once a second, to the port the peer's
  came from: the first one may have met a closed NAT, and that port is open now. libutp alone
  resends it only 3 s and 9 s after the dial, and gives up at 21 s. Once our dial is connected, a
  copy of the SYN that lost still opens no stream.

Two pairings still depend on the hash order at the hello, when the side that orders at the SYN keeps
the incoming: the other side does not know its own address, or both are at one address and the other
does not know its port.

**Our address and port.** The address is the one `NatSourceEcho::LocalUdpIP()` gives; requiring the
peer's echo would not help, since an echo equal to our login address keeps no key IP. The port is
Kad's verified one, else the one our server saw in a `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) in the last
5 minutes. The next login forgets the server's port, and it is not used when our NAT maps a port per
destination; Kad's still is. eMuleAI's `GetBestExternalUdpPort()` falls back the same way, to the
port its eServer buddy saw.

**Token.** A local outgoing-client token identifies the candidate through the dial and the adapter;
it is never peer identity. The accepted winner carries it, one-shot, until the verified `OP_HELLO`,
and it authorizes the incoming socket only for the peer whose outgoing attempt it matched. Only at
that hello is the matching outgoing attempt retired, outside the libutp callback. If the hello
cannot be matched to the candidate, the outgoing attempt stays and the ordinary fail-closed
source-socket policy applies.

### A lost SYN-ACK

libutp answers a SYN once: it drops every copy of a SYN that it has a socket for. If the SYN-ACK is
lost, the peer's dial could then never connect, although it sends its SYN again after 3 s and 9 s. So
while an accepted stream has no data from its peer, the adapter answers a copy of its SYN with the
same SYN-ACK, at most once a second (`ResendOpeningFrame()`). Its send time is 0, so that libutp
does not take the seconds between the two for a delay of the path.

### The stream that loses

A stream that a tie-break gives up, at the SYN or at the hello, is not closed at once: the peer may
still hold its source on it, and a close that reached the peer before the hello on the kept stream
would make it drop that source as dead. So the stream is detached from its client, ignores what
still arrives, and closes after `kTieBreakLoserGraceMs` (5 s). A uTP dial that is not connected yet
holds no source of the peer, so it closes at once. Otherwise libutp's next SYN could open an empty
stream at a peer whose NAT let none of the earlier ones in.

When the swap moves a source, a transfer on the stream given up ends, as after a reconnect (our
upload slot to that peer too). The file request is sent again, once, on the kept stream, from
`DS_CONNECTED` and `DS_ONQUEUE`.

### A uTP stream follows its peer to a new port

A peer's NAT may answer from another port than the one we dialled, or move the port of a running
stream. aMule follows it on the same address, IPv4 or IPv6, within ±512 ports. Upstream libutp keeps
the original tuple; the adapter translates both ways for the socket's life, so its sends follow the
move.

**During the handshake.** Only one live expected outgoing peer on that address may match, within its
30-second expectation. The reply must acknowledge the SYN that candidate sent, and transport state
changes only after the frame is claimed. Incoming SYNs keep normal admission, so the tie-break still
runs.

**On a connected stream.** The only connected stream on that address within ±512 ports of the port
it holds now may move, whether we dialled it or the peer opened it, once every ten seconds.
`utp_process_udp()` answers 1 for every non-SYN frame, whether processed, stale or unmatched, so its
return value proves nothing. The adapter therefore decides before it hands the frame over, from the
header alone:

| Field | Must be | Why |
| --- | --- | --- |
| type | never a reset or a SYN | |
| `connection_id` | the peer's own, learned from frames on that socket's tuple | |
| `ack_nr` | from one below the peer's last acknowledgement to the last number that socket sent | a keepalive sends exactly one below |
| `seq_nr` | within 1024 of the peer's last one, in either direction | see below |

The `seq_nr` window is open on purpose. The same number again is admitted: an ack-only `ST_STATE`
carries the number the peer's next data frame will use, so a stream that only downloads never
advances it, and a keepalive repeats both numbers. A lower one is admitted too: the frame that
recovers a stalled bulk transfer is the peer's resend of its oldest unacked packet, and libutp
measures the same distance (`utp_internal.cpp:1894-1907`). Both ranges are compared modulo 2^16.
What stops a replay from dragging a stream back is the refusal of an abandoned port, for the same
ten seconds, and the one-move limit.

**Failing closed.**

- The client UDP socket admits such a frame only when exactly one connected stream on that address
  is in range and the frame is not a SYN.
- A frame that a candidate could own but that does not prove itself is dropped, not passed on:
  libutp would answer an unmatched non-SYN with an RST to that source, the reflection the ingress
  gate exists to prevent. That includes a reply the gate admitted for a handshake which then fails
  to acknowledge our SYN.
- The new pair is installed before libutp gets the frame, because libutp sends frames of its own
  while it handles it. A move that libutp still refuses restores the previous pair.
- Two or more connected streams in range, a change outside the window, an unproven header or a
  refused rate limit still lose the stream.

**A quiet stream.** A receiver whose NAT dropped the incoming data has nothing to acknowledge, so it
would stay silent until its 29 s keepalive, while the sender gives up around 16.5 s. So
`CheckTimeouts()` probes a connected stream that received `ST_DATA` within the last 15 s but not in
the last 3 s, has not sent `ST_DATA` in the last 3 s (the uploader keeps its own mapping alive), and
was not probed in the last 3 s. It grows the receive buffer by one and calls `utp_read_drained()`: a
larger window makes libutp schedule an ack (`utp_internal.cpp:3232-3239`), which
`utp_issue_deferred_acks()` sends through the new mapping. That ack tells the peer where the stream
went.

**Bookkeeping.** The last sequence number recorded for a socket only ever advances, since a resend
carries an older number and an ack above it must still be admitted. `UTP_SENDTO` carries no socket,
so the adapter takes it from the overhead statistics that libutp reports just before each send: two
sockets to one peer, as a simultaneous open leaves, number their frames from unrelated starts.

### Silent streams

A connected stream that hears nothing from its peer for 75 s, keep-alives included, is ended as a
timeout (`kUtpSilentStreamMs`, checked in `CheckTimeouts()`). libutp times out only on its own
unacknowledged sends, so a downloader whose path died, for example because our address changed,
would otherwise keep the stream to the 100 s download timeout. A reask due then would go over the
dead stream, and the source would be lost. libutp sends a keep-alive after 29 s without sending, so
a live peer stays under 75 s even with one keep-alive lost. The stream ends while the client still
downloads, so the source is kept and the reask dials it again, as after a QUIC connection's idle
timeout.

### Resets

An `ST_RESET` reaches libutp only if it names one of our sockets on its source endpoint, by the
connection id libutp looks it up with, and its `ack_nr` is less than 1024 behind the last sequence
number that socket sent (`kUtpResetAckSpan`). libutp ends a stream on any reset that carries its
connection id, so the ack makes a blind forgery guess the send position too. libutp's own reset
echoes the `seq_nr` of the frame it could not match.

## Key frame (QUIC and uTP datagram obfuscation)

A key frame tells the receiver which user hash to obfuscate its datagrams to the sender with:

```text
0xB2 (OP_UDPRESERVEDPROT2) | 0xFF (OP_NATT_FRAME_KEY) | user hash (16 bytes)
```

The wire format is eMuleAI's. A receiver accepts a payload of at least 16 bytes, ignores any surplus
and rejects an all-zero hash. The decisions are in [`src/NatKeyFrame.h`](../src/NatKeyFrame.h),
driven from [`src/ClientUDPSocket.cpp`](../src/ClientUDPSocket.cpp) and
[`src/UtpLibraryAdapter.cpp`](../src/UtpLibraryAdapter.cpp).

**Rules for both transports:**

- Obfuscation needs `thePrefs::IsClientCryptLayerSupported()` and a
  [key IP](#split-tcp-and-udp-exit) toward the peer; where the peer sees a different source IP, its
  sender-IP check may reject the datagram.
- aMule sends its key frame only where the frame can itself be obfuscated, at most once per endpoint
  every 10 s for each transport. It is dropped rather than sent plain if obfuscation lapses before
  it leaves. eMuleAI also sends it in the clear when it has no key, which exposes the sender's user
  hash to anyone on the path.
- Nothing authenticates a key frame. The hash selects an obfuscation key for one live exchange and
  is not an identity, which the `OP_HELLO` still establishes. Nothing is persisted.
- The hello replaces the key-frame hash with the crypt parameters it establishes.

Ordinary client UDP falls back to plain, except a reask and its reply to a known sender: under
"require obfuscation" these are refused instead.

### Key frames for QUIC

**Sending.** Every QUIC datagram is obfuscated with the peer's hash when it is known: the identity
aMule dialled, or the hash a key frame announced. aMule's own key frame precedes a QUIC long-header
packet. When obfuscation is not possible, datagrams go plain with no key frame; under
"require obfuscation" they are dropped instead.

**Receiving.** A key frame counts only from an endpoint a rendezvous announced in the last 30 s, and
only when that rendezvous gave no peer hash: a vouched hash stays authoritative. An accepted key
frame can replace an earlier announced hash, never the identity aMule dialled.

**Lifetime.** A learned hash, a vouched one included, expires after 120 s without outbound use;
active datagrams refresh it. The 30 s window controls only the admission of key frames, not the
lifetime of a key in use. The table holds at most 256 endpoints.

**Conflicts.** Distinct live vouched hashes for one endpoint are ambiguous: QUIC datagrams and key
frames to it are dropped, never downgraded to plaintext, until the conflict expires, 30 s after the
last voucher.

The datagram's own TLS 1.3 protection does not depend on this layer, which only hides the Initial
and its ALPN from the path. eMuleAI does not require it: its QUIC receiver drops a frame only when
no session matches.

### Key frames for uTP

Without a key frame, a stream sends its SYN, SYN-ACK, hello and early STATEs in the clear, because
its crypt parameters are set only at the hello.

- **Dialling.** An obfuscated dial (the peer's hash and crypt support are known) sends aMule's key
  frame, obfuscated with the peer's hash, immediately before the SYN. A plain dial sends none. With
  no key IP toward the peer, a dial that either side only requests to be obfuscated goes plain,
  since the stream handshake never runs over a transport; one that either side requires is not made
  (`UtpDialObfuscationSatisfied()`).
- **Accepting.** A key frame from any endpoint is held for 5 s (at most 256 endpoints) for the next
  SYN from that endpoint. With a key, the SYN-ACK, which libutp sends before the stream is accepted,
  and every frame until the hello are obfuscated with it.
  - At the endpoint a rendezvous named, a live vouched hash outranks the key frame, and conflicting
    vouchers key nothing.
  - A NAT may have moved the dialler's port. So a SYN from another port of an address with one
    expected entry takes that entry's hash, or its conflict, but only when no key frame came from
    that port: another dialler behind the same NAT may have sent it.
  - A key never makes the stream count as obfuscated for "require obfuscation": that depends on how
    the peer's SYN arrived. Under it, a stream whose SYN arrived plain is refused at its hello, as a
    plain TCP connection is.
- **Answering.** A plain SYN with a key, from an endpoint a rendezvous announced or another port of
  an address with one expected entry, is preceded by aMule's key frame, so a dialler that did not
  know aMule's hash can switch.
- **Switching.** A key frame from the peer of a plain dial still in its handshake keys that dial's
  later frames, with the vouched hash when there is one, else with the announced hash, but only from
  an endpoint a rendezvous announced in the last 30 s. This covers a server punch whose `0x61` has
  no `peer_crypt` (25 or 29 bytes): the dial is plain, but each side has the other's hash.

## Punch schedule and port sweep

A punch is an empty `0xA1` (`OP_HOLEPUNCH`) under `0xC5` (`OP_EMULEPROT`) to the peer's UDP port.
Every path sends its punches on one schedule: the `0x61` (`OP_LOWID_HOLEPUNCH_INFO`), the
cross-server `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) answer, the extension wake, both sides of a NAT
callback and of a Kad buddy rendezvous, and both sides of a direct request, whose served side sweeps
no port. This section is about IPv4; for IPv6 see [the IPv6 burst](#the-ipv6-endpoint-of-a-0x61).

| Time | What goes out |
| --- | --- |
| 0 to 0.5 s | One punch every 100 ms to the given endpoint, so the peer's first punch, about one round trip after ours, meets an open mapping |
| from 0.5 s | If nothing has arrived from that address, one step every 175 ms (`kPortSweepStepMs`): a punch to the given endpoint, then one to the step's port |
| last | A punch to the given endpoint, so its port is the one left open |

`CClientUDPSocket::StartPunchSchedule()` sends the first punch. `SendDuePunches()` sends the rest
from the core timer and from a punch timer (`ID_PUNCH_TIMER_EVENT`, every 25 ms). The punch timer
runs only while a punch is owed sooner than the next core tick (`CFineTick`, as QUIC's fine tick),
so an idle schedule costs no wakeups.

### Order of the steps

1. **Known ports**, newest first: the ports of the same address that earlier Kad records of the
   source named (`SKadRendezvousTarget::FormerPortsAtAddress()`). They spend no sweep budget, since
   they are not a scan. Endpoints at another address keep a schedule of their own.
2. **The sweep:** each port from `given - 16` to `given + 16`, nearest first (`given + 1`,
   `given - 1`, `given + 2`, ...), without the given port and the known ones, clipped to 1024-65535
   (`NatPunch::SweptPorts()`). It happens once per schedule and takes 5.6 s in all.

The step's port is punched last because some mobile NATs keep one port per remote address, the last
one sent to, and drop what the peer sends from any other. A live check behind one got none of 20
replies from a port once one packet had gone to the next port, and all 20 once the first port was
sent to again. The given endpoint's punch in each step keeps us reachable for a peer that sweeps us
the same way.

16 is eMuleAI's window. It covers a NAT that maps the port statically a few ports up; a NAT that
picks a random port per destination cannot be reached by scanning at all. The live check found a
port 3 away in about 1 s and one 8 away in 2.4 s.

### Obfuscated punches

A punch is obfuscated with the peer's user hash, as any client UDP packet, when the rendezvous names
the peer, its crypt options say it supports obfuscation (`0x01`), and aMule has a
[key IP](#split-tcp-and-udp-exit) toward it. The crypt options come from the `0x61`, the
cross-server `0xA7` answer, the forwarded NAT callback, the `0xA0` (`OP_RENDEZVOUS`) a buddy
forwards, the `0x95` (`OP_DIRECTCALLBACKREQ`) of a direct request, or the Kad source we ask for.
Otherwise the punch goes plain. eMuleAI and eMuleQt decrypt a datagram before they read its opcode,
so both take an obfuscated punch.

Under "require obfuscation" no schedule starts for a peer that does not support obfuscation, or
while aMule has no key IP toward it (`NatPunch::IPv4PunchRefusalOf()`): no punch could be sent, and
the address's sweep budget would be spent for nothing. A punch that cannot be obfuscated is dropped.

### One schedule per endpoint

A second `0x61` for the same address and port restarts the schedule. A sweep is admitted once by the
budget below, and a schedule that replaces one whose sweep was admitted sweeps on that admission,
once (`PunchScheduleSet::TransferableSweep()`):

- **A `0x61` after an extension wake**, usually when the first `0x9F` (`OP_NATT_KEEPALIVE`) was
  lost. The server releases the requester's `0x61` only after our `0x9F`, so the wake swept before
  the requester could punch. A second `0x61` restarts both sides together.
- **A NAT callback dial after a wake.** A NAT callback dial starts its schedule just before it
  dials. When a wake falls back to that dial after 5 s, the dial's schedule replaces the wake's, so
  the two never run for one peer. The requester learns our endpoint only from the reverse this dial
  sends, so the earlier sweep ran before it could punch.
- **An endpoint hint that moves the source.** It drops the schedules of the source's earlier ports
  at that address and starts the hinted endpoint's with them. More hints buy no more sweeps of one
  address.

A dial or a hint after the earlier schedule ended asks the budget again, which refuses a second
sweep of the address within five minutes.

The NAT callback rendezvous also sends a keepalive punch to the endpoint every 3 s for 60 s
(`CCallbackRendezvous`), since the peer's dial can come later than the schedule lasts. It skips one
while the endpoint's schedule runs (`PunchScheduleSet::Runs()`): a keepalive in the middle of a step
would make the endpoint, not the step's port, the last one sent to.

### When a schedule stops

- **A punch arrives** from its address and port, or from any port of an address that has only this
  schedule (`CClientUDPSocket::HandleHolePunch()`). A punch from the step's port also makes that
  port the one we dial.
- **A dial comes in:** a uTP stream we accept, a QUIC CAPS request we answer or a QUIC handshake
  packet, from the schedule's endpoint, a known port, the current step's port or the one open before
  it (`PunchScheduleSet::CancelDialIn()`). The peer may have come through a swept port, which a
  later step would close, and we may read its packet only after the punch timer sent the next steps.
  From any other port it ends nothing, unlike a punch: an incoming stream is much more often another
  user behind the same address.
- **The peer's hello arrives** on a uTP or QUIC stream (`NoteRendezvousHello()`). It ends the
  schedules that vouched for the hello's hash, or else a lone schedule of that address that vouched
  for none.
- **Its expected endpoint expires,** 30 s (`NatPunch::kExpectedEndpointTtlMs`) after the rendezvous.

Dropping a schedule changes nothing about what the peer may make us do: a punch from another port
still redials there.

### Hold

Each datagram we send to a schedule's endpoint, or to one of its known ports, holds every schedule
at that address for 1 s (`kPunchHoldMs`): none sends to another port until then, so the port we sent
to stays the open one while its answer comes back. The steady punches of the schedule whose endpoint
it is go on, since they go to the same port; the others' wait too. A datagram to a port no schedule
there names holds nothing.

This covers each packet of a punch dial, retransmits included, such as libutp's SYN retransmit 3 s
after the SYN: each CAPS, QUIC datagram and uTP datagram (`SendQuicCapsRequest()`,
`SendQuicFrame()`, `SendUtpDatagram()`). When our Kad rendezvous asks the source's buddy again (at 5
and 10 s), the schedule punches the given endpoint and holds the same way, so the source's next
punch finds that endpoint open.

### Budgets

**Sweeps** (`NatPunch::SweepBudget`): one per destination address every five minutes, since a scan
aims at one address and that is what stops it, plus ten a minute overall. There are three separate
budgets: the server paths, the served Kad buddy side, and our own Kad rendezvous. A rendezvous that
a buddy relays can be forged, and must not use up the others' sweeps. The budget is asked once when
the sweep starts, before any of its ports leaves (`PunchScheduleSet::TakeDue()`). A refused sweep
spends nothing, and the schedule then punches only the given endpoint, once a step.

**Schedules** start under each path's own limit:

| Path | Limit |
| --- | --- |
| Server paths, the NAT callback among them | 20 actions a minute, shared (`ActionRateLimiter`) |
| A `0x61` that answers our own `0x60` | The 60 a minute that our `0x60` spend as they go out |
| Served Kad buddy side | `CServedRendezvousGate` ([Served node](#served-node)) |
| Our own Kad rendezvous and direct requests | `CKadRendezvousRequests`: one attempt per source, then its cooldown |
| Direct requests we serve | 20 a minute, all senders together |

One schedule is at most about 80 datagrams, and the holds only make it last longer. So the whole
feature stays bounded, whatever a server or a buddy says.

## Split TCP and UDP exit

This section is about IPv4. An IPv6 datagram is keyed on one IPv6 of ours and leaves from that
address: the advertised one ([IPv6.md](IPv6.md)), or, for a NAT-T datagram when we advertise none,
the stable local IPv6 aMule chose. So the problem below does not arise.

**The problem.** The ed2k client UDP key is MD5 over the receiver's user hash, a 32-bit IPv4,
`MAGICVALUE_UDP` and two random bytes. The sender puts in its own public IPv4, which aMule takes
from the server login; the receiver puts in the datagram's source. Behind a NAT that sends UDP from
another public IPv4 than TCP, the two differ, so the peer cannot decode our obfuscated datagrams,
while we still decode its. Secure ident has the same problem: a LowID peer signs the IPv4 it sees us
at, which on a uTP or QUIC stream is our UDP address.

**The key IP.** aMule keeps the address that each peer IPv4 sees our UDP at, only when it differs
from our login address (`NatSourceEcho::CKeyIps`, at most 256, each until an hour without use, or
until our login address changes). `CClientUDPSocket::ClientCryptKeyIP()` gives it to every
ed2k-keyed datagram queued to that peer: punches, uTP and QUIC alike. The
[uTP tie-break](#when-both-sides-dial) orders by it, else by Kad's view of our address. The same key
IP decides whether traffic to that peer is obfuscated at all, else our public IP, else a verified
stream's (`CMuleUDPSocket::ClientKeyIP()`). The key IP needs a login address, so while our public IP
is unknown only a verified stream's key IP keeps traffic to its peer obfuscated.

Two sources fill it:

- **The server field:** the `own_ip` of a `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) of 36 bytes or more. It
  is the key IP toward every peer punched in that login (`ExpectNatTPeer()`). A `0x61` without it,
  except an IPv6-only one, means the server has no fresh view, so it clears the value, and so does a
  new login. It covers both peers split, where neither can decode the other's echo, and a peer that
  never sends an echo.
- **The source echo:** when a datagram from an endpoint punched in the last 30 s fails every key,
  the receiver answers with `0xAB` (`OP_NATT_SOURCE_ECHO`) under `0xC5`, payload
  `<ip 4><port 2 LE>`: the source it saw, the IPv4 in the byte order of `0x61`. It covers punches
  without the field: other servers, older ed2k-server and the NAT callback. It wins over the server
  field, as it names the address this peer sees.

**Rules of the echo.** The receiver matches a failed datagram against the punched endpoints by IP
and port, or by IP alone when that IP has only one live punch, since a NAT may move the source port
(`NatSourceEcho::CPunchedPeers`). It obfuscates the echo with the vouched hash, and sends none
without one. It echoes at most once per 30 s to each punched endpoint, and once for all the other
ports of its IP.

The split side takes an echo only obfuscated, only from the exact endpoint it punched in the last 30
s, and only with a public IPv4. It uses it as the key IP toward that peer alone, never as its own
public IP. It takes none from a moved port: the echo sets the key IP for the whole IP, which a
neighbour behind the same carrier NAT must not be able to do. So when the echoing side's NAT moves
its port, only the server field can help. A client that does not know `0xAB` drops it, so a mixed
pair works as before.

**Secure ident.** `VerifyIdent()` does not use the key IP. It checks a `CRYPT_CIP_REMOTECLIENT`
signature on a uTP or QUIC stream against the server field while logged in, else Kad's view
(`NatSourceEcho::IdentUdpIP()`). The echo is the peer's own word, and a peer that relays another's
signature would echo its own IP.

**A peer that keys with another IPv4 than its source.** eMuleAI 1.6 does not know `0xAB`, and keys
with its own public IPv4, which without a server is Kad's, and after a move to another network Kad
can still hold the old one. So a served node keeps the IPv4 a requester names for itself in the tail
of a forwarded `0xA0` (`OP_RENDEZVOUS`) when it differs from the requester's source
(`NatSourceEcho::CSenderKeyIps`, at most 256, each until an hour without a datagram it decoded). A
datagram from that source that fails every key is tried once more with the ed2k key, with the named
IPv4 as the sender's.

**Not covered:** a NAT that gives each destination another public IPv4. The punch is matched by IP,
so it fails before obfuscation matters.

## HighID peers use TCP

aMule dials a HighID peer over TCP, also when the peer sets a NAT-T bit in `CT_MOD_MISCOPTIONS`. A
HighID peer accepts TCP, and on the same path TCP is much faster than uTP. aMule dials uTP and QUIC
only for a LowID rendezvous.

eMuleQt does the same. So does eMuleAI, bit or not, except when it answers a Kad callback
(`OP_CALLBACK`) for a peer it already knows: then it tries the transport that peer's hello declared
before TCP. aMule sets the bits only while firewalled (`LocalAdvertisedModMiscOptions()`), so a
HighID aMule is called back over TCP.

## LowID-to-LowID rounds

A source that a normal contact cannot reach gets one round of the paths in the [Summary](#summary).
`TryToContact()` starts it where it declines the LowID-to-LowID contact, and the source waits in
`DS_LOWTOLOWIP`.

- **First step.** A round starts with one server request: the cross-server `0xA6` when the source is
  on another server that takes it, else `0x60` when
  `NatServerHolePunch::ShouldRequestLowIdHolePunch()` allows it, else the NAT callback request.
- **Next step.** The next path is tried once nothing can answer the last one any more: a callback
  request has its answer or timeout, and the hole punch, the NAT callback and a cross-server
  callback have a 60 s answer window (`kNatStepAnswerWindowMs`). A `0x62`
  (`OP_LOWID_HOLEPUNCH_FAIL`) ends the punch at once. A NAT callback request held for the server's
  UDP key counts from when it is held, since the key can take up to 20 minutes, and still goes out
  when the key arrives. A `0x60` that the request limits held back keeps the Kad paths waiting until
  it has gone out.
- **Next round.** A round starts with the source's TCP ask. While no round reaches the source, the
  download queue's `DS_LOWTOLOWIP` pass starts the next one after the reask time, doubled for each
  further round, up to 4 hours (`SourceRetryPolicy::LowToLowRoundDelay()`), once no step is awaited.
  A connection resets the count.
- **IPv6 callback.** It has its own retry from that wait, once per reask
  ([IPv6_Server_Sources.md](IPv6_Server_Sources.md)). When it fails while a round is due, it stands
  for the round's IPv6 step, and the NAT-T steps follow at once.
- **An open stream.** A source we still hold a connected stream to is asked over that stream and
  gets no `0x60`, whose `0x61` would be dropped as a duplicate within 10 s of the last.

## ed2k-server LowID hole punch

The server coordinates a punch between two of its LowID clients with `0x60`
(`OP_LOWID_HOLEPUNCH_REQUEST`), `0x61` (`OP_LOWID_HOLEPUNCH_INFO`), `0x62`
(`OP_LOWID_HOLEPUNCH_FAIL`) and the UDP keepalive `0x9F` (`OP_NATT_KEEPALIVE`). It is described in
the eMule wiki ("NatT protocol") and in ed2k-server's README ("Implementing a compatible client").

```text
Requester            Server               Target
   |-- 0x9F (UDP) ---->|<---- 0x9F (UDP) ---|    every 60 s
   |-- 0x60 (TCP) ---->|                    |
   |<--- 0x61 (TCP) ---|---- 0x61 (TCP) --->|    each gets the other's endpoint
   |<========== punches 0xA1 (UDP) ========>|
   |------------ QUIC or uTP dial --------->|
```

**Servers.**

- ed2k-server announces it since 0.9.84 with `OP_IDCHANGE` TCP flag `0x20000`
  (`SRV_TCPFLG_LOWID_HOLEPUNCH`), and always sets it. It also runs the NAT callback
  (`lugdunum_natt`, on by default since 0.9.85), so one server can offer both.
- eNode-go runs the same exchange from v0.5.41, with its option `natTraversal.holePunch`, on by
  default: the same flags, frame sizes, failure reasons, wake and resend timing, and the IPv6
  endpoint of the 54-byte `0x61` when it announces its own IPv6. It differs in three details: it has
  no per-address port fallback, it sends a `0x62` once, and it takes a HighID target ID as connected
  when any connection comes from that address.

`CServer::SupportsLowIdHolePunch()` reads the flag directly off `cur_server`
(`NatServerHolePunch::ServerAcceptsHolePunchRequest()`). The TCP flags are live there, unlike the
NAT callback's UDP-only fields, so no server-list copy is needed.

**What aMule runs,** with UDP on (`NatServerHolePunch::OffersNatTraversal()`): the `0xF9` login tag,
the `0x9F` keepalive, sending `0x60` and keeping LowID sources. A build with QUIC alone reaches only
peers with QUIC: eMuleQt, and eMuleAI and aMule built with it. The uTP frames of a peer with uTP
alone are logged and dropped.

### Login and LowID sources

aMule sends `0xF9` (`CT_EMULE_UDPPORTS`), value `(kadUDPPort << 16) | clientUDPPort`
(`ServerConnect.cpp`). Kad and the client protocol share one UDP socket, so both halves carry
`thePrefs::GetEffectiveUDPPort()`. It is sent even when we never send `0x60` ourselves: it lets
another LowID client's `0x60` name us, since ed2k-server refuses a target with no known UDP port.

Since 0.9.86 ed2k-server sends LowID sources only to a LowID requester with NAT traversal (a UDP
port in `0xF9`, or `0x1000` or `0x100000` in `CT_SERVER_FLAGS`), and only sources that have it too.
aMule qualifies through its `0xF9`. `CPartFile::AddSources()` keeps such a source from our current,
hole-punch-announcing server (`NatServerHolePunch::ShouldKeepLowIdServerSource()`), independently of
the NAT callback check on the same call.

### Keepalive `0x9F`

The `0x9F` tells the server our UDP endpoint as it sees it.
`CServerConnect::TrySendLowIdHolePunchKeepalive()` sends it from the client UDP socket
(`theApp->clientudp`), once as soon as the connection reaches `CS_CONNECTED`
(`CServerConnect::ConnectionEstablished()`), and then about every 60 s from
`CamuleApp::OnCoreTimer`.

- **Where:** plain to the server's TCP port + 4, or obfuscated to its obfuscation UDP port on an
  [extension](#hole-punch-extension-ed2k-server-0985) server.
- **When** (`NatServerHolePunch::ShouldSendKeepalive()`): the server sets `0x20000` or runs the
  extension with us, we are LowID, and `thePrefs::GetEffectiveUDPPort()` is nonzero. ed2k-server
  refuses a HighID target (`FAIL_TARGET_IS_HIGHID`), and a disabled UDP port has no socket to send
  from.

**Payload.** Without a proof it is our 16-byte user hash alone, which the server takes only from the
session's own address. With one it is:

```text
<user hash 16><counter u32 LE><mac 16>
```

- The mac is the first 16 bytes of HMAC-SHA256, keyed with the session token, over the hash and
  counter (`NatServerHolePunch::BuildKeepaliveProof()`).
- The token is `0xAC` (`ST_NATT_TOKEN`, 16 bytes) in `OP_SERVERIDENT`, new at every login.
  ed2k-server sends it to a session that announced a UDP port in `0xF9` or set `0x1000` or
  `0x100000` in `CT_SERVER_FLAGS`. From 0.9.88 the same ident carries `0xA9` (`ST_NATT_PROOF`, u32 =
  1), which asks for the proof.
- The counter starts at 1 and rises with each `0x9F` of the login. The server takes only a counter
  above the last it accepted, from any address, so a client whose UDP leaves from another public IP
  still works.
- A proof `0x9F` is plain and needs no server UDP key, except under "require obfuscation". The token
  itself never goes on UDP. ed2k-server 0.9.87 also took `<user hash 16><token 16>`; aMule does not
  send that form, because anyone on the path can read the token and move the session's endpoint for
  the whole login.

### Keepalive over IPv6

In a build with IPv6 and NAT traversal, `CServerConnect` sends one more proof `0x9F` to `[ST_IPV6]`
at the server's TCP port + 4. ed2k-server stores the datagram's source as our IPv6 endpoint (a fresh
`natt_udp6` slot, 600 s) and gives it to peers in the 54-byte `0x61`. So it leaves from the client
UDP socket and from the source the punches use, `PeerAddressing::NatTSourceIPv6()`.

`NatServerHolePunch::ShouldSendIPv6Keepalive()` decides, at the moment of sending, whether it goes.
All of this must hold:

- the IPv4 `0x9F` is due and carries a proof;
- the server announced flag `0x01` of `ST_NATT_IPV6`;
- `ST_IPV6` is a global unicast address with no scope that the server IP filter does not refuse;
- we have such a source, and obfuscation is not required.

An `OP_SERVERIDENT` that withdraws the bit or the address stops it, even if one is pending. If the
chosen source changes, the server keeps the old endpoint until the next `0x9F`, at most 60 s.

**It waits for the IPv4 one.** The server keeps one monotonic counter per user hash for both
families. Two `0x9F` sent together can cross on their routes: if the IPv6 one arrived first, the
server would reject the IPv4 one as a replay, and the IPv4 port it hands to peers would go stale. So
the IPv6 one takes its counter when it is sent, and leaves only once `kIPv6KeepaliveGapMs` (3 s) has
passed since the last IPv4 `0x9F` and no burst `0x9F` is due within that gap
(`NatServerHolePunch::ShouldSendPendingIPv6Keepalive()`).

It goes only with the regular keepalive: login, the 60 s tick, or an `OP_SERVERIDENT` that changes
the proof or the key. The IPv6 slot lasts 600 s, so the wake burst after a `0x60` needs no IPv6
copy. The pending mark is cleared at every login and on disconnect.

**Under "require obfuscation"** the plain route sends nothing. When the server also announces flag
`0x02` of `ST_NATT_IPV6`, the same proof goes obfuscated instead
(`NatServerHolePunch::ShouldSendObfuscatedIPv6Keepalive()`), on the same conditions and gap. It is
encrypted with the /64 key of the server's IPv6 `0x97` answer and sent to the UDP obfuscation port
that answer carried, never to TCP port + 4, so a zero port sends nothing.

### The server's /64 key

The key for obfuscated UDP over IPv6 stays apart from the IPv4 server key. The `0x97` answer gives
it, the port and the /64 of the source our IPv6 datagrams pin to at arrival to
`CServer::SetServerKeyUDP64()`. `CServer::GetServerKeyUDP64()` returns it only while that /64 is
still the current one. The key is never written to a `server.met` and never expires on its own.

While the obfuscated `0x9F` is due but for the key or the port, aMule asks the server for its IPv6
status (`NatServerHolePunch::ShouldReaskIPv6ServerStatus()`): at once after a login, then at most
once per `UDPSERVSTATMINREASKTIME` (20 min). The request leaves from the source the `0x9F` leaves
from, so the answer's key is keyed to its /64. It goes by the route of every IPv6 status ping
(`ServerUDPIPv6::ChooseStatusRoute()`):

- **Crypt ping,** with flag `0x02` and the server UDP crypt layer enabled: to TCP port + 12, a
  nonzero 4-byte challenge plus 0 to 15 random bytes, unencrypted. Its `0xE3 0x97` reply comes from
  TCP port + 12, encrypted with that challenge as base key
  (`EncryptSendServer`/`DecryptReceivedServer` are unchanged).
- **Plain ping** otherwise: `0x96` to TCP port + 4.

The two challenges have a slot each. When the crypt ping has no answer after 20 s, one plain request
goes to TCP port + 4 (checked every 5 s), and requests stay plain until a plain answer re-arms the
crypt route. A reply is applied, key and port included, only when it is from the announced address
and port of its route, decrypts, and echoes the challenge.

### Sending `0x60`

`CUpDownClient::TrySendLowIdHolePunchRequest()` sends `<target_id 4><our_udp_port 2>` over the
server TCP link, at most once per round, and only when `thePrefs::GetEffectiveUDPPort()` is nonzero.

- **Pending:** up to 8 requests per server, one per target ID (`kMaxPendingRequests`). Each expires
  after 30 s or is released by a `0x62` for its target ID. A source whose request found no room is
  asked again from the `DS_LOWTOLOWIP` pass.
- **Rate:** 60 a minute for every file and the upload queue together (`kMaxRequestsPerWindow`,
  `CServerConnect::LowIdHolePunchRequestLimiter()`). A server that answers at once gets the next
  `0x60` at once, so this budget, not the 8 in flight, bounds what its answers make us punch and
  dial. A request held back there only waits for a later pass.

### Receiving `0x61`

`ServerSocket.cpp` handles it. Ports and `peer_id` are little-endian; addresses are in network
order.

| Offset | Size | Field | Present in |
| ---: | ---: | --- | --- |
| 0 | 4 | Peer IPv4; zero when the pair has none | all |
| 4 | 2 | Peer TCP port | all |
| 6 | 2 | Peer UDP port | all |
| 8 | 16 | Peer user hash | all |
| 24 | 1 | Role | all |
| 25 | 4 | `peer_id`: the server ID of the peer described | 29 bytes and more (ed2k-server 0.9.84) |
| 29 | 1 | `peer_crypt`: the peer's `(CT_SERVER_FLAGS >> 9) & 7` | 30 bytes and more: between two extension clients in 0.9.85, always since 0.9.86 |
| 30 | 6 | `own_ip` and `own_udp_port` (LE): our UDP endpoint as the server saw it in our last accepted `0x9F`; six zero bytes when absent | 36 bytes and more (0.9.88) |
| 36 | 18 | Peer IPv6 (16, network order) and UDP port (2 LE) | 54 bytes, when the server has a fresh IPv6 slot for both peers |

**Checks.** The IP must pass the LAN, IP-filter and ban policies. A repeated `0x61` for the same
hash is ignored for 10 s. A `0x61` we did not ask for spends one of the 20 server-directed actions a
minute (`ActionRateLimiter`); an answer to our own `0x60` spends none. The dropped `0x61` and the
held tries of a `0x60` are logged at most once a minute, each line with the count since the line
before; the last ones of a burst are counted in a line written with the next one let through.

**Who dials.** When `peer_id` names a target of one of our pending `0x60`, this side is the
**requester**: it punches and dials, with the transport chosen as in
[Sender behavior](#sender-behavior), which may hold a QUIC dial up to 1.5 s for a CAPS answer. Any
other `0x61`, including a 25-byte one, leaves this side the **target**: it punches and waits.

**Then** aMule registers the endpoint as expected for 30 s and
[punches it](#punch-schedule-and-port-sweep). Every dial a `0x61` leads to, the requester's at once
and the target's when the punch arrives, carries its hash and, when present, its crypt options
(`CUpDownClient::SetConnectOptions()`). So a peer that requires obfuscation accepts it, and the uTP
dial is obfuscated from its SYN.

**Identity.** Never write the `0x61` hash or address into a download source. The peer's `OP_HELLO`,
or the `OP_HELLOANSWER` to a dial of ours, establishes identity, and the existing client-list
matching attaches the stream to the LowID source.

**Our own port.** `own_udp_port` is a second observer of our UDP port beside Kad. When it differs
from Kad's verified port, or Kad's own nodes saw different ports, our NAT maps a port per
destination, and the debug log says so. It also feeds the [uTP tie-break](#when-both-sides-dial).
`own_ip` is a [key IP](#split-tcp-and-udp-exit).

### The IPv6 endpoint of a `0x61`

aMule takes the IPv6 endpoint only when it is a global unicast address with no scope and a nonzero
port. In a build with IPv6 and NAT traversal it registers it as an expected peer for 30 s
(`ExpectNatTPeer()`), beside the IPv4 one. It is read from each `0x61` alone, never carried over
from an earlier one, and it does not change the IPv4 handling.

- A `0x61` with such an IPv6 and no usable IPv4 (zero address, or a zero UDP or TCP port) is
  IPv6-only. One without a valid IPv6 is dropped on a zero port.
- An IPv6 that is banned or filtered is neither expected nor punched; with a valid IPv4 the frame
  goes on with that alone.

**The burst.** aMule sends 5 `OP_HOLEPUNCH` in 0.5 s, one every 100 ms, and only when it can key and
pin the datagrams, and obfuscate them when it requires that. There is no port sweep, since IPv6 has
no port remapping. An empty `OP_HOLEPUNCH` from that endpoint alone ends the burst. A second `0x61`
for the endpoint replaces it. At most 8 bursts run (the oldest is dropped), and a new server session
drops the server paths' bursts.

**The dial.** Only the requester dials:

- an IPv6-only `0x61`: right after the burst's first punch, with no TCP port needed;
- a `0x61` with both endpoints: the IPv4 one at once, and the IPv6 one 2 s later, unless the IPv4
  dial's stream said hello by then (from that IPv4, with the vouched hash) or a client with the
  vouched hash is connected over either family. So a pair whose IPv4 punch never opens, behind
  carrier NAT or DS-Lite, still connects. With no IPv4 dial started, it dials the IPv6 one at once.

It does not wait for the peer's IPv6 punch: a target whose `0x61` came first punches before our
firewall opens, and stops its burst at our first punch, so none may reach us. A new server session
drops these dials.

The dial needs a key for our UDP, a peer that passes the IP filter and ban list, a served transport
that runs over IPv6 (QUIC or uTP), room in the listen socket and a valid hash in the `0x61`. It goes
through `TryNatTDial()` like the IPv4 one, so it follows the same
[transport order](#transport-order). With "require obfuscation", the QUIC transport sends no
datagram it cannot key (the datagram sink passes `IsClientCryptLayerRequired()`).

### Receiving a punch

An `OP_HOLEPUNCH` from a recently expected endpoint is accepted once. It is matched by IP and UDP
port, since a carrier NAT can put two peers behind one IP. A punch from another port is the peer's
NAT moving the port, and matches only an IP with one expected endpoint.

- **A peer we already dialled:** nothing more when the punch comes from the port we dialled. From
  another port, aMule dials that **source** port, which is the NAT's real mapping.
- **A peer we did not dial** is dialled back after 5 s, only if it has not connected by then, which
  normally leaves a single connection. The 5 s wait out the peer's resend of a first packet that our
  NAT dropped before our punch opened it: a uTP SYN at 3 s, a QUIC Initial every 250 ms.

The dial-back and that check go by the hash the `0x61` vouched for, since two peers behind one IP
can also share a TCP port. So a newer punch from the same peer replaces its dial-back.

**One connection in the end.** `ShouldKeepFoundStream()` is the collision backstop. The hash order
decides only between two connected streams, and [the loser closes later](#the-stream-that-loses). A
dial still in its handshake loses to the stream that brought the `OP_HELLO`, since the peer may
never answer it (eMuleQt has no uTP). Whichever stream brings it, that hello ends the dial, as an
`OP_HELLOANSWER` on our own stream does: the client is an ordinary one from then on, and a NAT
callback's rendezvous is complete. The `OP_HELLOANSWER` of one rendezvous dial also ends our other
dial to that hash while it has no stream, over either family. Such a dial's client goes, so its dead
path stores no QUIC cooldown. No TCP fallback is available between two LowID peers.

**A dial that the hello leaves behind.** When the `OP_HELLO` on the peer's own stream goes to a
known client, such as the download source, our dial can still be out with a client of its own. A
hello over TCP ends that dial. One over QUIC does too, except for a uTP dial of a user who prefers
uTP. After a hello over uTP, the try that is out may finish, since QUIC copes better with loss and
eMuleAI may have moved to our uTP stream already (`NatTTransport::MayFinishAfterPeerHello()`). No
other transport follows a dial that goes on, and its end is no failed NAT callback. If it connects,
the hash order picks one of the two streams. All this holds only for a dial to the address the hello
came from, as its hash is only a claim. A NAT callback dial without a hash is matched by its
requester ID.

### When the punch fails

`0x62` is `<target_id 4><reason 1>`. The reasons, which eNode-go shares:

| Reason | Meaning |
| ---: | --- |
| 1 | The target is not connected or its session is dead |
| 2 | The target is HighID |
| 3 | A bad request |
| 4 | The target has no UDP port |
| 5 | A session is not over IPv4 |

Every reason, an unknown one too, means that the punch will not happen. None counts as a success.
Only a `0x62` that matches a pending `0x60` counts, and it takes that request. ed2k-server repeats
its answer at +1.2 and +3 s, and a `0x62` after a `0x61` leaves the dial that `0x61` started to its
own timeout.

The source with that ID moves on at once, if it is a source of our current server that still waits
on this punch: `DS_LOWTOLOWIP`, with the hole punch as its last step
(`CUpDownClient::LowIdHolePunchRefused()`). An upload callback that sent the `0x60` frees its
in-flight place, as a refused `0x36` (`OP_CALLBACK_FAIL`) does; the peer stays spent.

**Fallback.** The NAT callback can work where the punch does not, since there the source dials us.
So a source moves on to the [NAT callback](#nat-callback-eserver-1715) once per punch
(`NatServerHolePunch::HolePunchFallback`): at once on a `0x62`, else when it is still not connected
60 s (`kHolePunchFallbackMs`) after its `0x60`. A NAT callback request held for the server's UDP key
counts as sent. One that cannot go out, for example when the server runs no NAT callback, does not
use up the fallback: it is tried again 60 s later. When neither reaches a source with a Kad buddy,
it is asked through that buddy ([Requester](#requester)).

### Hole-punch extension (ed2k-server 0.9.85)

With the extension (andrey23127/ed2k-server#39) the server first wakes the target, which sends a
fresh `0x9F`, and hands out the UDP port from that, not from the last standing keepalive. aMule
calls it the wake keepalive.

**When it applies.** Only between two clients that announced it, on a server that sets `0x100000`
(`SRV_TCPFLG_PUNCH_WAKE`) in its `OP_IDCHANGE` TCP flags. Every other pair gets the punch above
unchanged.

- **We announce** `0x100000` (`SRVCAP_WAKE_KEEPALIVE`) in `CT_SERVER_FLAGS`, always with the NAT
  callback's `0x1000` (`SRVCAP_NAT_CALLBACK`), when NAT traversal is built and UDP is on. The server
  wakes such a target with the NAT callback's `0x37` (`OP_NAT_CALLBACKREQUESTED`), which only the
  NAT callback path serves.
- **The session uses it** when the server also set `0x100000` in its TCP or its UDP flags and
  answered our `0x1000` opt-in (`CServerConnect::IsWakeKeepaliveActive()`). aMule takes the bit from
  either word (`NatServerHolePunch::ServerWaitsForWakeKeepalive()`): eNode-go up to v0.5.40 sets it
  only in its UDP flags (`SRV_UDPFLG_FOREIGN_NAT_CALLBACK`) and runs no `0x60`, but it also waits
  for the woken target's `0x9F`. From v0.5.41 it sets both while its NAT callback is on, as
  ed2k-server does.
- **The UDP word** also comes in `0x92` (`ST_UDPFLAGS`) in `OP_SERVERIDENT`, from both servers.
  aMule reads it there because the connection's copy of the server (`cur_server`) is taken before
  the login, and a status answer updates only the server-list entry.

**The `0x9F` on such a server.** `NatServerHolePunch::ShouldObfuscateKeepalive()` decides its form.
One `0x9F` goes with each `0x60`.

| | Not required | "Require obfuscation" |
| --- | --- | --- |
| Proof | plain | obfuscated once the server's UDP key is known, else not sent |
| Hash alone | obfuscated once the key is known, else plain, and sent again obfuscated when the key arrives | obfuscated once the key is known, else not sent |

- An obfuscated one goes to the server's obfuscation UDP port, from the client UDP socket. The
  server ignores a session's plain `0x9F` after its first obfuscated one, unless it carries a valid
  proof.
- One that waits only for the key goes when it arrives
  ([Missing server UDP key](#missing-server-udp-key)). An older server always gets it plain, and
  under "require obfuscation" an older server, or one without UDP obfuscation, gets none.
- The server keys by the address our status ping leaves from (the server UDP socket), and the `0x9F`
  leaves from the client UDP socket. A split TCP and UDP exit still decodes, as long as both UDP
  sockets leave from one address. Where they do not, the server drops the unreadable proof, and
  nothing replaces it.

**Woken by `0x37`,** aMule sends `0x9F` at 0, 0.5 and 1 s and punches the requester's endpoint, with
no dial and no reverse callback. The `0x61` that follows decides who dials, as above.

- **No `0x61` within 5 s.** A `0x37` can also come from a NAT callback `0xA6`
  (`OP_NAT_CALLBACKREQUEST`), which no `0x61` follows. So aMule then dials the NAT callback way, as
  on any Lugdunum server (the server waits 3 s, then resends at +1.2 s and +3 s). Any `0x61` that
  names the requester answers the wake, even one the action limit or the duplicate window keeps us
  from acting on.
- **A server without `0x20000`** (`SRV_TCPFLG_LOWID_HOLEPUNCH`), eNode-go v0.5.40 and older
  included, runs no `0x60`. There a `0x37` with a requester ID is a NAT callback and is dialled at
  once (`NatServerHolePunch::ShouldAnswerWakeWithKeepalive()`).
- **Limits.** At most 16 wakes wait at once (`NatServerHolePunch::PendingWakeSet`). A second wake
  for a requester whose wake still waits sends the `0x9F` burst again, since the `0x9F` releases the
  `0x61`, but no punch, so it uses nothing from the action limit.
- **Over UDP.** A `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) from our own server answers a NAT callback
  `0xA6` of ours and is dialled at once. The exception is a cross-server wake (requester ID 0),
  which the server sends by UDP when we asked for a callback ourselves less than 20 s before. Both
  channels ask the same `ShouldAnswerWakeWithKeepalive()`, told which one the callback came on.

### LowID sources in source exchange

A source-exchange answer normally offers a LowID only in the extended format, with a Kad buddy
route, or with the direct callback to a peer that skips unknown tags. A peer whose hello declares a
NAT-T transport (`0x02` or `0x10` in `CT_MOD_MISCOPTIONS`) also gets a LowID that has an IPv4
server, since it reaches that source through the server paths.

The extended format carries it, and the classic one from version 3, whose hybrid IDs keep a LowID
apart from an IP. For that peer each source's connect options also carry the NAT-T transports the
source's hello declared (`0x80` uTP, `0x40` QUIC), as eMuleAI writes them. Every other peer gets the
answer as before. A firewalled aMule declares the bits, and keeps such a source while a server path
can reach it.

## NAT callback (eserver 17.15+)

Lugdunum servers relay a NAT callback between two LowID clients on the same server (eMule wiki,
"NatT protocol", section "eServer (Lugdunum)"). ed2k-server, eNode-go and JEmuleServer do it too.
The target dials first; its own request then makes the server tell the requester where to dial.

```text
Requester            Server               Target
   |-- 0xA6 (UDP) ---->|                    |
   |                   |-- 0x37 or 0xA7 --->|    the requester's endpoint
   |<=============== punches, dial =========|
   |                   |<---- 0xA6 (UDP) ---|    the reverse callback
   |<- 0x37 or 0xA7 ---|                    |    the target's endpoint
   |=== punches, dial =====================>|
```

| Opcode | Value | Direction | Payload |
| --- | --- | --- | --- |
| `OP_NAT_CALLBACKREQUEST` | `0xA6` | client UDP socket to server UDP | `<target ID 4><requester ID 4>` |
| the same, cross-server | `0xA6` | client UDP socket to the source's server UDP | `<target ID 4><0 4><crypt 1>[<user hash 16>]` |
| the same, cross-server over IPv6 | `0xA6` | client UDP socket to the source's server, IPv6 UDP | `<target ID 4><0 4><crypt 1><user hash 16>` |
| `OP_NAT_CALLBACKREQUESTED` | `0x37` | server TCP to client | `<seen IP 4><seen UDP port 2><requester ID 4>[<obfuscation settings 1><user hash 16>]` |
| `OP_NAT_CALLBACKREQUESTED_UDP` | `0xA7` | server UDP to client UDP socket | as `0x37` |
| the same, cross-server answer | `0xA7` | the source's server UDP to client UDP socket | `<target IP 4><target UDP port 2><target ID 4><crypt 1><user hash 16>`, exactly 27 bytes |
| the same, cross-server answer over IPv6 | `0xA7` | the source's server, IPv6 UDP, to client UDP socket | `<0 4><0 2><target ID 4><crypt 1><user hash 16><target IPv6 16, network order><target UDP port 2>`, exactly 45 bytes |

### Opt-in and support

aMule opts in with `0x1000` in `CT_SERVER_FLAGS` (`SRVCAP_NAT_CALLBACK`, `ServerConnect.cpp`), with
UDP on. The server then assigns an odd LowID and appends "your port" to `OP_IDCHANGE`:

```text
<ID 4><flags 4><server TCP port 4><reported IP 4><obfuscation TCP port 4><your port 4>
```

For a LowID, "your port" is our TCP port as the server sees it, after any NAT.

The server announces support with TCP flag `0x1000` (`SRV_TCPFLG_NAT_CALLBACK`). That bit alone is
not proof: another server uses `0x1000`/`0x2000` unofficially in its flags. So the callback is
active for the session (`CServer::IsNatCallbackActive()`) only when one `OP_IDCHANGE` both comes in
the 24-byte form and carries the flag (`NatCallback::IsNatCallbackActive()`).
`CServer::AnnouncesNatCallback()` still reports the flag alone. The wiki also lists a UDP flag,
`0x00010000`, but public Lugdunum servers do not set it (they report `0x17FB`), and eNode uses that
bit for meta search; aMule does not define it.

**LowID sources.** `CPartFile::AddSources()` keeps every LowID source from a callback-active server
(`NatCallback::ShouldKeepLowIdServerSource()`, `keepLowIdSource` to `CanAddSource()`), which it
otherwise drops while we are LowID. As in NeoMule (`CanLow2Low()`), an opted-in server sends only
LowID sources it can call back, and source records carry no NatT flag of their own.

### Sending the request

`CUpDownClient::TrySendNatCallbackRequest()` sends one `0xA6` per [round](#lowid-to-lowid-rounds),
from the client UDP socket, encrypted "the server way"
(`CEncryptedDatagramSocket::EncryptSendServer`) to the server's `GetObfuscationPortUDP()`, when:

- we are LowID, and the source is an odd LowID on our current, callback-active server. Both server
  families give callback-capable clients odd LowIDs, so an even one cannot answer; the reverse
  callback follows the same rule;
- server-way UDP works:
  `thePrefs::IsServerCryptLayerUDPEnabled() && GetServerKeyUDP() != 0 && SupportsObfuscationUDP()`.

When only the server's UDP key is missing, the source is marked and the key recovered
([Missing server UDP key](#missing-server-udp-key)). The `DS_LOWTOLOWIP` pass checks at most once
per 30 s per source, and sends that request once when the key arrives.

**Pacing.** Every `0xA6` to our server shares one pacer, reset at each login
(`CServerConnect::NatCallbackRequestPacer()`, `NatCallback::MakeNatCallbackRequestPacer()`): a burst
of 9, then one a second. That covers our requests, their copies, and the reverse callbacks we send
as a target. A server counts every `0xA6` a client sends, across all its targets, and drops the ones
over its limit with no answer:

| Server | Limit per client |
| --- | --- |
| ed2k-server, JEmuleServer | a burst of 10, then one a second |
| eNode-go | a burst of 60, then one a second |
| eserver 17.15 | none seen: it forwarded 40 at once, 5 a second for 30 s, and 2 a second to one target for a minute |

JEmuleServer also limits what it forwards to one target: a burst of 20, then one a second.

Our burst is one below the smallest, for jitter. Our own requests leave the last slot to a reverse
callback (`kNatCallbackReverseReserve`), since a requester's short UDP window waits on it. Copies
leave one more (`kNatCallbackResendReserve`), so a held-back request for a source not asked yet goes
first. A request the pacer holds back counts as the round's NAT callback step and goes from the
`DS_LOWTOLOWIP` pass with the next free slot; a reverse it holds back goes from the rendezvous tick.
Either asks the pacer first, so it looks no server up while it waits.

**Copies.** Lugdunum answers a request with no failure, and the request is a single UDP datagram. So
a request that brought neither the source's hello nor its reverse forward after 5 s is taken as
lost. The `DS_LOWTOLOWIP` pass sends it again every 5 s, at most four times
(`NatCallback::PendingCallbackRequest`, `CUpDownClient::ResendNatCallbackRequest()`). eMuleQt
resends the same way until the reverse forward comes.

- The copies keep the server's quick path open. A server forwards the target's reverse to us as a
  UDP `0xA7` only while our last `0xA6` is recent (20 s on ed2k-server and JEmuleServer, 19 s on
  eNode-go; eNode-go's notes measured 15 to 23 s on eserver 17.15), and otherwise as a TCP `0x37`.
  eserver sends each client its queued TCP packets together, every 13 to 16 s, so its `0x37` can
  take up to 16 s.
- A reverse forward we dial proves that the request arrived, so it ends the copies whether or not
  that dial works (`RequestedCallbackTargets::Awaits()`).
- The copies count no new attempt, and each restarts the step's 60 s answer window.
- An aMule target drops a copy that comes within 10 s of the one it acted on. For a later one it
  sends its reverse again, and dials only when its rendezvous with us no longer runs. If its dial to
  us failed, it still sends its reverse again while that rendezvous runs; after it, the 10-minute
  failure cooldown drops the copies.

### Receiving a callback

A `0x37` arrives on the server TCP link, only after opting in. A `0xA7` arrives server-way on the
client UDP socket. It is decrypted only when it comes from the current server with its callback
active, or from a server with a pending cross-server request of ours. `ClientUDPSocket.cpp` tries a
pending crypt-ping challenge first and then the established server key (`ServerUdpReceiveKeys()` in
[`src/UdpObfuscationPolicy.h`](../src/UdpObfuscationPolicy.h), which
`CServerUDPSocket::OnPacketReceived` uses too). It is acted on only if one of them decrypts it.

Both opcodes use the same action. Where the
[hole-punch extension](#hole-punch-extension-ed2k-server-0985) is active, a `0x37`, and a `0xA7`
with requester ID 0, are a wake. Otherwise either one starts a temporary dial to the observed IP and
UDP port, over QUIC when the forward carries a user hash and [Sender behavior](#sender-behavior)
allows it, else over uTP. A build with QUIC alone cannot dial a forward without a hash.

The requester ID is a routing hint, and a forwarded hash is the expected identity for CAPS and QUIC.
`OP_HELLO` still decides which source the stream attaches to: once it identifies a known source,
`ClientList.cpp` attaches the temporary socket to that verified peer. A zero requester ID still
permits the dial but forbids another callback request after failure.

**Punches.** Just before either side dials, it punches the forwarded endpoint on the
[punch schedule](#punch-schedule-and-port-sweep) (`RendezvousPath::NatCallback`, with the forwarded
hash when there is one), sweep included, under the server paths' budget. The rendezvous
(`NatCallback::CCallbackRendezvous`) then keeps the mapping open for the peer's dial with an empty
`0xA1` every 3 s, until the peer's hello or for 60 s.

**Reverse callback.** Right after its dial goes out, the target sends its own `0xA6` naming the
requester, so the server forwards the target's endpoint to the requester, which then dials it too.
The dial goes first, so the target's NAT already maps towards the requester when the requester's
dial comes. Behind most NATs the target's first dial cannot get in, so a wait before the request
only loses time. While the server's UDP key is missing, the reverse waits for it as long as the
rendezvous runs, with a look every second.

- **None is asked** for a forward with requester ID 0, or for one that answers our own request
  (`NatCallback::RequestedCallbackTargets`): every forward from that target within 60 s of our
  latest request. Its requester is the target we asked about, which has our endpoint, so a reverse
  of the reverse would only make it dial again (`NatCallback::ShouldRequestReverseCallback()`). A
  target may send its reverse again: eMuleQt does every 5 s, and an aMule target does on a copy of
  our request.
- **After a failed dial** the same rule holds: the reverse is asked for at once when the dial cannot
  start, which also starts the rendezvous, and otherwise only when its rendezvous no longer runs.
- Every reverse goes through the pacer, ahead of our own requests
  (`CClientUDPSocket::SendNatCallbackRequest()`).

**Repeats and limits.** Callback actions share one guard across `0x37` and `0xA7`:

- An identical routing tuple is suppressed for 10 s (up to 256 entries, `RecentDuplicates`).
- A forward for a tuple whose rendezvous still runs starts no dial, cooldown or not: a second dial
  to one endpoint makes the requester's SYN ambiguous, which the
  [uTP tie-break](#when-both-sides-dial) refuses. It sends the reverse callback again instead, under
  the pacer, and spends no action (`NatCallback::ChooseForwardedCallbackAction()`).
- Each dial spends one of the 20 actions a minute that every server-ordered punch and dial shares,
  except a `0x61` that answers our own `0x60` (`ActionRateLimiter`,
  `CServerConnect::RendezvousActionLimiter()`).
- A failed dial is remembered for 10 minutes by server, requester (endpoint only for requester ID
  zero) and observed endpoint. A changed endpoint can retry right after the 10 s window, and a
  verified hello clears the record. The source stays eligible for a later callback after the
  cooldown.

The codecs and the failure policy are in [`src/NatCallback.h`](../src/NatCallback.h).

## Cross-server NAT callback (ed2k-server 0.9.86)

Two LowIDs on different servers meet through the target's own server, without a registry
(andrey23127/ed2k-server#40). The source's server address and LowID come with the source, from
source exchange or a server's source answer. It needs NAT traversal built and UDP on. The payloads
are in the [NAT callback](#nat-callback-eserver-1715) table.

**Which server.** Only one that is in our own server list, sets `0x100000`
(`SRV_UDPFLG_FOREIGN_NAT_CALLBACK`) in the UDP flags of its status reply, and gave us its UDP key
for our address (`NatCallback::ServerTakesForeignCallback()`,
`CServerConnect::ForeignCallbackServer()`). A server address learnt from a peer is never asked.

**Keeping sources.** While we are firewalled, a LowID source of such a server survives
`CPartFile::CanAddSource()`, from source exchange or from another server's answer
(`NatServerHolePunch::ShouldKeepLowIdServerSource()`), whether or not we are logged in to a server.
A source whose server lacks only the UDP key is dropped, and that
[key is recovered](#missing-server-udp-key), so later sources of it are kept.

### Asking for a cross-server callback

**The request.** An odd LowID source on such a server gets `0xA6` (`OP_NAT_CALLBACKREQUEST`),
server-key obfuscated, from the client UDP socket to that server's obfuscation UDP port. Requester
ID 0 marks it foreign; `crypt` is our `(CT_SERVER_FLAGS >> 9) & 7`. Our user hash follows when we
support the crypt layer: a server that forwards it in the wake lets a target that requires
obfuscation key its punches (andrey23127/ed2k-server#68, ModderMule/eNode-go#4,
dagga/JEmuleServer#154). Servers that do not read it ignore it.

The server answers the address the request came from, so we need no session of our own, only its UDP
key for our current IP. None is sent to a server we are still logging in to. When we can take a
callback (`CanDoCallback()`: a HighID, or an open Kad), `TryToContact()` sends it too, once no Kad
buddy route is left (`NextSourceRoute()`).

**It is not sent** when one side requires the crypt layer and the other does not support it (the
source's side by its crypt options from source exchange), since the server answers nothing then. Nor
without the server's UDP key for our current IP (`CServer::GetServerKeyUDP()` is 0 once our public
IP changed): the key is recovered, and the request goes from the retry below when we cannot take a
callback, else at the source's next reask, which keeps the source meanwhile.

**Limits,** below the server's own: per server a burst of 5, then one every 2 s, and at most 30
different targets in 10 minutes. A request waits 30 s for its answer
(`NatCallback::ForeignCallbackRequests`). A target that never answers is not asked again for 10
minutes, nor is one whose answer was taken, so a dial that fails is not asked again at once. A
request that a limit or a cooldown held back is asked again from the `DS_LOWTOLOWIP` pass, at most
once per 30 s per source.

**The answer.** aMule takes a `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) only from that server's IP,
decrypted with its key, exactly 27 bytes, with a target UDP port other than 0, for a pending target,
and with the hash source exchange gave us for the source when it did. Only the first copy is used;
the server resends it at +1.2 s and +3 s.

The target endpoint is a foreign server's word, so it passes the LAN, IP-filter and ban policies
first. A target that fails them gets no punch and no dial, and its request expires unanswered. An
answer the action limit refuses is not taken, so the server's resend can still be used. The
requester then [punches](#punch-schedule-and-port-sweep) and dials as on the server punch, keyed
with the target's hash and crypt options. It also [expects the target's punch](#receiving-a-punch),
with or without a server session of its own: when the target's NAT maps a port per destination, the
punch comes from another port than the one the server named, and the requester dials that one.

**Unknown crypt options.** A server's UDP source answer (`0x9B`, `OP_GLOBFOUNDSOURCES`) gives no
crypt options and no user hash. Under "require obfuscation" such a LowID source is kept as long as
this request can reach it (`CUpDownClient::AwaitsCryptFromCrossServerAnswer()`), also while the
server's UDP key is missing. The server answers only if the source can obfuscate, and its `0xA7`
brings the crypt options and the hash that key the dial. Any other source without them is dropped.

### Woken by a cross-server request

While the session uses the [hole-punch extension](#hole-punch-extension-ed2k-server-0985), a `0x37`
(`OP_NAT_CALLBACKREQUESTED`) with requester ID 0 comes from a client logged in elsewhere. So does a
`0xA7` with requester ID 0 when we sent an `0xA6` ourselves less than 20 s before. No `0x61`
(`OP_LOWID_HOLEPUNCH_INFO`) follows it. The target punches the requester's endpoint, sends its
`0x9F` (`OP_NATT_KEEPALIVE`) burst and waits to be dialled, with no fallback dial of its own.

The punches are keyed with the requester's hash when the wake carries one; without it they go plain,
and none go under "require obfuscation". Without the extension, requester ID 0 keeps its NAT
callback meaning, a reverse callback.

### From the upload side

The upload side asks too, when a slot frees for a queued LowID peer
(`CUploadQueue::TryStartUploadCallback()`). It tries, in this order:

1. the direct `0x95` (`OP_DIRECTCALLBACKREQ`) and the `0x1C` (`OP_CALLBACKREQUEST`) server callback;
2. `0x52` (`KADEMLIA_CALLBACK_REQ`) through the Kad buddy, for a peer we also download from and
   whose buddy we know from that file's sources: once per upload request, and never within eMule's
   65-second flood interval for that buddy;
3. the cross-server `0xA6`, for a peer on another server. Its server address and ID come from its
   `OP_HELLO`, and the server is chosen as above. The upload side adds a new target only while that
   server has fewer than 15 of its 30 targets, so the download side keeps at least half;
4. the `0x60` (`OP_LOWID_HOLEPUNCH_REQUEST`) and the NAT callback.

## Cross-server NAT callback over IPv6 (ed2k-server 0.9.92)

The same request goes over IPv6 when the IPv4 one brings no stream (andrey23127/ed2k-server#70). A
carrier NAT that maps a port per destination defeats the IPv4 punch, while native IPv6 has only
firewalls to open. ed2k-server runs it from 0.9.92, and eNode-go from v0.5.45 (eNode-go gives no
answer to a requester whose hash is logged in there).

It belongs to the same step of the round, whose 60 s answer window starts again when it goes out, so
the next step waits that much longer. Only a LowID-to-LowID contact of a download uses it. A HighID
requester and the upload side send the IPv4 request alone. A HighID needs no more: the source's
punches reach it, and it dials the port they come from.

1. **Offer.** A server names its IPv6 (`0xAE`, `ST_IPV6`) and sets flag `0x04` of `0xA7`
   (`ST_NATT_IPV6`) in its `0xA3` (`OP_SERVER_DESC_RES`), the only answer that names it to clients
   that are not logged in. aMule needs flag `0x02` too, as the request is obfuscated. It keeps both
   until the next description, not in `server.met`. A description follows a status answer, which
   after a restart can be hours away, so when a source needs one that has not come yet, aMule asks
   for it at once, at most every 10 minutes (`ServerUDPIPv6::NextDescriptionStep()`).
2. **Key.** The server keys the request to our /64. aMule has no such key for a server it is not
   logged in to, so it sends the obfuscated status request to that server's IPv6 at TCP port + 12,
   pinned to the source its NAT-T datagrams use, and takes the UDP key and the obfuscation port from
   the answer. It asks when it sends the IPv4 request, so only when a source needs it. The server
   chooses that address, so it must be a global one that the IP filter lets through, and after 3
   unanswered requests aMule waits 10 minutes (`ServerUDPIPv6::ForeignKeyPings`). A key is asked for
   again after 4.5 hours, when our /64 changes, or when the server describes another address.
3. **Request.** 6 s after the IPv4 request (the server's 3 s wait for the target, then the IPv4
   dial), if the source is still not connected, `0xA6` (`OP_NAT_CALLBACKREQUEST`) goes from the
   client UDP socket to the server's IPv6 obfuscation port. It has the same bytes, always with our
   user hash: the server refuses it without. While the key is missing, or the request limits hold it
   back, it is tried again every 5 s inside the step's 60 s. The limits are those of the IPv4
   request, counted apart, as the server does.
4. **Wake.** The target's server sends it a 54-byte `0x61` (`OP_LOWID_HOLEPUNCH_INFO`) with the
   requester's IPv6 endpoint and hash, no IPv4 one, and peer ID `0xFFFFFFFF`
   (`NatServerHolePunch::kForeignWakePeerId`), which no client has. The target punches and waits, as
   for any `0x61` it did not ask for, and counts and shows it as a cross-server NAT callback. Its
   server needs a fresh IPv6 endpoint of it, from the
   [proof `0x9F` over IPv6](#keepalive-over-ipv6), and answers nothing without.
5. **Answer.** The requester gets the 45-byte `0xA7` (`OP_NAT_CALLBACKREQUESTED_UDP`) from the
   server's IPv6. The checks are those of the IPv4 answer. It then punches and dials that endpoint,
   unless a stream to the source is up by then.

The wake also carries the target's own IPv4 UDP endpoint when the server has a fresh one. With zeros
there, an IPv6-only `0x61` leaves the one we know alone: it says nothing about our IPv4. A `0x61`
that names an IPv4 peer without our endpoint makes aMule forget it, as the server then has no fresh
view.

## Missing server UDP key

Every server-way datagram above needs the server's UDP key for our current public IP. The key comes
from the answer to the server's status ping, which `CServerList::ServerStats()` sends every 3.5 to
4.5 hours: obfuscated first, then plain when the obfuscated one is not answered within 20 s. The
obfuscated answer always carries the key; the plain one does on ed2k-server but not on Lugdunum. So
a lost obfuscated ping to Lugdunum, or a round where both pings are lost, leaves no key for hours.

Meanwhile the NAT callback request, the reverse callback of a target and the cross-server `0xA6`
(`OP_NAT_CALLBACKREQUEST`) to that server are held back, and so is the extension `0x9F`
(`OP_NATT_KEEPALIVE`) under "require obfuscation". Without "require obfuscation" the `0x9F` goes
plain, and one without a proof is sent again, obfuscated, once the key arrives.

**Recovery.** When one of them waits only for the key (`NatCallbackAwaitsServerKey()`,
`KeepaliveAwaitsServerKey()`, `ForeignCallbackServerAwaitsKey()`, the last also from the LowID
source check), `CServerList::RecoverServerKeyUDP()` brings that server's next status ping forward
(`ServerKeyRecovery::RecoveryLastPingedTime()`): to now, but not within a wait after its last one
(`RecoveryReaskWait()`). After one unanswered obfuscated ping, which may only have been lost, that
wait is 15 s, so a running rendezvous can still use the key. It doubles with each further one, up to
20 minutes (`UDPSERVSTATMINREASKTIME`). When the last obfuscated ping was answered, it is 20 minutes
at once.

A new public IP voids the key. `CheckForExpiredUDPKeys()` then sets the next ping to 20 minutes after
the last one, but recovery asks 15 s after it when something waits for the key: that ping asked for
the key of the earlier IP. Only earlier pings without an answer make the wait longer. A plain ping
that is still due after an unanswered obfuscated one keeps its time.

- The ping goes out as an ordinary status ping, obfuscated first. No other packet is sent and
  nothing is queued: the waiting sources are the queue, and their own retries send once the key
  exists. They, and a waiting `0x9F`, check for the key at most once per 30 s, since each check
  looks the server up in the list. A waiting reverse callback looks every second, as its rendezvous
  lasts only 60 s.
- It never pushes a ping later. It does nothing while an obfuscated ping still waits for its answer,
  when the server does not support UDP obfuscation, when our public IP is unknown (the ping would go
  plain), or when the server crypt layer is off.
- A server that still gives no key is asked again after the next wait, while something still needs
  its key.

**Dead servers.** An unanswered plain ping counts as a failure, and `ServerStats()` removes a server
after `DeadServerRetry` failures. In a round that recovery brought forward it does not count
(`CServer::IsKeyRecoveryPing()`), so recovery never brings a server that answers no UDP closer to
removal.

**A server with no status answer yet,** one just added or from a `server.met` with no UDP flags,
gets no `0x9A` (`OP_GLOBGETSOURCES`) while its status ping is due, and for at most 30 s after its
last ping (`AwaitsFirstServerStatus()`). Asked earlier, it answers with LowID sources that the
source check drops, and is asked about them again only after `UDPSERVERREASKTIME`, about 22 minutes.
A server whose next ping is hours away, as saved in `server.met`, is asked without waiting. A NAT
callback request for a LowID source found in that time counts as held back by the missing key, since
the same answer brings the key and the flag that the server takes it.

## Kad buddy rendezvous

A firewalled node with a Kad buddy can be reached through that buddy. The requester sends its `0xA0`
(`OP_RENDEZVOUS`) to the buddy inside an `OP_REASKCALLBACKUDP` (`0x94`), and the buddy forwards it
to the node it serves inside an `OP_REASKCALLBACKTCP` (`0x9A`).

```text
Requester              Buddy               Served node
   |                     |<----- 0x51 (UDP) ----|    refresh: outside port, transports
   |-- 0x94 [0xA0] ----->|--- 0x9A [0xA0] ----->|
   |<------ 0xAA --------|                      |    endpoint hint
   |<============ punches 0xA1 (UDP) ==========>|
   |<--------------- 0x11 (IPv6) ---------------|    only with IPv6 endpoints
   |---------------- QUIC or uTP dial --------->|
```

### Declared transports

A node declares its NAT-T transports in the 35th byte of its `0x51` (`KADEMLIA_FINDBUDDY_REQ`):
connect options with `0x80` for uTP and `0x40` for QUIC. A 34-byte `0x51` declares none. The `0x51`
and the hello declare exactly the transports the served side arms, from one helper
(`ServedNatTTransports()`): with `ENABLE_NAT_TRAVERSAL`, uTP while it is available, and QUIC when it
is built.

The requester declares its own in the connect options of the `0xA0`, or names one in the last byte
of its 7-byte tail: `1` uTP, `2` QUIC. eMuleAI sets the bits; eMuleQt sets none and names QUIC in
the tail. Up to v0.7.41 eMuleQt sends the tail only when it knows its public IPv4; without it the
request declares no transport, and the served node drops it. Since ModderMule/emule-qt#265 (v0.7.42)
it always sends the full tail, with zeros while it does not know its IPv4.

### What the buddy does

- **Check.** It drops the `0xA0` only when both peers declared transports and share none, and counts
  the drop in its relay summary. If either declared none, it forwards. No CAPS exchange is needed:
  those frames are sent between the two endpoints, never through the buddy. An eMuleAI buddy
  forwards without this check. Our drop only ends a rendezvous that would fail anyway: the requester
  gets a [failure frame](#failure-frame) from our buddy or, behind an eMuleAI buddy, from the served
  node.
- **Rebuild.** It writes each forwarded `0xA0` from the fields it parsed, after the requester's
  observed endpoint. It copies received bytes only for extension elements of a type it does not
  know. A tail whose address it cannot use goes out with a zero address and port, so its transport
  byte still reaches the served node; eMuleAI reads that byte whatever the address.
- **Slots.** A third of the buddy slots is kept for nodes that declared a transport.

### Extension block

`<type 1><len 1><value>` elements can follow the tail of a `0xA0` (ModderMule/emule-qt#265). eMuleAI
reads up to the tail, so it ignores the block. The same elements go the other way, from the served
node to a requester, after the 35 bytes of a refresh and the 56 bytes of a `0xAA`.

| Type | Name | Value | In |
| --- | --- | --- | --- |
| `0x01` | `kExtRequesterUdp6` | The requester's IPv6 UDP endpoint, `<ipv6 16><udp port 2 LE>` | `0xA0` |
| `0x02` | `kExtServedUdp6` | The served node's IPv6 UDP endpoint, the same form | `0x51` refresh, `0xAA` |
| `0x03` | `kExtReadsHintBlock` | Empty: the requester reads a block after a `0xAA`. It is for the buddy and goes no further | `0xA0` |

**Common rules.** The buddy carries a `0x01` or `0x02` only when the address is globally routable
and the port is not zero, and writes it first. Elements of any other type follow as received, so a
new one needs no buddy upgrade; whoever reads them must check them. An element that runs past the
end, or a lone byte at the end, voids the whole block.

**Towards the served node.** The buddy reads the first `0x01`, writes it as 18 bytes, and writes the
tail before it. A block over 256 bytes (`kMaxForwardedExtensionSize`) loses the unknown elements but
keeps its `0x01`.

**From the served node.**

- The node appends its block to its refresh, never to the `0x51` of a buddy search, which goes to
  strangers. It must put nothing there that not every requester may see.
- Behind a proxy, which carries no IPv6, it names no IPv6 endpoint, here or as `0x01` in its own
  `0xA0`: that would only show the address the proxy hides.
- The buddy keeps the block of the last refresh and appends it to a `0xAA` only for a requester
  whose `0xA0` had a `0x03`: a reader of exactly 56 bytes would drop the whole hint. It leaves the
  `0x02` out for a requester that sent no `0x01` of its own.
- The whole block, `0x02` included, may take 128 bytes (`kMaxServedBlockSize`); a longer one loses
  the elements the buddy does not know. That is less than towards the served node, since a hint goes
  over UDP to an address nobody verified.

### Endpoint hint

A requester asks for a hint with `0x20` (`CONNECT_OPT_NATT_ENDPOINT_HINT`) in the connect options of
its `0xA0`. Once the `0xA0` is forwarded, the buddy sends the requester `OP_NATT_ENDPOINT_HINT`
(`0xAA`), 56 bytes, then one `OP_HOLEPUNCH` (`0xA1`):

```text
<version 1><target hash 16><buddy ID 16><file hash 16><IPv4 4><UDP port 2><connect options 1>
```

- **Endpoint:** the served node's IPv4 with the UDP port its `0x51` or its last refresh came from. A
  NAT keeps that outside port for every destination; the hello's Kad port is the inside one, so it
  is only the fallback.
- **Options:** the node's crypt bits and the transports its `0x51` declared.
- **Obfuscation:** both packets are keyed with the requester's hash when its `0xA0` connect options
  have `0x01` and aMule has a key IP toward it. Otherwise they go plain, as eMuleAI and eMuleQt send
  theirs, and under "require obfuscation" they are not sent.
- **No hint goes out** without a file hash, when the forward was over budget, to a requester a
  rendezvous may not punch (`IsRendezvousPeerAllowed()`), or without a public address: eMuleAI drops
  any other. A LAN address goes out only where LAN IPs are not filtered.

aMule's buddy sends it in every build. What a requester does with it is under
[Requester](#requester).

### Refresh

A served node repeats its `0x51`, followed by its block, keyed with the buddy's receiver key
(ModderMule/emule-qt#281). Buddies that know no block read only the 35 bytes.

**The buddy** takes a repeat as a refresh when it comes from a node we serve, with its user hash and
from its IP. It updates the port, checks no slot or firewall rule, sends no `0x5A`
(`KADEMLIA_FINDBUDDY_RES`), and does not count it as a request. When a refresh moves the port or
changes the block within 3 s of a hint, the buddy sends that requester a second `0xAA` with both; a
later refresh moves the port for the next hint. Any other repeat takes the normal request path, so
an unkeyed one from a node we serve is refused as an address we already serve. Stock eMule, eMuleAI
and older aMule refuse every repeat from a node they serve and do not answer, so a refresh to them
changes nothing.

**aMule as a served node** sends one with every `OP_BUDDYPING` (every 10 min) and when its buddy
relays an `0xA0` it acts on, but never within 45 s of its last `0x51`, counting the one that found
the buddy. A buddy drops a third `0x51` from an address within a minute and counts the dropped one
too, so one every 30 s, the rate its count drains at, would leave no margin. eMuleQt uses the same
two triggers, and the same 45 s gap since ModderMule/emule-qt@e9ecf3fb (after v0.7.46). aMule keys
its refresh with the key the buddy's `0x5A` carried, and sends none without one; eMuleQt takes that
key first, then the one its routing table holds for the buddy.

### Under "require obfuscation"

A classic callback (`OP_CALLBACK`) from an older client carries the caller's address but not its
user hash, so only a plain dial can answer it. That is why stock eMule looks for no buddy then.
aMule does while it serves a NAT-T transport (`Kademlia::MaySearchBuddy()`): the `0xA0` names the
requester's user hash and crypt options, so the punch, the CAPS and the stream go obfuscated. Any
buddy forwards it, since stock eMule and aMule 2.3.3 copy a `0x94` after the buddy ID unchanged.

A classic callback stays refused (`CryptSettingsForbidDial()`), unless its
[crypt fields](#obfuscated-kad-buddy-callbacks) came or the caller is a client we already know at
that address with its crypt support. An offer from a node we could reach only plain is not taken;
the next offer is.

### Served node

The forwarded `0x9A` holds the requester's observed IPv4 and UDP port, then 16 zero bytes where a
reask has its file hash, then the `0xA0` and its request. aMule takes it only from its own Kad
buddy. A forward from any other peer is ignored, and so is one for an IPv6 requester (`0xFFFFFFFF`,
16 address bytes and the port, then the payload), whose rendezvous counts only in `received`, not as
a reask.

- **No reask.** A forwarded control payload is not answered as a reask, so the requester gets no
  `OP_FILENOTFOUND`. `0xA0` and `0xAD`
  ([Obfuscated Kad buddy callbacks](#obfuscated-kad-buddy-callbacks)) are handled. A `0xA0` that
  does not parse, or an unusable endpoint, is dropped as malformed. Any other opcode is logged and
  dropped, with no count.
- **Who dials.** The requester. The served node chooses no transport: it arms every one both sides
  declared and lets the requester pick. With none in common it drops the `0xA0`, even after the
  buddy's check, because an eMuleAI buddy forwards without it. An eMuleQt requester names only QUIC,
  so only a QUIC build serves it.
- **Endpoint.** It punches only the endpoint the buddy saw. When the source an eMuleAI buddy saw is
  not public, that buddy writes the requester's self-reported endpoint in its place (the `forwardIP`
  fallback in eMuleAI's `ClientUDPSocket.cpp`), and that is the one punched. The requester's own
  hint is parsed but never punched: it would help only a requester on the buddy's own network. A
  requester whose address is banned, filtered by the IP filter, or on the LAN while LAN addresses
  are filtered (the default) is ignored, and counted only in `received`.
- **Action.** It records the requester with `ExpectNatTPeer()` first, so it answers the requester's
  CAPS, then starts the [punch schedule](#punch-schedule-and-port-sweep), sweep included, on the Kad
  buddy path. A server login does not end that schedule. The user hash in the `0xA0` is passed on,
  but no server vouches for it: the requester's hello decides which client the stream is.
- **Limits.** A repeat to the same endpoint within 20 s joins the attempt in flight; eMuleQt sends
  the request up to three times, 5 s apart. A requester address may start one attempt every 5 s, and
  all requesters together 20 a minute, apart from the server paths' 20 actions. Its port sweeps
  spend a budget of their own too. The source a buddy relays can be forged, so the per-address limit
  alone would not stop a sender that forges a new one each time.
- **Statistics.** `buddy.own.rendezvous` counts what the buddy forwarded: `received`, `malformed`,
  `no_shared_transport`, `accepted`, and `connected` when the requester's verified hello completes
  it. The statistics tree alone also has `kad_buddies_own_rendezvous_ipv6_endpoint`, the forwarded
  `0xA0` whose `0x01` endpoint went ahead, and `kad_buddies_own_rendezvous_handoffs_sent`, each
  `0x11` frame sent. Each outcome is logged under Kad buddy.
- **Build.** The action needs `ENABLE_NAT_TRAVERSAL`. Without it the `0xA0` is still recognised and
  counted, and dropped as having no shared transport.

### IPv6 handoff

The `0x01` element of a forwarded `0xA0` is a second endpoint: the requester's IPv6 one. The served
node expects and punches it, and hands over its own IPv6 endpoint with a `0x11`
(`OP_NATT_FRAME_IPV6HANDOFF`) frame from its IPv6 socket. It never dials. The requester takes the
source of that frame as the target's IPv6 endpoint and dials it.

It needs a build with IPv6 and NAT traversal (`AMULE_NAT_IPV6_PUNCH`). A build without it neither
punches, expects nor sends the `0x11`, and the `0x01` stays parsed but unused.

**When it goes ahead** (`IPv6HandoffRefusalOf()`): a nonzero port, a global unscoped address, an
allowed peer, an IPv6 of our own to name, a transport both sides declared that runs over IPv6, and a
key for the frames when we require obfuscation. When obfuscation is required and the request gave no
key, the handoff is refused up front, with a log: the endpoint is not expected, punched or counted,
and no frame is owed that could only be dropped at send time.

**The payload,** as eMuleQt's `sendHandoff` writes it:

| Offset | Size | Field |
| --- | --- | --- |
| 0 | 1 | Version: `1` |
| 1 | 1 | Flags: `0x04` caps, `0x02` answer, `0x01` HasIPv6 |
| 2 | 4 | Our client id, little-endian |
| 6 | 16 | Our user hash: it names the sender, and eMuleQt matches it |
| 22 | 1 | Connect options: our crypt bits (`0x01` supported, `0x02` requested, `0x04` required) and the served transports that run over IPv6 (uTP `0x80`, QUIC `0x40`) |
| 23 | 2 | Our TCP listen port, little-endian |
| 25 | 16 | Our public IPv6, only with the HasIPv6 flag |

- **Answer flag:** always set in what we send, since eMuleQt reads a `0x11` as an answer. We read a
  frame with the flag on or off (eMuleQt sends its own off).
- **HasIPv6 flag:** set only with our IPv6, the `NatTSourceIPv6()` source the datagrams pin to.
- **Options:** the crypt bits are ours, as an aMule requester reads them (`IPv6HandoffOptions()`).
  eMuleQt reads only the QUIC bit of the transports, and only with the caps flag.

**Sending.** The first frame goes with the punch, then one every 2 s until the requester's verified
hello, the end of the punch window (`kExpectedEndpointTtlMs`, 30 s), or a second forwarded `0xA0`
for the endpoint, or for another endpoint in its /64, which replaces it. The endpoint's first punch
brings a frame at once, since its firewall can have dropped the ones before; later punches bring
none, as forged ones would aim our frames at an endpoint the requester chose. At most 8 endpoints
are owed frames; the oldest is dropped for a new one. Each frame is keyed with the requester's hash
when the request's crypt options take it, plain otherwise.

**Reading, as the requester.** A `0x11` is read only while the rendezvous we sent with our `0x01` is
pending and the frame names that target's hash. aMule parses it strictly, admits the source once per
window, expects the peer, and dials the source of the frame. An attempt binds only its first handoff
source, as eMuleQt's does; a frame from any other source is dropped.

- With the caps flag, the options byte's NAT-T bits are the target's transport list over IPv6. The
  dial takes only those (`IPv6HandoffTransports()`, `PeerNamesTransport()`). A list with none we run
  over IPv6, an empty one too, stops the dial before its client exists
  (`IPv6DialRefusal::PeerNamesNoTransport`).
- Without the flag (eMuleQt up to 0.8.9), the frame carries no transport list, and the declared
  transports and a CAPS answer decide, as for any dial.
- The byte's crypt bits are the target's crypt options.

### Requester

A firewalled aMule with Kad connected asks for a rendezvous when a source is a LowID Kad source with
a buddy (type 3 or 5, with the buddy's ID, IPv4 and port) and the server paths do not reach it. A
server confirms who both sides are; a buddy only relays what the requester says. A node that serves
no NAT-T transport does not ask.

**The request** is an `OP_REASKCALLBACKUDP` (`0x94`) to the source's buddy:

```text
<buddy ID 16><zero 16><0xA0 1><our hash 16><options 1><file hash 16><our IPv4 4><UDP port 2><hint 1>
[<0x01 1><size 1><our IPv6 16><UDP port 2 LE>]<0x03 1><0 1>
```

- **Buddy ID:** as eMule's requester sends it: `TAG_BUDDYHASH` read into a `CUInt128` and written as
  its `ToByteArray()`, the form eMule, eMuleAI and eMuleQt buddies compare with, and the one our
  plain reask through a buddy sends. It is never converted: every source that speaks the rendezvous
  publishes the eMule layout. Our own buddy matches either layout.
- **Options:** our Kad connect options, the NAT-T transports we serve (`0x80` uTP, `0x40` QUIC), and
  `0x20` (`CONNECT_OPT_NATT_ENDPOINT_HINT`).
- **Tail:** always written, with our public IPv4 or zeros while we do not know it, so the block can
  follow it. The hint is 2 (QUIC) when we serve QUIC, else 1 (uTP).
- **UDP port:** the one peers see us from (`ExternalUdpPortForPeers()`: Kad's verified port, else
  our server's view), else the configured one. When Kad's nodes saw different ports, our NAT maps a
  port per destination and we name the configured one, even if our server saw a port. eMuleAI
  punches and sweeps the endpoint we name as well as the one its buddy saw, so a configured port our
  NAT does not use makes it send last to the wrong port, which shuts us out behind a NAT that
  [admits only the last port it sent to](#order-of-the-steps).
- **Block:** the `0x01` element goes when we serve a transport that runs over IPv6. It names our
  bound port, as IPv6 is not translated. The empty `0x03` follows always.
- **Sending:** up to three times, 5 s apart, until the source punches back. It stays plain under
  "require obfuscation" too: the Kad record names the buddy's ID, not the user hash that would key
  it.

**Kad's outside port.** While Kad uses one, it sends a `0x60` (`KADEMLIA2_PING`) to a random contact
every minute. That holds the mapping of a NAT that drops a quiet one after 2 minutes, and the `0x61`
(`KADEMLIA2_PONG`) names the port the contact saw. Another port starts a new measurement, and Kad's
port counts only for 5 minutes after the last answer that confirmed it.

### Requester: punch and dial

**Expect, then punch.** aMule records the source's Kad endpoint (the IP the storer recorded and the
source's Kad UDP port) and user hash with `ExpectNatTPeer()`, so it answers the source's CAPS, then
punches it with the schedule and sweep, under a budget of its own. A Kad result for a source we
already know gives its Kad endpoint whenever it names the buddy we use: a new address for a source
that had none, or the address we already have, as a source from extended source exchange arrives
with. A result naming another buddy is kept as the candidate with its Kad endpoint, and a switch to
it takes both.

**Former endpoints.** A source that restarts publishes a new port, while nodes still hand out its
older records for hours, in any order. So the endpoint taken last can be stale, and our NAT then
drops a punch from the source's real port. The source keeps up to three endpoints that earlier
records named; a rendezvous expects and punches each of them too, and a punch from any of them is
the source's. Those at the source's address are [steps of its own schedule](#order-of-the-steps).

**Taking a hint.** A `0xAA` counts only from the buddy we sent the `0xA0` to, naming the buddy ID we
sent, the target and the file, with an endpoint we could punch.

- The hinted endpoint is punched at once and becomes the first fallback dial; the record's endpoint
  stays punched and comes next. A hint that names another endpoint moves it again. Once the target
  has punched, a hint changes nothing.
- The hint's `0x02` (`kExtServedUdp6`), the source's IPv6 endpoint, is expected and punched at once.
  That opens our own firewall, which has dropped the source's `0x11` until then, so the next one
  gets in; the dial stays the one the `0x11` starts. aMule punches at most two hinted IPv6 endpoints
  per attempt, the second after the source moved, and none once a `0x11` or an IPv4 punch came.

**Dial.** On the source's first punch aMule dials the endpoint the punch came from, as the
[server paths dial](#sender-behavior). Without a punch within 3 s it dials the source's endpoints
itself, as eMuleAI dials the Kad endpoint at once: the hinted one first, then the record's, then the
former ones, newest first, one every 5 s, each once, until a punch comes or the attempt ends. A hint
that arrives after the first of these dials is dialled at once. A punch from an endpoint one of
these dials reached is not dialled again; one from another endpoint is. Every dial carries the
source's hash and the crypt options of its Kad record, as the punches do
(`SKadRendezvousTarget::Peer()`), so a source that requires obfuscation accepts it and the uTP dial
is obfuscated from its SYN.

**End.** A verified hello from the source ends the attempt. Otherwise it ends after 45 s, and that
source is not asked this way again for 10 minutes. One attempt per source is in flight, and at most
32 at once. A source left in `DS_LOWTOLOWIP` is asked again from the download queue's tick, once its
cooldown is over or the cap leaves room, and only while no server path
[works on it](#lowid-to-lowid-rounds).

**A source without the rendezvous** (stock eMule, older aMule) reads the `0xA0` as a reask for a
zero file hash and answers `OP_FILENOTFOUND`. During an attempt that answer ends the attempt and is
not taken as a dead source: the source is kept, and never asked for a rendezvous again in this
session. A known source at exactly that endpoint is the target only when it has the attempt's user
hash; any other one, behind the same shared address, answers its own reask and is handled as before.

**Statistics.** `buddy.own.requested_rendezvous` counts `started`, `sent` (each `0x94`), `punched`,
`fallback_dials` (each dial without a punch, usually up to five per attempt; each further hint that
moves the endpoint adds one), and how attempts end: `connected`, `timed_out`, `no_rendezvous` or
`failed` (a [failure frame](#failure-frame)). Each step is logged under client UDP.

## Direct NAT-T path (Kad type 6)

A firewalled node whose UDP check has passed publishes a type 6 Kad source record
(`DirectCallback`). A requester that finds it asks for a direct UDP callback, sent to the source's
Kad endpoint:

```text
OP_DIRECTCALLBACKREQ (0x95): <tcp port 2><user hash 16><connect options 1>
```

Stock eMule answers with a TCP dial-back to the requester, which a firewalled requester cannot
accept. A NAT-T bit in the options byte says "punch and take my NAT-T stream instead": `0x40`
(QUIC), as eMuleQt sets it (its `docs/protocol/natt-rendezvous.md`, "Direct UDP"), or `0x80` (uTP),
read the same way. These are the bits our records declare in `TAG_ENCRYPTION`
([Availability and discovery](#availability-and-discovery)).

eMuleAI sets no NAT-T bit in this request: a firewalled eMuleAI dials a type 6 source directly, over
QUIC when the record declares it, else over uTP on its next attempt after its CAPS goes unanswered.

### Serving a direct request

- **Decision.** The request is a direct NAT-T request when we are firewalled with Kad running and
  its options byte shares a NAT-T bit with `ServedNatTTransports()`. `DecideDirectCallback()` in
  [`src/DirectNatTPolicy.h`](../src/DirectNatTPolicy.h) is asked only while we take direct callbacks
  at all. Any other request (no NAT-T bit, none we serve, or while we are not firewalled) gets the
  stock handling: the TCP dial-back, or ignored.
- **Limits,** in this order: one request per IP every 3 minutes
  (`CClientList::AllowCallbackRequest()`, the stock limit, which also stops a requester's repeats);
  the sender must be allowed as a rendezvous peer (not banned, not filtered by the IP filter, not on
  a filtered LAN); and all senders together may start 20 punch schedules a minute.
- **Action.** No TCP dial-back. aMule records the sender with `ExpectNatTPeer()` first, so it
  answers its CAPS and admits its stream, then starts the punch schedule on
  `RendezvousPath::DirectUdp`. The request came straight from the sender, so its source port is
  already the mapping the sender dials us from: the schedule sweeps no port (`SweepsPorts()`), so a
  forged request costs its victim only those punches. A server login does not end the schedule. The
  user hash in the request is the sender's claim; its hello decides which client the stream is. The
  sender dials: eMuleQt over QUIC 1 s after it has our endpoint, with or without a CAPS_ACK.
- **Connection route.** The sender's stream is reported as `answered_direct_udp_callback` (route
  `11`), with its uTP or QUIC transport, unless a NAT-T step of ours to the same peer is out: that
  step names it.
- **Statistics.** `natt.direct.served` counts `received` (a request that passed the stock limit and
  declared a NAT-T bit while we are firewalled), which ends as `no_shared_transport`, `accepted`, or
  ignored (a sender that is not allowed, or held back by the 20-a-minute limit), and `connected`
  when the sender's verified hello completes an accepted one. They travel in the Kad buddy EC tag
  (`EC_TAG_KAD_BUDDY_NATT_DIRECT_SERVED_*`), in `GET /api/v1/kad`, and in `/metrics` as
  `amule_natt_direct_served_total`.
- **Build.** The action needs `ENABLE_NAT_TRAVERSAL`, and its QUIC parts `AMULE_QUIC_TRANSPORT`.
  Without them a request that declares NAT-T bits is counted and gets the stock handling. The
  counters are reported in every build, and read zero without the transports.

### Sending a direct request

- **Keeping the source.** While we are firewalled, a type 6 record is kept only when it has the
  direct callback flag (`0x08`) and its connect options declare a NAT-T transport we serve
  (`KeepsType6WhileFirewalled()` in [`src/DirectNatTPolicy.h`](../src/DirectNatTPolicy.h)). The
  stock direct callback makes the source dial our TCP, which nothing reaches.
- **When.** Last in the steps of `StartLowToLowContact()`, and again from the `DS_LOWTOLOWIP` retry
  under the same `MayRetryKadRendezvous()` rule as the buddy rendezvous. A type 6 source has no
  buddy, so the two never apply to one source.
- **Request.** `0x95` in its stock layout to the source's Kad endpoint, obfuscated when the source
  takes obfuscated UDP. The options byte is our crypt bits and only the NAT-T transports both sides
  share (`DirectRequestOptions()`), so the source arms exactly what it reads there. Up to three
  requests go 2 s apart, as eMuleQt sends them.
- **Punch and dial.** Before the first request the source is expected and punched at its Kad
  endpoint and the former ones, as for the buddy rendezvous. aMule dials its first punch; without
  one, its Kad endpoint after 1 s, then the former ones 5 s apart. The dial follows the
  [transport order](#transport-order) and carries the source's hash and crypt options.
- **Attempts.** They are tracked with the buddy rendezvous requests (`CKadRendezvousRequests`): the
  same 32 slots, 45 s attempt, 10-minute cooldown after a timeout, and verified hello that completes
  it.
- **Route.** The source list reports the step as `EContactRouteReport::DirectNatT` ("a direct NAT-T
  request"; `direct_natt` in amuleapi). The connection it leads to has no route of its own: it reads
  as `DirectUdpCallback`, and its uTP or QUIC transport tells it from the stock TCP dial-back.
- **Statistics.** `natt.direct.requested` counts `started`, which ends as `connected`, `timed_out`
  or `failed` (a [failure frame](#failure-frame)), `sent` (each request), `punched` (the attempts
  the source punched back, counted on the first punch even when the 1 s dial already went to that
  endpoint) and `fallback_dials`. They travel in the Kad buddy EC tag
  (`EC_TAG_KAD_BUDDY_NATT_DIRECT_REQUESTED_*`), in `GET /api/v1/kad`, and in `/metrics` as
  `amule_natt_direct_requested_total` and `amule_natt_direct_requests_sent_total`.
- **A source that does not serve the request.** A stock eMule or an older aMule is never asked: its
  type 6 record declares no NAT-T bit, so it is dropped. eMuleAI 1.6 is asked: its records declare
  the bits, but its `0x95` handler does not act on them and dials our TCP port, which fails while we
  are firewalled. Our dial to its open UDP port after 1 s is what reaches it, once it is a uTP dial:
  eMuleAI ignores the QUIC one here.

## Obfuscated Kad buddy callbacks

The classic Kad buddy callback makes the target open a normal TCP connection to a requester that is
not firewalled. It carries the requester's address but not its user hash or crypt options, so the
target could not obfuscate that connection, and a peer that requires obfuscation could not use it.
aMule appends these fields. They are optional, so every mix of old and new requesters, buddies and
targets still makes the classic callback.

```text
Requester -> Buddy   KADEMLIA_CALLBACK_REQ 0x52 (UDP): <BuddyID 16><FileHash 16><TCPPort 2><zero 4><CryptOptions 1><UserHash 16><tail>
Buddy -> Target      OP_CALLBACK 0x99 (TCP):           <BuddyID 16><FileHash 16><RequesterIP 4><TCPPort 2><CryptOptions 1><UserHash 16><tail>
Requester -> Buddy   OP_REASKCALLBACKUDP 0x94 (UDP):   <BuddyID 16><zero 16><0xAD 1><UserHash 16><CryptOptions 1><FileHash 16><zero 4><TCPPort 2><tail>
Buddy -> Target      OP_REASKCALLBACKTCP 0x9A (TCP):   <RequesterIP 4><UDPPort 2><zero 16><0xAD 1><UserHash 16><CryptOptions 1><FileHash 16><zero 4><TCPPort 2><tail>
```

**Fields.** The user hash is the raw 16-byte MD4 hash, not in Kad's word order, and the crypt
options are the bits `OP_CALLBACKREQUESTED` carries. The 4-byte slot is written as zero and skipped
on read: an installed eMuleAI buddy reads it as an IP hint, and ignores a zero one. In the `0xAD`
(`OP_KADCALLBACK_CRYPT`) message the file hash is raw too, as in any reask. The TCP port is
little-endian.

**Tail.** `<type 1><length 1><value>` elements, at most 256 bytes. No element is defined yet, so we
send none, and a target never reads one in place of a fixed field.

**Requester.** It sends the 55-byte `0x52` to a source's buddy. The Kad search for a buddy whose
address we do not know (`CSearch::FINDSOURCE`) still sends the legacy 34-byte `0x52`, to up to 20
nodes near the buddy ID: most are not the buddy and need no user hash.

When we or the target (by its Kad record's crypt options) require obfuscation, it first sends the
`0xAD` reask to the same buddy. So through a buddy that rebuilds the `0x52` without the fields, they
usually reach the target before the `0x99`. An `OP_FILENOTFOUND` from the target's IPv4 (its Kad
record's address until its hello) in the next 30 s answers that reask, from a target without the
extension, and keeps the source (`KadCallbackCrypt::SentReasks`).

**Buddy.** Every hello sets `0x1000` (`MOD_MISCOPT_KADCALLBACK_CRYPT`) in `CT_MOD_MISCOPTIONS`. From
a `0x52` of 55 bytes or more it builds the extended `0x99` and copies the tail unread; a tail over
256 bytes is dropped and the fields are kept. A shorter `0x52`, a partial extension too, gives the
legacy 38-byte `0x99`. The relay budget counts the real size. A `0xAD` reask goes on as any
zero-hash control message does.

**Target.** What it does with a `0x99`; the first row that fits applies:

| The target | Action |
| --- | --- |
| has the fields, in the `0x99` or from a `0xAD` of the same requester (its IPv4 and TCP port as the buddy saw them) in the last 10 s | Dials with that hash and those crypt options, through the same guards as a server callback (`CClientList::AnswerCallback()`): a client known by that hash at that endpoint first, and a known client with another hash is not trusted with the crypt options |
| has no fields, but knows the requester at that endpoint with a valid hash, and can dial it under our crypt settings (an older one in our queue, for example) | Dials it with that hash, as before; a later `0xAD` acts as in the next row |
| has no fields and does not require obfuscation | Dials plain, and again with the hash if a `0xAD` arrives in the next 10 s and the plain dial did not connect |
| has no fields, requires obfuscation and knows no such client | Waits up to 3 s for the `0xAD`, and with no hash does not dial. Behind a buddy whose hello sets `0x1000` it does not wait, as that buddy would have relayed the fields |

A `0xAD` alone dials nothing, and one for a file we neither share nor download is dropped
(`KadCallbackCrypt::Pending`).

**Control messages.** A `0x9A` with a zero file hash carries a control message: the target reads the
opcode after the zero hash (`HandleForwardedControl()`). `0xA0` is a
[rendezvous](#kad-buddy-rendezvous) and `0xAD` these fields. Any other is logged and dropped.

## Failure frame

`0x04` (`OP_NATT_FRAME_FAILED`) under `0xB2` (`OP_UDPRESERVEDPROT2`) tells a requester that its
NAT-T request will not be served, so it stops waiting instead of running out its 45 s attempt. The
type is aMule's; we asked eMuleAI and eMuleQt to reserve `0x04` for it (eMuleAI/eMuleAI#191,
ModderMule/emule-qt#313). eMuleAI 1.6, eMuleQt and older aMule drop a frame type they do not know
(here `RP2_UNKNOWN_TYPE`), and only peers in a NAT-T request get one.

**Payload:** `<ID 16><reason 1>` (`BuildNatTFailure()` in
[`src/NatRendezvousProtocol.h`](../src/NatRendezvousProtocol.h)). The ID is the serving buddy ID in
a buddy's frame, and the sender's own user hash in the others. Surplus bytes are read past, so the
payload can grow; a shorter one or a zero ID is dropped.

| Reason | Meaning | Sent by, when | ID |
| ---: | --- | --- | --- |
| 1 | No shared NAT-T transport | A buddy, when both sides declared transports and share none | Buddy ID |
| 1 | | A served node, when a forwarded `0xA0` shares no transport with us | Our user hash |
| 2 | Refused for now | A buddy whose relay budget is spent | Buddy ID |
| 2 | | A served node, when the per-requester or global rendezvous limit holds it back | Our user hash |
| 2 | | A type 6 source, for a direct request over the global limit | Our user hash |
| 3 | The buddy serves no node with that ID now | A buddy that serves no node for the `0xA0`'s buddy ID, or whose node has no socket | Buddy ID |

A request dropped for another reason (a filtered address, a malformed request, a resend that joins
the rendezvous in flight) gets no frame.

**Sending** (`SendNatTFailure()`). It is keyed with the requester's user hash when its connect
options take obfuscation. A request's source can be forged, so at most one frame goes to an address
every 3 s, and a direct request gets one at most every 3 minutes per address, under the stock limit.
The frame is 19 bytes, 27 obfuscated: smaller than a rendezvous request. It goes only to an address
a rendezvous may punch (`IsRendezvousPeerAllowed()`): the IP filter and the ban list pass it, and it
is not loopback, nor LAN while LAN IPs are filtered. For a served node, its buddy named that
address, and nothing from it has reached us; a buddy checks the source of the request it drops.

**Taking** (`CKadRendezvousRequests::TakeFailure()`). It matches an attempt that is still waiting:
not punched, and within its 45 s. The frame must come from the buddy we sent the `0xA0` to, naming
the buddy ID we sent, or from the target's address, naming its user hash. The attempt ends as
`failed`, its punches stop, and the target cools down for 10 minutes, as after a timeout. Any other
failure frame is dropped, with one log line a minute.

**Reason 2.** Any reason but `2`, one it does not know too, ends the attempt. The limits behind
reason `2` free up as their windows move: one new rendezvous per requester address every 5 s, 20 a
minute in all, and the buddy's relay budget. So a buddy-path attempt goes on after a `2` until its
last request has gone out, and each request can try again. A direct attempt ends at once, since the
stock limit drops its resends.

**Delivery.** A buddy's or a type 6 source's frame goes to an endpoint the requester has just sent
to, so the requester's NAT lets it in. A served node's frame can arrive before the requester's
punches open its NAT and be lost; the attempt then times out.

**Build.** Every build sends it as a buddy and as a served node. A build with no NAT-T transport
answers each forwarded `0xA0` (`OP_RENDEZVOUS`) with reason `1`. Only a build with
`ENABLE_NAT_TRAVERSAL` acts on one.

## Statistics

The statistics tree shows, per session, how often the paths start a session and how much data such
sessions carry. The nodes travel in the tree like any other, so amulegui and amuleapi show them
without new EC tags; each has a stable `key`. A session is classified when its hello is processed,
on the main thread; the upload disk I/O thread only reads the result.

**NAT Traversal (Session)** (`nat_traversal`, under Diagnostics, English only), in builds with uTP,
QUIC or NAT traversal:

| Key | Counts | Build |
| --- | --- | --- |
| `natt_server_punch_attempts`, `natt_server_punch_successes` | The ed2k-server punch, its extension included | `ENABLE_NAT_TRAVERSAL` |
| `natt_callback_attempts`, `natt_callback_successes` | The NAT callback, the extension's 5 s fallback dial and the cross-server request | `ENABLE_NAT_TRAVERSAL` |
| `natt_direct_served_*`, `natt_direct_requested_*` | The [direct NAT-T path](#direct-nat-t-path-kad-type-6) | `ENABLE_NAT_TRAVERSAL` |
| `natt_utp_stream_moves` | Connected uTP streams that followed their peer to a new source port, once per move libutp accepted. A refused or rate-limited move, and the port a handshake settles on, are not counted | uTP |
| `natt_quic_connection_moves` | QUIC connections that [followed their peer to a new port](#a-quic-connection-follows-its-peer-to-a-new-port), once per move | QUIC |

- **An attempt** is each rendezvous we act on, counted once per peer: a `0x61`
  (`OP_LOWID_HOLEPUNCH_INFO`) we punch for, or a NAT callback we dial for a peer's request. For our
  own NAT callback request, same server or cross-server, the attempt is the request, and one over
  IPv6 is its own. On the target of a cross-server request it is the wake.
- **A success** is a stream to or from that peer, on either side, whose hello is processed within 60
  s (`NatPunch::RendezvousOutcomes`, at most 64 pending). A stream over IPv6 has no IPv4 to match,
  so it completes the rendezvous that named its hash.

**Data** nodes, payload per session:

| Node | Keys | Counts | Build |
| --- | --- | --- | --- |
| LowID to LowID Data (Session) | `upload_lowid_to_lowid_data`, `download_lowid_to_lowid_data` | Exchanged with a LowID peer while we are LowID on a server, which only NAT traversal or an IPv6 connection links | `ENABLE_NAT_TRAVERSAL` |
| NAT Traversal Data (Session) | `upload_nat_traversal_data`, `download_nat_traversal_data` | Exchanged over a connection that NAT traversal made, whatever the two IDs | `ENABLE_NAT_TRAVERSAL` |
| IPv6 Data (Session) | `upload_ipv6_data`, `download_ipv6_data` | Exchanged with a peer connected over IPv6 | `ENABLE_IPV6` |

NAT traversal made a connection when its
[connection route](EC_Protocol.md#connection-route-of-a-client) is a foreign-server NAT callback, a
server hole punch, a NAT callback, a NAT callback we answered, a Kad buddy rendezvous either way, or
a direct UDP callback over uTP or QUIC. A HighID peer that wakes our LowID through a cross-server
callback counts there, not as LowID to LowID.

**IPv6 (Session)** (`ipv6`, under Diagnostics, English only), in `ENABLE_IPV6` builds:

| Key | Counts |
| --- | --- |
| `ipv6_dials` | TCP dials to a peer's IPv6 address |
| `ipv6_dials_answered`, `ipv6_dials_unanswered` | How they ended: the hellos completed, or the connection closed first. The two may sum to less than the dials while some are in flight |
| `ipv6_inbound_hellos` | Inbound hellos over IPv6 from outside our /48, the proof that we are reachable |
| `ipv6_hellos_with_address` | Hellos whose `CT_MOD_IP_V6` tag aMule kept |
| `ipv6_server_sources_accepted`, `ipv6_server_sources_ignored` | The IPv6 sentinel source records from servers that aMule tried, or dropped as unusable or IP-filtered |

The Kad buddy rendezvous counts apart: `buddy.own.rendezvous` ([Served node](#served-node)) and
`buddy.own.requested_rendezvous` ([Requester](#requester)).

## Interoperability and tests

### Tested live

| Path | Result (up to December 2026) |
| --- | --- |
| QUIC dial | aMule, eMuleQt and eMuleAI 1.6 |
| [ed2k-server LowID hole punch](#ed2k-server-lowid-hole-punch) | On ed2k-rust, a public ed2k-server, and on public eNode-go servers: over QUIC, over uTP and with "require obfuscation" on both peers. On ed2k-rust with IPv4 UDP blocked between the peers, the same three over IPv6: the source's 54-byte `0x61` named the requester's IPv6 endpoint |
| [NAT callback](#nat-callback-eserver-1715) | On eMule Sunrise (`17.15 (lugdunum)`) the opt-in and the relay: the server handed an opted-in LowID requester a `DS_LOWTOLOWIP` source, and the forwarded callback arrived as `0x37` over TCP, not `0xA7` over UDP. This predates the current uTP code, which ran on 17.15 in the lab |
| [Cross-server NAT callback](#cross-server-nat-callback-ed2k-server-0986) | With the source on a public ed2k-server and the requester on a public eNode-go server: over QUIC, over uTP and with "require obfuscation" on both peers. With IPv4 UDP blocked, the same three [over IPv6](#cross-server-nat-callback-over-ipv6-ed2k-server-0992) |
| [Kad buddy rendezvous](#kad-buddy-rendezvous) | From a firewalled aMule source: aMule over QUIC, over uTP and with "require obfuscation", and eMuleQt 0.8.31 and eMuleAI 1.6.0 over QUIC. On a mobile network, eMuleAI also over uTP. Both follow aMule's QUIC Retry. From a firewalled eMuleAI source: aMule over QUIC. Between two aMule nodes, also through an eMuleQt buddy, and with IPv4 UDP blocked over IPv6, by the buddy's endpoint hint |
| [Direct NAT-T path](#direct-nat-t-path-kad-type-6) | aMule with aMule, with eMuleQt 0.8.31 and with eMuleAI 1.6.0, in both directions, see below |

**The direct path.** Every requester was firewalled, and every source had passed its UDP check:

| Requester | Type 6 source | Result |
| --- | --- | --- |
| aMule | aMule | over QUIC and over uTP |
| eMuleQt | aMule | over QUIC |
| eMuleAI | aMule | over QUIC. eMuleAI sends no `0x95`: aMule takes its dial by the [type 6 rule](#who-may-open-a-utp-or-quic-stream) |
| aMule | eMuleQt | over QUIC |
| aMule | eMuleAI | over uTP. eMuleAI's record and CAPS declare QUIC, but after a `0x95` it takes only uTP, so a dial that starts with QUIC connects about 10 s later (eMuleAI/eMuleAI#190) |

### Lab coverage

Two lab runs in December 2026, in builds with `ENABLE_COVERAGE`, took every contact route of
`TryToContact()` (on `087a7233c`) and every part of the NAT-T dial (on `e07d120df`, on the real
network on `753eedaa0`), each with its failure path:

- **in Docker with ed2k-server,** behind port-restricted, port-changing, full cone and symmetric
  NATs, against aMule master, aMule 3.2.0 and eMuleQt 0.8.9; over QUIC and over uTP, in builds
  without QUIC, without uTP and without NAT traversal, and with a side whose address moves during a
  transfer;
- **on a Kad of aMule nodes,** with a buddy, a LowID source, a type 6 source, and open and
  firewalled requesters, also with obfuscation required and with uTP first;
- **against fake servers, peers and Kad nodes** that send what no real peer sends on demand: the
  30-byte and 54-byte `0x61`, stray, malformed and conflicting frames, type 7 records, more requests
  than the limits let through, and a source known by two routes;
- **on the real network,** with a requester behind a home router and behind a phone's carrier NAT,
  and sources on a public host: the buddy rendezvous, the direct request and the hole punch of a
  public ed2k server, each over QUIC and over uTP. The carrier NAT changed the requester's UDP port,
  and every route that found its source connected.

Lab-only builds shortened waits, counted the Kad UDP check as passed (in a Kad of a few nodes it
never verifies) and turned Kad's LAN mode off. The lines no run reached cannot run, or need a
crafted peer or a library failure.

**Before 3.3.0** the paths ran again on `bec8e7091`, also with eMuleQt 0.8.31 on either side:

- **on ed2k-server 0.9.93, eNode-go 0.5.47 and JEmuleServer 1.7.11,** about 40 cases each: the hole
  punch and the cross-server callback behind port-keeping and symmetric NATs, over QUIC, over uTP
  and with obfuscation required, and the direct dial and the server callback over IPv4 and IPv6
  (JEmuleServer has no IPv6 server callback: the hole punch takes its place);
- **on eserver 17.15,** the NAT callback over QUIC and over uTP, also with the first request or the
  first reverse request lost;
- **on a private Kad,** the buddy rendezvous, its IPv6 handoff, the direct path, both callbacks over
  TCP and an aMule source with only an IPv6 route;
- **from the upload side,** when a slot frees for a queued peer: a dial, the server callback, the
  hole punch and the cross-server callback;
- **behind a phone's carrier NAT,** over IPv4 on `73f4d6476`, with the other side behind a home
  router or on a public host: the hole punch and the cross-server callback, with the source or the
  requester on the phone's network, also after almost four minutes without traffic; the buddy
  rendezvous in both directions; the direct path as the requester; and eMuleAI as the source. The
  carrier NAT changed each UDP port, but kept the new one for every destination.

Every case connected by its expected route but two. A HighID requester did not reach a source behind
a symmetric NAT [on another server](#cross-server-nat-callback-over-ipv6-ed2k-server-0992). That is
fixed, and ran again on the same three servers. eMuleQt as the requester does not connect when both
NATs are symmetric, since it asks another server over IPv4 only (ModderMule/emule-qt#363).

### What the runs showed

- **Our own address changes during a transfer.** Neither stream follows it. Each ended 75 s after
  the move: the QUIC connection by its idle timeout, the uTP stream by the
  [silent-stream rule](#silent-streams). The source stays, and the transfer goes on when aMule asks
  it again, at its next reask.
- **IPv6 behind a stateful firewall** that admits only an endpoint it sent to first. The served node
  punches first, and the requester's firewall drops those punches. The served node stops at the
  requester's first punch, just when that firewall would let its punches in, so the requester gets
  none. This is why a dial over IPv6 does not wait for the peer's punch.
- **eMuleAI and a requester that prefers uTP.** Through the Kad buddy, eMuleAI 1.6 as the source
  prepares QUIC when the requester names both transports, and then resets its uTP stream. aMule
  [goes on over QUIC](#utp-first) at once.
- **A direct callback** waits 45 s, but the socket opened for it times out after 40 s
  (`CONNECTION_TIMEOUT`) and usually ends the wait first, as in eMule 0.70b. A chat with that peer
  doubles that socket's timeout, and then the 45 s expiry ends the wait.

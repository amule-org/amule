#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT callback our server forwards makes its target dial the requester (DialNatCallbackPeer()).

Two LowID daemons log in to a fake ed2k-server that runs the NAT callback (TCP flag 0x1000 in a
24-byte OP_IDCHANGE) but not the hole punch, and lists each as the other's source. It answers the
status request, plain or obfuscated, with a UDP key and an obfuscation UDP port. Daemon a downloads
b's file, so it sends the server an obfuscated OP_NAT_CALLBACKREQUEST (0xA6) for b. The server
forwards it to b with a's endpoint as it saw it, and the requester's crypt options and user hash:

- tcp: as OP_NAT_CALLBACKREQUESTED (0x37) on b's server connection.
- udp: as OP_NAT_CALLBACKREQUESTED_UDP (0xA7), obfuscated with the server's UDP key.

b dials a over its preferred transport, QUIC, and sends its own 0xA6 back, which the server forwards
to a: the reverse callback. a takes b's dial, as one its own request invited, and the file arrives.
More cases, forwarded as in tcp:

- after_punch: the server also runs the hole punch, and refuses a's OP_LOWID_HOLEPUNCH_REQUEST. a
  goes on to the NAT callback.
- quic_to_utp: a UDP relay between the daemons drops QUIC, so b's dial goes on over uTP.
- utp_to_quic: b prefers uTP, and the relay drops uTP. b's dial goes on over QUIC once libutp gives
  up on its SYN, after about 21 s: a answers no CAPS from b, whose reverse callback it never got.

- require_quic, require_utp: both daemons require obfuscation, and dial over that transport.
- late_status: the server answers no obfuscated status request, only the plain one 20 s later. That
  first answer brings its flags and its UDP key, long after a found b. a must still ask.

With the relay the server does not forward the reverse callback, so only b dials.

a must report the NAT callback and b the answered one, over the transport that brought the stream.
"""
import contextlib
from pathlib import Path
import struct
import sys
import tempfile

from DaemonRunner import retry_port_collisions, wait_for
from Ed2kServer import (OP_LOWID_HOLEPUNCH_FAIL, OP_LOWID_HOLEPUNCH_REQUEST,
                        SRV_TCPFLG_LOWID_HOLEPUNCH)
from HostAddresses import private_address
from NatTObfuscatedRig import ObfuscatedLogin, write_server_met
from NatTRig import (LOWIDS, OBFUSCATED_PORT_OFFSET, QUIC, TRANSPORTS, UTP, NatCallbackServer, Node,
                     Relay, log_in, number, print_failure)

# The delivery of the forward, b's transports in the order it dials them, the NAT-T frames the relay
# drops, None without a relay, and whether the server refuses a hole punch first.
CASES = {
    'tcp': ('tcp', ['quic'], None, False),
    'udp': ('udp', ['quic'], None, False),
    'after_punch': ('tcp', ['quic'], None, True),
    'quic_to_utp': ('tcp', ['quic', 'utp'], {QUIC}, False),
    'utp_to_quic': ('tcp', ['utp', 'quic'], {UTP}, False),
    'require_quic': ('tcp', ['quic'], None, False),
    'require_utp': ('tcp', ['utp'], None, False),
    'late_status': ('tcp', ['quic'], None, False),
}
REQUIRE = {'Obfuscation': {'IsClientCryptLayerRequired': 1}}
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
NAT_CALLBACK, ANSWERED_NAT_CALLBACK = 8, 12
REFUSED = 1  # A reason of OP_LOWID_HOLEPUNCH_FAIL; aMule goes on after any.


class CallbackServer(NatCallbackServer):
    """With relay, forwards only a's requests and names the relay in them. With punch, offers the
    hole punch and refuses it."""

    def __init__(self, address, lowids, delivery, relay, punch):
        self.relay = relay
        self.late_status = False
        self.refused = []
        if punch:
            self.ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_LOWID_HOLEPUNCH
        super().__init__(address, lowids, delivery)

    def handle(self, session, opcode, body):
        if opcode == OP_LOWID_HOLEPUNCH_REQUEST:
            target = struct.unpack('<I', body[:4])[0]
            self.refused.append((session.lowid, target))
            session.send(OP_LOWID_HOLEPUNCH_FAIL, struct.pack('<IB', target, REFUSED))
        else:
            super().handle(session, opcode, body)

    def answer_status(self, sock, answer, sender):
        if not self.late_status or sock is self.status:
            super().answer_status(sock, answer, sender)

    def forward(self, target_id, requester_id, sender):
        if self.relay is not None:
            if requester_id != LOWIDS[0]:
                return
            sender = (sender[0], self.relay.port_for('b'))
        super().forward(target_id, requester_id, sender)


class ObfuscatedCallbackServer(ObfuscatedLogin, CallbackServer):
    """Takes the obfuscated logins that "require obfuscation" sends."""


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = [fields for fields in node.peer_clients(other)
             if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def lines_with(node, text):
    return [line for line in node.log().splitlines() if text in line]


def run(binary, case, timeout=120):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    delivery, transports, drop, punch = CASES[case]
    require = case.startswith('require')
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-nat-callback-') as directory, \
            contextlib.ExitStack() as stack:
        a, b = nodes = [Node(Path(directory) / name, address, 300_007, transports[0], 0,
                             REQUIRE if require else None) for name in ('a', 'b')]
        relay = None
        if drop:
            relay = Relay(address, drop, clear_utp=False)
            stack.callback(relay.close)
            relay.start({'a': (address, a.ports[2]), 'b': (address, b.ports[2])})
        lowids = dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True))
        server = (ObfuscatedCallbackServer if require else CallbackServer)(
            address, lowids, delivery, relay, punch)
        server.late_status = case == 'late_status'
        stack.callback(server.close)
        a_id, b_id = LOWIDS
        try:
            if require:
                for node in nodes:
                    write_server_met(node.root, address, server.port,
                                     server.port + OBFUSCATED_PORT_OFFSET)
            log_in(binary, nodes, server, address, stack, connect=not require)
            if relay is not None:
                relay.hashes = {'a': a.user_hash, 'b': b.user_hash}
            a.download(b)
            wait_for(a.proc, 'a to receive b\'s file', lambda: a.received(b), timeout)
            opcode = 'OP_NAT_CALLBACKREQUESTED' + ('_UDP' if delivery == 'udp' else '')
            result.update(
                forwards=list(server.forwards),
                requested=lines_with(a, f'OP_NAT_CALLBACKREQUEST for source {b_id} '),
                forwarded=[line for line in lines_with(b, f'{opcode}: ')
                           if f'requester ID {a_id}' in line],
                dialled=lines_with(
                    b, f'NAT-T dial to {address}:{relay.port_for("b") if relay else a.ports[2]} '),
                refused=server.refused,
            )
            assert (a_id, b_id) in result['forwards'], result
            assert result['requested'] and result['forwarded'], result
            dials = [line.rsplit(' ', 1)[-1].lower() for line in result['dialled']]
            assert dials == transports, result
            assert ((a_id, b_id) in server.refused) == punch, result
            for node, other, route in ((a, b, NAT_CALLBACK), (b, a, ANSWERED_NAT_CALLBACK)):
                expected = route | TRANSPORTS[transports[-1]] << 4
                wait_for(node.proc, lambda n=node, o=other, e=expected: (
                    f'{n.root.name} to report route {e:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other, e=expected: route_of(n, o) == e, 20)
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: {sys.argv[2]}: the target of the NAT callback dialled, and the file arrived')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT-T rendezvous dial goes on over the other transport when the first fails.

Two daemons log in to CrossedDialIntegrationTest's fake server in its one-way mode: b downloads a's
file, so only b dials. A UDP relay sits between them. The server names the relay to each daemon as
the other's endpoint, so every datagram between them passes the relay, which drops one transport.
Obfuscation is off, so the relay reads each NAT-T frame's type: 0xB2 (OP_UDPRESERVEDPROT2), then
0x00 (OP_NATT_FRAME_UTP), 0x01 (OP_NATT_FRAME_QUIC), 0x02 (OP_NATT_FRAME_CAPS) or 0x03
(OP_NATT_FRAME_CAPS_ACK).

Four cases:
- quic_to_utp: b prefers QUIC and the relay drops QUIC. b's handshake times out, then b dials uTP.
- utp_to_quic: b prefers uTP and the relay drops uTP. a's CAPS answer names uTP, so b waits until
  libutp gives up on its SYN, then dials QUIC.
- caps_moves_to_quic: as utp_to_quic, but the relay clears the uTP bit in a's CAPS answer. b drops
  its unanswered uTP dial and dials QUIC at once, and sends no uTP frame after that.
- utp_refused: b prefers uTP. The stream connects, and the relay answers b's first data with a reset, as
  eMuleAI does once it has prepared QUIC for the peer. b dials QUIC at once. A client on another
  address that claims a's hash is connected to b by then, and does not stop that.

In each, b dials each transport at most once, in the expected order, a accepts one stream over the
other transport, and the file arrives. Only in utp_refused did a accept a uTP stream too.

In a last case, prefers_utp, both daemons download, so both dial. a prefers QUIC and b uTP, and the
relay drops uTP. a's hello comes over QUIC, which does not end b's uTP dial, since b's user prefers
uTP: b keeps a client for the dial until libutp gives up on the SYN, and then dials nothing else.
"""
import contextlib
import socket
import struct
import sys
import tempfile
import time
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from Ed2kWire import hello, wait_packet
from HostAddresses import private_address
from NatTRig import (ACCEPTED, LOWIDS, NATT_FRAME, OBFUSCATION_OFF, QUIC, TRANSPORTS, UTP, Node,
                     PunchServer, Relay, log_in, number, print_failure)

CASES = {
    'quic_to_utp': {'prefer': 'quic', 'drop': {QUIC}, 'clear_utp': False, 'dials': ['QUIC', 'uTP']},
    'utp_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': False, 'dials': ['uTP', 'QUIC']},
    'caps_moves_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': True, 'dials': ['uTP', 'QUIC']},
    'utp_refused': {'prefer': 'utp', 'drop': set(), 'clear_utp': False, 'dials': ['uTP', 'QUIC']},
}
REFUSED = 'utp_refused'
PREFERS_UTP = 'prefers_utp'
# When libutp gives up on a SYN, and some margin.
SYN_GIVE_UP_S = 32
DIAL = 'NAT-T dial to '
MOVED = 'names QUIC but not uTP: dropping our uTP dial for QUIC'
# uTP packet types, in the high nibble of the first byte. The version is 1.
ST_DATA, ST_RESET = 0, 3


class RefusingRelay(Relay):
    """Lets b's uTP dial connect, then answers its first data with a reset. a sees none of that data."""

    def filter_frame(self, sender, data):
        data = super().filter_frame(sender, data)
        if data is None or data[:2] != bytes([NATT_FRAME, UTP]) or sender != 'b' or data[2] >> 4 != ST_DATA:
            return data
        connection, sequence = data[4:6], data[18:20]
        # The connection ID that b sends with, and an ACK of what it just sent.
        reset = data[:2] + bytes([ST_RESET << 4 | 1, 0]) + connection + bytes(12) + bytes(2) + sequence
        self.sockets['b'].sendto(reset, self.real['b'])
        return None


class RelayedPunchServer(PunchServer):
    """Names the relay to each daemon as the other's UDP endpoint."""

    def __init__(self, relay, ports, *args, **kwargs):
        self.relay = relay
        self.names = ports
        super().__init__(*args, **kwargs)

    def info(self, peer, recipient):
        body = bytearray(PunchServer.info(peer, recipient))
        # The peer's UDP port follows its IPv4 and TCP port.
        body[6:8] = self.relay.port_for(self.names[recipient.tcp_port]).to_bytes(2, 'little')
        return bytes(body)


def dials(node):
    """The transports node's NAT-T dials took, in order."""
    lines = node.log().splitlines()
    return [line.rsplit(' ', 1)[-1] for line in lines if DIAL in line]


def claim_hash(address, port, user_hash):
    """A LowID on loopback that says hello with this hash and stays connected."""
    conn = socket.create_connection((address, port), 10, ('127.0.0.1', 0))
    body = hello(b'other', None, 4662, user_hash=user_hash, lowid=0x1005)
    conn.sendall(struct.pack('<BIB', 0xE3, len(body) + 1, 0x01) + body)
    assert wait_packet(conn, 0x4C, 10) is not None, 'no OP_HELLOANSWER'
    return conn


def run(binary, case, timeout=120):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    setup = CASES[case]
    began = time.monotonic()
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-natt-fallback-') as directory, contextlib.ExitStack() as stack:
        nodes = [Node(Path(directory) / name, address, size, setup['prefer'], 0, OBFUSCATION_OFF)
                 for name, size in (('a', 300_007), ('b', 200_003))]
        a, b = nodes
        relay = (RefusingRelay if case == REFUSED else Relay)(address, setup['drop'], setup['clear_utp'])
        stack.callback(relay.close)
        relay.start({'a': (address, a.ports[2]), 'b': (address, b.ports[2])})
        server = RelayedPunchServer(relay, {a.ports[1]: 'a', b.ports[1]: 'b'}, address,
                                    dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)),
                                    one_way=True)
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
            if case == REFUSED:
                stack.enter_context(claim_hash(address, b.ports[1], server.sessions[LOWIDS[0]].hash))
            b.download(a)
            wait_for(b.proc, f'b to receive {a.files[0][0]}: dials {dials(b)}',
                     lambda: b.received(a), timeout)
            result['transfer_s'] = round(time.monotonic() - began, 2)
            expected = 'utp' if setup['dials'][-1] == 'uTP' else 'quic'
            wait_for(b.proc, f'b to hold a over {expected}',
                     lambda: any(number(f, 'EC_TAG_CLIENT_CONNECTED') == 1
                                 and (number(f, 'EC_TAG_CLIENT_CONNECTION_ROUTE') >> 4) & 3 == TRANSPORTS[expected]
                                 for f in b.peer_clients(a)), 20)
            log = b.log()
            result['dials'] = dials(b)
            result['accepted'] = {name: a.log().count(f'Accepted {label} stream from ')
                                  for name, label in ACCEPTED.items()}
            result['moved'] = log.count(MOVED)
            assert result['dials'] == setup['dials'], result
            # The refused uTP stream had connected.
            other = 'quic' if expected == 'utp' else 'utp'
            assert result['accepted'] == {expected: 1, other: int(case == REFUSED)}, result
            if setup['clear_utp']:
                assert result['moved'] == 1, result
                quic = relay.sent('b', QUIC)
                assert quic, result
                # One dial at a time: no uTP frame from b once its QUIC dial started.
                assert not [at for at in relay.sent('b', UTP) if at > quic[0]], result
                result['utp_to_quic_s'] = round(quic[0] - relay.sent('b', UTP)[0], 2)
                assert result['utp_to_quic_s'] < 5, result
            else:
                assert result['moved'] == 0, result
            if case == REFUSED:
                result['utp_to_quic_s'] = round(relay.sent('b', QUIC)[0] - relay.sent('b', UTP)[0], 2)
                assert result['utp_to_quic_s'] < 5, result
            if case == 'utp_to_quic':
                # QUIC waited for libutp to give up on the SYN.
                quic = relay.sent('b', QUIC)
                result['utp_to_quic_s'] = round(quic[0] - relay.sent('b', UTP)[0], 2)
                assert result['utp_to_quic_s'] > 15, result
        except BaseException:
            print_failure(result, nodes)
            raise
    result['total_s'] = round(time.monotonic() - began, 2)
    return result


def run_prefers_utp(binary, timeout=60):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {'case': PREFERS_UTP}
    with tempfile.TemporaryDirectory(prefix='amule-natt-prefers-') as directory, contextlib.ExitStack() as stack:
        nodes = [Node(Path(directory) / name, address, size, prefer, 0, OBFUSCATION_OFF)
                 for name, size, prefer in (('a', 300_007, 'quic'), ('b', 200_003, 'utp'))]
        a, b = nodes
        relay = Relay(address, {UTP}, False)
        stack.callback(relay.close)
        relay.start({'a': (address, a.ports[2]), 'b': (address, b.ports[2])})
        server = RelayedPunchServer(relay, {a.ports[1]: 'a', b.ports[1]: 'b'}, address,
                                    dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)))
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
            a.download(b)
            b.download(a)
            # Looked at as soon as b is connected: the dial lives only about 20 s.
            wait_for(b.proc, 'b to hold a over a stream', lambda: any(
                number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1 for fields in b.peer_clients(a)), timeout)
            # The source, connected over QUIC, and the dial.
            result['clients'] = len(b.peer_clients(a))
            assert result['clients'] == 2, result
            for node, other in ((a, b), (b, a)):
                wait_for(node.proc, f'{node.root.name} to receive its file: dials {dials(node)}',
                         lambda n=node, o=other: n.received(o), timeout)
            wait_for(b.proc, 'the uTP dial to end', lambda: len(b.peer_clients(a)) == 1, SYN_GIVE_UP_S)
            result['dials'] = {node.root.name: dials(node) for node in nodes}
            assert result['dials'] == {'a': ['QUIC'], 'b': ['uTP']}, result
            assert b.transport_to(a) == 'quic', result
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


def main():
    names = (*CASES, PREFERS_UTP)
    if len(sys.argv) != 3 or sys.argv[2] not in names:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(names)}')
    if sys.argv[2] == PREFERS_UTP:
        print(retry_port_collisions(run_prefers_utp, sys.argv[1]))
        print('PASS: a hello over QUIC left the dial of a user who prefers uTP alone')
        return
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the NAT-T dial went on over the other transport ({sys.argv[2]})')


if __name__ == '__main__':
    main()

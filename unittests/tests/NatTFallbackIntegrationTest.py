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

Three cases:
- quic_to_utp: b prefers QUIC and the relay drops QUIC. b's handshake times out, then b dials uTP.
- utp_to_quic: b prefers uTP and the relay drops uTP. a's CAPS answer names uTP, so b waits until
  libutp gives up on its SYN, then dials QUIC.
- caps_moves_to_quic: as utp_to_quic, but the relay clears the uTP bit in a's CAPS answer. b drops
  its unanswered uTP dial and dials QUIC at once, and sends no uTP frame after that.

In each, b dials each transport at most once, in the expected order, a accepts one stream over the
other transport, and the file arrives.
"""
import contextlib
import select
import socket
import sys
import tempfile
import threading
import time
from pathlib import Path

from AllSearchIntegrationTest import retry_port_collisions, wait_for
from CrossedDialIntegrationTest import (ACCEPTED, LOWIDS, TRANSPORTS, Node, PunchServer, log_in, number,
                                        print_failure, private_address)

NATT_FRAME = 0xB2
UTP, QUIC, CAPS, CAPS_ACK = 0x00, 0x01, 0x02, 0x03
# EAQC frame: "EAQC", version, then the options byte.
CAPS_MAGIC = b'EAQC'
CAPS_OPTIONS = 2 + 5
CAP_UTP = 0x80
CASES = {
    'quic_to_utp': {'prefer': 'quic', 'drop': {QUIC}, 'clear_utp': False, 'dials': ['QUIC', 'uTP']},
    'utp_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': False, 'dials': ['uTP', 'QUIC']},
    'caps_moves_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': True, 'dials': ['uTP', 'QUIC']},
}
DIAL = 'NAT-T dial to '
MOVED = 'names QUIC but not uTP: dropping our uTP dial for QUIC'
OBFUSCATION_OFF = {'Obfuscation': {'IsClientCryptLayerSupported': 0, 'IsCryptLayerRequested': 0,
                                   'IsClientCryptLayerRequired': 0}}


class Relay:
    """A UDP hop between two daemons. Each daemon talks to its own relay socket, which forwards to
    the other daemon from the other relay socket. NAT-T frames of a dropped type go nowhere."""

    def __init__(self, address, drop, clear_utp):
        self.drop = drop
        self.clear_utp = clear_utp
        self.sockets = {}
        self.real = {}
        for name in ('a', 'b'):
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.bind((address, 0))
            self.sockets[name] = sock
        # (time, sender, frame type) of every NAT-T frame forwarded or dropped.
        self.frames = []
        self.lock = threading.Lock()
        self.running = True

    def port_for(self, name):
        """The port the daemon called name sends to, to reach the other."""
        return self.sockets[name].getsockname()[1]

    def start(self, real):
        self.real = real
        threading.Thread(target=self.forward, daemon=True).start()

    def forward(self):
        other = {'a': 'b', 'b': 'a'}
        by_socket = {sock: name for name, sock in self.sockets.items()}
        while self.running:
            ready, _, _ = select.select(list(self.sockets.values()), [], [], 0.2)
            for sock in ready:
                try:
                    data, _ = sock.recvfrom(65535)
                except OSError:
                    continue
                sender = by_socket[sock]
                data = self.filter(sender, data)
                if data is not None:
                    with contextlib.suppress(OSError):
                        self.sockets[other[sender]].sendto(data, self.real[other[sender]])

    def filter(self, sender, data):
        if len(data) < 2 or data[0] != NATT_FRAME:
            return data
        frame = data[1]
        with self.lock:
            self.frames.append((time.monotonic(), sender, frame))
        if frame in self.drop:
            return None
        if (self.clear_utp and frame == CAPS_ACK and sender == 'a' and len(data) > CAPS_OPTIONS
                and data[2:6] == CAPS_MAGIC):
            data = bytearray(data)
            data[CAPS_OPTIONS] &= ~CAP_UTP & 0xff
            return bytes(data)
        return data

    def sent(self, sender, frame):
        """When sender sent frames of this type."""
        with self.lock:
            return [at for at, who, kind in self.frames if who == sender and kind == frame]

    def close(self):
        self.running = False
        for sock in self.sockets.values():
            sock.close()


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
        relay = Relay(address, setup['drop'], setup['clear_utp'])
        stack.callback(relay.close)
        relay.start({'a': (address, a.ports[2]), 'b': (address, b.ports[2])})
        server = RelayedPunchServer(relay, {a.ports[1]: 'a', b.ports[1]: 'b'}, address,
                                    dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)),
                                    one_way=True)
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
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
            assert result['accepted'] == {expected: 1, ('quic' if expected == 'utp' else 'utp'): 0}, result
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


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the NAT-T dial went on over the other transport ({sys.argv[2]})')


if __name__ == '__main__':
    main()

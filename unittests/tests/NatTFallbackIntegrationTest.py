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
import sys
import tempfile
import time
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from HostAddresses import private_address
from NatTRig import (ACCEPTED, LOWIDS, OBFUSCATION_OFF, QUIC, TRANSPORTS, UTP, Node, PunchServer,
                     Relay, log_in, number, print_failure)

CASES = {
    'quic_to_utp': {'prefer': 'quic', 'drop': {QUIC}, 'clear_utp': False, 'dials': ['QUIC', 'uTP']},
    'utp_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': False, 'dials': ['uTP', 'QUIC']},
    'caps_moves_to_quic': {'prefer': 'utp', 'drop': {UTP}, 'clear_utp': True, 'dials': ['uTP', 'QUIC']},
}
DIAL = 'NAT-T dial to '
MOVED = 'names QUIC but not uTP: dropping our uTP dial for QUIC'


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

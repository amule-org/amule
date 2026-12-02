#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A uTP SYN or QUIC Initial is answered only from an IP a rendezvous named, at any port.

A fake ed2k-server gives the daemon a LowID and the hole punch (0x20000). Before any rendezvous, a
uTP SYN (`0xB2 0x00`) and a QUIC Initial (`0xB2 0x01`) from the daemon's own private address and
from loopback get no answer. Then the server sends an OP_LOWID_HOLEPUNCH_INFO (0x61) naming a peer
at the private address. A new socket at that address, on another port, gets an ST_STATE for its
SYN and a Retry for its Initial; loopback still gets nothing.
"""
import contextlib
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from AllSearchIntegrationTest import retry_port_collisions
from CrossedDialIntegrationTest import Node, OP_LOWID_HOLEPUNCH_INFO, PunchServer
from KadSourceBuddyIdIntegrationTest import private_address
from NatTObfuscationIntegrationTest import LOWID, ObfuscatedPunchServer, Peer, log_in, write_server_met

NATT_FRAME = 0xB2
FRAME_UTP, FRAME_QUIC = 0x00, 0x01
UTP_SYN, UTP_STATE = 4, 2
STRANGER = '127.0.0.1'
# Each probe is sent a few times, as a real dialler resends it.
PROBE_SENDS, PROBE_INTERVAL = 3, 0.5
ANSWER_WAIT = 2.0


def utp_syn():
    # <type 4 << 4 | version 1><extension><connection id><timestamp><timestamp diff><window><seq><ack>
    return struct.pack('>BBHIIIHH', UTP_SYN << 4 | 1, 0, int.from_bytes(os.urandom(2), 'big'),
                       int(time.monotonic() * 1e6) & 0xFFFFFFFF, 0, 1 << 20, 1, 0)


def quic_initial():
    """1200 bytes the daemon's header check takes as an Initial: version 1, 8-byte IDs, no token."""
    header = bytes([0xC3]) + struct.pack('>I', 1) + bytes([8]) + os.urandom(8) + bytes([8]) + os.urandom(8) + b'\0'
    rest = 1200 - len(header) - 2
    return header + struct.pack('>H', 0x4000 | rest) + os.urandom(rest)


def answers(peer):
    """What the daemon sent back: 'utp' for an ST_STATE, 'quic' for a Retry."""
    seen = set()
    for _form, payload in peer.received:
        if not payload or len(payload) < 3 or payload[0] != NATT_FRAME:
            continue
        if payload[1] == FRAME_UTP and payload[2] >> 4 == UTP_STATE:
            seen.add('utp')
        elif payload[1] == FRAME_QUIC and payload[2] & 0xF0 == 0xF0:
            seen.add('quic')
    return seen


def probe(peer, address, port):
    for _ in range(PROBE_SENDS):
        peer.sock.sendto(bytes([NATT_FRAME, FRAME_UTP]) + utp_syn(), (address, port))
        peer.sock.sendto(bytes([NATT_FRAME, FRAME_QUIC]) + quic_initial(), (address, port))
        time.sleep(PROBE_INTERVAL)
    time.sleep(ANSWER_WAIT)
    return answers(peer)


def drive(binary, address):
    with tempfile.TemporaryDirectory(prefix='amule-natt-admission-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0)
        server = ObfuscatedPunchServer(address, {node.ports[1]: LOWID})
        stack.callback(server.close)
        write_server_met(node.root, address, server.port)
        named = Peer(address, 0x01)
        stack.callback(named.close)
        session = log_in(binary, node, server, stack)
        udp = node.ports[2]
        result = {}
        early = Peer(address, 0)
        stack.callback(early.close)
        stranger = Peer(STRANGER, 0)
        stack.callback(stranger.close)
        result['before, same address'] = probe(early, address, udp)
        result['before, loopback'] = probe(stranger, address, udp)
        session.send(OP_LOWID_HOLEPUNCH_INFO, PunchServer.info(named, session))
        time.sleep(1.0)
        other_port = Peer(address, 0)
        stack.callback(other_port.close)
        result['after, another port of the named IP'] = probe(other_port, address, udp)
        stranger.received.clear()
        result['after, loopback'] = probe(stranger, address, udp)
        expected = {
            'before, same address': set(),
            'before, loopback': set(),
            'after, another port of the named IP': {'utp', 'quic'},
            'after, loopback': set(),
        }
        if result != expected:
            print({k: sorted(v) for k, v in result.items()}, file=sys.stderr)
            print(node.log()[-6000:], file=sys.stderr)
            return False
        return True


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its peer')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address))
    print('PASS' if ok else 'FAIL')
    return ok


if __name__ == '__main__':
    if len(sys.argv) != 2:
        print(f'usage: {sys.argv[0]} <amuled>', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1]) else 1)

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A LowID downloads from a LowID source on another server, through that server's NAT callback.

Daemon a logs in to one fake server, daemon b to a second one, which a has in its list. The second
server announces the cross-server NAT callback (SRV_UDPFLG_FOREIGN_NAT_CALLBACK) and the wake
(SRV_TCPFLG_PUNCH_WAKE), and gives a its UDP key. a downloads b's file:

1. a's global source request gets b's LowID from b's server (OP_GLOBFOUNDSOURCES).
2. a asks that server for b with an OP_NAT_CALLBACKREQUEST whose requester ID is 0.
3. The server wakes b with an OP_NAT_CALLBACKREQUESTED that names a's endpoint, requester ID 0, and
   answers a with an OP_NAT_CALLBACKREQUESTED_UDP that names b's endpoint, crypt options and hash.
4. b punches a and waits. a punches b and dials it over the transport named after the daemon: utp or
   quic.

The file must arrive. a must report the foreign NAT callback and b the answered one, over that
transport.
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, string
from Ed2kObfuscation import encode_to_client
from Ed2kServer import OP_GETSOURCES, OP_GETSOURCES_OBFU, SRV_UDPFLG_UDPOBFUSCATION
from HostAddresses import private_address
from NatTRig import (LOWIDS, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST, OP_NAT_CALLBACKREQUESTED,
                     OP_NAT_CALLBACKREQUESTED_UDP, SERVER_UDP_KEY, TRANSPORTS, NatCallbackServer,
                     Node, PunchServer, log_in, number, print_failure)

OP_GLOBGETSOURCES2, OP_GLOBGETSOURCES, OP_GLOBFOUNDSOURCES = 0x94, 0x9A, 0x9B
SRV_TCPFLG_PUNCH_WAKE = 0x100000
SRV_UDPFLG_FOREIGN_NAT_CALLBACK = 0x100000
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
FOREIGN_NAT_CALLBACK, ANSWERED_NAT_CALLBACK = 6, 12


class HomeServer(PunchServer):
    """a's server: knows no source."""

    ID_FLAGS = 0

    def handle(self, session, opcode, body):
        if opcode not in (OP_GETSOURCES, OP_GETSOURCES_OBFU):
            super().handle(session, opcode, body)


class ForeignServer(NatCallbackServer):
    """b's server: lists b for every file, and runs the cross-server NAT callback for it."""

    ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_PUNCH_WAKE
    UDP_FLAGS = SRV_UDPFLG_UDPOBFUSCATION | SRV_UDPFLG_FOREIGN_NAT_CALLBACK

    def __init__(self, address, lowids):
        self.asked = []
        super().__init__(address, lowids, 'tcp')

    def received(self, form, payload, sender):
        opcode, body = payload[1], payload[2:]
        if payload[0] != OP_EDONKEYPROT:
            return
        if opcode in (OP_GLOBGETSOURCES, OP_GLOBGETSOURCES2) and len(body) >= 16:
            with self.lock:
                source = next(iter(self.sessions.values()))
            answer = (bytes([OP_EDONKEYPROT, OP_GLOBFOUNDSOURCES]) + body[:16] + b'\x01'
                      + struct.pack('<IH', source.lowid, source.tcp_port))
            if form == 'obfuscated':
                self.obfuscated.sendto(encode_to_client(answer, SERVER_UDP_KEY), sender)
            else:
                self.status.sendto(answer, sender)
        elif opcode == OP_NAT_CALLBACKREQUEST and form == 'obfuscated' and len(body) >= 9:
            self.wake(*struct.unpack_from('<IIB', body), body[9:25], sender)

    def wake(self, target_id, requester_id, crypt, requester_hash, sender):
        self.asked.append((target_id, requester_id))
        target = self.sessions.get(target_id)
        if requester_id != 0 or target is None:
            return
        target.send(OP_NAT_CALLBACKREQUESTED, socket.inet_aton(sender[0]) + struct.pack(
            '<HIB', sender[1], 0, crypt) + requester_hash)
        answer = (bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUESTED_UDP])
                  + socket.inet_aton(target.ip)
                  + struct.pack('<HIB', target.udp_port, target_id, target.crypt) + target.hash)
        self.obfuscated.sendto(encode_to_client(answer, SERVER_UDP_KEY), sender)


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = [fields for fields in node.peer_clients(other)
             if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def run(binary, transport, timeout=150):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {}
    with tempfile.TemporaryDirectory(prefix='amule-foreign-callback-') as directory, \
            contextlib.ExitStack() as stack:
        a, b = nodes = [Node(Path(directory) / name, address, 300_007, transport, 0)
                        for name in ('a', 'b')]
        home = HomeServer(address, {a.ports[1]: LOWIDS[0]})
        stack.callback(home.close)
        foreign = ForeignServer(address, {b.ports[1]: LOWIDS[1]})
        stack.callback(foreign.close)
        try:
            log_in(binary, [b], foreign, address, stack)
            log_in(binary, [a], home, address, stack)
            # The hole punch request that would name b's UDP port never comes.
            foreign.sessions[LOWIDS[1]].udp_port = b.ports[2]
            assert a.ec.call(C['EC_OP_SERVER_ADD'], [string(
                C['EC_TAG_SERVER_ADDRESS'], f'{address}:{foreign.port}')])[0] == C['EC_OP_NOOP']
            a.download(b)
            wait_for(a.proc, "a to receive b's file", lambda: a.received(b), timeout)
            result['asked'] = foreign.asked
            assert (LOWIDS[1], 0) in foreign.asked, result
            for node, other, route in ((a, b, FOREIGN_NAT_CALLBACK), (b, a, ANSWERED_NAT_CALLBACK)):
                expected = route | TRANSPORTS[transport] << 4
                wait_for(node.proc, lambda n=node, o=other, e=expected: (
                    f'{n.root.name} to report route {e:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other, e=expected: route_of(n, o) == e, 20)
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in TRANSPORTS:
        sys.exit(f'usage: {sys.argv[0]} AMULED utp|quic')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print('PASS: the other server woke the source, the downloader dialled it, and the file arrived')

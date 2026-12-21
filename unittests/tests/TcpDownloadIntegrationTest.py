#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A HighID downloads a file from another daemon over TCP, plain or obfuscated.

A fake server logs both daemons in with the HighID of their address on this host. It answers the
downloader's source request with the seeder, its crypt options and its user hash, as ed2k-server
does. The downloader then dials the seeder. The server.met lists the server as taking obfuscated
logins, as "require" connects to no other server. The argument after the daemon picks the case:
- plain: neither daemon supports the crypt layer.
- obfuscated: both support and request it, the defaults.
- required: both require it, and the seeder refuses a plain hello.
- mismatch: the downloader requires it and the seeder does not support it, so the downloader drops
  the source and never dials.
"""
from contextlib import ExitStack
import socket
import struct
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, running_daemon, wait_for
from Ed2kObfuscation import ServerStream
from Ed2kPeer import refused
from Ed2kServer import (OP_FOUNDSOURCES, OP_FOUNDSOURCES_OBFU, OP_GETSOURCES, OP_GETSOURCES_OBFU,
                        SRV_TCPFLG_TCPOBFUSCATION, FakeServer)
from HostAddresses import local_ipv4
from NatTObfuscatedRig import write_server_met
from NatTRig import OP_EDONKEYPROT, Node, number, print_failure
from SharedFiles import wait_shared

# Obfuscation settings of the seeder and the downloader.
CASES = {
    'plain': ({'IsClientCryptLayerSupported': 0}, {'IsClientCryptLayerSupported': 0}),
    'obfuscated': ({}, {}),
    'required': ({'IsClientCryptLayerRequired': 1}, {'IsClientCryptLayerRequired': 1}),
    'mismatch': ({'IsClientCryptLayerSupported': 0}, {'IsClientCryptLayerRequired': 1}),
}
# EC_TAG_CLIENT_OBFUSCATION_STATUS: OBST_ENABLED, OBST_DISABLED.
OBFUSCATED, CRYPT_DISABLED = 1, 4
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport above it.
DIAL, INBOUND, TCP = 1, 2, 0
SIZE = 1 << 20


class SourceServer(FakeServer):
    """Logs each daemon in with the HighID of address, and gives each the other as the source."""

    def __init__(self, address):
        self.by_port = {}
        super().__init__(address, client_id=int.from_bytes(socket.inet_aton(address), 'little'),
                         tcp_flags=SRV_TCPFLG_TCPOBFUSCATION, backlog=2)

    def serve(self, peer):
        # A plain login starts with the protocol byte, which an obfuscated handshake never sends.
        try:
            first = peer.recv(1, socket.MSG_PEEK)
        except OSError:
            return
        if first and first[0] != OP_EDONKEYPROT:
            try:
                peer = ServerStream.accept(peer)
            except (EOFError, OSError):
                return
        super().serve(peer)

    def log_in(self, peer, body):
        # Both daemons have the same HighID, so their TCP port tells them apart.
        session = super().log_in(peer, body)
        with self.lock:
            self.by_port[session.tcp_port] = session
        return session

    def handle(self, session, opcode, body):
        if opcode not in (OP_GETSOURCES, OP_GETSOURCES_OBFU):
            super().handle(session, opcode, body)
            return
        with self.lock:
            other = next(s for s in self.by_port.values() if s is not session)
        if opcode == OP_GETSOURCES_OBFU:
            # The crypt options, with 0x80 for the user hash after them.
            session.send(OP_FOUNDSOURCES_OBFU, body[:16] + b'\x01' + struct.pack(
                '<IHB', other.lowid, other.tcp_port, other.crypt | 0x80) + other.hash)
        else:
            session.send(OP_FOUNDSOURCES,
                         body[:16] + b'\x01' + struct.pack('<IH', other.lowid, other.tcp_port))


def log_in(binary, nodes, server, address, stack):
    """Starts the daemons, which log in to the server of their server.met, and waits until they
    share their files."""
    for node in nodes:
        write_server_met(node.root, address, server.port)
        node.proc, node.ec = stack.enter_context(running_daemon(binary, node.root, node.ports))
    assert server.wait_login(30, logins=len(nodes)), 'the daemons did not both log in'
    for node in nodes:
        node.hashes = wait_shared(node.proc, node.ec, [name for name, _ in node.files], 60)
    for node in nodes:
        node.user_hash = server.by_port[node.ports[1]].hash


def check_connection(node, other, route, obfuscation):
    """node's client for other: one, on a TCP connection over route, with this obfuscation."""
    found = node.peer_clients(other)
    assert len(found) == 1, f'{node.root.name} lists {len(found)} clients for {other.root.name}'
    packed = number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
    assert packed & 0x0F == route and (packed >> 4) & 3 == TCP and not packed & 0xC0, (
        f'{node.root.name}: route {packed:#x}, expected route {route} over TCP on IPv4')
    status = number(found[0], 'EC_TAG_CLIENT_OBFUSCATION_STATUS')
    assert status == obfuscation, (
        f'{node.root.name}: obfuscation status {status}, expected {obfuscation}')


def run(binary, case):
    address = local_ipv4()
    seeder_crypt, downloader_crypt = CASES[case]
    with tempfile.TemporaryDirectory(prefix='amule-tcp-download-') as directory, ExitStack() as stack:
        root = Path(directory)
        debug = {'Debug': {'Cat_DownloadQueue': 1}}
        seeder = Node(root / 'seeder', address, SIZE, None, 0,
                      sections={'Obfuscation': seeder_crypt, **debug})
        downloader = Node(root / 'downloader', address, SIZE, None, 0,
                          sections={'Obfuscation': downloader_crypt, **debug})
        nodes = (seeder, downloader)
        server = stack.enter_context(SourceServer(address))
        try:
            log_in(binary, nodes, server, address, stack)
            downloader.download(seeder)
            name = seeder.files[0][0]
            if case == 'mismatch':
                dropped = (f'Dropped source {address}:{seeder.ports[1]} of \'{name}\': '
                           'encryption settings do not match')
                wait_for(downloader.proc, 'the dropped source', lambda: dropped in downloader.log(), 60)
                assert not seeder.peer_clients(downloader), 'the downloader dialled the seeder'
                print('mismatch: the downloader dropped a source that cannot obfuscate')
                return
            wait_for(downloader.proc, f'{name} downloaded', lambda: downloader.received(seeder), 120)
            obfuscation = CRYPT_DISABLED if case == 'plain' else OBFUSCATED
            check_connection(downloader, seeder, DIAL, obfuscation)
            check_connection(seeder, downloader, INBOUND, obfuscation)
            plain_refused = refused(address, seeder.ports[1])
            assert plain_refused == (case == 'required'), (
                f'a plain hello was {"refused" if plain_refused else "answered"}')
        except BaseException:
            print_failure(case, nodes)
            raise
    print(f'{case}: the download went over TCP from our dial, with the expected obfuscation')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

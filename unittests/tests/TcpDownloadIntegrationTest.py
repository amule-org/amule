#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A daemon downloads a file from another over TCP, plain, obfuscated, as a LowID with the same public IP, or on IPv6.

A fake server logs both daemons in with the HighID of their address on this host, except the
downloader in shared_ip. It answers the downloader's source request with the seeder, its crypt options
and its user hash, as ed2k-server does. The downloader then dials the seeder. The server.met lists the
server as taking obfuscated logins, as "require" connects to no other server. The argument after the
daemon picks the case:
- plain: neither daemon supports the crypt layer.
- obfuscated: both support and request it, the defaults.
- required: both require it, and the seeder refuses a plain hello.
- mismatch: the downloader requires it and the seeder does not support it, so the downloader drops
  the source and never dials.
- shared_ip: the downloader has a LowID behind the seeder's public IP. It dials the seeder, whose port
  is another, and ignores the record with its own port.
- ipv6: both daemons take ::1 as their IPv6 (AMULE_TEST_LOOPBACK_IPV6) and send it at login. The
  server lists the seeder by its IPv6 alone, so the downloader dials it over TCP6.
"""
from contextlib import ExitStack
import socket
import struct
import sys
import tempfile
from pathlib import Path

from DaemonConfig import daemon_env
from DaemonRunner import retry_port_collisions, running_daemon, wait_for
from Ed2kObfuscation import ServerStream
from Ed2kPeer import refused
from Ed2kServer import (OP_FOUNDSOURCES, OP_FOUNDSOURCES_OBFU, OP_GETSOURCES, OP_GETSOURCES_OBFU,
                        OP_IDCHANGE, SRV_TCPFLG_TCPOBFUSCATION, FakeServer, Session)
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
    'shared_ip': ({}, {}),
    'ipv6': ({}, {}),
}
# EC_TAG_CLIENT_OBFUSCATION_STATUS: OBST_ENABLED, OBST_DISABLED.
OBFUSCATED, CRYPT_DISABLED = 1, 4
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport above it.
DIAL, INBOUND, TCP = 1, 2, 0
IPV6_ROUTE = 0x40
# A source record with this ID carries an IPv6 address after its other fields.
IPV6_SENTINEL = 0xFFFFFFFF
LOW_ID = 0x101
SIZE = 1 << 20


class SourceServer(FakeServer):
    """Logs each daemon in with the HighID of address, and gives each the other as the source: by
    that HighID, or by ::1 alone when ipv6. The daemon on lowid_port gets a LowID and address as its
    public IP instead, and its own endpoint as one more source."""

    def __init__(self, address, ipv6, lowid_port=None):
        self.by_port = {}
        self.ipv6 = ipv6
        self.lowid_port = lowid_port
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
        # Both daemons have the same IP, so their TCP port tells them apart.
        session = Session(peer, LOW_ID, body)
        if session.tcp_port == self.lowid_port:
            # ID, flags, aux port, reported IP.
            session.send(OP_IDCHANGE, struct.pack(
                '<4I', LOW_ID, SRV_TCPFLG_TCPOBFUSCATION, 0, self.client_id))
            self.add_session(session)
        else:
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
        source_id = IPV6_SENTINEL if self.ipv6 else other.lowid
        own = struct.pack('<IH', self.client_id, session.tcp_port)
        if opcode == OP_GETSOURCES_OBFU:
            own += b'\0'  # No crypt options and no user hash.
            # The crypt options, with 0x80 for the user hash after them.
            record = struct.pack('<IHB', source_id, other.tcp_port, other.crypt | 0x80) + other.hash
            reply = OP_FOUNDSOURCES_OBFU
        else:
            record = struct.pack('<IH', source_id, other.tcp_port)
            reply = OP_FOUNDSOURCES
        if self.ipv6:
            record += socket.inet_pton(socket.AF_INET6, '::1')
        records = [own, record] if session.tcp_port == self.lowid_port else [record]
        session.send(reply, body[:16] + bytes([len(records)]) + b''.join(records))


def log_in(binary, nodes, server, address, stack, env):
    """Starts the daemons, which log in to the server of their server.met, and waits until they
    share their files. env adds variables to each daemon's environment."""
    for node in nodes:
        write_server_met(node.root, address, server.port)
        node.proc, node.ec = stack.enter_context(running_daemon(
            binary, node.root, node.ports, env=daemon_env(node.root, **env)))
    assert server.wait_login(30, logins=len(nodes)), 'the daemons did not both log in'
    for node in nodes:
        node.hashes = wait_shared(node.proc, node.ec, [name for name, _ in node.files], 60)
    for node in nodes:
        node.user_hash = server.by_port[node.ports[1]].hash


def check_connection(node, other, route, obfuscation, ipv6):
    """node's client for other: one, on a TCP connection over route, with this obfuscation."""
    found = node.peer_clients(other)
    assert len(found) == 1, f'{node.root.name} lists {len(found)} clients for {other.root.name}'
    packed = number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
    family = IPV6_ROUTE if ipv6 else 0
    assert packed & 0x0F == route and (packed >> 4) & 3 == TCP and packed & 0xC0 == family, (
        f'{node.root.name}: route {packed:#x}, expected route {route} over TCP on '
        f'{"IPv6" if ipv6 else "IPv4"}')
    status = number(found[0], 'EC_TAG_CLIENT_OBFUSCATION_STATUS')
    assert status == obfuscation, (
        f'{node.root.name}: obfuscation status {status}, expected {obfuscation}')


def run(binary, case):
    address = local_ipv4()
    seeder_crypt, downloader_crypt = CASES[case]
    ipv6 = case == 'ipv6'
    # On IPv6 each daemon listens on [::], takes ::1 as its IPv6, and advertises it without the
    # reachability proof, which needs a peer outside its /48.
    bind, emule, env = (('', {'AdvertiseIPv6Mode': 1}, {'AMULE_TEST_LOOPBACK_IPV6': '1'}) if ipv6
                        else (address, {}, {}))
    with tempfile.TemporaryDirectory(prefix='amule-tcp-download-') as directory, ExitStack() as stack:
        root = Path(directory)
        debug = {'Debug': {'Cat_DownloadQueue': 1, 'Cat_PartFiles': 1}}
        seeder = Node(root / 'seeder', bind, SIZE, None, 0,
                      sections={'Obfuscation': seeder_crypt, **debug}, **emule)
        downloader = Node(root / 'downloader', bind, SIZE, None, 0,
                          sections={'Obfuscation': downloader_crypt, **debug}, **emule)
        nodes = (seeder, downloader)
        server = stack.enter_context(SourceServer(
            address, ipv6, downloader.ports[1] if case == 'shared_ip' else None))
        try:
            log_in(binary, nodes, server, address, stack, env)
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
            check_connection(downloader, seeder, DIAL, obfuscation, ipv6)
            check_connection(seeder, downloader, INBOUND, obfuscation, ipv6)
            if case == 'shared_ip':
                ignored = f'Ignored source {address}:{downloader.ports[1]}'
                assert ignored in downloader.log(), 'the downloader took itself as a source'
            plain_refused = refused(address, seeder.ports[1])
            assert plain_refused == (case == 'required'), (
                f'a plain hello was {"refused" if plain_refused else "answered"}')
        except BaseException:
            print_failure(case, nodes)
            raise
    family = 'IPv6' if ipv6 else 'IPv4'
    print(f'{case}: the download went over TCP on {family} from our dial, with the expected '
          'obfuscation')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

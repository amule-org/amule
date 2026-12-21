#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two LowID daemons that their server punches to each other over IPv6 download over it.

Both daemons take ::1 as their IPv6 (AMULE_TEST_LOOPBACK_IPV6) and advertise none, as a firewalled
host. They log in to CrossedDialIntegrationTest's fake server in its one-way mode: b downloads a's
file, so only b asks for the punch (OP_LOWID_HOLEPUNCH_REQUEST). The server answers each daemon with
a 54-byte OP_LOWID_HOLEPUNCH_INFO. a punches b over IPv6, and b dials a over IPv6 with its preferred
transport. The argument after the daemon picks the case:
- utp, quic: the frame names the other daemon by its IPv6 endpoint alone. The IPv4 address and
  ports are zero, as the server writes them for an IPv6-only pair, and b dials IPv6 at once.
- utp_fallback, quic_fallback: the frame also names an IPv4 endpoint, with a UDP port where
  nothing answers. b dials that first, and IPv6 when it brings no stream.
- utp_require, quic_require: as utp and quic, and both daemons require obfuscation, so neither
  dials or goes on in the clear.

The file must arrive, and both daemons must report the server hole punch over that transport on
IPv6.
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from DaemonRunner import retry_port_collisions, wait_for
from HostAddresses import DEAD_PORT, local_ipv4
from NatTObfuscatedRig import ObfuscatedLogin, write_server_met
from NatTRig import LOWIDS, TRANSPORTS, Node, PunchServer, log_in, number, print_failure

# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
SERVER_HOLE_PUNCH = 7
IPV6_ROUTE = 0x40
# b's log line when the IPv4 dial brought no stream.
FALLBACK_LOG = 'No stream from the IPv4 dial of OP_LOWID_HOLEPUNCH_INFO'
CASES = [transport + suffix for transport in TRANSPORTS for suffix in ('', '_fallback', '_require')]
EMULE = {'AdvertiseIPv6Mode': 2}
REQUIRE = {'Obfuscation': {'IsClientCryptLayerRequired': 1}}
ENV = {'AMULE_TEST_LOOPBACK_IPV6': '1'}


class IPv6PunchServer(PunchServer):
    """Names each daemon to the other by its IPv6 endpoint; with dead_ipv4, by an IPv4 one too."""

    def __init__(self, address, lowids, dead_ipv4):
        self.dead_ipv4 = dead_ipv4
        super().__init__(address, lowids, one_way=True)

    def info(self, peer, recipient):
        # The 36-byte frame with another IPv4 endpoint for the peer, then its IPv6 endpoint.
        ipv4 = (socket.inet_aton(peer.ip) + struct.pack('<HH', peer.tcp_port, DEAD_PORT)
                if self.dead_ipv4 else bytes(8))
        return (ipv4 + PunchServer.info(peer, recipient)[8:]
                + socket.inet_pton(socket.AF_INET6, '::1') + struct.pack('<H', peer.udp_port))


class ObfuscatedIPv6PunchServer(ObfuscatedLogin, IPv6PunchServer):
    """Takes the obfuscated logins that "require obfuscation" sends."""


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = node.peer_clients(other)
    if len(found) != 1 or number(found[0], 'EC_TAG_CLIENT_CONNECTED') != 1:
        return None
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')


def run(binary, case, timeout=120):
    # The daemons add no server on loopback.
    address = local_ipv4()
    began = time.monotonic()
    transport, _, variant = case.partition('_')
    require = variant == 'require'
    result = {'case': case}
    expected = SERVER_HOLE_PUNCH | TRANSPORTS[transport] << 4 | IPV6_ROUTE
    with tempfile.TemporaryDirectory(prefix='amule-server-punch-ipv6-') as directory, \
            contextlib.ExitStack() as stack:
        sections = REQUIRE if require else None
        nodes = [Node(Path(directory) / name, '', size, transport, 0, sections, **EMULE)
                 for name, size in (('a', 300_007), ('b', 200_003))]
        a, b = nodes
        server = (ObfuscatedIPv6PunchServer if require else IPv6PunchServer)(
            address, dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)),
            dead_ipv4=variant == 'fallback')
        stack.callback(server.close)
        if require:
            for node in nodes:
                write_server_met(node.root, address, server.port)
        try:
            log_in(binary, nodes, server, address, stack, ENV, connect=not require)
            b.download(a)
            wait_for(b.proc, f'b to receive {a.files[0][0]}', lambda: b.received(a), timeout)
            result['transfer_s'] = round(time.monotonic() - began, 2)
            for node, other in ((a, b), (b, a)):
                wait_for(node.proc, lambda n=node, o=other: (
                    f'{n.root.name} to report route {expected:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other: route_of(n, o) == expected, 20)
            assert server.punch_requests == 1, f'{server.punch_requests} punch requests'
            dials = b.log().count(FALLBACK_LOG)
            assert dials == int(variant == 'fallback'), f'{dials} IPv6 dials after an IPv4 one'
        except BaseException:
            print_failure(result, nodes)
            raise
    result['total_s'] = round(time.monotonic() - began, 2)
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: {sys.argv[2]}: the server punched both daemons, and the file went over IPv6')


if __name__ == '__main__':
    main()

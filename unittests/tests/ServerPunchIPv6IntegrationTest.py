#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two LowID daemons that their server punches to each other over IPv6 alone download over it.

Both daemons take ::1 as their IPv6 (AMULE_TEST_LOOPBACK_IPV6) and send it at login. They log in to
CrossedDialIntegrationTest's fake server in its one-way mode: b downloads a's file, so only b asks
for the punch (OP_LOWID_HOLEPUNCH_REQUEST). The server answers each daemon with a 54-byte
OP_LOWID_HOLEPUNCH_INFO that names the other by its IPv6 endpoint alone: the IPv4 address and ports
are zero, as the server writes them for an IPv6-only pair. a punches b over IPv6, and b dials a over
IPv6 with its preferred transport, the argument after the daemon: utp or quic.

The file must arrive, and both daemons must report the server hole punch over that transport on IPv6.
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from DaemonRunner import retry_port_collisions, wait_for
from HostAddresses import local_ipv4
from NatTRig import LOWIDS, TRANSPORTS, Node, PunchServer, log_in, number, print_failure

# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
SERVER_HOLE_PUNCH = 7
IPV6_ROUTE = 0x40
# Each daemon listens on [::], takes ::1 as its IPv6, and advertises it without the reachability
# proof, which needs a peer outside its /48.
EMULE = {'AdvertiseIPv6Mode': 1}
ENV = {'AMULE_TEST_LOOPBACK_IPV6': '1'}


class IPv6PunchServer(PunchServer):
    """Names each daemon to the other by its IPv6 endpoint alone."""

    @staticmethod
    def info(peer, recipient):
        # The 36-byte frame with the peer's IPv4 endpoint zeroed, then its IPv6 endpoint.
        body = bytes(8) + PunchServer.info(peer, recipient)[8:]
        return body + socket.inet_pton(socket.AF_INET6, '::1') + struct.pack('<H', peer.udp_port)


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = node.peer_clients(other)
    if len(found) != 1 or number(found[0], 'EC_TAG_CLIENT_CONNECTED') != 1:
        return None
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')


def run(binary, transport, timeout=120):
    # The daemons add no server on loopback.
    address = local_ipv4()
    began = time.monotonic()
    result = {'transport': transport}
    expected = SERVER_HOLE_PUNCH | TRANSPORTS[transport] << 4 | IPV6_ROUTE
    with tempfile.TemporaryDirectory(prefix='amule-server-punch-ipv6-') as directory, \
            contextlib.ExitStack() as stack:
        nodes = [Node(Path(directory) / name, '', size, transport, 0, **EMULE)
                 for name, size in (('a', 300_007), ('b', 200_003))]
        a, b = nodes
        server = IPv6PunchServer(address, dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)),
                                 one_way=True)
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack, ENV)
            b.download(a)
            wait_for(b.proc, f'b to receive {a.files[0][0]}', lambda: b.received(a), timeout)
            result['transfer_s'] = round(time.monotonic() - began, 2)
            for node, other in ((a, b), (b, a)):
                wait_for(node.proc, lambda n=node, o=other: (
                    f'{n.root.name} to report route {expected:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other: route_of(n, o) == expected, 20)
            assert server.punch_requests == 1, f'{server.punch_requests} punch requests'
        except BaseException:
            print_failure(result, nodes)
            raise
    result['total_s'] = round(time.monotonic() - began, 2)
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in TRANSPORTS:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(TRANSPORTS)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the server punched both daemons over IPv6, and the file went over {sys.argv[2]}')


if __name__ == '__main__':
    main()

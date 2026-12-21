#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A LowID source dials the downloader back when their server relays the callback request.

Two real daemons log in to a fake server. b downloads a file of a, a LowID that b cannot dial. b
asks the server for a callback, the server forwards b's address, crypt options and user hash to a,
and a dials b over TCP. The argument after the daemon picks the case:
- ipv4: b is a HighID and sends OP_CALLBACKREQUEST. a gets OP_CALLBACKREQUESTED with b's IPv4.
- ipv6: b is a LowID too. Both daemons take ::1 as their IPv6 (AMULE_TEST_LOOPBACK_IPV6), and the
  server says it reached it (ST_IPV6_STATUS) and offers the IPv6 callback (ST_IPV6_CALLBACK). a opts
  in, b sends OP_IPV6_CALLBACK_REQUEST, and a gets OP_IPV6_CALLBACKREQUESTED with b's IPv6.

The file must arrive, and both daemons must report the callback over TCP in that family, obfuscated.
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile

from DaemonRunner import retry_port_collisions, wait_for
from Ed2kServer import (OP_CALLBACKREQUEST, OP_CALLBACKREQUESTED, OP_IPV6_CALLBACK_OPTIN,
                        OP_IPV6_CALLBACK_REQUEST, OP_IPV6_CALLBACKREQUESTED, OP_SERVERIDENT,
                        SRV_TCPFLG_TCPOBFUSCATION, ST_IPV6_CALLBACK, ST_IPV6_STATUS, ST_SERVERNAME,
                        string_tag, uint32_tag)
from HostAddresses import local_ipv4
from NatTRig import LOWIDS, Node, PunchServer, log_in, number, print_failure

# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble; no transport bits for TCP.
SERVER_CALLBACK, ANSWERED_SERVER_CALLBACK, IPV6_ROUTE = 3, 9, 0x40
OBFUSCATED = 1  # EC_TAG_CLIENT_OBFUSCATION_STATUS: OBST_ENABLED
REACHED = 0x07  # ST_IPV6_STATUS: the dial-back reached our IPv6
SIZE = 1 << 20


class CallbackServer(PunchServer):
    """Relays callback requests, and offers the IPv6 ones when ipv6."""

    ID_FLAGS = SRV_TCPFLG_TCPOBFUSCATION

    def __init__(self, address, ids, ipv6):
        self.ipv6 = ipv6
        self.opted_in = set()
        self.relayed = []
        super().__init__(address, ids)

    def log_in(self, peer, body):
        session = super().log_in(peer, body)
        if self.ipv6:
            tags = [string_tag(ST_SERVERNAME, b'Callback fixture'),
                    uint32_tag(ST_IPV6_STATUS, REACHED), uint32_tag(ST_IPV6_CALLBACK, 1)]
            session.send(OP_SERVERIDENT, bytes(22) + struct.pack('<I', len(tags)) + b''.join(tags))
        return session

    def handle(self, session, opcode, body):
        if opcode == OP_IPV6_CALLBACK_OPTIN:
            self.opted_in.add(session.lowid)
        elif opcode in (OP_CALLBACKREQUEST, OP_IPV6_CALLBACK_REQUEST):
            target = self.sessions[struct.unpack('<I', body[:4])[0]]
            self.relayed.append((opcode, session.lowid, target.lowid))
            if opcode == OP_CALLBACKREQUEST:
                reply, address = OP_CALLBACKREQUESTED, socket.inet_aton(session.ip)
            else:
                reply, address = OP_IPV6_CALLBACKREQUESTED, socket.inet_pton(socket.AF_INET6, '::1')
            target.send(reply, address + struct.pack('<HB', session.tcp_port, session.crypt)
                        + session.hash)
        else:
            super().handle(session, opcode, body)


def check_connection(node, other, route):
    """node's one client for other came about over route, obfuscated."""
    found = node.peer_clients(other)
    assert len(found) == 1, f'{node.root.name} lists {len(found)} clients for {other.root.name}'
    got = number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
    assert got == route, f'{node.root.name}: route {got:#x}, expected {route:#x}'
    status = number(found[0], 'EC_TAG_CLIENT_OBFUSCATION_STATUS')
    assert status == OBFUSCATED, f'{node.root.name}: obfuscation status {status}'


def run(binary, case):
    address = local_ipv4()
    ipv6 = case == 'ipv6'
    # On IPv6 each daemon listens on [::] and needs no proof of reachability from outside our /48.
    bind, emule, env = (('', {'AdvertiseIPv6Mode': 1}, {'AMULE_TEST_LOOPBACK_IPV6': '1'}) if ipv6
                        else (address, {}, {}))
    with tempfile.TemporaryDirectory(prefix='amule-server-callback-') as directory, \
            contextlib.ExitStack() as stack:
        nodes = [Node(Path(directory) / name, bind, SIZE, None, 0, **emule) for name in ('a', 'b')]
        a, b = nodes
        source_id = LOWIDS[0]
        b_id = LOWIDS[1] if ipv6 else int.from_bytes(socket.inet_aton(address), 'little')
        server = CallbackServer(address, {a.ports[1]: source_id, b.ports[1]: b_id}, ipv6)
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack, env)
            if ipv6:
                wait_for(a.proc, 'a to opt in to the IPv6 callback',
                         lambda: source_id in server.opted_in, 20)
            b.download(a)
            wait_for(b.proc, f'b to receive {a.files[0][0]}', lambda: b.received(a), 120)
            request = OP_IPV6_CALLBACK_REQUEST if ipv6 else OP_CALLBACKREQUEST
            assert server.relayed == [(request, b_id, source_id)], server.relayed
            family = IPV6_ROUTE if ipv6 else 0
            check_connection(a, b, ANSWERED_SERVER_CALLBACK | family)
            check_connection(b, a, SERVER_CALLBACK | family)
        except BaseException:
            print_failure({'case': case, 'relayed': server.relayed}, nodes)
            raise
    print(f'{case}: the source answered the server callback, and the file arrived')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in ('ipv4', 'ipv6'):
        sys.exit(f'usage: {sys.argv[0]} <amuled> ipv4|ipv6')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

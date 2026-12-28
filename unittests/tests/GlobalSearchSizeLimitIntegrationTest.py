#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A global search sends each server the size limits that it can read.

One server is connected, with or without large files. Three more take UDP searches: one with large
files, two without. A limit over 32 bits must reach the first of them whole, whatever the connected
server can do. The others have no file over 4 GiB, so for them such a maximum is cut to 32 bits, and
they are not asked at all when the minimum is over 32 bits. They must never get a 64-bit limit.
"""
from pathlib import Path
import re
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C
from Ed2kServer import (OP_SEARCHREQUEST, OP_SEARCHRESULT, ST_SERVERNAME, ST_UDPFLAGS, FakeServer, string_tag,
                        uint32_tag)
from SearchParamsRestoreIntegrationTest import start_search

OP_GLOBSEARCHREQ3, OP_GLOBSEARCHREQ2, OP_GLOBSEARCHREQ = 0x90, 0x92, 0x98
SRV_UDPFLG_EXT_GETFILES, SRV_UDPFLG_LARGEFILES, SRV_TCPFLG_LARGEFILES = 0x2, 0x100, 0x100
ST_DYNIP = 0x85
UINT32_MAX = 0xffffffff
GIB = 1 << 30
GREATER_EQUAL, LESS_EQUAL = 3, 4
FINISHED = 2
# name: (UDP flags, the opcode it is asked with)
SERVERS = {
    'large files': (SRV_UDPFLG_LARGEFILES | SRV_UDPFLG_EXT_GETFILES, OP_GLOBSEARCHREQ3),
    'extended search': (SRV_UDPFLG_EXT_GETFILES, OP_GLOBSEARCHREQ2),
    'no flags': (0, OP_GLOBSEARCHREQ),
}
LIMITS = [(0, 8 * GIB), (5 * GIB, 8 * GIB), (1, 4 * GIB), (UINT32_MAX, UINT32_MAX), (4 * GIB, 0)]


def size_limits(request):
    """The size limits in a search request: (bits, operator, value)."""
    found = []
    for bits, pattern, layout in ((32, rb'\x03(.{4})', '<I'), (64, rb'\x08(.{8})', '<Q')):
        for match in re.finditer(pattern + rb'([\x03\x04])\x01\x00\x02', request, re.DOTALL):
            found.append((bits, match[2][0], struct.unpack(layout, match[1])[0]))
    return sorted(found, key=lambda limit: limit[1])


def expected_limits(minimum, maximum, large_files):
    limits = [(operator, value) for operator, value in ((GREATER_EQUAL, minimum), (LESS_EQUAL, maximum)) if value]
    if not large_files:
        limits = [(operator, min(value, UINT32_MAX)) for operator, value in limits]
    return [(64 if value > UINT32_MAX else 32, operator, value) for operator, value in limits]


def server_met(servers):
    data = b'\xe0' + struct.pack('<I', len(servers))
    for port, flags in servers:
        # The daemon takes no loopback address from this file, only a name for one.
        tags = [string_tag(ST_SERVERNAME, b'server'), string_tag(ST_DYNIP, b'localhost'),
                uint32_tag(ST_UDPFLAGS, flags)]
        data += bytes(4) + struct.pack('<HI', port, len(tags)) + b''.join(tags)
    return data


def run(binary, connected_large_files):
    asked = {}

    def search(session, body):
        asked['connected'] = body
        session.send(OP_SEARCHRESULT, struct.pack('<I', 0))

    def receive(name, sock):
        try:
            while True:
                data = sock.recv(4096)
                if data[1] in (OP_GLOBSEARCHREQ, OP_GLOBSEARCHREQ2, OP_GLOBSEARCHREQ3):
                    asked[name] = data
        except OSError:
            pass

    sockets = {}
    with tempfile.TemporaryDirectory(prefix='amule-global-size-') as directory, FakeServer(
            tcp_flags=SRV_TCPFLG_LARGEFILES if connected_large_files else 0,
            handlers={OP_SEARCHREQUEST: search}) as server:
        root = Path(directory)
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToED2K=1, FilterLanIPs=0)
        try:
            for name in SERVERS:
                sockets[name] = sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                sock.bind(('127.0.0.1', 0))
                threading.Thread(target=receive, args=(name, sock), daemon=True).start()
            (root / 'server.met').write_bytes(server_met([(server.port, 0)] + [
                (sockets[name].getsockname()[1] - 4, flags) for name, (flags, _) in SERVERS.items()]))
            with running_daemon(binary, root, ports, server_udp=True) as (proc, ec):
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert server.wait_login(30), 'the daemon did not log in'
                wait_for(proc, 'the connection', lambda: ec.call(
                    C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][0] & 1, 10)
                for minimum, maximum in LIMITS:
                    asked.clear()
                    sid = start_search(ec, 'sizelimit', kind=C['EC_SEARCH_GLOBAL'], min_size=minimum, max_size=maximum)
                    wait_for(proc, 'the end of the search', lambda: ec.progress(sid)[
                        C['EC_TAG_SEARCH_LIFECYCLE_STATE']][0] == FINISHED, 30)
                    time.sleep(0.2)  # The last request may still be on its way.
                    label = (f'limits {minimum} and {maximum}, '
                             f'connected server with large files: {connected_large_files}')
                    assert size_limits(asked['connected']) == expected_limits(
                        minimum, maximum, connected_large_files), f'{label}: {asked["connected"].hex()}'
                    for name, (flags, opcode) in SERVERS.items():
                        large_files = bool(flags & SRV_UDPFLG_LARGEFILES)
                        if minimum > UINT32_MAX and not large_files:
                            assert name not in asked, f'{label}: the server with {name} was asked'
                            continue
                        assert name in asked, f'{label}: the server with {name} was not asked'
                        got, wanted = size_limits(asked[name]), expected_limits(minimum, maximum, large_files)
                        assert (asked[name][1], got) == (opcode, wanted), (
                            f'{label}: the server with {name} got 0x{asked[name][1]:02x} {got}, expected {wanted}')
        finally:
            for sock in sockets.values():
                sock.close()
    print(f'PASS: each server got its size limits, connected server with large files: {connected_large_files}')


if __name__ == '__main__':
    for with_large_files in (False, True):
        retry_port_collisions(run, sys.argv[1], with_large_files)

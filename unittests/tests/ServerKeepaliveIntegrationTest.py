#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The eD2k server connection has TCP keepalive on, so a server that vanished is noticed.

An idle connection carries no eD2k packets, so only the kernel's probes can find it dead. The test
reads the armed timer from /proc/net/tcp rather than wait five minutes for the first probe.
"""
import os
from pathlib import Path
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kServer import FakeServer

KEEPALIVE_TIMER = 2
# SERVER_KEEPALIVE_IDLE_SEC in ServerSocket.cpp.
IDLE_S = 300


def socket_timer(local_port, remote_port):
    """The kind of the socket's pending timer and the seconds left on it."""
    for line in Path('/proc/net/tcp').read_text().splitlines()[1:]:
        fields = line.split()
        if [int(address.split(':')[1], 16) for address in fields[1:3]] == [local_port, remote_port]:
            kind, ticks = (int(value, 16) for value in fields[5].split(':'))
            return kind, ticks / os.sysconf('SC_CLK_TCK')
    raise AssertionError(f'no socket from port {local_port} to {remote_port}')


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-server-keepalive-') as directory, \
            FakeServer() as server:
        root = Path(directory)
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], ConnectToED2K=1,
                         FilterLanIPs=0)
        with running_daemon(binary, root, ports) as (proc, ec):
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')
            ])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30), 'the daemon did not log in'
            local_port = server.last.sock.getpeername()[1]

            def timer():
                return socket_timer(local_port, server.port)

            # The login's own retransmission timer can still be pending.
            wait_for(proc, lambda: f'the keepalive timer; timer: {timer()}',
                     lambda: timer()[0] == KEEPALIVE_TIMER, 10)
            left = timer()[1]
            assert IDLE_S - 60 < left <= IDLE_S, f'the first probe is due in {left} s'
    print(f'PASS: the first keepalive probe to the server is due in {left:.0f} s')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

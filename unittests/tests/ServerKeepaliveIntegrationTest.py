#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The eD2k server connection has TCP keepalive on, so a server that vanished is noticed.

An idle connection carries no eD2k packets, so only the kernel's probes can find it dead. The test
reads the armed timer from /proc/net/tcp rather than wait five minutes for the first probe.
"""
from pathlib import Path
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_keepalive
from ECClient import C, string
from Ed2kServer import FakeServer

# SERVER_KEEPALIVE_IDLE_SEC in ServerSocket.cpp.
IDLE_S = 300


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
            left = wait_keepalive(proc, server.last.sock.getpeername()[1], server.port, IDLE_S)
    print(f'PASS: the first keepalive probe to the server is due in {left:.0f} s')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

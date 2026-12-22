#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A daemon with a proxy logs in to an eD2k server through it.

The server is also reachable directly, so the test checks that the proxy was asked for the
server's address.
"""
from pathlib import Path
import sys
import tempfile

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kServer import FakeServer
from Proxies import HttpProxy, Socks4aProxy, Socks4Proxy, Socks5Proxy

PROXIES = {'socks5': Socks5Proxy, 'socks4': Socks4Proxy, 'socks4a': Socks4aProxy,
           'http': HttpProxy}
CONNECTED_ED2K = 0x01


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix=f'amule-proxy-{case}-') as directory, \
            FakeServer() as server, PROXIES[case]() as proxy:
        root = Path(directory)
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], ConnectToED2K=1,
                         FilterLanIPs=0, sections={'Proxy': proxy.section()})
        with running_daemon(binary, root, ports, env=daemon_env(root)) as (proc, ec):
            # A name: the daemon refuses to add a server by a loopback address.
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')
            ])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            wait_for(proc,
                     lambda: f'the login; logins: {server.logins}, asked for: {proxy.targets}',
                     lambda: ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][0]
                     & CONNECTED_ED2K, 60)
            assert ('127.0.0.1', server.port) in proxy.targets, (
                f'the proxy was not asked for the server: {proxy.targets}')
    print(f'PASS: the daemon logged in to the server through the {case} proxy')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in PROXIES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(PROXIES)}')
    retry_port_collisions(run, *sys.argv[1:])

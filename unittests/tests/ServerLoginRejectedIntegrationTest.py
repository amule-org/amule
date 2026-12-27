#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A server that rejects our login, by assigning client ID 0, ends that login attempt.

The automatic selection must go on to the next server at once, and a server the user picked must
leave the daemon idle. The attempt used to stay listed with a pointer to its freed socket, which
the login timeout read 25 s later (#3083).
"""
from pathlib import Path
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string, tag
from Ed2kServer import FakeServer

EC_TAGTYPE_IPV4 = 8
CONNECTED_ED2K = 0x01
CONNECTING_ED2K = 0x02
# CONSERVTIMEOUT, the login timeout.
LOGIN_TIMEOUT_S = 25


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-server-login-rejected-') as directory, \
            FakeServer(client_id=0) as rejecting, FakeServer() as accepting:
        root = Path(directory)
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], ConnectToED2K=1,
                         FilterLanIPs=0, Scoresystem=0, SafeServerConnect=1)
        with running_daemon(binary, root, ports) as (proc, ec):
            def state():
                return ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][0]

            # The daemon tries them in this order.
            for server in (rejecting, accepting):
                assert ec.call(C['EC_OP_SERVER_ADD'], [
                    string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')
                ])[0] == C['EC_OP_NOOP']

            # Picked by the user: nothing else to try. The address of a named server is 0.
            picked = tag(C['EC_TAG_SERVER'], bytes(4) + struct.pack('!H', rejecting.port), EC_TAGTYPE_IPV4)
            assert ec.call(C['EC_OP_SERVER_CONNECT'], [picked])[0] == C['EC_OP_NOOP']
            assert rejecting.wait_login(10), 'the daemon did not log in to the picked server'
            wait_for(proc, 'the rejected login to end',
                     lambda: not state() & (CONNECTED_ED2K | CONNECTING_ED2K), 10)

            # Automatic: the next server gets its login well before the first one's would time out.
            rejected = time.monotonic()
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert rejecting.wait_login(10, logins=2), 'the selection did not start with the first server'
            assert accepting.wait_login(10), 'the selection did not go on to the next server'
            wait_for(proc, 'the login to the next server', lambda: state() & CONNECTED_ED2K, 10)

            # Past the login timeout, which no longer finds the rejected attempt.
            while time.monotonic() - rejected < LOGIN_TIMEOUT_S + 3:
                assert state() & CONNECTED_ED2K, 'the daemon lost the next server'
                time.sleep(0.5)
    print('PASS: a rejected login ends its attempt, and the next server follows at once')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

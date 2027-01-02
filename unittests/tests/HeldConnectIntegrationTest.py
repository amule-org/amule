#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The user connects to a server while the automatic connect still waits for the router.

At startup the daemon holds the automatic connect until the router has mapped its ports, because a server
tests the port at login. If the user connected meanwhile and got a HighID, the connection must stay. With a
LowID the daemon logs in again, which can turn it into a HighID. A server that takes OP_RECHECKFIREWALL is asked
for a new test instead, and the daemon logs in again only if it does not answer.

Needs own_network.sh, where there is no real router.
"""
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kServer import (HIGH_ID, OP_IDCHANGE, OP_RECHECKFIREWALL, SRV_TCPFLG_FIREWALL_RECHECK,
                        FakeServer)
from HostAddresses import private_address
from UPnPPortMappingIntegrationTest import FakeGateway

LOWID = 0x101
# The daemon tries the held connect every 300 ms.
SETTLED_S = 3
# CServerPortRecheck::kAnswerTimeoutMs
ANSWER_S = 30
# Long enough for the daemon, which looks once a second, to ask and get the answer before the wait ends.
SLOW_S = 3


def run(binary, client_id, logins, recheck=None, event_delay=0):
    """recheck: None for a server without OP_RECHECKFIREWALL, else the ID it answers with, 0 for none.
    event_delay: how long the router takes from the mapping to the event subscription that ends the wait."""
    asked = []

    def test_port(session, body):
        asked.append(body)
        if recheck:
            session.send(OP_IDCHANGE, struct.pack('<II', recheck, SRV_TCPFLG_FIREWALL_RECHECK))

    host = private_address()
    with tempfile.TemporaryDirectory(prefix='amule-held-connect-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ec_port, peer_port = free_ports(2, peer_index=1)
        write_amule_conf(root, ec_port, Address=None, Port=peer_port, UDPEnable=0, ConnectToED2K=1,
                         FilterLanIPs=0, Autoconnect=1, UPnPEnabled=1,
                         sections={'Obfuscation': {'IsClientCryptLayerSupported': 0}})
        # The router describes its second service only when it is released.
        flags = 0 if recheck is None else SRV_TCPFLG_FIREWALL_RECHECK
        with FakeServer(host, client_id=client_id, tcp_flags=flags,
                        handlers={OP_RECHECKFIREWALL: test_port}) as server, \
                FakeGateway(services=('ip', 'ppp'), held='ppp', event_delay=event_delay) as router, \
                running_daemon(binary, root, (ec_port, peer_port), stop_timeout=30) as (daemon, ec):
            assert router.first_registered.wait(15), 'the daemon did not find the router'
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'{host}:{server.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(20), 'the daemon did not log in'
            assert not server.wait_login(SETTLED_S, 2), 'the held connect did not wait for the router'
            router.release.set()
            wait_for(daemon, 'the router', router.registered.is_set, 20)
            if recheck == 0:
                wait_for(daemon, 'the request for a port test', lambda: asked, 20)
                assert not server.wait_login(ANSWER_S - SETTLED_S, 2), 'the daemon did not wait for an answer'
            again = server.wait_login(20 if logins > 1 else SETTLED_S, 2)
            assert again == (logins > 1), f'{server.logins} logins with client ID {client_id:#x}, not {logins}'
            assert asked == ([] if recheck is None else [struct.pack('<H', peer_port)]), asked
            assert not server.last.ended, 'the daemon left the server'


if __name__ == '__main__':
    # libupnp takes no other interface.
    subprocess.run(['ip', 'link', 'set', 'private0', 'multicast', 'on'], check=True)
    for case in ((HIGH_ID, 1), (LOWID, 2), (LOWID, 1, HIGH_ID), (LOWID, 1, LOWID), (LOWID, 2, 0),
                 (LOWID, 1, LOWID, SLOW_S)):
        retry_port_collisions(run, Path(sys.argv[1]), *case)
    print('A HighID connection stays, and a LowID one is made again once the router answered')

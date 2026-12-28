#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The router closes the pinhole for our IPv6, and opens it again, while the daemon is on a server.

The server announces the dial-back probe, and has reached our IPv6. Then the router reports a change and
refuses the pinhole. The verdict came through that pinhole, so the daemon must ask for a new one: it
withdraws the address (OP_IPV6_UPDATE with zeros) and sends it again, because a server keeps the verdict of
an address that it is only sent once more. The server now reports that it cannot reach us. When the router
takes the pinhole again, the daemon must send the address once more, or the server never tries again.

Needs own_network.sh, where it may set addresses and there is no real router.
"""
from pathlib import Path
import subprocess
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kServer import (OP_IPV6_UPDATE, SRV_TCPFLG_IPV6, SRV_TCPFLG_IPV6_PROBE, SRV_TCPFLG_IPV6_UPDATE,
                        FakeServer)
from HostAddresses import private_address
from IPv6AddressChangeIntegrationTest import OLD as OUR_IPV6, octets, set_ipv6, skip_without_ipv6
from IPv6AdvertisingStateIntegrationTest import (FAILED, PROBE_FAILED, VERIFIED, VERIFIED_BY_SERVER,
                                                 WAITING_FOR_PROBE, ident, wait_state)
from UPnPPortMappingIntegrationTest import ADD_PINHOLE, UPDATE_PINHOLE, FakeGateway

FIREWALL = 'ipv6fw'
# The daemon acts once the router has been quiet for 5 s, and does not renew a pinhole of the last 5 s.
QUIET_S = 5


def run(binary):
    set_ipv6(OUR_IPV6)
    # libupnp takes no other interface.
    subprocess.run(['ip', 'link', 'set', 'private0', 'multicast', 'on'], check=True)
    with tempfile.TemporaryDirectory(prefix='amule-ipv6-pinhole-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ec_port, peer_port = free_ports(2, peer_index=1)
        write_amule_conf(root, ec_port, Address=None, Port=peer_port, UDPEnable=0, ConnectToED2K=1,
                         FilterLanIPs=0, Autoconnect=0, UPnPEnabled=1)
        host = private_address()
        flags = SRV_TCPFLG_IPV6 | SRV_TCPFLG_IPV6_UPDATE | SRV_TCPFLG_IPV6_PROBE
        with FakeServer(host, tcp_flags=flags) as server, FakeGateway(services=('ip', FIREWALL)) as router, \
                running_daemon(binary, root, (ec_port, peer_port), stop_timeout=30) as (daemon, ec):
            def sent():
                return server.wait_request(OP_IPV6_UPDATE, QUIET_S + 15)[0]

            wait_for(daemon, 'the pinhole', lambda: router.registered.is_set() and any(
                port == str(peer_port) for _, port, _ in router.pinholes.values()), 60)
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'{host}:{server.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(20), 'the daemon did not log in'
            assert sent() == octets(OUR_IPV6), 'the server did not get the address to test'
            server.send(ident(VERIFIED))
            wait_state(ec, VERIFIED_BY_SERVER, 'after the dial-back')

            router.reject_pinhole_actions |= {ADD_PINHOLE, UPDATE_PINHOLE}
            router.pinholes.clear()
            router.event(FIREWALL, 'InboundPinholeAllowed', 0)
            assert (sent(), sent()) == (bytes(16), octets(OUR_IPV6)), 'the server is not asked to test us again'
            wait_state(ec, WAITING_FOR_PROBE, 'after the pinhole was lost')
            server.send(ident(FAILED))
            wait_state(ec, PROBE_FAILED, 'after the failed dial-back')

            router.reject_pinhole_actions.clear()
            router.event(FIREWALL, 'InboundPinholeAllowed', 1)
            assert sent() == octets(OUR_IPV6), 'the server is not asked to test us through the new pinhole'
            assert router.pinholes, 'the daemon asked for a test without a pinhole'
            server.send(ident(VERIFIED))
            wait_state(ec, VERIFIED_BY_SERVER, 'after the dial-back through the new pinhole')
            assert server.inbox[OP_IPV6_UPDATE].empty(), 'more updates than changes'


if __name__ == '__main__':
    skip_without_ipv6()
    retry_port_collisions(run, Path(sys.argv[1]))
    print('A lost and a new IPv6 pinhole each get a new test by the server')

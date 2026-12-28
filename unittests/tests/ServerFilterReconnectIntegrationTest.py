#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon connects to another server when a new IP filter covers its own.

The filter also covers the servers before and after it in the list. The daemon must drop all three before
it picks the next one. That one has a LAN address, which the daemon refuses as soon as it tries it. The
next takes the connection and says nothing, so the daemon gives it up after 25 s. Then it must go on to
the last. It tries one server at a time here (SafeServerConnect), so an attempt that is over, but still
counts, would stop it. MALLOC_PERTURB_ fills freed memory, so the outcome does not depend on chance.
"""
from pathlib import Path
import socket
import sys
import tempfile

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string, tag
from Ed2kServer import FakeServer
from HostAddresses import private_address

# own_network.sh makes these local, and aMule takes them for public ones.
BEFORE, CONNECTED, AFTER, SILENT, LAST = (f'203.0.113.{host}' for host in range(1, 6))
LOGIN_TIMEOUT_S = 25


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-server-filter-') as directory:
        root = Path(directory)
        ec_port, peer_port = free_ports(2, peer_index=1)
        # No crypt layer: a first pass would take only servers with an obfuscation port, and ours have none.
        write_amule_conf(root, ec_port, Address=None, Port=peer_port, UDPEnable=0, ConnectToED2K=1,
                         FilterLanIPs=0, SafeServerConnect=1,
                         sections={'Obfuscation': {'IsClientCryptLayerSupported': 0}})
        before, connected, after, last = map(FakeServer, (BEFORE, CONNECTED, AFTER, LAST))
        silent = socket.create_server((SILENT, 0))
        silent.settimeout(10)
        servers = [(BEFORE, before.port), (CONNECTED, connected.port), (AFTER, after.port),
                   (private_address(), 4661), (SILENT, silent.getsockname()[1]), (LAST, last.port)]
        try:
            with running_daemon(binary, root, (ec_port, peer_port),
                                env=daemon_env(root, MALLOC_PERTURB_=165)) as (proc, ec):
                def listed():
                    return len(ec.call_list(C['EC_OP_GET_SERVER_LIST'])[1])

                def logged_in():
                    state = ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']]
                    return state[0] & 1

                for address, port in servers:
                    assert ec.call(C['EC_OP_SERVER_ADD'], [
                        string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{port}')])[0] == C['EC_OP_NOOP']
                assert listed() == len(servers)
                endpoint = socket.inet_aton(CONNECTED) + connected.port.to_bytes(2, 'big')
                assert ec.call(C['EC_OP_SERVER_CONNECT'],
                               [tag(C['EC_TAG_SERVER'], endpoint, 8)])[0] == C['EC_OP_NOOP']
                wait_for(proc, 'the login', logged_in, 20)
                # On from here: the server in the list is refused, but only when the daemon tries it.
                assert ec.call(C['EC_OP_SET_PREFERENCES'], [tag(C['EC_TAG_PREFS_SECURITY'], children=[
                    integer(C['EC_TAG_IPFILTER_SERVERS'], 1),
                    integer(C['EC_TAG_IPFILTER_FILTER_LAN'], 1)])])[0] == C['EC_OP_NOOP']
                (root / 'ipfilter.dat').write_text(f'{BEFORE} - {AFTER} , 000 , test\n')
                assert ec.call(C['EC_OP_IPFILTER_RELOAD'])[0] == C['EC_OP_NOOP']
                attempt, _ = silent.accept()
                with attempt:
                    wait_for(proc, 'the filtered servers to leave the list', lambda: listed() == 3, 10)
                    log = (root / 'logfile').read_text(errors='replace')
                    assert f'Server IP {private_address()}' in log, 'the daemon did not try the LAN server'
                    for address in (BEFORE, AFTER):
                        assert f'Server IP {address}' not in log, f'the daemon tried the filtered {address}'
                    assert last.wait_login(LOGIN_TIMEOUT_S + 10), (
                        'the daemon did not go on to the last server after the silent one')
        finally:
            silent.close()
            for each in (before, connected, after, last):
                each.close()
    print('the daemon dropped the filtered servers and went on to the last one')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

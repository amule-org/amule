#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Server connection attempts that meet a new IP filter or a timeout."""
from pathlib import Path
import select
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string, tag

# own_network.sh makes these local, and aMule takes them for public ones.
SERVERS = [f'203.0.113.{host}' for host in range(1, 5)]
LOGIN_TIMEOUT_S = 25


def listed(ec):
    return len(ec.call_list(C['EC_OP_GET_SERVER_LIST'])[1])


def filter_servers(ec):
    assert ec.call(C['EC_OP_SET_PREFERENCES'], [tag(C['EC_TAG_PREFS_SECURITY'], children=[
        integer(C['EC_TAG_IPFILTER_SERVERS'], 1)])])[0] == C['EC_OP_NOOP']


def early_filter(proc, ec, root, servers):
    """A preference changes while the filter still loads. It covers none of the servers."""
    def ready():
        return 'IP filter is ready' in (root / 'logfile').read_text(errors='replace')
    filter_servers(ec)
    if ready():
        print('SKIP: the filter was loaded before the preference changed')
        sys.exit(77)
    wait_for(proc, 'the filter', ready, 90)
    assert listed(ec) == len(servers), f'{listed(ec)} of {len(servers)} servers are left'


def login(proc, ec, root, servers):
    """A new filter covers the server that the daemon is logging in to."""
    filter_servers(ec)
    address, port = servers[0].getsockname()
    assert ec.call(C['EC_OP_SERVER_CONNECT'], [
        tag(C['EC_TAG_SERVER'], socket.inet_aton(address) + struct.pack('!H', port), 8)])[0] == C['EC_OP_NOOP']
    servers[0].settimeout(10)
    peer, _ = servers[0].accept()
    with peer:
        (root / 'ipfilter.dat').write_text(f'{address} - {address} , 000 , test\n')
        assert ec.call(C['EC_OP_IPFILTER_RELOAD'])[0] == C['EC_OP_NOOP']
        wait_for(proc, 'the server to leave the list', lambda: listed(ec) == len(servers) - 1, 20)
        assert select.select(servers[1:], [], [], 10)[0], 'the daemon tried no other server'
        peer.settimeout(5)
        try:
            while peer.recv(4096):
                pass
        except ConnectionResetError:
            pass
        except TimeoutError:
            raise AssertionError('the daemon still logs in to the filtered server') from None


def timeout(proc, ec, root, servers):
    """Two servers that never answer time out together. The next ones get their own time."""
    assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
    tried = {}
    end = time.monotonic() + LOGIN_TIMEOUT_S + 15
    while len(tried) < len(servers) and time.monotonic() < end:
        for server in select.select(servers, [], [], 1)[0]:
            tried[server], _ = server.accept()
    assert len(tried) == len(servers), f'the daemon tried {len(tried)} servers'
    time.sleep(2)
    for server in servers[2:]:
        peer = tried[server]
        peer.setblocking(False)
        try:
            while peer.recv(4096):
                pass
        except BlockingIOError:
            continue  # still open
        except ConnectionResetError:
            pass
        raise AssertionError(f'the daemon gave up {server.getsockname()[0]} at once')
    for peer in tried.values():
        peer.close()


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix='amule-server-attempts-') as directory:
        root, ports = Path(directory), free_ports(2, peer_index=1)
        # No crypt layer: a first pass would take only servers with an obfuscation port, and ours have none.
        write_amule_conf(root, ports[0], Address=None, Port=ports[1], UDPEnable=0, ConnectToED2K=1,
                         FilterLanIPs=0, SafeServerConnect=0,
                         sections={'Obfuscation': {'IsClientCryptLayerSupported': 0}})
        servers = [socket.create_server((address, 0)) for address in SERVERS]
        if case == 'early_filter':
            # Large, so that it still loads when the daemon takes the first request.
            (root / 'ipfilter.dat').write_text(''.join(
                f'{11 + i // 65536}.{i // 256 % 256}.{i % 256}.0 - {11 + i // 65536}.{i // 256 % 256}.{i % 256}.9 '
                ', 000 , test\n' for i in range(1000000)))
            (root / 'staticservers.dat').write_text(''.join(
                '{}:{},0,test\n'.format(*server.getsockname()) for server in servers))
        try:
            with running_daemon(binary, root, ports) as (proc, ec):
                if case != 'early_filter':
                    for server in servers:
                        assert ec.call(C['EC_OP_SERVER_ADD'], [string(
                            C['EC_TAG_SERVER_ADDRESS'], '{}:{}'.format(*server.getsockname()))])[0] == C['EC_OP_NOOP']
                assert listed(ec) == len(servers)
                CASES[case](proc, ec, root, servers)
        finally:
            for server in servers:
                server.close()
    print(f'PASS: {case}')


CASES = {'early_filter': early_filter, 'login': login, 'timeout': timeout}

if __name__ == '__main__':
    retry_port_collisions(run, *sys.argv[1:3])

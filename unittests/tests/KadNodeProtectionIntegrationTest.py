#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The Kad node protection is on by default, bans a node that keeps changing its Kad ID and logs it.

One node says hello under three Kad IDs, each keyed so that it proves its address. The third ID bans
the address. Turning the setting off over EC lifts the ban.
"""
import os
import socket
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, integer, tag
from HostAddresses import private_address
from KadDaemon import UDP_KEY_SECRET, kad_id, running_kad_daemon, verify_key
from KadWire import KADEMLIA2_HELLO_REQ, encrypted, kad2_hello


def protection_enabled(ec):
    tags = ec.call(C['EC_OP_GET_PREFERENCES'],
                   [integer(C['EC_TAG_SELECT_PREFS'], C['EC_PREFS_SECURITY'])])[1]
    return C['EC_TAG_SECURITY_KAD_NODE_PROTECTION'] in tags[C['EC_TAG_PREFS_SECURITY']][1]


def disable_protection(ec):
    assert ec.call(C['EC_OP_SET_PREFERENCES'], [
        integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_FULL']),
        tag(C['EC_TAG_PREFS_SECURITY'], children=[
            integer(C['EC_TAG_SECURITY_KAD_NODE_PROTECTION'], 0)])])[0] == C['EC_OP_NOOP']


def banned_addresses(ec):
    nodes = ec.call_list(C['EC_OP_GET_STATSTREE'])[1]
    while nodes:
        _, _, children = nodes.pop()
        values = {name: value for name, value, _ in children}
        if values.get(C['EC_TAG_STAT_NODE_KEY']) == b'clients_kad_banned\0':
            return int.from_bytes(values[C['EC_TAG_STAT_NODE_VALUE']], 'big')
        nodes += children
    raise AssertionError('no clients_kad_banned row in the statistics tree')


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad node')
        sys.exit(77)

    with tempfile.TemporaryDirectory(prefix='kad-node-protection-') as directory:
        root = Path(directory)
        with running_kad_daemon(binary, root, FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                                sections={'Debug': {'Cat_Kademlia Node Tracking': 1},
                                          'Obfuscation': {'CryptoKadUDPKey': UDP_KEY_SECRET}}) as (
                                    proc, ec, udp_port, _):
            assert protection_enabled(ec), 'the protection is off by default'
            daemon_id = kad_id(ec)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as node:
                node.bind((address, 0))
                for _ in range(3):
                    hello = bytes([0xE4, KADEMLIA2_HELLO_REQ]) + kad2_hello(peer_id=os.urandom(16))
                    node.sendto(encrypted(hello, daemon_id, verify_key(address)),
                                ('127.0.0.1', udp_port))
            line = (f'Kad: banned {address} after a second rejected identity change; '
                    '1 address(es) now banned')
            wait_for(proc, f'the log line {line!r}',
                     lambda: line in (root / 'logfile').read_text(errors='replace'), 10)
            wait_for(proc, 'the ban to be counted', lambda: banned_addresses(ec) == 1, 10)

            disable_protection(ec)
            assert not protection_enabled(ec), 'the setting did not change'
            wait_for(proc, 'the ban to be lifted', lambda: banned_addresses(ec) == 0, 10)
    print('PASS: on by default, a node with three Kad IDs is banned and logged, '
          'and turning it off lifts the ban')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

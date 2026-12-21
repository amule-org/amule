#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A firewalled Kad source answers a callback through its buddy, and the download runs over TCP.

The target daemon is firewalled in Kad and shares a file. An unreachable public contact keeps it
out of LAN mode, in which it would count as open, and AMULE_TEST_FIND_BUDDY_AFTER_S starts its
buddy search a few seconds after Kad starts. A fake node, the only Kad contact of both daemons,
offers itself as the buddy and takes the target's buddy link. The downloader daemon finds the
target as a source behind that buddy and sends its callback request there. The buddy relays it as
OP_CALLBACK, and the target dials the downloader. The argument after the daemon picks the case:
- plain: a stock buddy, which relays no requester hash, so the target dials plain.
- crypt: a buddy that relays the requester's hash and crypt options, so the target dials
  obfuscated.
"""
import os
from pathlib import Path
import sys
import tempfile

from DaemonConfig import daemon_env
from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, add_link
from HostAddresses import private_address
from KadBuddySource import NODE_VERSION, SOURCE_PORT, BuddyNode
from KadDaemon import running_kad_daemon, write_contacts
from NatTRig import merge_clients, number
from SharedFiles import wait_shared

# Whether the buddy relays the requester's hash and crypt options.
CASES = {'plain': False, 'crypt': True}
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport above it.
KAD_BUDDY_CALLBACK, ANSWERED_KAD_CALLBACK, TCP = 4, 10, 0
# EC_TAG_CLIENT_OBFUSCATION_STATUS: OBST_ENABLED, OBST_SUPPORTED.
OBFUSCATED, SUPPORTED = 1, 2
NAME = 'kad-callback.bin'
# TEST-NET-2, which IsGoodIP() accepts and nothing answers.
UNREACHABLE = '198.51.100.9'
SIZE = 1 << 20


def client_on_route(ec, route):
    """The daemon's one client whose connection came about over route, on TCP and IPv4.

    Call it once per EC connection: a later update leaves out the fields that did not change.
    """
    clients = merge_clients(ec, {}).values()
    found = [fields for fields in clients if number(fields, 'EC_TAG_CLIENT_CONNECTION_ROUTE') & 0x0F == route]
    assert len(found) == 1, (f'{len(found)} clients on route {route}; routes: '
                             f'{[hex(number(f, "EC_TAG_CLIENT_CONNECTION_ROUTE")) for f in clients]}')
    packed = number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
    assert (packed >> 4) & 3 == TCP and not packed & 0xC0, f'route {packed:#x} is not TCP on IPv4'
    return found[0]


def run(binary, case):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)
    node = BuddyNode(address, SIZE, CASES[case])
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix='amule-kad-callback-') as directory:
            target_root, downloader_root = Path(directory) / 'target', Path(directory) / 'downloader'
            for root in (target_root, downloader_root):
                for name in ('Incoming', 'Temp'):
                    (root / name).mkdir(parents=True)
            fake = (address, node.port, SOURCE_PORT, NODE_VERSION)
            write_contacts(target_root, [fake, (UNREACHABLE, 4672, 4662, 8)])
            write_contacts(downloader_root, [fake])
            data = os.urandom(SIZE)
            (target_root / 'Incoming' / NAME).write_bytes(data)
            conf = dict(Address=address, FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                        sections={'Debug': {'Cat_Kademlia Buddy': 1}})
            env = daemon_env(target_root, AMULE_TEST_FIND_BUDDY_AFTER_S=2)
            with running_kad_daemon(binary, target_root, env=env, **conf) as (target, target_ec, *_), \
                    running_kad_daemon(binary, downloader_root, **conf) as (downloader, downloader_ec, *_):
                file_hash = wait_shared(target, target_ec, [NAME], 60)[NAME]
                wait_for(target, 'the buddy link', node.linked.is_set, 90)
                link = f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|/'
                assert add_link(downloader_ec, link) == C['EC_OP_NOOP']
                received = downloader_root / 'Incoming' / NAME
                wait_for(downloader, f'{NAME} downloaded',
                         lambda: received.exists() and received.read_bytes() == data, 180)
                assert node.relayed, 'the download came another way than the buddy callback'
                answered = client_on_route(target_ec, ANSWERED_KAD_CALLBACK)
                source = client_on_route(downloader_ec, KAD_BUDDY_CALLBACK)
                assert source.get(C['EC_TAG_CLIENT_HASH']) == node.target_hash, 'another client dialled'
                obfuscation = OBFUSCATED if case == 'crypt' else SUPPORTED
                for side, fields in (('target', answered), ('downloader', source)):
                    status = number(fields, 'EC_TAG_CLIENT_OBFUSCATION_STATUS')
                    assert status == obfuscation, f'{side}: obfuscation status {status}, expected {obfuscation}'
    finally:
        node.stop()
    print(f'{case}: the target answered the callback through its buddy, and the download ran over TCP')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

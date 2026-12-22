#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A downloader reaches a firewalled Kad source through its buddy or directly, and the file arrives.

The target daemon is firewalled in Kad and shares a file. An unreachable public contact keeps it
out of LAN mode, in which it would count as open, and AMULE_TEST_FIND_BUDDY_AFTER_S starts its
buddy search a few seconds after Kad starts. A fake node, the only live Kad contact of both
daemons, learns the target from that search, and in the buddy cases becomes its buddy. The
downloader daemon finds the target as a source through the fake. The argument after the daemon
picks the case:
- plain: the downloader is reachable and sends the buddy a callback request. A stock buddy relays
  it as OP_CALLBACK with no requester hash, so the target dials plain over TCP.
- crypt: the same, through a buddy that relays the requester's hash and crypt options, so the
  target dials obfuscated.
- required: as plain, and both daemons require obfuscation. The downloader's hash and crypt options reach
  the target in an OP_REASKCALLBACKUDP that the buddy passes on, so the target dials obfuscated.
- required_late: the same, and the callback overtakes the reask, so the target waits for it.
- required_again: only the downloader requires obfuscation. The callback comes first, the downloader
  refuses the plain connection, and the target dials again when the reask comes.
- utp, quic: the downloader is firewalled too and asks the buddy for a rendezvous. The buddy
  forwards it, the target punches, and the downloader dials over its preferred transport.
- utp6, quic6: the same with ::1 as the IPv6 of both daemons (AMULE_TEST_LOOPBACK_IPV6), and a dead
  IPv4 UDP port for each. The downloader's request names its IPv6 endpoint. The target punches it
  and hands over its own with OP_NATT_FRAME_IPV6HANDOFF, and the downloader dials that.
- utp6_firewalls, quic6_firewalls: the same, and a firewall on each side drops every IPv6 packet from
  an endpoint its side sent nothing to. The target's refresh tells its buddy its IPv6 endpoint, the
  buddy passes it on in the endpoint hint, and the downloader punches it. Only that lets the target's
  handoff in.
- quic_blocked_ipv6: as quic, and both know an IPv6 endpoint of the other where every packet is lost.
  They must connect over IPv4, and not later: IPv6 is an extra way, not a step before the others.
- quic_proxy: as quic, with ::1 as the IPv6 of both, and both behind a SOCKS5 proxy. The proxy carries
  no IPv6, so neither may name its IPv6 endpoint: that would only show the address the proxy hides.
- direct: no buddy. The target is a source that takes a direct callback, and the reachable
  downloader sends it OP_DIRECTCALLBACKREQ over UDP. The target dials it over TCP.
- direct_utp, direct_quic: the same with a firewalled downloader. The source declares its NAT-T
  transports, so the request asks for a punch, and the downloader dials over its preferred one.
"""
from datetime import datetime
import os
from pathlib import Path
import sys
import tempfile
import time

from DaemonConfig import daemon_env
from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, add_link
from HostAddresses import private_address
from KadBuddySource import NODE_VERSION, RENDEZVOUS_SIZE, SOURCE_PORT, BuddyNode, Firewalls
from KadDaemon import running_kad_daemon, write_contacts
from KadWire import EXT_READS_HINT_BLOCK, elements
from NatTRig import merge_clients, number
from SharedFiles import wait_shared
from Socks5Proxy import Socks5Proxy

# Whether the buddy relays the requester's hash and crypt options, the BuddyNode route, and the
# NAT-T transport; None for a connection over TCP, which the target dials.
CASES = {
    'plain': (False, 'callback', None),
    'crypt': (True, 'callback', None),
    'required': (False, 'callback', None),
    'required_late': (False, 'callback', None),
    'required_again': (False, 'callback', None),
    'utp': (True, 'rendezvous', 'utp'),
    'quic': (True, 'rendezvous', 'quic'),
    'utp6': (True, 'rendezvous6', 'utp'),
    'quic6': (True, 'rendezvous6', 'quic'),
    'utp6_firewalls': (True, 'rendezvous6', 'utp'),
    'quic6_firewalls': (True, 'rendezvous6', 'quic'),
    'quic_blocked_ipv6': (True, 'rendezvous', 'quic'),
    'quic_proxy': (True, 'rendezvous', 'quic'),
    'direct': (True, 'direct', None),
    'direct_utp': (True, 'direct_natt', 'utp'),
    'direct_quic': (True, 'direct_natt', 'quic'),
}
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, EConnectionTransport above it.
# Each route as the target and as the downloader report it.
ROUTES = {'callback': (10, 4), 'rendezvous': (14, 13), 'rendezvous6': (14, 13), 'direct': (11, 5),
          'direct_natt': (11, 5)}
IPV6_ROUTE = 0x40
TRANSPORTS = {None: 0, 'utp': 1, 'quic': 2}
# EC_TAG_CLIENT_OBFUSCATION_STATUS: OBST_ENABLED, OBST_SUPPORTED.
OBFUSCATED, SUPPORTED = 1, 2
NAME = 'kad-callback.bin'
# TEST-NET-2, which IsGoodIP() accepts and nothing answers.
UNREACHABLE = '198.51.100.9'
SIZE = 1 << 20
# kademlia's CBuddyRefreshGate: a target refreshes its buddy only this long after its last request.
REFRESH_GATE_S = 45
# The first fallback dial of a rendezvous without a punch (kRequesterFallbackDialMs).
FALLBACK_DIAL_S = 3


def client_on_route(ec, route, transport, ipv6):
    """The daemon's one client whose connection came about over route, on transport and IP family.

    Call it once per EC connection: a later update leaves out the fields that did not change.
    """
    clients = merge_clients(ec, {}).values()
    found = [fields for fields in clients
             if number(fields, 'EC_TAG_CLIENT_CONNECTION_ROUTE') & 0x0F == route]
    assert len(found) == 1, (f'{len(found)} clients on route {route}; routes: '
                             f'{[hex(number(f, "EC_TAG_CLIENT_CONNECTION_ROUTE")) for f in clients]}')
    packed = number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
    family = IPV6_ROUTE if ipv6 else 0
    assert (packed >> 4) & 3 == TRANSPORTS[transport] and packed & 0xC0 == family, (
        f'route {packed:#x} is not {transport or "TCP"} on {"IPv6" if ipv6 else "IPv4"}')
    return found[0]


def logged_at(log, text):
    """When the first line with text was logged, in seconds."""
    line = next(line for line in log.splitlines() if text in line)
    return datetime.fromisoformat(line.split()[0]).timestamp()


def run(binary, case):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)
    relays_crypt, route, transport = CASES[case]
    ipv6 = route == 'rendezvous6'
    blocked = case.endswith('_blocked_ipv6')
    firewalls = Firewalls(blocked) if blocked or case.endswith('_firewalls') else None
    proxy = Socks5Proxy(address) if case.endswith('_proxy') else None
    required = case.startswith('required')
    node = BuddyNode(address, SIZE, relays_crypt, route, firewalls,
                     crypt_late=case != 'required' if required else None)
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix='amule-kad-callback-') as directory:
            target_root, downloader_root = Path(directory) / 'target', Path(directory) / 'downloader'
            for root in (target_root, downloader_root):
                for name in ('Incoming', 'Temp'):
                    (root / name).mkdir(parents=True)
            fake = (address, node.port, SOURCE_PORT, NODE_VERSION)
            unreachable = (UNREACHABLE, 4672, 4662, 8)
            write_contacts(target_root, [fake, unreachable])
            # In LAN mode the downloader counts as reachable and asks for a callback; firewalled, it asks
            # for a rendezvous.
            write_contacts(downloader_root, [fake, unreachable] if transport else [fake])
            data = os.urandom(SIZE)
            (target_root / 'Incoming' / NAME).write_bytes(data)
            conf = dict(Address=address, FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                        sections={'Debug': {'Cat_Kademlia Buddy': 1, 'Cat_ClientUDPSocket': 1}})
            loopback = {}
            if proxy:
                conf['sections']['Proxy'] = proxy.section()
            if ipv6 or blocked or proxy:
                # Listens on [::]. Always (1) needs no proof of reachability from outside our /48. With
                # Never (2) a rendezvous names the IPv6 endpoint all the same.
                conf.update(Address='', AdvertiseIPv6Mode=2 if firewalls else 1)
                loopback['AMULE_TEST_LOOPBACK_IPV6'] = 1
            env = daemon_env(target_root, AMULE_TEST_FIND_BUDDY_AFTER_S=2, **loopback)
            downloader_env = daemon_env(downloader_root, **loopback)
            downloader_conf = dict(conf)
            if required:
                sections = dict(conf['sections'], Obfuscation={'IsClientCryptLayerRequired': 1})
                downloader_conf['sections'] = sections
                if case == 'required_again':
                    # A daemon takes a plain connection from an address it asked for a firewall check,
                    # which the fake node's is.
                    conf['Address'] = '127.0.0.2'
                else:
                    conf['sections'] = sections
            if transport:
                downloader_conf['NatTPreferredTransport'] = int(transport == 'utp')
            with running_kad_daemon(binary, target_root, env=env, **conf) as (target, target_ec, *_), \
                    running_kad_daemon(binary, downloader_root, env=downloader_env,
                                       **downloader_conf) as (downloader, downloader_ec, *_):
                file_hash = wait_shared(target, target_ec, [NAME], 60)[NAME]
                if route.startswith('direct'):
                    wait_for(target, 'the buddy search', lambda: node.target is not None, 90)
                else:
                    wait_for(target, 'the buddy link', node.linked.is_set, 90)
                    if proxy or (firewalls and not blocked):
                        time.sleep(REFRESH_GATE_S)
                link = f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|/'
                assert add_link(downloader_ec, link) == C['EC_OP_NOOP']
                received = downloader_root / 'Incoming' / NAME
                wait_for(downloader, f'{NAME} downloaded',
                         lambda: received.exists() and received.read_bytes() == data, 180)
                if route == 'callback':
                    assert node.relayed, 'the download came another way than the buddy callback'
                    assert bool(node.crypt_fields) == required, f'{len(node.crypt_fields)} crypt reasks'
                elif route in ('rendezvous', 'rendezvous6'):
                    assert node.forwarded, 'the download came another way than the forwarded rendezvous'
                else:
                    assert not node.relayed and not node.forwarded, (
                        'a direct request went through the buddy')
                if proxy:
                    assert node.refreshes and not any(node.refreshes), (
                        f'the refreshes of the target: {[block.hex() for block in node.refreshes]}')
                    asked = elements(node.forwarded[0][RENDEZVOUS_SIZE:])
                    assert asked == {EXT_READS_HINT_BLOCK: b''}, f'the request carried {asked}'
                log = (downloader_root / 'logfile').read_text(errors='replace')
                if blocked:
                    assert len(node.hints) == 1 and min(firewalls.dropped.values()) > 0, (
                        f'not both sides tried IPv6: {firewalls.dropped}')
                    asked, dialled = (logged_at(log, line) for line in (
                        'OP_REASKCALLBACKUDP carrying a rendezvous', f'NAT-T dial to {address}:'))
                    assert 0 <= dialled - asked < FALLBACK_DIAL_S, (
                        f'the IPv4 dial came {dialled - asked:.1f} s after the request')
                elif firewalls:
                    assert len(node.hints) == 1, f'{len(node.hints)} refreshes with an IPv6 endpoint'
                    assert firewalls.dropped['target'] > 5, (
                        f"the firewall dropped {firewalls.dropped['target']} packets of the target, not "
                        'its first punches and handoff')
                    # Its IPv4 endpoint is the one the record named, so only the IPv6 one is taken.
                    assert 'Ignored an endpoint hint' not in log, 'the hint logs as ignored too'
                target_route, downloader_route = ROUTES[route]
                answered = client_on_route(target_ec, target_route, transport, ipv6)
                source = client_on_route(downloader_ec, downloader_route, transport, ipv6)
                assert source.get(C['EC_TAG_CLIENT_HASH']) == node.target_hash, 'another client dialled'
                if transport is None:
                    # The direct request carries the requester's hash, as the crypt relay does.
                    obfuscation = SUPPORTED if case == 'plain' else OBFUSCATED
                    for side, fields in (('target', answered), ('downloader', source)):
                        status = number(fields, 'EC_TAG_CLIENT_OBFUSCATION_STATUS')
                        assert status == obfuscation, (
                            f'{side}: obfuscation status {status}, expected {obfuscation}')
    finally:
        node.stop()
        for helper in (firewalls, proxy):
            if helper:
                helper.close()
    print(f'{case}: the target answered the downloader over the {route} route, and the download ran')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

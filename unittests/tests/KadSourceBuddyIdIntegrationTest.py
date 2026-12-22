#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A Kad source entry decides whether the buddy route looks the buddy up, or stays unused.

With TAG_BUDDYHASH and no buddy address, the downloader looks the buddy ID up and asks the nodes
around it to relay a callback. Without the tag there is no buddy ID at all: the route must stay
unused, not look up the zero Kad ID. Records in that shape stay in the network for a republish
period after a publisher stops making them, so a receiver still has to handle them.

One fake Kad node is the daemon's only contact. It answers the bootstrap, the file lookup and the
source search, then records the lookups and callback requests the daemon sends next.
"""
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, string
from HostAddresses import private_address
from KadBuddySource import FILE_HASH, NODE_VERSION, POINTER_KEY, SOURCE_PORT, FakeNode
from KadDaemon import FILE_SIZE, running_kad_daemon, write_private_contacts

ZERO_ID = bytes(16)
SETTLE_SECONDS = 25


def drive(binary, address, with_buddy_hash, source_type=3, forged=False):
    """Feed one daemon a source entry and return the fake node it talked to."""
    node = FakeNode(address, with_buddy_hash, source_type, forged)
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix='kad-source-buddy-') as directory:
            root = Path(directory)
            write_private_contacts(root, 1, address=address, udp_port=node.port,
                                   tcp_port=SOURCE_PORT, version=NODE_VERSION)
            # One private contact puts Kad in LAN mode, where IsFirewalled() is false, so the
            # buddy route is eligible without staging a firewall check.
            with running_kad_daemon(binary, root, FilterLanIPs=0) as (proc, ec, _udp, _peer):
                wait_for(proc, 'the fake node to be asked for contacts',
                         lambda: len(node.lookups) > 0, 60)
                link = f'ed2k://|file|buddy-id.bin|{FILE_SIZE}|{FILE_HASH}|/'
                assert ec.call(C['EC_OP_ADD_LINK'],
                               [string(C['EC_TAG_STRING'], link)])[0] == C['EC_OP_NOOP']
                wait_for(proc, 'the daemon to search Kad for sources of the file',
                         lambda: node.source_searches > 0, 180)
                if with_buddy_hash and source_type != 7 and not forged:
                    wait_for(proc, 'a callback request for the published buddy ID',
                             lambda: bool(node.callbacks), 120)
                else:
                    _settle(proc, node)
    finally:
        node.stop()
    return node


def _settle(proc, node, seconds=SETTLE_SECONDS):
    """Give the daemon time to contact the source. Buddy traffic now is the defect, so the
    timeout is what passes."""
    try:
        wait_for(proc, 'buddy traffic that must not happen',
                 lambda: ZERO_ID in node.lookups or bool(node.callbacks), seconds)
    except AssertionError:
        return
    raise AssertionError(f'buddy traffic for a source that must not get any: '
                         f'lookups={[target.hex() for target in node.lookups]} '
                         f'callbacks={[body.hex() for body in node.callbacks]}')


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)

    published = drive(binary, address, with_buddy_hash=True)
    assert published.callbacks, 'no callback request for a source that published a buddy hash'
    for body in published.callbacks:
        assert body[:16] != ZERO_ID, ('callback request for the zero buddy ID', body.hex())
    assert any(target != ZERO_ID for target in published.lookups), published.lookups

    silent = drive(binary, address, with_buddy_hash=False)
    assert silent.source_searches > 0, 'the daemon never searched Kad for sources'
    assert ZERO_ID not in silent.lookups, 'looked up the zero Kad ID'
    assert not silent.callbacks, ('callback request without a buddy hash',
                                  [body.hex() for body in silent.callbacks])
    # The source would get a callback if the searcher took the result.
    forged = drive(binary, address, with_buddy_hash=True, forged=True)
    assert forged.source_searches > 0, 'the daemon never searched Kad for sources'
    assert not forged.callbacks, ('callback request for a result with two source IPs',
                                  [body.hex() for body in forged.callbacks])

    # Type 7 names its routes in tags, so its buddy hash must start no callback whatever it says.
    routes_in_tags = drive(binary, address, with_buddy_hash=True, source_type=7)
    assert routes_in_tags.source_searches > 0, 'the daemon never searched Kad for sources'
    assert not routes_in_tags.callbacks, ('callback request for a type 7 source',
                                          [body.hex() for body in routes_in_tags.callbacks])
    # Without `bpv` there is no pointer to its next buddy either.
    assert POINTER_KEY not in routes_in_tags.lookups, 'a pointer lookup for a record without bpv'
    print('PASS: a published buddy hash is looked up; a source without one gets no buddy lookup; '
          'a result with two source IPs is skipped; a type 7 gets no callback and no pointer lookup')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

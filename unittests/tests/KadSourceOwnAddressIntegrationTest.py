#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A firewalled Kad source with our own public IP and TCP port is kept: it is another client behind our router.

One fake Kad node, the daemon's only contact, tells it its public IP and answers the source search with
records that all carry this IP and the daemon's own TCP port:
- Three must be ignored. Two would be contacted at the daemon's own address: an open source (type 1),
  and a direct callback source (type 6) with the daemon's UDP port. The third has the daemon's hash.
- Two must be asked for a callback: a source behind a buddy (type 3) through the buddy, and a type 6
  with another UDP port at that port.
"""
import socket
import struct
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, string
from HostAddresses import private_address
from KadBuddySource import BUDDY_HASH, DIRECT_CALLBACK, FILE_HASH, NODE_ID, SOURCE_PORT, FakeNode
from KadDaemon import FILE_SIZE, running_kad_daemon, write_contacts
from KadWire import (KADEMLIA2_SEARCH_RES, KADEMLIA2_SEARCH_SOURCE_REQ, KADEMLIA_FIREWALLED2_REQ,
                     KADEMLIA_FIREWALLED_RES, TAG_BUDDYHASH, TAG_ENCRYPTION, TAG_FILESIZE, TAG_SOURCEIP,
                     TAG_SOURCEPORT, TAG_SOURCETYPE, TAG_SOURCEUPORT, tag)

# The first one that sends its user hash with a firewall check.
KAD_VERSION = 7
OP_DIRECTCALLBACKREQ = 0x95
IGNORED_ADDRESS = 'Trying to add myself as source, ignore'
IGNORED_HASH = 'Tried to add source with matching hash to your own.'


class RouterNode(FakeNode):
    """The daemon's only Kad contact, also the address of the sources."""

    version = KAD_VERSION

    def __init__(self, address):
        super().__init__(address, with_buddy_hash=True)
        # As Kad carries it, in host order.
        self.public_ip = int.from_bytes(socket.inet_aton(address), 'big')
        self.tcp_port = self.daemon_hash = None
        self.direct_callbacks = []

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA_FIREWALLED2_REQ:
            # <TCP port 2><user hash 16><connect options 1>
            self.tcp_port, self.daemon_hash = struct.unpack_from('<H', body)[0], body[2:18]
            self.send(peer, KADEMLIA_FIREWALLED_RES, struct.pack('<I', self.public_ip))
        elif opcode == KADEMLIA2_SEARCH_SOURCE_REQ:
            self.source_searches += 1
            sources = [(b'\x11' * 16, self.source(1, peer[1])),
                       (b'\x22' * 16, self.source(6, peer[1])),
                       (self.daemon_hash, self.source(3, self.port)),
                       (b'\x33' * 16, self.source(3, self.port)),
                       (b'\x44' * 16, self.source(6, self.port))]
            self.send(peer, KADEMLIA2_SEARCH_RES, NODE_ID + body[:16] + struct.pack('<H', len(sources))
                      + b''.join(identity + bytes([len(tags)]) + b''.join(tags) for identity, tags in sources))
        else:
            super().handle(opcode, body, peer)

    def source(self, kind, udp_port):
        tags = [tag(TAG_SOURCETYPE, 0x09, kind), tag(TAG_SOURCEIP, 0x03, self.public_ip),
                tag(TAG_SOURCEPORT, 0x08, self.tcp_port), tag(TAG_SOURCEUPORT, 0x08, udp_port),
                tag(TAG_FILESIZE, 0x03, FILE_SIZE),
                tag(TAG_ENCRYPTION, 0x09, DIRECT_CALLBACK if kind == 6 else 0)]
        return tags + [tag(TAG_BUDDYHASH, 0x02, BUDDY_HASH)] if kind == 3 else tags

    def handle_client(self, opcode, body, peer):
        if opcode == OP_DIRECTCALLBACKREQ:
            self.direct_callbacks.append(body)


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)

    node = RouterNode(address)
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix='kad-own-address-') as directory:
            root = Path(directory)
            write_contacts(root, [(address, node.port, SOURCE_PORT, KAD_VERSION, NODE_ID)])
            # One private contact puts Kad in LAN mode, where IsFirewalled() is false, so both kinds of
            # callback are possible.
            with running_kad_daemon(binary, root, FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                                    sections={'Debug': {'Cat_Kademlia Search': 1, 'Cat_DownloadQueue': 1}}
                                    ) as (proc, ec, _udp, _peer):
                wait_for(proc, 'the daemon to ask for its public IP', lambda: node.daemon_hash, 120)
                link = f'ed2k://|file|own-address.bin|{FILE_SIZE}|{FILE_HASH}|/'
                assert ec.call(C['EC_OP_ADD_LINK'],
                               [string(C['EC_TAG_STRING'], link)])[0] == C['EC_OP_NOOP']
                wait_for(proc, 'the daemon to search Kad for sources of the file',
                         lambda: node.source_searches > 0, 180)
                wait_for(proc, 'a direct callback request to the other UDP port',
                         lambda: node.direct_callbacks, 120)
                wait_for(proc, 'a callback request for the buddy', lambda: node.callbacks, 120)
                log = (root / 'logfile').read_text(errors='replace')
                counts = [log.count(line) for line in (IGNORED_ADDRESS, IGNORED_HASH)]
                # A second search gets the same records.
                assert counts == [2 * node.source_searches, node.source_searches], (counts, node.source_searches)
    finally:
        node.stop()
    print('PASS: with our IP and TCP port, a source behind a buddy and one with another UDP port were asked '
          'for a callback; an open source, one with our UDP port and our own record were ignored')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

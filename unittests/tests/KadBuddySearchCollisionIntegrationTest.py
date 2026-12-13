#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two sources whose buddy is searched for by one ID: the second waits, and the daemon lives.

A buddy without both an IP and a port is found by a Kad search for its ID (StartKadBuddyCallback()),
and Kad starts one search per target. TryToContact() must decline the second contact
(DS_TOOMANYCONNSKAD) before it starts that search: a refused search ends in a wxFAIL, which the
harness's --disable-fatal turns into an abort. Two type 3 records name one buddy ID with a buddy IP
and no buddy port:

- records: both are LowID sources, so the second meets the first's search.
- hello: the first is also an open (type 1) record at a closed port, a HighID with that buddy. Its
  hello, before the records come, names the buddy's IP without the port (CT_EMULE_BUDDYIP without
  CT_EMULE_BUDDYUDP), and we chat with it so that its client stays. Its dial fails, the buddy route
  is next, and its search meets the second source's.

Pass: the daemon still runs, and one buddy search started.
"""
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from AllSearchIntegrationTest import C, string, tag, wait_for
from DownloadDisplayRatesIntegrationTest import hello
from KadLanModeIntegrationTest import write_private_contacts
from KadSourceBuddyIdIntegrationTest import (FILE_HASH, FILE_SIZE, NODE_ID, NODE_VERSION, SOURCE_PORT, FakeNode,
                                             kad_ip, private_address)
from KadSourceTagsECTest import (KADEMLIA2_SEARCH_RES, KADEMLIA2_SEARCH_SOURCE_REQ, TAG_BUDDYHASH, TAG_FILESIZE,
                                 TAG_SERVERIP, TAG_SOURCEIP, TAG_SOURCEPORT, TAG_SOURCETYPE, running_kad_daemon,
                                 tag as kad_tag)
from UploadRefillIntegrationTest import send
from UploadSlotScopeIntegrationTest import OP_HELLOANSWER, wait_packet

CASES = ('records', 'hello')
BUDDY_ID = b'4c' * 16
CT_EMULE_BUDDYIP = 0xFC
SEARCHING = 'Searching buddy for lowid connection'


def source_ip(address):
    """TAG_SOURCEIP as Kad carries it: the address as a big-endian number."""
    return int.from_bytes(socket.inet_aton(address), 'big')


class FileOnlyNode(FakeNode):
    """Answers the file's source search with the records; a search for the buddy ID stays open."""

    def __init__(self, address, records):
        super().__init__(address, with_buddy_hash=False)
        self.records = records
        self.file_target = None

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_SEARCH_SOURCE_REQ:
            target = body[:16]
            if self.file_target is None:
                self.file_target = target
            if target == self.file_target:
                self.source_searches += 1
                entries = b''.join(sid + bytes([len(tags)]) + b''.join(tags) for sid, tags in self.records)
                self.send(peer, KADEMLIA2_SEARCH_RES,
                          NODE_ID + target + struct.pack('<H', len(self.records)) + entries)
            return
        super().handle(opcode, body, peer)


def log_lines(root, needle):
    lines = []
    for name in ('logfile', 'console.log', 'stdout.log'):
        path = root / name
        if path.exists():
            lines += [line for line in path.read_text(errors='replace').splitlines() if needle in line]
    return lines


def call_us(address, peer_port, user_hash, user_port):
    """Our HighID calls the daemon with a hello naming its buddy's IP and no buddy port."""
    body = bytearray(hello(b'kad-buddy-search', address, user_port, user_hash=user_hash))
    buddy_ip = b'\x03\x01\x00' + bytes([CT_EMULE_BUDDYIP]) + socket.inet_aton(address)
    tag_count_at = 1 + 16 + 4 + 2
    tags = struct.unpack_from('<I', body, tag_count_at)[0]
    struct.pack_into('<I', body, tag_count_at, tags + 1)
    body[-6:-6] = buddy_ip
    sock = socket.socket()
    sock.bind((address, 0))
    sock.connect(('127.0.0.1', peer_port))
    send(sock, 0x01, bytes(body))
    if wait_packet(sock, OP_HELLOANSWER, 10) is None:
        sock.close()
        raise AssertionError('no hello answer')
    return sock


def run(binary, case):
    address = private_address()
    if address is None:
        print('SKIP: no private IPv4 on this host')
        return 77

    def record(i):
        return [kad_tag(TAG_SOURCETYPE, 0x09, 3), kad_tag(TAG_SOURCEIP, 0x03, source_ip(f'198.51.100.{90 + i}')),
                kad_tag(TAG_SOURCEPORT, 0x08, SOURCE_PORT), kad_tag(TAG_FILESIZE, 0x03, FILE_SIZE),
                kad_tag(TAG_SERVERIP, 0x03, kad_ip(address)), kad_tag(TAG_BUDDYHASH, 0x02, BUDDY_ID)]

    records = [(bytes([0x70 + i]) * 16, record(i)) for i in range(2)]
    closed_port = None
    if case == 'hello':
        closed = socket.socket()
        closed.bind((address, 0))
        closed_port = closed.getsockname()[1]
        closed.close()
        open_record = [kad_tag(TAG_SOURCETYPE, 0x09, 1), kad_tag(TAG_SOURCEIP, 0x03, source_ip(address)),
                       kad_tag(TAG_SOURCEPORT, 0x08, closed_port), kad_tag(TAG_FILESIZE, 0x03, FILE_SIZE)]
        records = [(records[0][0], open_record)] + records
    node = FileOnlyNode(address, records)
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix=f'kad-buddy-search-{case}-') as directory:
            root = Path(directory)
            write_private_contacts(root, 1, address=address, udp_port=node.port, tcp_port=SOURCE_PORT,
                                   version=NODE_VERSION)
            with running_kad_daemon(binary, root, FilterLanIPs=0) as (proc, ec, udp, peer_port):
                if case == 'hello':
                    # A HighID's buddy route needs us able to take a callback: not firewalled in Kad.
                    from KadBuddyLifecycleIntegrationTest import LAN_MODE_TIMEOUT, pass_firewall_check
                    from KadLanModeIntegrationTest import wait_stat
                    pass_firewall_check(udp)
                    wait_stat(proc, ec, 'EC_TAG_STATS_KAD_IN_LAN_MODE', 1, LAN_MODE_TIMEOUT)
                wait_for(proc, 'contacts asked', lambda: len(node.lookups) > 0, 60)
                if case == 'hello':
                    sock = call_us(address, peer_port, records[0][0], closed_port)
                    ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], records[0][0], 9),
                                                  string(C['EC_TAG_CHAT'], 'kad buddy search')])
                    time.sleep(2)
                    sock.close()
                    time.sleep(3)
                ec.call(C['EC_OP_ADD_LINK'],
                        [string(C['EC_TAG_STRING'], f'ed2k://|file|kad-buddy-search.bin|{FILE_SIZE}|{FILE_HASH}|/')])
                wait_for(proc, 'the source search', lambda: node.source_searches > 0, 180)
                # The second contact comes once the first source's search runs, or after the HighID's
                # dial fails.
                deadline = time.monotonic() + 55
                while time.monotonic() < deadline and proc.poll() is None:
                    time.sleep(1)
                alive = proc.poll() is None
            searches = log_lines(root, SEARCHING)
            asserts = log_lines(root, 'ssert')
        print(f'{case}: daemon alive {alive}, buddy searches started {len(searches)}')
        if not alive or len(searches) != 1 or asserts:
            for line in asserts[:5]:
                print('  ', line[:200])
            print('FAIL')
            return 1
        print('PASS')
        return 0
    finally:
        node.stop()


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        print(f'usage: {sys.argv[0]} <amuled> <{"|".join(CASES)}>')
        return 2
    return run(sys.argv[1], sys.argv[2])


if __name__ == '__main__':
    sys.exit(main())

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Publish Kad keyword entries to an isolated daemon: the size limits of one entry, a full index and its answer."""
import os
import socket
import struct
import sys
import tempfile
import time
from pathlib import Path
from DaemonRunner import retry_port_collisions
from ECClient import C
from KadDaemon import kad_id, running_kad_daemon, search, start_kad, stat
from KadWire import (KADEMLIA2_PUBLISH_KEY_REQ, KADEMLIA2_PUBLISH_RES, TAG_FILEFORMAT, TAG_FILENAME,
                     TAG_FILESIZE, TAG_FILETYPE, TAG_MEDIA_ALBUM, TAG_MEDIA_ARTIST, TAG_MEDIA_BITRATE,
                     TAG_MEDIA_CODEC, TAG_MEDIA_LENGTH, TAG_MEDIA_TITLE, TAG_SOURCES, tag)

TEXT_TAGS = (TAG_FILETYPE, TAG_FILEFORMAT, TAG_MEDIA_ARTIST, TAG_MEDIA_ALBUM, TAG_MEDIA_TITLE, TAG_MEDIA_CODEC)
NUMBER_TAGS = (TAG_SOURCES, TAG_MEDIA_LENGTH, TAG_MEDIA_BITRATE)
FULL = 100000  # KADEMLIAMAXENTRIES
FILES_PER_KEYWORD = 1000
MAX_RESULTS = 300  # of one keyword search


def named(name, *tags):
    return [tag(TAG_FILENAME, 0x02, name), tag(TAG_FILESIZE, 0x03, 4096), *tags]


def publish(udp_port, keyword, entries):
    """Publish (file ID, tags) entries in one packet; returns the load in the answer."""
    # A daemon takes three keyword publishes a minute from one IP, which is what this test sends.
    packet = bytes([0xE4, KADEMLIA2_PUBLISH_KEY_REQ]) + keyword + struct.pack('<H', len(entries)) + b''.join(
        file_id + bytes([len(tags)]) + b''.join(tags) for file_id, tags in entries)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind(('127.0.0.1', 0))
        peer.settimeout(10)
        peer.sendto(packet, ('127.0.0.1', udp_port))
        response, _ = peer.recvfrom(65535)
    assert response[:18] == bytes([0xE4, KADEMLIA2_PUBLISH_RES]) + keyword, ('publish', response)
    return response[18]


def check_entry_limits(udp_port, keyword):
    files = [bytes([i]) * 16 for i in range(1, 9)]
    first, longest, too_long, at_limit, over, repeated, budget, last = files
    # 768 characters of 3 bytes each: the limit counts characters.
    long_name = '東'.encode() * 768
    load = publish(udp_port, keyword, [
        (first, named(b'first.bin')),
        (longest, named(long_name)),
        (too_long, named(long_name + b'x')),
        (at_limit, named(b'limit.bin', *(tag(name, 0x02, b't' * 128) for name in TEXT_TAGS),
                         *(tag(name, 0x03, 7) for name in NUMBER_TAGS),
                         tag(b'xa', 0x02, b'a' * 193), tag(b'xb', 0x02, b'b' * 49))),
        (over, named(b'over.bin', *(tag(name, 0x02, b't' * 129) for name in TEXT_TAGS),
                     *(tag(name, 0x02, b'7') for name in NUMBER_TAGS),
                     tag(b'xa', 0x02, b'a' * 193), tag(b'xb', 0x02, b'b' * 50), tag(b'xc', 0x09, 1))),
        (repeated, named(b'repeated.bin', *(t for name in TEXT_TAGS for t in (
            tag(name, 0x03, 1), tag(name, 0x02, b'first'), tag(name, 0x02, b'second'))),
                         *(t for name in NUMBER_TAGS for t in (
                             tag(name, 0x02, b'x'), tag(name, 0x03, 1), tag(name, 0x03, 2))))),
        # The budget is spent by unknown tags only.
        (budget, named(b'budget.bin', tag(b'xa', 0x02, b'a' * 300), tag(TAG_FILETYPE, 0x02, b'Program'))),
        (last, named(b'last.bin'))])
    assert load < 100, ('an oversized entry reported a full node', load)

    stored = search(udp_port, keyword, repeats=True, keyword=True)
    assert stored.keys() == set(files) - {too_long}, ('stored files', sorted(stored))
    assert dict(stored[longest])[TAG_FILENAME] == long_name

    kept = dict(stored[at_limit])
    for name in TEXT_TAGS:
        assert kept.get(name) == b't' * 128, ('text at the limit dropped', name)
    for name in NUMBER_TAGS:
        assert kept.get(name) == 7, ('number dropped', name)
    assert kept.get(b'xa') == b'a' * 193 and kept.get(b'xb') == b'b' * 49, 'unknown tags at the limit dropped'

    kept = dict(stored[over])
    for name in TEXT_TAGS + NUMBER_TAGS + (b'xb', b'xc'):
        assert name not in kept, ('tag over the limit kept', name)
    assert kept.get(b'xa') == b'a' * 193, 'unknown tag before the limit dropped'

    for name, value in [(name, b'first') for name in TEXT_TAGS] + [(name, 1) for name in NUMBER_TAGS]:
        assert [v for n, v in stored[repeated] if n == name] == [value], ('repeated tag', name, stored[repeated])

    kept = dict(stored[budget])
    assert b'xa' not in kept and kept.get(TAG_FILETYPE) == b'Program', kept


def write_full_index(path, own_id, files):
    """A key_index.dat with FULL entries, the first keyword with these files."""
    now = int(time.time())
    tags = named(b'full.bin', tag(TAG_FILETYPE, 0x02, b'Program'))
    entry = (struct.pack('<II', 1, now + 3600) + struct.pack('<IH', 1, 8) + b'full.bin' + struct.pack('<I', 1)
             + struct.pack('<III', 1, 0x0100007f, now) + bytes([len(tags)]) + b''.join(tags))
    keywords = FULL // FILES_PER_KEYWORD
    with path.open('wb') as index:
        index.write(struct.pack('<II', 3, now + 3600) + own_id + struct.pack('<I', keywords))
        for i in range(keywords):
            index.write((os.urandom(16) if i else own_id) + struct.pack('<I', FILES_PER_KEYWORD))
            for file_id in files:
                index.write(file_id + entry)


def check_full_index(ec, proc, root, udp_port, keyword):
    assert ec.call(C['EC_OP_KAD_STOP'])[0] == C['EC_OP_NOOP']
    files = [os.urandom(16) for _ in range(FILES_PER_KEYWORD)]
    write_full_index(root / 'key_index.dat', keyword, files)
    start_kad(ec, proc)
    assert stat(ec, 'EC_TAG_STATS_KAD_INDEXED_KEYWORDS') == FULL
    found = search(udp_port, keyword, keyword=True)
    assert len(found) == MAX_RESULTS and found.keys() <= set(files), ('results of a full keyword', len(found))

    program = tag(TAG_FILETYPE, 0x02, b'Program')
    refresh = (files[0], named(b'full.bin', program))
    refused = (os.urandom(16), named(b'new.bin', program))
    load = publish(udp_port, keyword, [refresh])
    assert load == FILES_PER_KEYWORD * 100 // 50000, ('refresh on a full node', load)
    load = publish(udp_port, keyword, [refresh, refused, refresh])
    assert load == 100, ('a refresh hid that the node is full', load)
    assert stat(ec, 'EC_TAG_STATS_KAD_INDEXED_KEYWORDS') == FULL


def run(binary):
    with tempfile.TemporaryDirectory(prefix='kad-keyword-limits-') as directory:
        root = Path(directory)
        with running_kad_daemon(binary, root, console='stdout.log') as (proc, ec, udp_port, _):
            # A publish aimed at our Kad ID is within tolerance.
            keyword = kad_id(ec)
            check_entry_limits(udp_port, keyword)
            check_full_index(ec, proc, root, udp_port, keyword)
    print('PASS: entries with a name over the limit skipped, the others in the packet stored; '
          'known tags kept once and within their limits, unknown tags within the budget; '
          'a full index took a refresh and reported load 100 for a new file; '
          'the most results of one search came in packets within the size limit')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

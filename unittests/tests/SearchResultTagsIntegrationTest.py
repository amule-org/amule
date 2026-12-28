#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A search result gets the size and the rating that the server's tags mean.

A server sends a size above 4 GiB as two 32-bit tags, and their order must not matter. It packs the
rating: the low byte is the average of the votes * 51, the high byte the share of sources that voted.
"""
from pathlib import Path
import os
import struct
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string
from Ed2kServer import OP_SEARCHREQUEST, OP_SEARCHRESULT, FakeServer, string_tag, uint32_tag
from KadSearchIntegrationTest import value

FT_FILENAME, FT_FILESIZE, FT_SOURCES, FT_FILESIZE_HI, FT_FILERATING = 0x01, 0x02, 0x15, 0x3a, 0xf7
GIB = 1 << 30
FINISHED = 2


def low(size):
    return uint32_tag(FT_FILESIZE, size & 0xffffffff)


def high(size):
    return uint32_tag(FT_FILESIZE_HI, size >> 32)


def uint64_size(size):
    return b'\x0b\x01\x00' + bytes([FT_FILESIZE]) + struct.pack('<Q', size)


# name: (tags, size, rating)
RESULTS = {
    'low word only': ([low(GIB)], GIB, 0),
    'low, high': ([low(5 * GIB), high(5 * GIB)], 5 * GIB, 0),
    'high, low': ([high(5 * GIB), low(5 * GIB)], 5 * GIB, 0),
    'high, low of zero': ([high(4 * GIB), low(4 * GIB)], 4 * GIB, 0),
    '64-bit size': ([uint64_size(5 * GIB)], 5 * GIB, 0),
    '64-bit size, high': ([uint64_size(5 * GIB), high(5 * GIB)], 5 * GIB, 0),
}
# The last three are averages: of 4 and 5, of 3 and 4, and of 1 and 2.
for packed, rating in ((0x0033, 1), (0x1933, 1), (0x6466, 2), (0x6499, 3), (0x64cc, 4), (0x64ff, 5),
                       (0x42e5, 4), (0x64b2, 3), (0x644c, 1)):
    RESULTS[f'rating 0x{packed:04x}'] = ([low(GIB), uint32_tag(FT_FILERATING, packed)], GIB, rating)


def search_result():
    records = []
    for name, (tags, _, _) in RESULTS.items():
        tags = [string_tag(FT_FILENAME, f'{name}.bin'.encode()), *tags, uint32_tag(FT_SOURCES, 1)]
        records.append(os.urandom(16) + struct.pack('<IHI', 0, 0, len(tags)) + b''.join(tags))
    return struct.pack('<I', len(records)) + b''.join(records)


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-search-result-tags-') as directory:
        root = Path(directory)
        ports = ec_port, peer_port = free_ports(2, peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, ConnectToED2K=1, FilterLanIPs=0)
        with FakeServer(handlers={OP_SEARCHREQUEST: lambda session, _: session.send(
                OP_SEARCHRESULT, search_result())}) as server, \
                running_daemon(binary, root, ports) as (proc, ec):
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30), 'the daemon did not log in'
            sid = ec.start('tags', kind=C['EC_SEARCH_LOCAL'], wait=True)

            def listed():
                found = {}
                for name, _, children in ec.call_list(C['EC_OP_SEARCH_RESULTS'], [
                        integer(C['EC_TAG_SEARCH_ID'], sid)])[1]:
                    if name == C['EC_TAG_SEARCHFILE']:
                        fields = {key: data for key, data, _ in children}
                        file_name = fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode()
                        found[file_name.removesuffix('.bin')] = (value(fields, 'EC_TAG_PARTFILE_SIZE_FULL'),
                                                                 value(fields, 'EC_TAG_KNOWNFILE_RATING'))
                return found

            wait_for(proc, 'the end of the search', lambda: ec.progress(sid)[
                C['EC_TAG_SEARCH_LIFECYCLE_STATE']][0] == FINISHED, 30)
            got = listed()
            wrong = {name: f'got {got.get(name)}, expected {(size, rating)}'
                     for name, (_, size, rating) in RESULTS.items() if got.get(name) != (size, rating)}
            assert not wrong, wrong
    print(f'PASS: {len(RESULTS)} results have the right size and rating')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

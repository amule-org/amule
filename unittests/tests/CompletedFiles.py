# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""An EC client that lists and deletes downloads and shared files, and the part files tests seed."""
import hashlib
import socket
import struct
import time

from ECClient import C, EC as FixtureEC, integer, tag


def decode(data, offset, count):
    """Keep repeated tags: file-list replies have one KNOWNFILE per record."""
    entries = []
    for _ in range(count):
        name, kind, length = struct.unpack_from('!HBI', data, offset)
        offset += 7
        children = []
        if name & 1:
            n = struct.unpack_from('!H', data, offset)[0]
            offset += 2
            start = offset
            children, offset = decode(data, offset, n)
            length -= offset - start
        value = data[offset:offset + length]
        offset += length
        if kind in (2, 3, 4, 5):
            value = int.from_bytes(value, 'big')
        entries.append((name >> 1, value, children))
    return entries, offset


def field(tags, name):
    return next((value for key, value, _ in tags if key == C[name]), None)


def eventually(fn, timeout=30):
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        value = fn()
        if value:
            return value
        time.sleep(.1)
    raise AssertionError('timed out waiting for fixture state')


class EC(FixtureEC):
    def __init__(self, port):
        self.sock = socket.create_connection(('127.0.0.1', port), timeout=10)
        from ECWire import authenticate
        caps = [tag(C['EC_TAG_CAN_PARTIAL_UPDATE'])] if getattr(self, 'partial', False) else []
        self.sock, op, tags = authenticate(self.sock, hashlib.md5(b'regression').digest(), capabilities=caps)
        assert op == C['EC_OP_AUTH_OK'] and C['EC_TAG_CAN_DELETE_COMPLETE'] in tags, (op, tags)
        if caps: assert C['EC_TAG_CAN_PARTIAL_UPDATE'] in tags
        self.file_cache = {}

    def call(self, op, tags=()):
        reply = self._reply(C[op], tags)
        return reply[0], decode(reply, 3, struct.unpack_from('!H', reply, 1)[0])[0]

    def files(self, shared=False):
        if shared:
            _, tags = self.call('EC_OP_GET_SHARED_FILES')
            return {field(children, 'EC_TAG_PARTFILE_HASH').hex(): (ecid, children)
                    for name, ecid, children in tags if name == C['EC_TAG_KNOWNFILE']}
        # GET_DLOAD_QUEUE contains active downloads only. Completed rows ride in
        # GET_UPDATE, where legacy clients merge changed children/alive markers
        # and infer deletion from absence (we advertise no partial-update flag).
        _, tags = self.call('EC_OP_GET_UPDATE', [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
        current = {}
        for name, ecid, children in tags:
            if name not in (C['EC_TAG_PARTFILE'], C['EC_TAG_KNOWNFILE']):
                continue
            previous = self.file_cache.get(ecid, (name, {}))[1].copy()
            previous.update({key: (key, value, nested) for key, value, nested in children})
            current[ecid] = (name, previous)
        self.file_cache = current
        return {field(list(children.values()), 'EC_TAG_PARTFILE_HASH').hex(): (ecid, list(children.values()))
                for ecid, (name, children) in current.items() if name == C['EC_TAG_PARTFILE']}

    def target(self, file_hash, shared=False):
        ecid, children = self.files(shared)[file_hash]
        return [tag(C['EC_TAG_KNOWNFILE'], bytes.fromhex(file_hash), 9),
                integer(C['EC_TAG_ECID'], ecid),
                tag(C['EC_TAG_KNOWNFILE_PATH'], field(children, 'EC_TAG_KNOWNFILE_PATH'), 6),
                tag(C['EC_TAG_PARTFILE_NAME'], field(children, 'EC_TAG_PARTFILE_NAME'), 6)]


# Standard MD4 test vectors; files are < one eD2k chunk, so this is their file hash.
FIXTURES = [
    (b'a', 'bde52cb31de33e46245e05fbdbd6fb24'),
    (b'abc', 'a448017aaf21d8525fc10ae87aa6729d'),
    (b'message digest', 'd9130a8164549fe818874806e1c7014b'),
    (b'abcdefghijklmnopqrstuvwxyz', 'd79e1c308aa5bbcdeea8ed63df412da9'),
    (b'1234567890' * 8, 'e33b4ddc9c38f2199c3e7b164fcc0536'),
    (b'The quick brown fox jumps over the lazy dog', '1bee69a46ba811185c194762abaeae90'),
    (b'The quick brown fox jumps over the lazy dog.', '2812c6c7136898c51f6f6739ad08750e'),
    (b'ab', 'ec388dd78999dfc7cf4632465693b6bf'),
    # Completes into an excluded name. Incomplete downloads are exempt from the filter.
    (b'The quick brown fox jumps over the lazy dog!', '087bccb2b4007ab7d394dbfacc111c34'),
]


def seed_part(root, number, content, file_hash, name=None):
    part = root / 'Temp' / f'{number:03}.part'
    part.write_bytes(content)
    filename = (name or f'completed-{number}.txt').encode()
    tags = (b'\x02\x01\x00\x01' + struct.pack('<H', len(filename)) + filename +
            b'\x03\x01\x00\x02' + struct.pack('<I', len(content)))
    part.with_suffix('.part.met').write_bytes(
        b'\xe0' + struct.pack('<I', int(part.stat().st_mtime)) + bytes.fromhex(file_hash) +
        struct.pack('<HI', 0, 2) + tags)

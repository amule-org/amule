# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon's shared files as EC lists them, and the eD2k hash and part.met a test seeds."""
import struct

import DaemonRunner
from ECClient import C


def shared(ec):
    """Map each shared file name to its eD2k hash."""
    opcode, tags = ec.call_list(C['EC_OP_GET_SHARED_FILES'])
    assert opcode == C['EC_OP_SHARED_FILES'], opcode
    files = {}
    for name, _, children in tags:
        if name == C['EC_TAG_KNOWNFILE']:
            fields = {child: value for child, value, _ in children}
            files[fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode()] = fields[C['EC_TAG_PARTFILE_HASH']]
    return files


def wait_shared(proc, ec, names, timeout):
    """shared() once it lists every file in names."""
    def listed():
        files = shared(ec)
        return files if set(names) <= files.keys() else None
    return DaemonRunner.wait_for(proc, f'{", ".join(names)} to be shared', listed, timeout)


def md4(data):
    """RFC 1320. hashlib offers MD4 only through OpenSSL's legacy provider."""
    def rotl(x, n):
        return ((x << n) | (x >> (32 - n))) & 0xffffffff
    length = len(data) * 8
    data += b'\x80' + b'\0' * ((55 - len(data)) % 64) + struct.pack('<Q', length)
    h = [0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476]
    for off in range(0, len(data), 64):
        x = struct.unpack_from('<16I', data, off)
        a, b, c, d = h
        for i in range(16):
            k, s = i, (3, 7, 11, 19)[i % 4]
            a, b, c, d = d, rotl((a + ((b & c) | (~b & d)) + x[k]) & 0xffffffff, s), b, c
        for i in range(16):
            k, s = (i % 4) * 4 + i // 4, (3, 5, 9, 13)[i % 4]
            a, b, c, d = d, rotl((a + ((b & c) | (b & d) | (c & d)) + x[k] + 0x5a827999) & 0xffffffff, s), b, c
        for i in range(16):
            k, s = (0, 8, 4, 12, 2, 10, 6, 14, 1, 9, 5, 13, 3, 11, 7, 15)[i], (3, 9, 11, 15)[i % 4]
            a, b, c, d = d, rotl((a + (b ^ c ^ d) + x[k] + 0x6ed9eba1) & 0xffffffff, s), b, c
        h = [(v + n) & 0xffffffff for v, n in zip(h, (a, b, c, d))]
    return struct.pack('<4I', *h)


PARTSIZE = 9728000
# The MD4 of a part of zeros, as a sparse .part file has it.
ZERO_PART_HASH = bytes.fromhex('d7def262a127cd79096a108e7a9fc138')


def part_met(file_hash, name, size, gaps=(), part_hashes=()):
    """A .part.met, of a single part without part_hashes. Without gap tags the file loads as fully
    downloaded."""
    name = name.encode()
    large = size > 0xFFFFFFFF
    kind, number = (0x0b, '<Q') if large else (0x03, '<I')
    tags = [bytes([0x82, 0x01]) + struct.pack('<H', len(name)) + name,  # FT_FILENAME
            bytes([0x80 | kind, 0x02]) + struct.pack(number, size)]  # FT_FILESIZE
    for i, (start, end) in enumerate(gaps):
        for mark, value in ((0x09, start), (0x0a, end)):  # FT_GAPSTART, FT_GAPEND
            key = bytes([mark]) + str(i).encode()
            tags.append(bytes([kind]) + struct.pack('<H', len(key)) + key + struct.pack(number, value))
    return ((b'\xe2' if large else b'\xe0') + struct.pack('<I', 0) + file_hash
            + struct.pack('<H', len(part_hashes)) + b''.join(part_hashes)
            + struct.pack('<I', len(tags)) + b''.join(tags))


def seed_download(root, content, met):
    """A download whose .part.met carries the date of its .part, so the daemon trusts it."""
    part = root / 'Temp/001.part'
    part.write_bytes(content)
    part.with_suffix('.part.met').write_bytes(met[:1] + struct.pack('<I', int(part.stat().st_mtime)) + met[5:])

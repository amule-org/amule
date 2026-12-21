# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The EC wire for integration tests: protocol codes, tags and a client."""
import hashlib
from pathlib import Path
import re
import socket
import struct
import time


# Resolve wire constants from the protocol source, so renumbering stays visible.
def load_codes():
    source = Path(__file__).resolve().parents[2] / 'src/libs/ec/abstracts/ECCodes.abstract'
    return {name: int(value, 0) for name, value in re.findall(
        r'^\s*(EC_[A-Z0-9_]+)\s+(0x[0-9A-Fa-f]+|[0-9]+)\s*$',
        source.read_text(), re.MULTILINE)}


C = load_codes()


def exact(sock, n):
    data = b''
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise EOFError('connection closed')
        data += part
    return data


def tag(name, value=b'', kind=1, children=()):
    nested = b''.join(children)
    return (struct.pack('!HBI', name * 2 + bool(children), kind, len(value) + len(nested))
            + (struct.pack('!H', len(children)) if children else b'') + nested + value)


def string(name, value):
    return tag(name, value.encode() + b'\0', 6)


def integer(name, value):
    return tag(name, struct.pack('!I', value), 4)


def parse_tags(data, offset, count):
    result = {}
    for _ in range(count):
        name, kind, length = struct.unpack_from('!HBI', data, offset)
        offset += 7
        children = {}
        if name & 1:
            n = struct.unpack_from('!H', data, offset)[0]
            offset += 2
            start = offset
            children, offset = parse_tags(data, offset, n)
            length -= offset - start
        value = data[offset:offset + length]
        offset += length
        if kind in (2, 3, 4, 5):
            value = int.from_bytes(value, 'big')
        result[name >> 1] = (value, children)
    return result, offset


def tag_list(data, offset, count):
    """Like parse_tags, but keeps repeated tag names: one EC_TAG_KNOWNFILE per shared file."""
    result = []
    for _ in range(count):
        name, kind, length = struct.unpack_from('!HBI', data, offset)
        offset += 7
        children = []
        if name & 1:
            n = struct.unpack_from('!H', data, offset)[0]
            offset += 2
            start = offset
            children, offset = tag_list(data, offset, n)
            length -= offset - start
        result.append((name >> 1, data[offset:offset + length], children))
        offset += length
    return result, offset


class EC:
    def __init__(self, port, host="127.0.0.1", password="regression", timeout=60, capabilities=(),
                 multi_search=True):
        self.sock = socket.create_connection((host, port), timeout=timeout)
        from ECWire import authenticate
        # multi_search=False is a pre-multi-search client, which has only the 0xffffffff search.
        caps = [tag(C[name]) for name in ('EC_TAG_CAN_MULTI_SEARCH', 'EC_TAG_CAN_SEARCH_LIST',
                                          'EC_TAG_CAN_PARTIAL_SEARCH')] if multi_search else []
        caps.extend(capabilities)
        self.sock, op, tags = authenticate(self.sock, hashlib.md5(password.encode()).digest(), capabilities=caps)
        assert op == C['EC_OP_AUTH_OK'] and C['EC_TAG_CAN_SEARCH_ALL'] in tags, (op, tags)
        self.auth_tags = tags

    def _reply(self, op, tags):
        payload = bytes([op]) + struct.pack('!H', len(tags)) + b''.join(tags)
        self.sock.sendall(struct.pack('!II', 0x20, len(payload)) + payload)
        flags, length = struct.unpack('!II', exact(self.sock, 8))
        assert flags == 0x20, flags
        return exact(self.sock, length)

    def call(self, op, tags=()):
        reply = self._reply(op, tags)
        return reply[0], parse_tags(reply, 3, struct.unpack_from('!H', reply, 1)[0])[0]

    def call_list(self, op, tags=()):
        reply = self._reply(op, tags)
        return reply[0], tag_list(reply, 3, struct.unpack_from('!H', reply, 1)[0])[0]

    def start(self, query, kind=C['EC_SEARCH_ALL'], wait=False):
        request = tag(C['EC_TAG_SEARCH_TYPE'], bytes([kind]), 2, [string(C['EC_TAG_SEARCH_NAME'], query), string(C['EC_TAG_SEARCH_FILE_TYPE'], '')])
        for _ in range(100 if wait else 1):
            op, tags = self.call(C['EC_OP_SEARCH_START'], [request])
            if op == C['EC_OP_STRINGS']:
                break
            time.sleep(0.1)
        assert op == C['EC_OP_STRINGS'], (op, tags)
        assert C['EC_TAG_SEARCH_KAD_ACTIVE'] in tags, tags
        return tags[C['EC_TAG_SEARCH_ID']][0]

    def progress(self, sid):
        return self.call(C['EC_OP_SEARCH_PROGRESS'], [integer(C['EC_TAG_SEARCH_ID'], sid)])[1]


def add_link(ec, link, category=None):
    children = [tag(C['EC_TAG_PARTFILE_CAT'], bytes([category]), 2)] if category is not None else []
    return ec.call(C['EC_OP_ADD_LINK'], [tag(C['EC_TAG_STRING'], link.encode() + b'\0', 6, children)])[0]

# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Search records and StoredSearches.dat contents, as aMule writes them."""
import struct
import time

from ECClient import C


def search_record(name, sources=10):
    name = name.encode() if isinstance(name, str) else name
    tags = (b'\x02\x01\x00\x01' + struct.pack('<H', len(name)) + name
            + b'\x03\x01\x00\x02' + struct.pack('<I', 4096)
            + b'\x03\x01\x00\x15' + struct.pack('<I', sources)
            + b'\x03\x01\x00\x30' + struct.pack('<I', 3))
    return bytes(range(16)) + struct.pack('<IHI', 0, 0, 4) + tags


def stored_result(name, children=(), networks=None):
    record = search_record(name, max(networks) if networks else 10)
    if networks is not None:
        extra = b''
        for key, value in zip((b'AllSearchEd2kSources', b'AllSearchKadSources'), networks):
            extra += b'\x03' + struct.pack('<H', len(key)) + key + struct.pack('<I', value)
        record = record[:22] + struct.pack('<I', 6) + record[26:] + extra
    # Stored results omit the network record's client IP/port before the tags,
    # then append Kad, directory, client/server endpoints, publish info and lists.
    return (record[:16] + record[22:]
            + struct.pack('<BHIHIHIHH', 0, 0, 0, 0, 0, 0, 0, 0, len(children))
            + b''.join(children))


def stored_string_tag(name, value):
    """A named TAGTYPE_STRING param tag, as CFileDataIO::WriteTag lays it out."""
    name = name.encode()
    value = value.encode()
    return b'\x02' + struct.pack('<H', len(name)) + name + struct.pack('<H', len(value)) + value


def stored_int_tag(name, value):
    """A named integer param tag in the smallest type CTagVarInt picks."""
    name = name.encode()
    if value <= 0xFF:
        return b'\x09' + struct.pack('<H', len(name)) + name + struct.pack('<B', value)
    if value <= 0xFFFF:
        return b'\x08' + struct.pack('<H', len(name)) + name + struct.pack('<H', value)
    if value <= 0xFFFFFFFF:
        return b'\x03' + struct.pack('<H', len(name)) + name + struct.pack('<I', value)
    return b'\x0b' + struct.pack('<H', len(name)) + name + struct.pack('<Q', value)


def stored_param_tags(*tags):
    """The 0x02 start-parameter block: a count byte followed by the tags."""
    if not tags:
        return b''
    return bytes([len(tags)]) + b''.join(tags)


def stored_search(results, kind=C['EC_SEARCH_ALL'], params=b'', search_id=123):
    query = b'restored'
    data = (struct.pack('<BIIH', 1, 1, search_id, len(query)) + query
            + struct.pack('<BQ', kind, int(time.time()))
            + struct.pack('<I', len(results)) + b''.join(results))
    # Start parameters are a trailing block after the records: marker, count, then an id
    # and a tag list per search. Omitted when the search has no recorded form.
    if params:
        data += struct.pack('<II', 0x534D5052, 1) + struct.pack('<I', search_id) + params
    return data

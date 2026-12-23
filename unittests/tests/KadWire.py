# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Kad opcodes and tag names, and the Kad packets and tags a fake node sends and reads."""
import hashlib
import os
import socket
import struct
import zlib


KADEMLIA2_BOOTSTRAP_REQ, KADEMLIA2_BOOTSTRAP_RES = 0x01, 0x09
KADEMLIA2_HELLO_REQ = 0x11
KADEMLIA2_HELLO_RES = 0x19
KADEMLIA2_REQ = 0x21
KADEMLIA2_RES = 0x29
KADEMLIA2_SEARCH_KEY_REQ = 0x33
KADEMLIA2_SEARCH_SOURCE_REQ = 0x34
KADEMLIA2_SEARCH_NOTES_REQ = 0x35
KADEMLIA2_SEARCH_RES = 0x3B
KADEMLIA2_PUBLISH_KEY_REQ = 0x43
KADEMLIA2_PUBLISH_SOURCE_REQ = 0x44
KADEMLIA2_PUBLISH_NOTES_REQ = 0x45
KADEMLIA2_PUBLISH_RES = 0x4B
KADEMLIA_FIREWALLED_REQ = 0x50
KADEMLIA_FINDBUDDY_REQ = 0x51
KADEMLIA_CALLBACK_REQ = 0x52
KADEMLIA_FIREWALLED2_REQ = 0x53
KADEMLIA_FIREWALLED_RES = 0x58
KADEMLIA_FIREWALLED_ACK_RES = 0x59
KADEMLIA_FINDBUDDY_RES = 0x5A
KADEMLIA2_PING, KADEMLIA2_PONG = 0x60, 0x61
KADEMLIA2_FIREWALLUDP = 0x62

TAG_SOURCETYPE, TAG_SOURCEIP, TAG_SOURCEPORT, TAG_FILESIZE = b'\xff', b'\xfe', b'\xfd', b'\x02'
TAG_SERVERIP, TAG_SERVERPORT, TAG_BUDDYHASH, TAG_ENCRYPTION = b'\xfb', b'\xfa', b'\xf8', b'\xf3'
TAG_FILENAME, TAG_DESCRIPTION, TAG_FILERATING = b'\x01', b'\x0b', b'\xf7'
TAG_SOURCEUPORT = b'\xfc'
TAG_FILETYPE, TAG_FILEFORMAT, TAG_SOURCES = b'\x03', b'\x04', b'\x15'
TAG_MEDIA_ARTIST, TAG_MEDIA_ALBUM, TAG_MEDIA_TITLE = b'\xd0', b'\xd1', b'\xd2'
TAG_MEDIA_LENGTH, TAG_MEDIA_BITRATE, TAG_MEDIA_CODEC = b'\xd3', b'\xd4', b'\xd5'
TAG_BUDDYPOINTER = b'bpv'


def tag(name, kind, value):
    head = bytes([kind]) + struct.pack('<H', len(name)) + name
    if kind == 0x02:
        return head + struct.pack('<H', len(value)) + value
    if kind == 0x0A:
        return head + bytes([len(value)]) + value
    return head + struct.pack({0x03: '<I', 0x08: '<H', 0x09: '<B'}[kind], value)


def parse_tags(data, offset, count):
    tags = []
    for _ in range(count):
        kind = data[offset]
        length = struct.unpack_from('<H', data, offset + 1)[0]
        name = data[offset + 3:offset + 3 + length]
        offset += 3 + length
        if kind == 0x02:
            size = struct.unpack_from('<H', data, offset)[0]
            tags.append((name, data[offset + 2:offset + 2 + size]))
            offset += 2 + size
        elif kind == 0x0A:
            tags.append((name, data[offset + 1:offset + 1 + data[offset]]))
            offset += 1 + data[offset]
        else:
            size = {0x03: 4, 0x08: 2, 0x09: 1, 0x0B: 8}[kind]
            tags.append((name, int.from_bytes(data[offset:offset + size], 'little')))
            offset += size
    return tags, offset


def unpack_kad_packet(packet):
    if packet[0] == 0xE5:
        # OP_KADEMLIAPACKEDPROT: the payload after the opcode is zlib-compressed.
        return bytes([0xE4, packet[1]]) + zlib.decompress(packet[2:])
    return packet


def kad_ip(address):
    """An IPv4 address the way Kad carries it: network-order bytes read little-endian."""
    return int.from_bytes(socket.inet_aton(address), 'little')


def kad2_hello(*, peer_id=None, tcp_port=1, version=8):
    """A Kad2 hello body, with a random Kad ID by default and no tags."""
    return (os.urandom(16) if peer_id is None else peer_id) + struct.pack('<HBB', tcp_port, version, 0)


# Elements <type 1><len 1><value> after a rendezvous, a served node's refresh and an endpoint hint.
EXT_REQUESTER_UDP6, EXT_SERVED_UDP6, EXT_READS_HINT_BLOCK = 0x01, 0x02, 0x03


def udp6_element(kind, port, address='::1'):
    return bytes([kind, 18]) + socket.inet_pton(socket.AF_INET6, address) + struct.pack('<H', port)


def elements(block):
    """The value of each element, by type."""
    found, at = {}, 0
    while at < len(block):
        kind, size = block[at], block[at + 1]
        found[kind] = block[at + 2:at + 2 + size]
        at += 2 + size
    return found


MAGIC_UDP_SYNC_CLIENT = 0x395F2EC1
MARKER_KAD_NODE_ID = 0x04
# The sender key in the packets encrypted() makes: a daemon's answer comes encrypted with it.
SENDER_KEY = 0x11111111


def rc4(key, data):
    state = list(range(256))
    j = 0
    for i in range(256):
        j = (j + state[i] + key[i % len(key)]) & 0xff
        state[i], state[j] = state[j], state[i]
    i = j = 0
    out = bytearray()
    for byte in data:
        i = (i + 1) & 0xff
        j = (j + state[i]) & 0xff
        state[i], state[j] = state[j], state[i]
        out.append(byte ^ state[(state[i] + state[j]) & 0xff])
    return bytes(out)


def encrypted(packet, kad_id, receiver_key):
    """As EncryptSendClient sends to a known Kad ID."""
    random_part = os.urandom(2)
    key = hashlib.md5(kad_id + random_part).digest()
    body = struct.pack('<IBII', MAGIC_UDP_SYNC_CLIENT, 0, receiver_key, SENDER_KEY) + packet
    return bytes([MARKER_KAD_NODE_ID]) + random_part + rc4(key, body)


def decrypted(packet, key):
    """The Kad packet in a datagram from EncryptSendClient, or packet itself if it is plain. key is the
    receiver key it was sent with, or the receiver's Kad ID as packets carry it."""
    if packet[:1] in (b'\xe4', b'\xe5'):
        return packet
    if isinstance(key, int):
        key = struct.pack('<I', key)
    plain = rc4(hashlib.md5(key + packet[1:3]).digest(), packet[3:])
    magic, padding = struct.unpack_from('<IB', plain)
    assert magic == MAGIC_UDP_SYNC_CLIENT, 'not encrypted with this key'
    # After the padding come the receiver and the sender key.
    return plain[5 + padding + 8:]

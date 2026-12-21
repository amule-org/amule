# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A firewalled Kad source behind a buddy, its fake nodes, and the waits the buddy tests use."""
import socket
import struct
import threading
import time

from KadDaemon import FILE_SIZE
from KadWire import (KADEMLIA2_BOOTSTRAP_REQ, KADEMLIA2_BOOTSTRAP_RES, KADEMLIA2_HELLO_REQ,
                     KADEMLIA2_HELLO_RES, KADEMLIA2_PING, KADEMLIA2_PONG, KADEMLIA2_REQ,
                     KADEMLIA2_RES, KADEMLIA2_SEARCH_RES, KADEMLIA2_SEARCH_SOURCE_REQ,
                     KADEMLIA_CALLBACK_REQ, TAG_BUDDYHASH, TAG_BUDDYPOINTER, TAG_ENCRYPTION,
                     TAG_FILESIZE, TAG_SERVERIP, TAG_SERVERPORT, TAG_SOURCEIP, TAG_SOURCEPORT,
                     TAG_SOURCETYPE, kad2_hello, kad_ip, tag, unpack_kad_packet)


# The fake node's Kad ID, as write_private_contacts packs the first contact.
NODE_ID = struct.pack('<4I', 0xA0000000, 0, 0, 1)

# Below 6, so the daemon sends this contact plain packets instead of obfuscated ones.
NODE_VERSION = 5
BUDDY_HASH = b'5b' * 16
FILE_HASH = '0123456789abcdef0123456789abcdef'
SOURCE_ID = b'\x5a' * 16

# TEST-NET-2, which IsGoodIP() accepts, so the source is not filtered away.
SOURCE_ADDRESS = '198.51.100.7'
FORGED_ADDRESS = '198.51.100.8'
SOURCE_PORT = 4662

# No 4-byte group is a palindrome, so the two layouts differ.
ASYMMETRIC_BUDDY_HASH = b'00112233445566778899aabbccddeeff'

# eMule drops a second request from an IP within a minute of the last one.
FLOOD_INTERVAL = 60

# A wrong request to the same buddy would follow the last one by its 65 s wait. Only the one-buddy
# case waits for it: the two-buddy case needs three such waits already, and its last request ends
# the route the same way.
SETTLE_SECONDS = 75
# The daemon's callback socket gives up after this long.
SOCKET_TIMEOUT = 40
POINTER_KEY = bytes(0xFF ^ b for b in SOURCE_ID)


def source_tags(with_buddy_hash, source_type=3, forged=False, with_size=True):
    """A firewalled source with no buddy address, as older publishers sent it.

    forged adds a second TAG_SOURCEIP, as a storer that keeps a publisher's one serves it.
    with_size=False leaves out the file size, as in a buddy pointer.
    """
    tags = [tag(TAG_SOURCETYPE, 0x09, source_type),
            tag(TAG_SOURCEIP, 0x03, kad_ip(SOURCE_ADDRESS)),
            tag(TAG_SOURCEPORT, 0x08, SOURCE_PORT)]
    if with_size:
        tags.append(tag(TAG_FILESIZE, 0x03, FILE_SIZE))
    if source_type == 7:
        # A route the receiver parses and then refuses: 2001:db8::/32 is documentation space, so
        # the record reaches the type 7 branch of the downloader and nothing is ever dialled.
        tags.append(tag(b'ip6', 0x02, b'20010db8' * 4))
    if with_buddy_hash:
        tags.append(tag(TAG_BUDDYHASH, 0x02, BUDDY_HASH))
    if forged:
        tags.append(tag(TAG_SOURCEIP, 0x03, kad_ip(FORGED_ADDRESS)))
    return tags


def core_tags(tcp_port):
    # A firewalled source behind a buddy with IPv6, as eMuleAI and emule-qt publish it.
    return [tag(TAG_SOURCETYPE, 0x09, 3), tag(TAG_SERVERIP, 0x03, 0x0100007f),
            tag(TAG_SERVERPORT, 0x08, 4672), tag(TAG_BUDDYHASH, 0x02, b'ab' * 16),
            tag(TAG_SOURCEPORT, 0x08, tcp_port), tag(TAG_FILESIZE, 0x03, FILE_SIZE),
            tag(TAG_ENCRYPTION, 0x09, 3), tag(b'ip6', 0x02, b'20010db8' * 4),
            tag(b'bi6', 0x02, b'20010db9' * 4)]


def record(address, port, with_size=True):
    """A firewalled source reached through the buddy at address:port."""
    return source_tags(False, with_size=with_size) + [
        tag(TAG_BUDDYHASH, 0x02, ASYMMETRIC_BUDDY_HASH),
        tag(TAG_SERVERIP, 0x03, kad_ip(address)),
        tag(TAG_SERVERPORT, 0x08, port)]


def marked_record(buddy_address, buddy_port, with_size=True):
    """A firewalled source reached through the buddy at buddy_address:buddy_port, with `bpv`."""
    return record(buddy_address, buddy_port, with_size) + [tag(TAG_BUDDYPOINTER, 0x09, 1)]


class FakeNode(threading.Thread):
    """The daemon's only Kad contact."""

    daemon = True

    def __init__(self, address, with_buddy_hash, source_type=3, forged=False):
        super().__init__()
        self.with_buddy_hash = with_buddy_hash
        self.source_type = source_type
        self.forged = forged
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.sock.settimeout(0.5)
        self.port = self.sock.getsockname()[1]
        self.lookups = []
        self.callbacks = []
        self.source_searches = 0
        self.greeted = False
        self.running = True

    def send(self, peer, opcode, body=b''):
        self.sock.sendto(bytes([0xE4, opcode]) + body, peer)

    def send_hello(self, peer, opcode):
        self.send(peer, opcode,
                  kad2_hello(peer_id=NODE_ID, tcp_port=SOURCE_PORT, version=NODE_VERSION))

    def send_records(self, peer, target, records):
        """Answer a source search at target with one SOURCE_ID entry per tag list."""
        entries = b''.join(SOURCE_ID + bytes([len(tags)]) + b''.join(tags) for tags in records)
        self.send(peer, KADEMLIA2_SEARCH_RES,
                  NODE_ID + target + struct.pack('<H', len(records)) + entries)

    def run(self):
        while self.running:
            try:
                packet, peer = self.sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                return
            packet = unpack_kad_packet(packet)
            if packet[:1] == b'\xe4':
                if not self.greeted:
                    # Otherwise the daemon checks us a minute after Kad starts, and a lookup that
                    # starts before our answer finds no contact to ask.
                    self.send_hello(peer, KADEMLIA2_HELLO_REQ)
                    self.greeted = True
                self.handle(packet[1], packet[2:], peer)

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_BOOTSTRAP_REQ:
            self.send(peer, KADEMLIA2_BOOTSTRAP_RES,
                      NODE_ID + struct.pack('<HBH', SOURCE_PORT, NODE_VERSION, 0))
        elif opcode == KADEMLIA2_HELLO_REQ:
            self.send_hello(peer, KADEMLIA2_HELLO_RES)
        elif opcode == KADEMLIA2_PING:
            self.send(peer, KADEMLIA2_PONG)
        elif opcode == KADEMLIA2_REQ:
            # <type 1><target 16><receiver 16>. No contacts, so the lookup converges on us
            # and the follow-up request comes here.
            target = body[1:17]
            self.lookups.append(target)
            self.send(peer, KADEMLIA2_RES, target + b'\x00')
        elif opcode == KADEMLIA2_SEARCH_SOURCE_REQ:
            # <target 16><startposition 2><filesize 8>
            self.source_searches += 1
            self.send_records(peer, body[:16],
                              [source_tags(self.with_buddy_hash, self.source_type, self.forged)])
        elif opcode == KADEMLIA_CALLBACK_REQ:
            self.callbacks.append(body)

    def stop(self):
        self.running = False
        self.join(timeout=5)
        self.sock.close()


class SecondBuddy(threading.Thread):
    """A buddy that is no Kad contact: it only records the callback requests it gets."""

    daemon = True

    def __init__(self, address, requests, label='second'):
        super().__init__()
        self.requests = requests
        self.label = label
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.sock.settimeout(0.5)
        self.port = self.sock.getsockname()[1]
        self.running = True

    def run(self):
        while self.running:
            try:
                packet, _peer = self.sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                return
            packet = unpack_kad_packet(packet)
            if packet[:2] == bytes([0xE4, KADEMLIA_CALLBACK_REQ]):
                self.requests.append((time.monotonic(), self.label, packet[2:18]))

    def stop(self):
        self.running = False
        self.join(timeout=5)
        self.sock.close()


class Storer(FakeNode):
    """Holds the file record, naming itself as the buddy, and the pointer, naming `live`."""

    def __init__(self, address, live):
        super().__init__(address, with_buddy_hash=False)
        self.live = live
        self.requests = live.requests if live else []
        self.pointer_searches = []

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_SEARCH_SOURCE_REQ:
            # <target 16><startposition 2><filesize 8>
            address = self.sock.getsockname()[0]
            if body[:16] == POINTER_KEY:
                self.pointer_searches.append((time.monotonic(), struct.unpack('<Q', body[18:26])[0]))
                records = [marked_record(address, self.live.port, with_size=False)] if self.live else []
            else:
                self.source_searches += 1
                records = [marked_record(address, self.port)]
            self.send_records(peer, body[:16], records)
        elif opcode == KADEMLIA_CALLBACK_REQ:
            self.requests.append((time.monotonic(), 'record', body[:16]))
        else:
            super().handle(opcode, body, peer)

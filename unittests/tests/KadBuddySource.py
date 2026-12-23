# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A firewalled Kad source behind a buddy, its fake nodes, and the waits the buddy tests use."""
import os
import select
import socket
import struct
import threading
import time

from ECClient import exact
from Ed2kObfuscation import ClientStream
from Ed2kWire import OP_HELLOANSWER, send
from HostAddresses import DEAD_PORT
from KadDaemon import FILE_SIZE
from KadWire import (EXT_READS_HINT_BLOCK, EXT_REQUESTER_UDP6, EXT_SERVED_UDP6,
                     KADEMLIA2_BOOTSTRAP_REQ, KADEMLIA2_BOOTSTRAP_RES, KADEMLIA2_HELLO_REQ,
                     KADEMLIA2_HELLO_RES, KADEMLIA2_PING, KADEMLIA2_PONG, KADEMLIA2_REQ,
                     KADEMLIA2_RES, KADEMLIA2_SEARCH_RES, KADEMLIA2_SEARCH_SOURCE_REQ,
                     KADEMLIA_CALLBACK_REQ, KADEMLIA_FINDBUDDY_REQ, KADEMLIA_FINDBUDDY_RES, SENDER_KEY,
                     TAG_BUDDYHASH, TAG_BUDDYPOINTER, TAG_ENCRYPTION, TAG_FILESIZE, TAG_SERVERIP,
                     TAG_SERVERPORT, TAG_SOURCEIP, TAG_SOURCEPORT, TAG_SOURCETYPE, TAG_SOURCEUPORT,
                     decrypted, elements, encrypted, kad2_hello, kad_ip, tag, udp6_element,
                     unpack_kad_packet)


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
    version = NODE_VERSION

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
                  kad2_hello(peer_id=NODE_ID, tcp_port=SOURCE_PORT, version=self.version))

    def send_records(self, peer, target, records, source_id=SOURCE_ID):
        """Answer a source search at target with one source_id entry per tag list."""
        entries = b''.join(source_id + bytes([len(tags)]) + b''.join(tags) for tags in records)
        self.send(peer, KADEMLIA2_SEARCH_RES,
                  NODE_ID + target + struct.pack('<H', len(records)) + entries)

    def receive(self):
        packet, peer = self.sock.recvfrom(65535)
        # From version 6 on, a contact gets its packets encrypted with its Kad ID.
        if self.version > 5 and packet[:1] != bytes([OP_EMULEPROT]):
            try:
                packet = decrypted(packet, NODE_ID)
            except (AssertionError, struct.error):
                # Not for us: another test's daemon can send to this port.
                return b'', peer
        return unpack_kad_packet(packet), peer

    def run(self):
        while self.running:
            try:
                packet, peer = self.receive()
            except socket.timeout:
                continue
            except OSError:
                return
            if packet[:1] == b'\xe4':
                if not self.greeted:
                    # Otherwise the daemon checks us a minute after Kad starts, and a lookup that
                    # starts before our answer finds no contact to ask.
                    self.send_hello(peer, KADEMLIA2_HELLO_REQ)
                    self.greeted = True
                self.handle(packet[1], packet[2:], peer)
            elif packet[:1] == bytes([OP_EMULEPROT]):
                self.handle_client(packet[1], packet[2:], peer)

    def handle_client(self, opcode, body, peer):
        """An eD2k client datagram, as a buddy gets them."""

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_BOOTSTRAP_REQ:
            self.send(peer, KADEMLIA2_BOOTSTRAP_RES,
                      NODE_ID + struct.pack('<HBH', SOURCE_PORT, self.version, 0))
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


OP_EDONKEYPROT, OP_EMULEPROT = 0xE3, 0xC5
OP_HELLO, OP_CALLBACK, OP_BUDDYPING, OP_BUDDYPONG = 0x01, 0x99, 0x9F, 0xA0
OP_REASKCALLBACKUDP, OP_REASKCALLBACKTCP, OP_RENDEZVOUS = 0x94, 0x9A, 0xA0
OP_NATT_ENDPOINT_HINT, OP_KADCALLBACK_CRYPT = 0xAA, 0xAD
# CT_MOD_MISCOPTIONS, and its bit for a buddy that relays the requester's hash and crypt options.
CT_MOD_MISCOPTIONS, MOD_MISCOPT_KADCALLBACK_CRYPT = 0xAA, 1 << 12
# The connect options bit of a source that takes OP_DIRECTCALLBACKREQ.
DIRECT_CALLBACK = 0x08
# KadCallbackCrypt.h: a callback request's hint slot, then its crypt fields, then at most this tail.
HINT_SLOT, CRYPT_FIELDS, MAX_TAIL = 4, 1 + 16, 256
# <buddy ID 16><zero 16><OP_RENDEZVOUS 1><hash 16><options 1><file hash 16><IPv4 4><UDP port 2><hint 1>
RENDEZVOUS_SIZE = 73
# The target punches for 0.5 s (kSteadyPunchWindowMs) with its first handoff. The hint comes later, as
# over a real path, so all of those are dropped.
HINT_DELAY_S = 0.7
# A target waits 3 s for the crypt fields of a callback (kReaskWaitMs).
CRYPT_DELAY_S = 1


class Firewalls(threading.Thread):
    """The IPv6 firewalls of a requester and a target, both on ::1. Each side knows the other by the
    port of a socket here. A packet passes only when the side it goes to sent one to that socket
    before; with blocked, none does."""

    daemon = True

    def __init__(self, blocked=False):
        super().__init__()
        self.blocked = blocked
        self.target_side, self.requester_side = (
            socket.socket(socket.AF_INET6, socket.SOCK_DGRAM) for _ in range(2))
        for sock in (self.target_side, self.requester_side):
            sock.bind(('::1', 0))
        # The ports the target and the requester send to, to reach the other.
        self.to_requester = self.target_side.getsockname()[1]
        self.to_target = self.requester_side.getsockname()[1]
        # The UDP ports of the two, from their own elements.
        self.target = self.requester = None
        self.open = set()
        self.dropped = {'target': 0, 'requester': 0}
        self.start()

    def run(self):
        while True:
            try:
                ready = select.select([self.target_side, self.requester_side], [], [])[0]
                for sock in ready:
                    data = sock.recv(65535)
                    self.open.add(sock)
                    # What the target sends arrives at the requester from the requester's socket here.
                    sender, other, port = (('target', self.requester_side, self.requester)
                                           if sock is self.target_side
                                           else ('requester', self.target_side, self.target))
                    if other in self.open and port and not self.blocked:
                        other.sendto(data, ('::1', port))
                    else:
                        self.dropped[sender] += 1
            except (OSError, ValueError):
                return

    def close(self):
        self.target_side.close()
        self.requester_side.close()


def swap_words(value):
    """A 16-byte ID between Kad's packet layout and the byte array, which swap each 32-bit word."""
    return b''.join(value[i:i + 4][::-1] for i in range(0, 16, 4))


class BuddyNode(FakeNode):
    """The only Kad contact of a firewalled target and of a downloader, and maybe the target's buddy.

    It learns the target from the target's buddy search. route picks what follows:
    - callback: it offers itself as the buddy and takes the target's TCP buddy link. A downloader's
      source search gets the target behind this buddy, and its KADEMLIA_CALLBACK_REQ reaches the
      target as OP_CALLBACK, as a buddy relays it. With relays_crypt, the buddy hello says so and
      the relay keeps the requester's hash and crypt options; without, it relays as a stock buddy.
      A downloader that requires obfuscation sends these in an OP_REASKCALLBACKUDP too, which every
      buddy passes on: before the callback, or with crypt_late after it. The target may require
      obfuscation of its buddy as well, so with crypt_late not None the link is obfuscated.
    - rendezvous: the same, and the record names the target's UDP endpoint, which lets a
      firewalled downloader ask for a rendezvous. Its OP_REASKCALLBACKUDP reaches the target as
      OP_REASKCALLBACKTCP.
    - rendezvous6: the same, but each side gets DEAD_PORT as the other's IPv4 UDP port, so only the
      IPv6 endpoints they name themselves connect them.
      With firewalls, a Firewalls, both sides also drop what they did not ask for: each gets the
      other's endpoint there, and the downloader gets the target's in the endpoint hint, with the
      block the target's refresh carried. Blocked ones are hinted before the target hears of the
      downloader.
    - direct, direct_natt: no buddy. The target is a type 6 source, which takes
      OP_DIRECTCALLBACKREQ at its UDP endpoint; direct_natt also declares its NAT-T transports.
    """

    def __init__(self, address, file_size, relays_crypt, route='callback', firewalls=None,
                 crypt_late=None):
        super().__init__(address, with_buddy_hash=False)
        self.crypt_late = crypt_late
        # The reask with crypt fields that waits for the callback, as (body, requester), and all of them.
        self.unsent_crypt = None
        self.crypt_fields = []
        self.address = address
        self.file_size = file_size
        self.relays_crypt = relays_crypt
        self.route = route
        self.firewalls = firewalls
        # The rendezvous waiting for a hint with the target's block: (requester, reask).
        self.unhinted = None
        self.hints = []
        # The block of each refresh from the target.
        self.refreshes = []
        self.greeted = set()
        self.user_hash = os.urandom(16)
        # The target's KADEMLIA_FINDBUDDY_REQ: <buddy ID 16><client hash 16><TCP port 2><options 1>.
        self.target = None
        # The target's UDP endpoint: Kad and client UDP share its socket.
        self.target_udp = None
        self.link = None
        self.linked = threading.Event()
        self.relayed = []
        self.forwarded = []
        self.listener = socket.socket()
        self.listener.bind((address, 0))
        self.listener.listen(1)
        self.tcp_port = self.listener.getsockname()[1]
        threading.Thread(target=self.serve_link, daemon=True).start()

    @property
    def target_hash(self):
        """The target's user hash, as EC lists it."""
        return swap_words(self.target[16:32])

    def run(self):
        while self.running:
            try:
                packet, peer = self.sock.recvfrom(65535)
            except socket.timeout:
                continue
            except OSError:
                return
            if packet[:1] not in (b'\xe4', b'\xe5', bytes([OP_EMULEPROT])):
                packet = decrypted(packet, SENDER_KEY)
            packet = unpack_kad_packet(packet)
            if packet[:1] == b'\xe4':
                if peer not in self.greeted:
                    self.send_hello(peer, KADEMLIA2_HELLO_REQ)
                    self.greeted.add(peer)
                self.handle(packet[1], packet[2:], peer)
            elif packet[:2] == bytes([OP_EMULEPROT, OP_REASKCALLBACKUDP]) and self.link is not None:
                self.forward(packet[2:], peer)

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA_FINDBUDDY_REQ and self.linked.is_set():
            self.refreshes.append(body[35:])
            self.hint(body[35:])
        elif opcode == KADEMLIA_FINDBUDDY_REQ:
            assert len(body) == 35, 'a node that is not its buddy got more than the request'
            self.target = body[:35]
            self.target_udp = peer
            if self.route in ('callback', 'rendezvous', 'rendezvous6'):
                # Echo its buddy ID; then our hash, our TCP port and our crypt options, 0 for a plain link.
                # Encrypted to its Kad ID, the inverse of its buddy ID, so it has our key for a refresh.
                offer = (bytes([0xE4, KADEMLIA_FINDBUDDY_RES]) + body[:16] + swap_words(self.user_hash)
                         + struct.pack('<HB', self.tcp_port, 0 if self.crypt_late is None else 3))
                self.sock.sendto(encrypted(offer, bytes(0xFF ^ byte for byte in body[:16]), 0), peer)
        elif opcode == KADEMLIA2_SEARCH_SOURCE_REQ and self.target is not None:
            self.send(peer, KADEMLIA2_SEARCH_RES, NODE_ID + body[:16] + struct.pack('<H', 1)
                      + self.target[16:32] + self.source_record())
        elif opcode == KADEMLIA_CALLBACK_REQ and self.link is not None:
            self.relayed.append(body)
            self.relay(body, peer[0])
        else:
            super().handle(opcode, body, peer)

    def source_record(self):
        """The target as a firewalled source of route. Of its connect options only the crypt bits,
        and its NAT-T transports for direct_natt: with them a downloader could take a NAT-T route
        the route does not ask for."""
        tcp_port, options = struct.unpack_from('<HB', self.target, 32)
        direct = self.route in ('direct', 'direct_natt')
        if direct:
            natt = options & 0xC0 if self.route == 'direct_natt' else 0
            options = (options & 0x07) | DIRECT_CALLBACK | natt
        else:
            options &= 0x07
        # TAG_SOURCEIP in host order, as Kad carries it; TAG_SERVERIP as aMule stores it.
        tags = [tag(TAG_SOURCETYPE, 0x09, 6 if direct else 3),
                tag(TAG_SOURCEIP, 0x03, int.from_bytes(socket.inet_aton(self.address), 'big')),
                tag(TAG_SOURCEPORT, 0x08, tcp_port),
                tag(TAG_FILESIZE, 0x03, self.file_size),
                tag(TAG_ENCRYPTION, 0x09, options)]
        if self.route != 'callback':
            port = DEAD_PORT if self.route == 'rendezvous6' else self.target_udp[1]
            tags.append(tag(TAG_SOURCEUPORT, 0x08, port))
        if not direct:
            tags += [tag(TAG_BUDDYHASH, 0x02, swap_words(self.target[:16]).hex().encode()),
                     tag(TAG_SERVERIP, 0x03, kad_ip(self.address)),
                     tag(TAG_SERVERPORT, 0x08, self.port)]
        return bytes([len(tags)]) + b''.join(tags)

    def relay(self, request, requester_ip):
        """KADEMLIA_CALLBACK_REQ <buddy ID 16><file 16><TCP port 2>[<hint 4><fields 17>[tail]] as
        OP_CALLBACK <buddy ID 16><file 16><IP 4, Kad's host order><TCP port 2>[<fields 17>[tail]]."""
        body = (self.target[:16] + request[16:32]
                + struct.pack('<I', int.from_bytes(socket.inet_aton(requester_ip), 'big'))
                + request[32:34])
        rest = request[34:]
        if self.relays_crypt and len(rest) >= HINT_SLOT + CRYPT_FIELDS:
            tail = rest[HINT_SLOT + CRYPT_FIELDS:]
            body += rest[HINT_SLOT:HINT_SLOT + CRYPT_FIELDS] + (tail if len(tail) <= MAX_TAIL else b'')
        self.link.sendall(struct.pack('<BIB', OP_EMULEPROT, len(body) + 1, OP_CALLBACK) + body)
        if self.unsent_crypt is not None:
            time.sleep(CRYPT_DELAY_S)
            self.pass_on(*self.unsent_crypt)
            self.unsent_crypt = None

    def pass_on(self, reask, requester, port=None):
        """OP_REASKCALLBACKUDP <buddy ID 16>... as OP_REASKCALLBACKTCP <requester IP 4><UDP port 2>..."""
        body = socket.inet_aton(requester[0]) + struct.pack('<H', port or requester[1]) + reask[16:]
        self.link.sendall(struct.pack('<BIB', OP_EMULEPROT, len(body) + 1, OP_REASKCALLBACKTCP) + body)

    def forward(self, reask, requester):
        """OP_REASKCALLBACKUDP <buddy ID 16><zero hash 16><OP_RENDEZVOUS>... as OP_REASKCALLBACKTCP
        <requester IP 4><UDP port 2> and the rendezvous after the buddy ID, as aMule's buddy sends a
        well-formed one. The crypt fields of a callback go the same way. Other reasks are not forwarded."""
        if reask[16:33] == bytes(16) + bytes([OP_KADCALLBACK_CRYPT]):
            self.crypt_fields.append(reask)
            if self.crypt_late:
                self.unsent_crypt = reask, requester
            else:
                self.pass_on(reask, requester)
            return
        if len(reask) < 33 or reask[16:32] != bytes(16) or reask[32] != OP_RENDEZVOUS:
            return
        self.forwarded.append(reask)
        port = DEAD_PORT if self.route == 'rendezvous6' else requester[1]
        if self.firewalls:
            block = elements(reask[RENDEZVOUS_SIZE:])
            assert EXT_READS_HINT_BLOCK in block, 'the requester does not read a block after a hint'
            self.firewalls.requester = struct.unpack_from('<H', block[EXT_REQUESTER_UDP6], 16)[0]
            reask = reask[:RENDEZVOUS_SIZE] + udp6_element(EXT_REQUESTER_UDP6, self.firewalls.to_requester)
            self.unhinted = requester, reask
            if self.firewalls.blocked:
                self.hint(udp6_element(EXT_SERVED_UDP6, DEAD_PORT), delay=0)
        self.pass_on(reask, requester, port)

    def hint(self, block, delay=HINT_DELAY_S):
        """Pass the block of the target's refresh on to the requester that waits for it."""
        if self.unhinted is None or EXT_SERVED_UDP6 not in elements(block):
            return
        requester, reask = self.unhinted
        self.unhinted = None
        self.hints.append(block)
        time.sleep(delay)
        self.firewalls.target = struct.unpack_from('<H', elements(block)[EXT_SERVED_UDP6], 16)[0]
        # <version 1><target hash 16><buddy ID 16><file hash 16><IPv4 4><UDP port 2><options 1>
        self.sock.sendto(bytes([OP_EMULEPROT, OP_NATT_ENDPOINT_HINT, 1]) + self.target_hash + reask[:16]
                         + reask[50:66] + socket.inet_aton(self.address)
                         + struct.pack('<HB', DEAD_PORT if self.route == 'rendezvous6' else self.target_udp[1], 0)
                         + udp6_element(EXT_SERVED_UDP6, self.firewalls.to_target), requester)

    def hello_answer(self):
        name = b'buddy'
        tags = [b'\x02\x01\x00\x01' + struct.pack('<H', len(name)) + name,
                b'\x03\x01\x00\x11' + struct.pack('<I', 0x3C)]
        if self.relays_crypt:
            tags.append(b'\x03\x01\x00' + bytes([CT_MOD_MISCOPTIONS])
                        + struct.pack('<I', MOD_MISCOPT_KADCALLBACK_CRYPT))
        return (self.user_hash + socket.inet_aton(self.address)
                + struct.pack('<HI', self.tcp_port, len(tags)) + b''.join(tags) + bytes(6))

    def serve_link(self):
        try:
            sock = self.listener.accept()[0]
            if self.crypt_late is not None:
                sock = ClientStream(sock, self.user_hash)
            while True:
                protocol, length = struct.unpack('<BI', exact(sock, 5))
                data = exact(sock, length)
                if (protocol, data[0]) == (OP_EDONKEYPROT, OP_HELLO):
                    send(sock, OP_HELLOANSWER, self.hello_answer())
                    self.link = sock
                    self.linked.set()
                elif (protocol, data[0]) == (OP_EMULEPROT, OP_BUDDYPING):
                    sock.sendall(struct.pack('<BIB', OP_EMULEPROT, 1, OP_BUDDYPONG))
        except (EOFError, OSError):
            pass

    def stop(self):
        super().stop()
        self.listener.close()
        if self.link is not None:
            self.link.close()

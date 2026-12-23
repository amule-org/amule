#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A client that waits in an upload queue asks over UDP whether it still has its place.

The argument after the daemon picks the side it plays:
- answer: the daemon uploads. Clients that wait in its queue ask over UDP, and it answers with their
  rank, and with the part status for UDP version 4. It also answers for a file it does not share, tells
  a stranger when its queue is full, obfuscates the answer to a client that wants that, and bans a client
  that asks too often. The daemon is firewalled, and gets the same questions through its Kad buddy.
  With ipv6, it also knows a client by the IPv6 the client advertised.
- ask: the daemon downloads, from sources that put it in their queue and close the connection. Each
  answers its UDP reask differently: with a new rank, plain or obfuscated, with "queue full", with "file
  not found", or not at all. The daemon may connect again only to a source that does not answer, or that
  says its queue is full although the daemon is in it. One source is firewalled, so its reask goes to its
  Kad buddy. One source knows no other source, so it never answers when it is asked for some. The daemon
  must not connect to it at each reask only to ask again. With ipv6, a Kad record also names a client in
  the daemon's upload queue, with the IPv6 of a stranger, who must not get that client's place.

With ipv6 as the third argument some clients and sources are on ::1, which the daemon takes for a public
address (AMULE_TEST_LOOPBACK_IPV6).
"""
import hashlib
import os
from pathlib import Path
import select
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, integer, string, tag as ec_tag
from Ed2kObfuscation import decode, encode
from Ed2kPeer import Peer, refused
from Ed2kServer import OP_IDCHANGE, FakeServer, packet as server_packet
from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_SETREQFILEID, OP_STARTUPLOADREQ, hello, packet,
                      send)
from HostAddresses import private_address
from KadBuddySource import (NODE_VERSION, OP_REASKCALLBACKUDP, SOURCE_PORT, BuddyNode, FakeNode, record,
                            swap_words)
from KadDaemon import kad_stats, start_kad, write_contacts
from KadWire import KADEMLIA2_SEARCH_SOURCE_REQ, KADEMLIA_CALLBACK_REQ, TAG_SOURCEPORT, TAG_SOURCETYPE, tag
from NatTRig import merge_clients, number
from SharedFiles import wait_shared

OP_HELLO, OP_REQUESTFILENAME, OP_REQFILENAMEANSWER, OP_FILESTATUS = 0x01, 0x58, 0x59, 0x50
OP_EMULEPROT, OP_QUEUERANKING, OP_REQUESTSOURCES = 0xC5, 0x60, 0x81
OP_REASKFILEPING, OP_REASKACK, OP_FILENOTFOUND, OP_QUEUEFULL = 0x90, 0x91, 0x92, 0x93
VERSION = 50 << 10  # CT_EMULE_VERSION 0.50
# CT_EMULE_MISCOPTIONS1: Unicode, the UDP version, extended requests 2.
OPTIONS = 1 << 28 | 2 << 8
UDP_VERSION_SHIFT, SOURCE_EXCHANGE = 24, 3 << 12
# CT_EMULE_MISCOPTIONS2: supports and requests the crypt layer.
CRYPT = 1 << 7 | 1 << 8
NAME, SIZE = 'reasked.bin', 1 << 20
# AMULE_TEST_SOURCE_REASK_MIN. The UDP reask goes out UDP_REASK_LEAD before the TCP one.
REASK_S, LEAD_S = 60, 20
# The new rank that a source answers.
ACK = OP_REASKACK, struct.pack('<HH', 0, 3)
# The rank EC gives for a source whose queue is full.
QUEUE_IS_FULL = 0xFFFF
LOWID, BUDDY_CONNECTED = 0x1001, 2
# TEST-NET-2, which IsGoodIP() accepts and nothing answers. It keeps a daemon out of Kad's LAN mode, where
# it would count as reachable, and dial no Kad source over IPv6 as it does not know its own ID.
UNREACHABLE = ('198.51.100.9', 4672, 4662, 8)


def datagram(opcode, body=b''):
    return bytes([OP_EMULEPROT, opcode]) + body


def udp_socket(address):
    sock = socket.socket(socket.AF_INET6 if ':' in address else socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind((address, 0))
    return sock


class Asker:
    """A UDP socket that asks the daemon for a place in its queue."""

    def __init__(self, address, daemon, udp_port, crypt=0):
        self.address, self.daemon, self.udp_port, self.crypt = address, daemon, udp_port, crypt
        self.hash = os.urandom(16)
        self.udp = udp_socket(address)
        self.udp.connect((daemon, udp_port))

    def reask(self, file_hash, sock=None, buddy=None):
        """The daemon's answer to a reask, over UDP or through its buddy: the form, opcode and body, or
        None if none comes before the answer for a file it does not share."""
        sock = sock or self.udp
        for wanted in (file_hash, os.urandom(16)):
            reask = wanted + struct.pack('<HH', 0, 1)
            if buddy:
                buddy.pass_on(bytes(16) + reask, sock.getsockname())
            else:
                # Obfuscated, the daemon must know our hash; a stranger's reask is plain.
                request = datagram(OP_REASKFILEPING, reask)
                sock.send(encode(request, self.daemon_hash, self.address) if self.crypt else request)
        sock.settimeout(10)
        answers = []
        while not answers or answers[-1][1] != OP_FILENOTFOUND:
            form, data = decode(sock.recv(4096), self.hash, self.daemon)
            assert data is not None, 'an answer nobody can read'
            assert form == 'plain' or self.crypt, 'an obfuscated answer to a client without a crypt layer'
            answers.append((form, data[1], data[2:]))
        assert len(answers) <= 2, answers
        return answers[0] if len(answers) == 2 else None


class Waiter(Asker):
    """A client in the daemon's upload queue, with a UDP socket for its reasks. advertises is an (IPv6
    or None, UDP port) and tcp_port a port that it tells the daemon in its hello."""

    def __init__(self, address, daemon, peer_port, udp_port, file_hash, udp_version=4, crypt=0,
                 advertises=None, tcp_port=None):
        super().__init__(address, daemon, udp_port, crypt)
        ipv6, port = advertises or (None, self.udp.getsockname()[1])
        with socket.socket(self.udp.family) as sock:
            sock.bind((address, 0))
            sock.settimeout(10)
            sock.connect((daemon, peer_port))
            # Its client ID is its IPv4, or a LowID.
            identity = dict(lowid=port) if ':' in address else {}
            send(sock, OP_HELLO, hello(os.urandom(4).hex().encode(), '0.0.0.0' if identity else address,
                                       tcp_port or sock.getsockname()[1], user_hash=self.hash, version=VERSION,
                                       options=OPTIONS | udp_version << UDP_VERSION_SHIFT,
                                       kad=(crypt, port), ipv6=ipv6, **identity))
            while (answer := packet(sock))[1] != OP_HELLOANSWER:
                pass
            self.daemon_hash = answer[2][:16]
            send(sock, OP_STARTUPLOADREQ, file_hash)
            while (answer := packet(sock))[:2] != (OP_EMULEPROT, OP_QUEUERANKING):
                assert answer[1] != OP_ACCEPTUPLOADREQ, 'a waiting client got a slot'
            self.rank = struct.unpack_from('<H', answer[2])[0]


def log_in(ec, server, address):
    """Connect the daemon to server, which tells it its IP: obfuscated UDP is keyed with that."""
    assert ec.call(C['EC_OP_SERVER_ADD'], [
        string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
    assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
    assert server.wait_login(30), 'the daemon did not log in'


def ipv4_int(address):
    return int.from_bytes(socket.inet_aton(address), 'little')


def ipv6_conf(ipv6):
    # Listens on [::], and names ::1 as its IPv6, which keys its obfuscated UDP.
    return dict(Address='', AdvertiseIPv6Mode=1) if ipv6 else {}


def answer(binary, root, ipv6):
    for name in (NAME, 'other.bin'):
        (root / 'Incoming' / name).write_bytes(os.urandom(SIZE))
    ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
    buddy = BuddyNode(private_address(), SIZE, relays_crypt=False)
    write_contacts(root, [(buddy.address, buddy.port, SOURCE_PORT, NODE_VERSION), UNREACHABLE])
    # Below 10 kB/s the daemon has its minimum of two upload slots.
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToED2K=1, ConnectToKad=1,
                     FilterLanIPs=0, MaxUpload=5, **ipv6_conf(ipv6))
    # A LowID, so the daemon looks for a buddy. ID, flags, aux port, its IP, obfuscation port, its port.
    server = FakeServer(login_reply=server_packet(OP_IDCHANGE, struct.pack(
        '<6I', LOWID, 0, 0, ipv4_int('127.0.0.1'), 0, peer_port)))
    holders = []
    buddy.start()
    try:
        with running_daemon(binary, root, ports,
                            env=daemon_env(root, AMULE_TEST_FIND_BUDDY_AFTER_S=2,
                                           AMULE_TEST_LOOPBACK_IPV6=int(ipv6))) as (proc, ec):
            # By name: the daemon adds no server with a loopback address.
            log_in(ec, server, 'localhost')
            start_kad(ec, proc)
            hashes = wait_shared(proc, ec, [NAME, 'other.bin'], 60)
            wanted, other = hashes[NAME], hashes['other.bin']
            for index in (2, 3):
                holders.append(Peer(f'127.0.0.{index}', '127.0.0.1', peer_port, f'holder-{index}', wanted))
                assert holders[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), 'a slot holder got no slot'
            waiting = []

            def waiter(address=None, **options):
                waiting.append(address)
                found = Waiter(address or f'127.0.1.{len(waiting)}', '::1' if address else '127.0.0.1',
                               peer_port, udp_port, wanted, **options)
                assert found.rank == len(waiting), f'client {len(waiting)} got rank {found.rank}'
                return found

            first, old, private = waiter(), waiter(udp_version=3), waiter(crypt=CRYPT)

            def check(client, expected, *args, **how):
                got = client.reask(*args, **how)
                assert got == expected, f'{client.address} {how}: {got}, expected {expected}'

            def rank(value, form='plain'):
                # Version 4 adds the part status: a part count of 0, as the file is complete.
                return form, OP_REASKACK, struct.pack('<HH', 0, value)

            check(first, rank(1), wanted)
            check(old, ('plain', OP_REASKACK, struct.pack('<H', 2)), wanted)
            check(private, rank(3, 'obfuscated'), wanted)
            # Not the file it waits for.
            check(first, None, other)
            # From another port of the only client at its address: its NAT moved it.
            with udp_socket(old.address) as moved:
                moved.connect(('127.0.0.1', udp_port))
                check(old, ('plain', OP_REASKACK, struct.pack('<H', 2)), wanted, moved)
            if ipv6:
                with udp_socket('::1') as sock, udp_socket('::1') as elsewhere:
                    for each in (sock, elsewhere):
                        each.connect(('::1', udp_port))
                    # It queued over IPv4 and asks from the IPv6 it advertised.
                    moved = waiter(advertises=sock.getsockname()[:2])
                    check(moved, rank(4), wanted, sock)
                    # That address is not proven, so it counts only with the right port, and for one client.
                    check(moved, None, wanted, elsewhere)
                    waiter(advertises=sock.getsockname()[:2])
                    check(moved, None, wanted, sock)
                    # A client that said hello from the address comes before both, also from a new port.
                    plain6 = waiter('::1')
                    check(plain6, rank(6), wanted, sock)
                check(plain6, rank(6), wanted)
                private6 = waiter('::1', crypt=CRYPT)
                check(private6, rank(7, 'obfuscated'), wanted)
            # Each reask so far came early. The daemon bans at a score of 10, 3 for each.
            hasty = waiter()
            for number_ in (1, 2, 3):
                assert hasty.reask(wanted) is not None, f'reask {number_} got no answer'
            hasty.udp.send(datagram(OP_REASKFILEPING, wanted + struct.pack('<HH', 0, 1)))
            wait_for(proc, 'the hasty client banned',
                     lambda: refused(hasty.address, peer_port, '127.0.0.1'), 10)
            # What comes through its buddy does not count towards a ban.
            wait_for(proc, 'the buddy link', lambda: kad_stats(ec).get(
                C['EC_TAG_STATS_BUDDY_STATUS'], (None,))[0] == BUDDY_CONNECTED, 60)
            check(first, rank(1), wanted, buddy=buddy)
            check(old, ('plain', OP_REASKACK, struct.pack('<H', 2)), wanted, buddy=buddy)
            check(private, rank(3, 'obfuscated'), wanted, buddy=buddy)
            check(first, None, other, buddy=buddy)
            stranger = Asker('127.0.2.1', '127.0.0.1', udp_port)
            for full in (False, True):
                if full:
                    no_queue = integer(C['EC_TAG_CORETW_UL_QUEUE'], 0)
                    assert ec.call(C['EC_OP_SET_PREFERENCES'], [
                        ec_tag(C['EC_TAG_PREFS_CORETWEAKS'], children=[no_queue])])[0] == C['EC_OP_NOOP']
                for how in ({}, {'buddy': buddy}):
                    check(stranger, ('plain', OP_QUEUEFULL, b'') if full else None, wanted, **how)
    finally:
        server.close()
        buddy.stop()
        for holder in holders:
            holder.close()


class Source(threading.Thread):
    """A source of the file that puts the daemon in its queue, closes the connection, and answers its
    UDP reask with reply: an opcode and a body, or None. Without a rank it says nothing over TCP, as a
    source with a full queue. With a buddy, a (address, UDP port), it is firewalled: it has a LowID, and
    connects only when the buddy calls it. With exchange it can be asked for sources, and never answers."""

    def __init__(self, name, address, file_hash, reply, rank=5, crypt=0, buddy=None, exchange=False):
        super().__init__(daemon=True)
        self.name, self.address, self.file_hash = name, address, file_hash
        self.reply, self.rank, self.crypt, self.buddy = reply, rank, crypt, buddy
        self.options = OPTIONS | 4 << UDP_VERSION_SHIFT | (SOURCE_EXCHANGE if exchange else 0)
        self.asked_for_sources = 0
        self.hash = hashlib.md5(name.encode()).digest()
        self.udp = udp_socket(address)
        self.listener = socket.socket(self.udp.family)
        self.listener.bind((address, 0))
        self.listener.listen(4)
        self.port = self.listener.getsockname()[1]
        self.connected, self.reasks, self.errors = [], [], []
        self.daemon_hash = None
        self.start()

    def run(self):
        while True:
            try:
                ready = select.select([self.listener, self.udp], [], [])[0]
                if self.listener in ready:
                    with self.listener.accept()[0] as sock:
                        self.queue(sock)
                if self.udp in ready:
                    data, daemon = self.udp.recvfrom(4096)
                    form, data = decode(data, self.hash, daemon[0])
                    assert data is not None and data[:2] == datagram(OP_REASKFILEPING), (
                        f'{form} datagram {data!r}')
                    assert form == ('obfuscated' if self.crypt else 'plain'), f'a {form} reask'
                    self.answer(data[2:], daemon)
            except (OSError, ValueError):
                if self.listener.fileno() == -1:
                    return
            except (EOFError, AssertionError) as error:
                self.errors.append(f'{self.name}: {error!r}')

    def hello(self):
        identity = {'lowid': self.port} if self.buddy or ':' in self.address else {}
        return hello(self.name.encode(), '0.0.0.0' if identity else self.address, self.port,
                     user_hash=self.hash, version=VERSION, options=self.options,
                     kad=(self.crypt, self.udp.getsockname()[1]), buddy=self.buddy, **identity)

    def call(self, daemon):
        """Connect to the daemon, as a firewalled source its buddy asked to."""
        try:
            with socket.socket() as sock:
                sock.bind((self.address, 0))
                sock.connect(daemon)
                send(sock, OP_HELLO, self.hello())
                self.queue(sock)
        except (OSError, EOFError, ValueError, AssertionError) as error:
            self.errors.append(f'{self.name}: {error!r}')

    def queue(self, sock):
        """Put the daemon in our queue: up to its upload request and our rank."""
        self.connected.append(time.monotonic())
        sock.settimeout(20)
        while True:
            _, opcode, data = packet(sock)
            if opcode == OP_HELLO:
                self.daemon_hash = data[1:17]
                # Unlike the hello, its answer has no size byte before the hash.
                send(sock, OP_HELLOANSWER, self.hello()[1:])
            elif opcode == OP_REQUESTFILENAME:
                send(sock, OP_REQFILENAMEANSWER,
                     self.file_hash + struct.pack('<H', len(NAME)) + NAME.encode())
            elif opcode == OP_SETREQFILEID:
                send(sock, OP_FILESTATUS, self.file_hash + bytes(2))
            elif opcode == OP_REQUESTSOURCES:
                self.asked_for_sources += 1
            elif opcode == OP_STARTUPLOADREQ:
                if self.rank is not None:
                    sock.sendall(struct.pack('<BIBH', OP_EMULEPROT, 13, OP_QUEUERANKING, self.rank)
                                 + bytes(10))
                return

    def answer(self, reask, daemon):
        # <file hash 16><part count 2, 0 for no part yet><complete sources 2>
        assert reask[:16] == self.file_hash and len(reask) >= 20, reask.hex()
        self.reasks.append(time.monotonic())
        if self.reply is not None:
            reply = datagram(*self.reply)
            self.udp.sendto(encode(reply, self.daemon_hash, self.address) if self.crypt else reply, daemon)

    def close(self):
        self.listener.close()
        self.udp.close()


class SourceNode(FakeNode):
    """The daemon's only live Kad contact. It knows the sources on IPv6, and the firewalled one, whose
    buddy it is."""

    def __init__(self, address, file_hash, ipv6):
        super().__init__(address, with_buddy_hash=False)
        self.firewalled = Source('firewalled', address, file_hash, ACK, buddy=(address, self.port))
        self.sources = [self.firewalled]
        self.named = None  # (user hash, TCP port) of a record for ::1, sent before the others
        if ipv6:
            self.sources += [Source('ranked6', '::1', file_hash, ACK),
                             Source('private6', '::1', file_hash, ACK, crypt=CRYPT),
                             Source('gone6', '::1', file_hash, (OP_FILENOTFOUND,))]

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_SEARCH_SOURCE_REQ:
            def on_ipv6(port):
                # A source on IPv6 is one no buddy serves (type 7), with its address in hexadecimal.
                return [tag(TAG_SOURCETYPE, 0x09, 7), tag(TAG_SOURCEPORT, 0x08, port),
                        tag(b'ip6', 0x02, socket.inet_pton(socket.AF_INET6, '::1').hex().encode())]

            if self.named:
                user_hash, port = self.named
                self.send_records(peer, body[:16], [on_ipv6(port)], swap_words(user_hash))
            for source in self.sources:
                tags = (record(self.sock.getsockname()[0], self.port, with_size=False) if source.buddy
                        else on_ipv6(source.port))
                self.send_records(peer, body[:16], [tags], swap_words(source.hash))
        elif opcode == KADEMLIA_CALLBACK_REQ:
            threading.Thread(target=self.firewalled.call, daemon=True,
                             args=((peer[0], struct.unpack_from('<H', body, 32)[0]),)).start()
        else:
            super().handle(opcode, body, peer)

    def handle_client(self, opcode, body, peer):
        # <buddy ID 16>, then the reask.
        if opcode == OP_REASKCALLBACKUDP:
            try:
                self.firewalled.answer(body[16:], peer)
            except (OSError, AssertionError) as error:
                self.firewalled.errors.append(f'{self.firewalled.name}: {error!r}')


def ask(binary, root, ipv6):
    address = private_address()
    file_hash = os.urandom(16)
    (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(SIZE))
    ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
    write_amule_conf(root, ec_port, **{'Address': address, **ipv6_conf(ipv6)}, Port=peer_port,
                     UDPPort=udp_port, ConnectToED2K=1, ConnectToKad=1, FilterLanIPs=0, MaxUpload=5)
    sources = {name: Source(name, address, file_hash, *behaviour) for name, behaviour in {
        'ranked': (ACK,),
        'private': (ACK, 5, CRYPT),
        'full': ((OP_QUEUEFULL,), None),
        # It says that its queue is full although the daemon is in it.
        'confused': ((OP_QUEUEFULL,),),
        'gone': ((OP_FILENOTFOUND,),),
        'silent': (None,),
        'lone': (ACK, 5, 0, None, True),
    }.items()}
    listed = ','.join(f'{address}:{source.port}' for source in sources.values())
    node = SourceNode(address, file_hash, ipv6)
    sources.update((source.name, source) for source in node.sources)
    write_contacts(root, [(address, node.port, SOURCE_PORT, NODE_VERSION), UNREACHABLE])
    # The daemon asks for sources only while it is connected.
    server = FakeServer(address, client_id=ipv4_int(address))
    holders, stranger = [], udp_socket('::1') if ipv6 else None
    node.start()
    try:
        with running_daemon(binary, root, ports,
                            env=daemon_env(root, AMULE_TEST_SOURCE_REASK_MIN=1,
                                           AMULE_TEST_LOOPBACK_IPV6=int(ipv6))) as (proc, ec):
            log_in(ec, server, address)
            start_kad(ec, proc)
            if ipv6:
                shared = wait_shared(proc, ec, ['shared.bin'], 60)['shared.bin']
                for index in (2, 3):
                    holders.append(Peer(f'127.0.0.{index}', '127.0.0.1', peer_port, f'holder-{index}', shared))
                    assert holders[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), 'a slot holder got no slot'
                # The stranger takes the daemon's connection and says nothing, so nothing proves its address.
                # The client in the queue has the same ports, so only the address tells them apart.
                holders.append(socket.create_server(('::1', 0), family=socket.AF_INET6))
                port = holders[-1].getsockname()[1]
                waiting = Waiter('127.0.1.1', '127.0.0.1', peer_port, udp_port, shared, tcp_port=port,
                                 advertises=(None, stranger.getsockname()[1]))
                node.named = waiting.hash, port
            link = f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|sources,{listed}|/'
            assert add_link(ec, link) == C['EC_OP_NOOP']

            def healthy(ready):
                errors = [error for source in sources.values() for error in source.errors]
                assert not errors, errors
                return ready()

            clients = {}

            def ranks():
                """The rank the daemon has at each source it still has."""
                return {fields[C['EC_TAG_CLIENT_NAME']].rstrip(b'\0').decode():
                        number(fields, 'EC_TAG_CLIENT_REMOTE_QUEUE_RANK')
                        for fields in merge_clients(ec, clients).values()
                        if C['EC_TAG_CLIENT_NAME'] in fields}

            def without(events):
                return [name for name, source in sources.items() if not getattr(source, events)]

            wait_for(proc, lambda: f'every source connected; not: {without("connected")}',
                     lambda: healthy(lambda: not without('connected')), 60)
            if ipv6:
                assert select.select([holders[-1]], [], [], 10)[0], 'the daemon did not take the record'
                stranger.connect(('::1', udp_port))
                got = waiting.reask(shared, stranger)
                assert got is None, f'the daemon took a stranger for a client in its queue: {got}'
                got = waiting.reask(shared)
                assert got == ('plain', OP_REASKACK, struct.pack('<HH', 0, 1)), got
            # Each closed right after its rank, the last packet it sent.
            first = {name: source.rank or QUEUE_IS_FULL for name, source in sources.items()}
            wait_for(proc, lambda: f'the first ranks {first}; ranks: {ranks()}',
                     lambda: healthy(lambda: first.items() <= ranks().items()), 10)
            # Asked again at each reask, it would get none over UDP. This shows only on a machine that has
            # been up for longer than the 160 minutes between two such requests.
            assert sources['lone'].asked_for_sources == 1, sources['lone'].asked_for_sources
            wait_for(proc, lambda: f'every source asked over UDP; not: {without("reasks")}',
                     lambda: healthy(lambda: not without('reasks')), REASK_S)
            for name, source in sources.items():
                waited = source.reasks[0] - source.connected[0]
                assert waited >= REASK_S - LEAD_S - 5, f'{name}: asked over UDP after {waited:.0f} s'
            ranked = [name for name, source in sources.items() if source.reply == ACK]
            wait_for(proc, lambda: f'the new ranks; ranks: {ranks()}',
                     lambda: healthy(lambda: all(ranks().get(name) == 3 for name in ranked)), 5)
            again = [sources[name] for name in ('silent', 'confused')]
            wait_for(proc, 'the sources without an answer connected again',
                     lambda: healthy(lambda: all(len(s.connected) > 1 for s in again)), LEAD_S + 15)
            time.sleep(3)
            for name, source in sources.items():
                assert source in again or len(source.connected) == 1, (
                    f'{name}: answered over UDP, but asked over TCP too')
    finally:
        server.close()
        node.stop()
        for each in (*sources.values(), *holders, *([stranger] if stranger else [])):
            each.close()


CASES = {'answer': answer, 'ask': ask}


def run(binary, case, ipv6):
    if private_address() is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)
    with tempfile.TemporaryDirectory(prefix='amule-udp-reask-') as directory:
        for name in ('Incoming', 'Temp'):
            (Path(directory) / name).mkdir()
        CASES[case](binary, Path(directory), ipv6)
    print(f'{case}: every UDP reask went as expected')


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or sys.argv[2] not in CASES or sys.argv[3:] not in ([], ['ipv6']):
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)} [ipv6]')
    retry_port_collisions(run, sys.argv[1], sys.argv[2], bool(sys.argv[3:]))

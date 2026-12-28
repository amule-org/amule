#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon answers each packet type when it comes whole, and runs on when it comes damaged.

These are packet types that other integration tests send only undamaged or not at all. Each one goes out
whole, where the daemon must keep the connection, and give the answer if there is one. Then it goes out
damaged: cut short at every length, with bytes after it, and with each byte in turn set to 0 and to 255,
which gives wrong counts, lengths and types. A request the daemon always answers follows each, so the test
knows that the packet was handled. A failed assertion ends the daemon (DAEMON_ARGS), so the test also fails
on one. The argument after the daemon picks who sends:
- client: an eD2k client, over TCP and UDP.
- browse: a client the user asked for its shared files. Its answers are read only then.
- kad: a Kad node.
- kad_hello: Kad nodes of every version, each with hellos that carry a UDP key. Lookups then ask them.
- server: the connected eD2k server over TCP, and the others over UDP.
"""
import itertools
import os
from pathlib import Path
import select
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, exact, integer, string, tag as ec_tag
from Ed2kServer import (OP_SEARCHREQUEST, OP_SEARCHRESULT, OP_SERVERLIST, OP_SERVERMESSAGE,
                        ST_SERVERNAME, FakeServer, string_tag)
from Ed2kWire import OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_SETREQFILEID, OP_STARTUPLOADREQ, hello
from KadDaemon import UDP_KEY_SECRET, kad_id, running_kad_daemon, verify_key
from KadWire import (KADEMLIA2_BOOTSTRAP_REQ, KADEMLIA2_BOOTSTRAP_RES, KADEMLIA2_HELLO_REQ, KADEMLIA2_HELLO_RES,
                     KADEMLIA2_PING, KADEMLIA2_PONG, KADEMLIA2_PUBLISH_NOTES_REQ, KADEMLIA2_PUBLISH_RES,
                     KADEMLIA2_REQ, KADEMLIA2_SEARCH_NOTES_REQ, KADEMLIA2_SEARCH_RES, SENDER_KEY,
                     TAG_DESCRIPTION, TAG_FILENAME, TAG_FILESIZE, decrypted, encrypted, kad2_hello, tag,
                     unpack_kad_packet)
from NatTRig import merge_clients, number
from SharedFiles import PARTSIZE, ZERO_PART_HASH, md4, part_met, wait_shared
from StoredSearch import search_record

ED2K, EMULE, PACKED, ED2KV2, KAD, KAD_PACKED = 0xE3, 0xC5, 0xD4, 0xF4, 0xE4, 0xE5
OP_FILEREQANSNOFIL, OP_END_OF_DOWNLOAD, OP_ASKSHAREDFILES, OP_ASKSHAREDFILESANSWER = 0x48, 0x49, 0x4A, 0x4B
OP_CHANGE_CLIENT_ID, OP_FILESTATUS, OP_OUTOFPARTREQS, OP_REQUESTFILENAME = 0x4D, 0x50, 0x57, 0x58
OP_CHANGE_SLOT, OP_QUEUERANK, OP_ASKSHAREDDIRS, OP_ASKSHAREDFILESDIR = 0x5B, 0x5C, 0x5D, 0x5E
OP_ASKSHAREDDIRSANS, OP_ASKSHAREDFILESDIRANS, OP_ASKSHAREDDENIEDANS = 0x5F, 0x60, 0x61
OP_CHANGE_CLIENT_IP, OP_SENDINGPART = 0xAC, 0x46
# The eMule protocol's.
OP_QUEUERANKING, OP_FILEDESC, OP_ANSWERSOURCES, OP_REQUESTPREVIEW, OP_PREVIEWANSWER = 0x60, 0x61, 0x82, 0x90, 0x91
OP_COMPRESSEDPART, OP_REQUESTSOURCES, OP_ANSWERSOURCES2 = 0x40, 0x81, 0x84
OP_MULTIPACKET, OP_MULTIPACKETANSWER, OP_PUBLICIP_REQ, OP_PUBLICIP_ANSWER = 0x92, 0x93, 0x97, 0x98
OP_AICHREQUEST, OP_AICHANSWER, OP_AICHFILEHASHANS, OP_AICHFILEHASHREQ = 0x9B, 0x9C, 0x9D, 0x9E
OP_BUDDYPING, OP_BUDDYPONG, OP_REQUESTPARTS_I64 = 0x9F, 0xA0, 0xA3
# Over UDP.
OP_REASKFILEPING, OP_REASKACK, OP_FILENOTFOUND, OP_QUEUEFULL = 0x90, 0x91, 0x92, 0x93
OP_NATT_SOURCE_ECHO = 0xAB
KADEMLIA2_HELLO_RES_ACK, KADEMLIA_SEARCH_RES, KADEMLIA_SEARCH_NOTES_RES = 0x22, 0x38, 0x3A
KADEMLIA_SEARCH_NOTES_REQ, KADEMLIA_PUBLISH_RES = 0x32, 0x48
# A server's.
OP_REJECT, OP_SERVERSTATUS = 0x05, 0x34
OP_GLOBSERVSTATREQ, OP_GLOBSERVSTATRES, OP_GLOBSEARCHRES = 0x96, 0x97, 0x99
OP_SERVER_DESC_REQ, OP_SERVER_DESC_RES = 0xA2, 0xA3
OP_GLOBSEARCHREQS = (0x90, 0x92, 0x98)
ST_DESCRIPTION = 0x0B

# CT_EMULE_MISCOPTIONS1: AICH, Unicode, UDP version 4, zlib, source exchange 3, comments, multipacket.
OPTIONS = 1 << 29 | 1 << 28 | 4 << 24 | 1 << 20 | 3 << 12 | 2 << 8 | 1 << 4 | 1 << 1
VERSION = 50 << 10
# CT_EMULE_MISCOPTIONS2: files over 4 GB.
LARGE_FILES = 1 << 4
SHARED, WANTED, LARGE = 'shared.bin', 'wanted.bin', 'large.bin'
SHARED_SIZE, WANTED_SIZE, LARGE_SIZE = 1 << 20, 20 << 20, (1 << 32) + 1
INCOMPLETE = b'!Incomplete Files'  # OP_INCOMPLETE_SHARED_FILES
BLOCK = 184320
AICH_SIZE = 20
ANSWER_S = 10
CLOSED_WAIT_S = 0.02

# A new address and ID for each peer, so no ban, flood limit or dead source mark reaches the next one.
addresses = (f'127.0.{net}.{host}' for net in range(1, 256) for host in range(1, 255))
low_ids = itertools.count(1)


def damaged(body):
    """body cut short at every length, with bytes after it, and with one byte set to 0 or 255."""
    return ([body[:end] for end in range(len(body))] + [body + bytes(8)]
            + [body[:at] + bytes([value]) + body[at + 1:]
               for at in range(len(body)) for value in (0, 255) if body[at] != value])


def text(value):
    return struct.pack('<H', len(value)) + value


def frame(protocol, opcode, body=b''):
    return struct.pack('<BIB', protocol, len(body) + 1, opcode) + body


class Client:
    """An eD2k client that has said hello to the daemon."""

    def __init__(self, port, options2=0):
        self.address = next(addresses)
        self.name = f'peer-{self.address}'
        self.sock = socket.socket()
        self.sock.bind((self.address, 0))
        self.sock.settimeout(ANSWER_S)
        self.sock.connect(('127.0.0.1', port))
        # A LowID: the daemon takes no source with a loopback address as its HighID.
        self.send(ED2K, 0x01, hello(self.name.encode(), self.address, self.sock.getsockname()[1],
                                    version=VERSION, options=OPTIONS, lowid=next(low_ids),
                                    kad=(options2, 0)))
        self.wait(OP_HELLOANSWER)

    def send(self, protocol, opcode, body=b''):
        self.sock.sendall(frame(protocol, opcode, body))

    def receive(self):
        protocol, size = struct.unpack('<BI', exact(self.sock, 5))
        data = exact(self.sock, size)
        if protocol == PACKED:
            protocol, data = EMULE, data[:1] + zlib.decompress(data[1:])
        return protocol, data[0], data[1:]

    def wait(self, opcode):
        while (received := self.receive())[1] != opcode:
            pass
        return received[2]

    def ask(self, protocol, opcode, body):
        """What the daemon sends between this packet and its answer to a request for our address, or
        None when it closes the connection."""
        answers = []
        try:
            self.sock.sendall(frame(protocol, opcode, body) + frame(EMULE, OP_PUBLICIP_REQ))
            while (received := self.receive())[:2] != (EMULE, OP_PUBLICIP_ANSWER) or (
                    (protocol, opcode) == (EMULE, OP_PUBLICIP_REQ) and not answers):
                answers.append(received)
        except (EOFError, ConnectionError):
            self.sock.close()
            return None
        return answers


def answered(answers, opcode, label):
    found = [data for _, received, data in answers or () if received == opcode]
    assert found, f'{label}: no answer with opcode {opcode:#x}, but {answers}'
    return found[0]


def client(binary, root):
    for name in ('Incoming', 'Temp'):
        (root / name).mkdir()
    (root / 'Incoming' / SHARED).write_bytes(os.urandom(SHARED_SIZE))
    # A file over 4 GB with its first part downloaded, so it is shared too.
    part_hashes = [ZERO_PART_HASH] * (LARGE_SIZE // PARTSIZE + 1)
    large = md4(b''.join(part_hashes))
    with (root / 'Temp' / '001.part').open('wb') as part:
        part.truncate(PARTSIZE)
    (root / 'Temp' / '001.part.met').write_bytes(part_met(
        large, LARGE, LARGE_SIZE, [(PARTSIZE, LARGE_SIZE)], part_hashes))
    ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
    # Everybody may see the shared files, and many clients may connect at once.
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, FilterLanIPs=0, SeeShare=0,
                     MaxConnectionsPerFiveSeconds=1000)
    with running_daemon(binary, root, ports) as (proc, ec):
        shared = wait_shared(proc, ec, [SHARED, LARGE], 60)[SHARED]
        wanted = os.urandom(16)
        assert add_link(ec, f'ed2k://|file|{WANTED}|{WANTED_SIZE}|{wanted.hex()}|/') == C['EC_OP_NOOP']
        aich = Client(peer_port).ask(EMULE, OP_AICHFILEHASHREQ, shared)
        aich = answered(aich, OP_AICHFILEHASHANS, 'AICH root request')
        assert aich[:16] == shared and len(aich) == 16 + AICH_SIZE, aich.hex()
        root_hash = aich[16:]
        record = (os.urandom(16) + socket.inet_aton('198.51.100.3') + struct.pack('<HI', 4662, 2)
                  + tag(TAG_FILENAME, 0x02, b'song.mp3') + tag(TAG_FILESIZE, 0x03, 4096))
        sources = struct.pack('<H', 1) + struct.pack('<IHIH', 0x03643312, 4662, 0, 0) + os.urandom(16)

        # The file name request carries the asker's part status, none here, and its count of complete
        # sources. That count must not be read as two more requests.
        name_request = bytes([OP_REQUESTFILENAME, 0, 0, OP_REQUESTFILENAME, OP_REQUESTFILENAME])

        def asks(file_hash):
            return file_hash + name_request + bytes([OP_SETREQFILEID, OP_AICHFILEHASHREQ])

        def asked(file_hash, options2=0):
            """A client that asked for a file. If the daemon downloads the file, it is a source now, and
            some answers are read only from a source."""
            peer = Client(peer_port, options2)
            peer.ask(EMULE, OP_MULTIPACKET, asks(file_hash))
            return peer

        def downloading():
            """A client with an upload slot, for a file that the daemon has one part of."""
            peer = asked(large, LARGE_FILES)
            peer.send(ED2K, OP_STARTUPLOADREQ, large)
            peer.wait(OP_ACCEPTUPLOADREQ)
            return peer

        def sender(opcode, complete):
            """The client that can make the daemon read all of this packet."""
            if opcode == OP_REQUESTPARTS_I64 and complete:
                return downloading()
            return asked(shared if opcode == OP_END_OF_DOWNLOAD else wanted)
        # (protocol, opcode, body, the opcode of the answer to the whole packet, or None)
        packets = [
            (ED2K, OP_FILEREQANSNOFIL, wanted, None),
            (ED2K, OP_QUEUERANK, struct.pack('<I', 7), None),
            (ED2K, OP_END_OF_DOWNLOAD, shared, None),
            (ED2K, OP_OUTOFPARTREQS, b'', None),
            (ED2K, OP_CHANGE_CLIENT_ID, struct.pack('<II', 0x12345678, 0x03643312), None),
            (ED2K, OP_CHANGE_CLIENT_IP, socket.inet_pton(socket.AF_INET6, '2606:4700::1111'), None),
            (ED2K, OP_CHANGE_SLOT, bytes(4), None),
            (ED2K, OP_ASKSHAREDFILES, b'', OP_ASKSHAREDFILESANSWER),
            (ED2K, OP_ASKSHAREDFILESANSWER, struct.pack('<I', 1) + record, None),
            (ED2K, OP_ASKSHAREDDIRS, b'', OP_ASKSHAREDDIRSANS),
            (ED2K, OP_ASKSHAREDFILESDIR, text(b'Incoming'), OP_ASKSHAREDFILESDIRANS),
            (ED2K, OP_ASKSHAREDFILESDIR, text(INCOMPLETE), OP_ASKSHAREDFILESDIRANS),
            (ED2K, OP_ASKSHAREDDIRSANS, struct.pack('<I', 1) + text(b'music'), None),
            (ED2K, OP_ASKSHAREDFILESDIRANS, text(b'music') + struct.pack('<I', 1) + record, None),
            (ED2K, OP_ASKSHAREDDENIEDANS, b'', None),
            (EMULE, OP_MULTIPACKET, asks(shared), OP_MULTIPACKETANSWER),
            (EMULE, OP_MULTIPACKETANSWER, wanted + bytes([OP_FILESTATUS]) + struct.pack('<HB', 3, 7), None),
            (EMULE, OP_REQUESTPARTS_I64, large + struct.pack('<6Q', 0, 0, 0, BLOCK, 0, 0), None),
            (EMULE, OP_QUEUERANKING, struct.pack('<H', 5) + bytes(10), None),
            (EMULE, OP_ANSWERSOURCES, wanted + sources, None),
            (EMULE, OP_ANSWERSOURCES2, b'\x03' + wanted + sources, None),
            (EMULE, OP_FILEDESC, b'\x03' + struct.pack('<I', 4) + b'fine', None),
            (EMULE, OP_REQUESTPREVIEW, wanted, None),
            (EMULE, OP_PREVIEWANSWER, wanted + b'\x00', None),
            (EMULE, OP_PUBLICIP_ANSWER, socket.inet_aton('198.51.100.4'), None),
            (EMULE, OP_PUBLICIP_REQ, b'', OP_PUBLICIP_ANSWER),
            (EMULE, OP_AICHREQUEST, shared + struct.pack('<H', 0) + root_hash, OP_AICHANSWER),
            (EMULE, OP_AICHANSWER, wanted + struct.pack('<H', 0) + root_hash + struct.pack('<HH', 0, 0), None),
            (EMULE, OP_AICHFILEHASHANS, wanted + root_hash, None),
            (EMULE, OP_AICHFILEHASHREQ, shared, OP_AICHFILEHASHANS),
            (EMULE, OP_BUDDYPING, b'', None),
            (EMULE, OP_BUDDYPONG, b'', None),
            (ED2KV2, OP_QUEUERANK, b'\x01' + tag(b'\x01', 0x03, 9), None),
            (PACKED, OP_AICHFILEHASHREQ, zlib.compress(shared), OP_AICHFILEHASHANS),
        ]
        peer, total = None, 0
        for protocol, opcode, body, answer in packets:
            label = f'packet {protocol:#x}/{opcode:#x}'
            for data in [body, *damaged(body)]:
                if peer is None:
                    # A slot takes a second, and a packet that is cut short needs none.
                    peer = sender(opcode, len(data) >= len(body))
                answers = peer.ask(protocol, opcode, data)
                total += 1
                alive(proc, f'{label} of {len(data)} of {len(body)} bytes: {data.hex()}', answers is None)
                if data is body:
                    # The daemon asked for no recovery data; AICHAnswerIntegrationTest answers a request.
                    assert answers is not None or opcode == OP_AICHANSWER, f'{label}: disconnected'
                    if answer is not None:
                        check_answer(answered(answers, answer, label), answer, shared, root_hash)
                    if opcode == OP_REQUESTPARTS_I64:
                        while not any(received in (OP_COMPRESSEDPART, OP_SENDINGPART)
                                      for _, received, _ in answers):
                            answers = [peer.receive()]
                if opcode == OP_AICHREQUEST:
                    if len(data) == len(body):
                        answered(answers, OP_AICHANSWER, f'{label}: {data.hex()}')
                    # The fifth request in a row gets a client banned.
                    if answers is not None:
                        peer.sock.close()
                        answers = None
                if answers is None:
                    peer = None
            # A repeated request can get a client banned.
            if peer is not None:
                peer.sock.close()
                peer = None
        # The answers to a repeated request would make a small packet large.
        for request in (name_request, bytes([OP_SETREQFILEID]), bytes([OP_AICHFILEHASHREQ]),
                        bytes([OP_REQUESTSOURCES])):
            for count in (1, 2):
                answers = Client(peer_port).ask(EMULE, OP_MULTIPACKET, shared + request * count)
                assert (answers is None) == (count == 2), f'{count} of {request.hex()}: {answers}'
        # Only a client that supports files over 4 GB gets such a file, and only then is it counted.
        for opcode, body, answer, count in (
                (OP_ASKSHAREDFILES, b'', OP_ASKSHAREDFILESANSWER, 2),
                (OP_ASKSHAREDFILESDIR, text(INCOMPLETE), OP_ASKSHAREDFILESDIRANS, 1)):
            data = answered(Client(peer_port, LARGE_FILES).ask(ED2K, opcode, body), answer, 'a list')
            assert data[len(body):len(body) + 4] == struct.pack('<I', count) and large in data, data
        total += client_udp(proc, udp_port, shared)
        Client(peer_port).sock.close()
        return f'{total} packets of a client'


def check_answer(data, opcode, shared, root_hash):
    if opcode == OP_ASKSHAREDFILESANSWER:
        assert data[:4] == struct.pack('<I', 1) and shared in data and SHARED.encode() in data, data
        assert LARGE.encode() not in data, 'a file over 4 GB for a client that does not support it'
    elif opcode == OP_ASKSHAREDFILESDIRANS:
        name, listed = (INCOMPLETE, 0) if INCOMPLETE in data else (b'Incoming', 1)
        assert data[:len(name) + 6] == text(name) + struct.pack('<I', listed), data
        assert (shared in data) == bool(listed), data
    elif opcode == OP_AICHANSWER:
        assert data[:16] == shared and data[18:38] == root_hash and len(data) > 100, (
            f'no recovery data: {len(data)} bytes')
    elif opcode == OP_MULTIPACKETANSWER:
        assert data[:16] == shared and root_hash in data, data
        assert data.count(SHARED.encode()) == 1, data


def client_udp(proc, udp_port, shared):
    """The same over UDP. A reask for an unknown file is always answered, with OP_FILENOTFOUND."""
    status = struct.pack('<HB', 3, 7)
    packets = [
        (EMULE, OP_REASKFILEPING, shared + status + struct.pack('<H', 1)),
        (EMULE, OP_REASKACK, status + struct.pack('<H', 5)),
        (EMULE, OP_QUEUEFULL, b''),
        (EMULE, OP_FILENOTFOUND, b''),
        (EMULE, OP_NATT_SOURCE_ECHO, socket.inet_aton('198.51.100.5') + struct.pack('<H', 4672)),
    ]
    total = 0
    for protocol, opcode, body in packets:
        for data in [body, *damaged(body)]:
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                sock.bind((next(addresses), 0))
                sock.settimeout(ANSWER_S)
                sock.connect(('127.0.0.1', udp_port))
                sock.send(bytes([protocol, opcode]) + data)
                sock.send(bytes([EMULE, OP_REASKFILEPING]) + os.urandom(16))
                label = f'datagram {protocol:#x}/{opcode:#x} of {len(data)} bytes: {data.hex()}'
                while sock.recv(4096)[:2] != bytes([EMULE, OP_FILENOTFOUND]):
                    pass
                alive(proc, label)
                total += 1
    return total


def browse(binary, root):
    ports = ec_port, peer_port, _ = free_ports(3, udp_indices=(2,), peer_index=1)
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=ports[2], FilterLanIPs=0)
    with running_daemon(binary, root, ports) as (proc, ec):
        song = os.urandom(16)
        files = struct.pack('<I', 1) + (
            song + socket.inet_aton('198.51.100.3') + struct.pack('<HI', 4662, 2)
            + tag(TAG_FILENAME, 0x02, b'song.mp3') + tag(TAG_FILESIZE, 0x03, 4096))
        directories = struct.pack('<I', 2) + text(b'music') + text(b'films')
        listing = text(b'music') + files

        def browsed(answers):
            """The peer, after the daemon asked it for its directories and got these answers."""
            peer = Client(peer_port)
            found = [ecid for ecid, fields in merge_clients(ec, {}).items()
                     if peer.name.encode() in fields.get(C['EC_TAG_CLIENT_NAME'], b'')]
            assert len(found) == 1, f'{len(found)} clients named {peer.name}'
            request = ec_tag(C['EC_TAG_FRIEND_SHARED'], b'', 1, [
                integer(C['EC_TAG_CLIENT'], int.from_bytes(found[0], 'big'))])
            opcode, tags = ec.call(C['EC_OP_FRIEND'], [request])
            assert opcode != C['EC_OP_FAILED'], tags
            peer.wait(OP_ASKSHAREDDIRS)
            for opcode, body in answers:
                if peer.ask(ED2K, opcode, body) is None:
                    break
            peer.sock.close()
            return tags

        total = 0
        whole = [(OP_ASKSHAREDDIRSANS, directories), (OP_ASKSHAREDFILESDIRANS, listing)]
        for index, (opcode, body) in enumerate(whole):
            for data in damaged(body):
                browsed([*whole[:index], (opcode, data)])
                total += 1
                alive(proc, f'browse answer {opcode:#x} of {len(data)} of {len(body)} bytes: {data.hex()}')
        for data in [*damaged(files), files]:
            browsed([(OP_ASKSHAREDFILESANSWER, data)])
            total += 1
            alive(proc, f'browse answer 0x4b of {len(data)} of {len(files)} bytes: {data.hex()}')
        browsed([(OP_ASKSHAREDDENIEDANS, b'')])
        alive(proc, 'a refused browse')
        browsed([*whole, (OP_ASKSHAREDFILESDIRANS, text(b'films') + struct.pack('<I', 0))])
        alive(proc, 'a whole browse')
        return f'{total + 2} answers of a browsed client'


def kad(binary, root):
    with running_kad_daemon(binary, root, FilterLanIPs=0) as (proc, ec, udp_port, _):
        own_id = kad_id(ec)
        # The daemon keeps only what is near its own ID.
        note_file = own_id

        def exchange(data, wanted=None):
            """Send data from a new address, then a ping; the first answer with opcode wanted."""
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                sock.bind((next(addresses), 0))
                sock.settimeout(ANSWER_S)
                sock.connect(('127.0.0.1', udp_port))
                sock.send(data)
                sock.send(bytes([KAD, KADEMLIA2_PING]))
                found = None
                while (answer := unpack_kad_packet(sock.recv(65535)))[1] != KADEMLIA2_PONG:
                    if answer[1] == wanted:
                        found = answer[2:]
                return found

        # A note for the search below: <file 16><publisher 16><tag count 1><tags>.
        assert exchange(bytes([KAD, KADEMLIA2_PUBLISH_NOTES_REQ]) + note_file + os.urandom(16) + b'\x03'
                        + tag(TAG_FILENAME, 0x02, b'noted.bin') + tag(TAG_FILESIZE, 0x03, 4096)
                        + tag(TAG_DESCRIPTION, 0x02, b'a comment'), KADEMLIA2_PUBLISH_RES), 'note refused'
        entry = os.urandom(16) + b'\x02' + tag(TAG_FILENAME, 0x02, b'x.bin') + tag(TAG_FILESIZE, 0x03, 1)
        results = os.urandom(16) + struct.pack('<H', 1) + entry
        packets = [
            (KADEMLIA2_BOOTSTRAP_REQ, b'', KADEMLIA2_BOOTSTRAP_RES),
            (KADEMLIA2_SEARCH_NOTES_REQ, note_file + struct.pack('<Q', 4096), KADEMLIA2_SEARCH_RES),
            (KADEMLIA2_HELLO_RES_ACK, os.urandom(16) + b'\x00', None),
            (KADEMLIA_SEARCH_RES, results, None),
            (KADEMLIA_SEARCH_NOTES_RES, results, None),
            (KADEMLIA_PUBLISH_RES, os.urandom(16) + b'\x05', None),
            (KADEMLIA_SEARCH_NOTES_REQ, os.urandom(32), None),
        ]
        total = 0
        for opcode, body, wanted in packets:
            for data in [body, *damaged(body)]:
                for packed in (False, True):
                    head = bytes([KAD_PACKED if packed else KAD, opcode])
                    found = exchange(head + (zlib.compress(data) if packed else data), wanted)
                    total += 1
                    alive(proc, f'Kad packet {opcode:#x} of {len(data)} of {len(body)} bytes'
                          f'{", packed" if packed else ""}: {data.hex()}')
                    if data is body and wanted is not None:
                        assert found is not None, f'Kad packet {opcode:#x} got no answer {wanted:#x}'
                        if opcode == KADEMLIA2_BOOTSTRAP_REQ:
                            assert found[:16] == own_id, found.hex()
                        else:
                            assert b'a comment' in found, found.hex()
        # Packed data that is none.
        whole = zlib.compress(own_id * 4)
        for data in [*damaged(whole), bytes(40)]:
            exchange(bytes([KAD_PACKED, KADEMLIA2_BOOTSTRAP_REQ]) + data)
            total += 1
            alive(proc, f'packed Kad packet with broken data: {data.hex()}')
        return f'{total} packets of a Kad node'


def kad_hello(binary, root):
    # Only a node with a public address becomes a contact: these are own_network.sh's.
    try:
        login = FakeServer('203.0.113.2')
    except OSError:
        print('SKIP: needs own_network.sh')
        sys.exit(77)
    nodes = {}
    try:
        # The login tells the daemon its public IP. Without one it takes every UDP key for empty.
        with running_kad_daemon(binary, root, Address='203.0.113.1', ConnectToED2K=1, sections={
                'Obfuscation': {'CryptoKadUDPKey': UDP_KEY_SECRET}}) as (proc, ec, udp_port, _):
            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'203.0.113.2:{login.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert login.wait_login(30), 'the daemon did not log in'
            own_id = kad_id(ec)
            asked = set()  # by a lookup

            def receive(version):
                """The opcode of the next packet to this node, and whether it is plain."""
                sock, peer_id = nodes[version]
                data = sock.recv(65535)
                # The marker's second bit: encrypted with our UDP key, not with our Kad ID.
                opcode = unpack_kad_packet(decrypted(data, SENDER_KEY if data[0] & 2 else peer_id))[1]
                if opcode == KADEMLIA2_REQ:
                    asked.add(version)
                return opcode, data[0] in (KAD, KAD_PACKED)

            for version in range(1, 11):
                address, peer_id = f'203.0.113.{10 + version}', os.urandom(16)
                sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
                nodes[version] = sock, peer_id
                sock.bind((address, 0))
                sock.settimeout(ANSWER_S)
                sock.connect(('203.0.113.1', udp_port))
                # With this receiver key the first hello proves the address, so the daemon keeps the contact.
                greeting = encrypted(bytes([KAD, KADEMLIA2_HELLO_REQ]) + kad2_hello(peer_id=peer_id, version=version),
                                     own_id, verify_key(address))
                for which in ('first', 'second'):
                    label = f'the {which} hello of version {version} with a UDP key'
                    sock.send(greeting)
                    sock.send(bytes([KAD, KADEMLIA2_PING]))
                    answers = {}
                    while KADEMLIA2_PONG not in answers:
                        try:
                            opcode, plain = receive(version)
                        except TimeoutError:
                            alive(proc, label)
                            raise
                        answers[opcode] = plain
                    alive(proc, label)
                    # Kad2 starts at version 2, and UDP keys at version 6.
                    expected = None if version < 2 else version < 6
                    assert answers.get(KADEMLIA2_HELLO_RES) == expected, f'{label}: {answers}'
            # The routing table takes two contacts from one /24: versions 2 and 3. Lookups ask both.
            ec.start('robustness', C['EC_SEARCH_KAD'], wait=True)
            end = time.monotonic() + 40
            while asked != {2, 3} and time.monotonic() < end:
                for version, (sock, _) in nodes.items():
                    if select.select([sock], [], [], 0.05)[0]:
                        receive(version)
                alive(proc, f'a lookup that had asked the nodes of versions {sorted(asked)}')
            assert asked == {2, 3}, f'the lookups asked versions {sorted(asked)}'
            return 'hellos with a UDP key from Kad versions 1 to 10, and lookups that ask them'
    finally:
        login.close()
        for sock, _ in nodes.values():
            sock.close()


def server(binary, root):
    ports = ec_port, peer_port, _ = free_ports(3, udp_indices=(2,), peer_index=1)
    # No crypt layer: the status request is then the plain one we can answer.
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=ports[2], ConnectToED2K=1, FilterLanIPs=0,
                     AddServerListFromServer=1, sections={'Obfuscation': {'IsClientCryptLayerSupported': 0}})
    login = FakeServer(handlers={OP_SEARCHREQUEST: lambda session, _: session.send(
        OP_SEARCHRESULT, struct.pack('<I', 0))}, backlog=8)
    other = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    other.bind(('127.0.0.1', 0))
    other_port = other.getsockname()[1] - 4
    try:
        with running_daemon(binary, root, ports, server_udp=True) as (proc, ec):
            def add(port):
                assert ec.call(C['EC_OP_SERVER_ADD'], [
                    string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{port}')])[0] == C['EC_OP_NOOP']

            def servers():
                """Each server of the list: {name: (users, description)}."""
                _, tags = ec.call_list(C['EC_OP_GET_SERVER_LIST'])
                listed = {}
                for _, _, fields in tags:
                    values = {name: value for name, value, _ in fields}
                    listed[values.get(C['EC_TAG_SERVER_NAME'], b'').rstrip(b'\0').decode()] = (
                        int.from_bytes(values.get(C['EC_TAG_SERVER_USERS'], b''), 'big'),
                        values.get(C['EC_TAG_SERVER_DESC'], b'').rstrip(b'\0').decode())
                return listed

            def connect():
                logins = login.logins
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert login.wait_login(30, logins + 1), 'the daemon did not log in'

            add(login.port)
            connect()
            # First: the server lists below add servers, and the daemon asks one server at a time.
            total = server_udp(proc, ec, other, lambda: add(other_port), servers)
            users = itertools.count(1000)
            listed = b'\x02' + b''.join(socket.inet_aton(f'198.51.100.{n}') + struct.pack('<H', 4661)
                                        for n in (21, 22))
            message = (b'server version 17.15\r\nERROR : full\r\nWARNING : slow\r\n'
                       b'[emDynIP: localhost]\r\nwelcome')
            for opcode, body in ((OP_SERVERMESSAGE, text(message)), (OP_SERVERSTATUS, struct.pack('<II', 5, 6)),
                                 (OP_SERVERLIST, listed), (OP_REJECT, b'')):
                for data in [body, *damaged(body)]:
                    # A status follows, and its user count shows that both were read. The daemon leaves a
                    # server whose packet it cannot read.
                    count, session = next(users), login.last
                    try:
                        session.send(opcode, data)
                        session.send(OP_SERVERSTATUS, struct.pack('<II', count, 1))
                    except OSError:
                        pass

                    def handled():
                        return session.ended or any(number == count for number, _ in servers().values())
                    label = f'server packet {opcode:#x} of {len(data)} of {len(body)} bytes: {data.hex()}'
                    wait_for(proc, label, handled, ANSWER_S, 0.01)
                    alive(proc, label)
                    total += 1
                    if not any(number == count for number, _ in servers().values()):
                        connect()
            assert {'198.51.100.21', '198.51.100.22'} <= set(servers()), servers()
            return f'{total} packets of servers'
    finally:
        login.close()
        other.close()


def server_udp(proc, ec, sock, add, servers):
    """A server that is in the list: its description, and its answers to a global search."""
    sock.settimeout(30)
    total = 0
    add()

    def wait_request(opcodes):
        while True:
            data, daemon = sock.recvfrom(4096)
            if data[0] == ED2K and data[1] in opcodes:
                return data[2:], daemon

    # The description as tags, after the challenge of the daemon's request, which follows our status. The
    # daemon takes one answer per request.
    challenge, daemon = wait_request((OP_GLOBSERVSTATREQ,))
    sock.sendto(bytes([ED2K, OP_GLOBSERVSTATRES]) + challenge[:4] + struct.pack('<II', 7, 8), daemon)
    challenge, _ = wait_request((OP_SERVER_DESC_REQ,))
    tags = [string_tag(ST_SERVERNAME, b'new name'), string_tag(ST_DESCRIPTION, b'new description')]
    sock.sendto(bytes([ED2K, OP_SERVER_DESC_RES]) + challenge[:4] + struct.pack('<I', len(tags))
                + b''.join(tags), daemon)
    wait_for(proc, 'the new description', lambda: servers().get('new name', (0, ''))[1] == 'new description',
             ANSWER_S)
    sid = ec.start('packets', kind=C['EC_SEARCH_GLOBAL'], wait=True)
    wait_request(OP_GLOBSEARCHREQS)
    record = search_record('found.bin')
    # search_record() gives every file one hash; another makes this a second result.
    second = bytes([ED2K, OP_GLOBSEARCHRES]) + os.urandom(16) + search_record('second.bin')[16:]
    for data in [*damaged(record), *(record + part for part in damaged(second)), record + second]:
        sock.sendto(bytes([ED2K, OP_GLOBSEARCHRES]) + data, daemon)
        total += 1

    def results():
        return ec.progress(sid)[C['EC_TAG_SEARCH_RESULT_COUNT']][0]
    # A damaged hash or size makes a result of its own.
    wait_for(proc, 'the search results', lambda: results() > 2, ANSWER_S)
    alive(proc, 'answers to a global search')
    # The description in its old form: two strings.
    old = text(b'old description') + text(b'old name')
    for data in [*damaged(old), old]:
        sock.sendto(bytes([ED2K, OP_SERVER_DESC_RES]) + data, daemon)
        total += 1
    wait_for(proc, 'the old description', lambda: servers().get('old name', (0, ''))[1] == 'old description',
             ANSWER_S)
    alive(proc, 'server descriptions')
    return total + 2


def alive(proc, label, closed_connection=False):
    """Fail with label if the daemon ended. It first writes a backtrace, so a connection it closed gives
    it a moment."""
    if closed_connection:
        try:
            proc.wait(CLOSED_WAIT_S)
        except subprocess.TimeoutExpired:
            return
    assert proc.poll() is None, f'the daemon ended on {label}'


CASES = {'client': client, 'browse': browse, 'kad': kad, 'kad_hello': kad_hello, 'server': server}


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix='amule-packets-') as directory:
        print(f'{CASES[case](binary, Path(directory))}: the daemon runs on')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A bad answer to a request for AICH recovery data does not stop the recovery.

A daemon downloads a file of two parts, and gets the first part corrupt from a scripted source. It then asks
the sources that know the AICH root hash for recovery data, one after the other. Each of them answers
something else: too short data, a wrong count, an identifier deeper than the hash tree, a wrong hash. After
each one the daemon must ask the next source, and recover the part with the right data of the last one. The
right data comes from another daemon, which shares the file and is no source here.
"""
import base64
import os
from pathlib import Path
import queue
import select
import socket
import struct
import sys
import tempfile
import threading

from CorruptPartIntegrationTest import (NAME, OP_FILESTATUS, OP_HASHSETANSWER, OP_HASHSETREQUEST, OP_HELLO,
                                        OP_REQFILENAMEANSWER, OP_REQUESTFILENAME, OPTIONS, SIZE, VERSION,
                                        BadSource, file_fields, hashset_of)
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link
from Ed2kServer import FakeServer
from Ed2kWire import BLOCK, OP_HELLOANSWER, OP_SETREQFILEID, hello, packet, send, wait_packet
from HostAddresses import local_ipv4
from NatTRig import number
from SharedFiles import PARTSIZE, wait_shared
from UdpReaskIntegrationTest import ipv4_int, log_in

OP_EMULEPROT = 0xC5
OP_AICHREQUEST, OP_AICHANSWER, OP_AICHFILEHASHANS, OP_AICHFILEHASHREQ = 0x9B, 0x9C, 0x9D, 0x9E
OP_PUBLICIP_REQ = 0x97
AICH = 1 << 29  # In CT_EMULE_MISCOPTIONS1.
# The daemon drops a client that is silent for 40 s.
KEEP_ALIVE_S = 10
# <file hash 16><part 2><root hash 20>, then <hash count 2> and per hash <identifier 2><hash 20>.
COUNT_AT, FIRST_HASH_AT = 38, 40


def send_emule(sock, opcode, body):
    sock.sendall(struct.pack('<BIB', OP_EMULEPROT, len(body) + 1, opcode) + body)


def bad_answers(good):
    count = struct.unpack_from('<H', good, COUNT_AT)[0]
    deep, wrong = bytearray(good), bytearray(good)
    deep[FIRST_HASH_AT:FIRST_HASH_AT + 2] = b'\xff\xff'
    wrong[FIRST_HASH_AT + 2] ^= 0xFF
    return {'empty': b'', 'no root hash': good[:30], 'half a hash count': good[:COUNT_AT + 1],
            'no hashes': good[:FIRST_HASH_AT], 'cut short': good[:-10],
            'a wrong count': good[:COUNT_AT] + struct.pack('<H', count + 1) + good[FIRST_HASH_AT:],
            'too deep an identifier': bytes(deep), 'a wrong hash': bytes(wrong)}


class HashSource(threading.Thread):
    """A source that has no part of the file yet, but knows its AICH root hash. It takes its answer to a
    request for recovery data from answers."""

    def __init__(self, index, daemon, file_hash, root_hash, hashset, answers):
        super().__init__(daemon=True)
        self.file_hash, self.root_hash = file_hash, root_hash
        self.hashset, self.answers = hashset, answers
        self.known = threading.Event()
        self.sock = socket.socket()
        self.sock.bind((f'127.0.1.{index}', 0))
        self.sock.settimeout(120)
        self.sock.connect(daemon)
        address, port = self.sock.getsockname()
        # A LowID, as the one of BadSource.
        send(self.sock, OP_HELLO, hello(f'hash-source-{index}'.encode(), address, port, version=VERSION,
                                        options=OPTIONS | AICH, lowid=0x2001 + index))
        send(self.sock, OP_REQUESTFILENAME, file_hash + bytes(4))
        self.start()

    def run(self):
        try:
            while True:
                if not select.select([self.sock], [], [], KEEP_ALIVE_S)[0]:
                    send_emule(self.sock, OP_PUBLICIP_REQ, b'')
                    continue
                _, opcode, _ = packet(self.sock)
                if opcode == OP_REQUESTFILENAME:
                    send(self.sock, OP_REQFILENAMEANSWER,
                         self.file_hash + struct.pack('<H', len(NAME)) + NAME.encode())
                elif opcode == OP_SETREQFILEID:
                    send(self.sock, OP_FILESTATUS, self.file_hash + struct.pack('<HB', 2, 0))
                elif opcode == OP_HASHSETREQUEST:
                    send(self.sock, OP_HASHSETANSWER, self.hashset)
                elif opcode == OP_AICHFILEHASHREQ:
                    send_emule(self.sock, OP_AICHFILEHASHANS, self.file_hash + self.root_hash)
                    self.known.set()
                elif opcode == OP_AICHREQUEST:
                    send_emule(self.sock, OP_AICHANSWER, self.answers.get_nowait()[1])
        except (EOFError, OSError):
            pass


def recovery_data(address, port, file_hash, root_hash):
    """The answer of the daemon that shares the file, for its first part."""
    with socket.socket() as sock:
        sock.connect((address, port))
        send(sock, OP_HELLO, hello(b'recovery', address, sock.getsockname()[1], version=VERSION,
                                   options=OPTIONS | AICH))
        assert wait_packet(sock, OP_HELLOANSWER, 10) is not None, 'no hello answer'
        send_emule(sock, OP_AICHREQUEST, file_hash + struct.pack('<H', 0) + root_hash)
        body = wait_packet(sock, OP_AICHANSWER, 10)
        assert body is not None and body[:16] == file_hash and len(body) > FIRST_HASH_AT, body
        return body


def run(binary):
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-aich-answer-') as directory:
        roots = good_root, down_root = Path(directory) / 'good', Path(directory) / 'down'
        ports = [free_ports(3, udp_indices=(2,), peer_index=1) for _ in roots]
        for root, (ec_port, peer_port, udp_port) in zip(roots, ports, strict=True):
            for name in ('Incoming', 'Temp'):
                (root / name).mkdir(parents=True)
            write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                             FilterLanIPs=0, ConnectToED2K=1)
        data = os.urandom(SIZE)
        (good_root / 'Incoming' / NAME).write_bytes(data)
        with running_daemon(binary, good_root, ports[0]) as (good, ec):
            file_hash = wait_shared(good, ec, [NAME], 60)[NAME]
            root_text = file_fields(ec, C['EC_OP_GET_SHARED_FILES'], C['EC_TAG_KNOWNFILE'])[
                C['EC_TAG_KNOWNFILE_AICH_MASTERHASH']].rstrip(b'\0').decode()
            root_hash = base64.b32decode(root_text)
            hashset = hashset_of(address, ports[0][1], file_hash)
            right = recovery_data(address, ports[0][1], file_hash, root_hash)
        # The downloader asks for sources only while it is connected.
        server, bad, sources = FakeServer(address, client_id=ipv4_int(address)), None, []
        try:
            with running_daemon(binary, down_root, ports[1]) as (down, ec):
                log_in(ec, server, address)
                # A root from the link is trusted.
                assert add_link(ec, f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|h={root_text}|/') == (
                    C['EC_OP_NOOP'])
                daemon = address, ports[1][1]
                answers = queue.Queue()
                for answer in [*bad_answers(right).items(), ('the right one', right)]:
                    answers.put(answer)
                sources = [HashSource(index, daemon, file_hash, root_hash, hashset, answers)
                           for index in range(1, answers.qsize() + 1)]
                for source in sources:
                    assert source.known.wait(30), f'{source.sock.getsockname()} was not asked for its root hash'
                bad = BadSource('127.0.0.9', daemon, file_hash, data, hashset)
                wrong = sum(min(BLOCK, PARTSIZE - start) for start in bad.wrong)

                def partfile(name):
                    return number(file_fields(ec, C['EC_OP_GET_DLOAD_QUEUE'], C['EC_TAG_PARTFILE']), name)

                wait_for(down, lambda: f'the recovery; answers not asked for: '
                         f'{[name for name, _ in answers.queue]}, {partfile("EC_TAG_PARTFILE_SIZE_DONE")} bytes '
                         f'are there, of {bad.sent} from the bad source',
                         lambda: partfile('EC_TAG_PARTFILE_LOST_CORRUPTION') == PARTSIZE
                         and partfile('EC_TAG_PARTFILE_SIZE_DONE') == PARTSIZE - wrong, 90)
                assert answers.empty(), list(answers.queue)
        finally:
            server.close()
            for source in [*sources, *([bad] if bad else [])]:
                source.sock.close()
    print(f'recovered {PARTSIZE - wrong} of {PARTSIZE} bytes after {len(sources) - 1} bad answers')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

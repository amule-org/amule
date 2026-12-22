#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A part that arrives corrupt is repaired with AICH recovery data, and the source of the bad data is
banned.

A daemon downloads a file of two parts from two sources: another daemon that shares it, and a scripted
source. The other daemon first puts the downloader in its queue, so the whole first part comes from the
scripted source, with every second AICH block wrong. The MD4 of the part then fails, and the downloader
asks the other daemon for the part's AICH recovery data. It must keep the right blocks and download only
the wrong ones again. It must ban the scripted source, and not the other daemon.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, integer, tag
from Ed2kPeer import Peer, refused
from Ed2kServer import FakeServer
from Ed2kWire import (BLOCK, OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_SETREQFILEID, OP_STARTUPLOADREQ, hello,
                      packet, send, wait_packet)
from HostAddresses import local_ipv4
from NatTRig import number
from SharedFiles import PARTSIZE, wait_shared
from UdpReaskIntegrationTest import ipv4_int, log_in

OP_HELLO, OP_SENDINGPART, OP_REQUESTPARTS, OP_FILESTATUS = 0x01, 0x46, 0x47, 0x50
OP_HASHSETREQUEST, OP_HASHSETANSWER, OP_REQUESTFILENAME, OP_REQFILENAMEANSWER = 0x51, 0x52, 0x58, 0x59
NAME = 'corrupt-part.bin'
SIZE = PARTSIZE + 3 * BLOCK
VERSION = 50 << 10
# CT_EMULE_MISCOPTIONS1: Unicode, extended requests 2.
OPTIONS = 1 << 28 | 2 << 8
LOWID, BAD_ADDRESS = 0x1001, '127.0.0.9'
CHUNK = 10240


class BadSource(threading.Thread):
    """Offers the first part, with every second AICH block of it wrong."""

    def __init__(self, address, daemon, file_hash, data, hashset):
        super().__init__(daemon=True)
        self.file_hash, self.hashset = file_hash, hashset
        part = bytearray(data[:PARTSIZE])
        self.wrong = range(0, PARTSIZE, 2 * BLOCK)
        for start in self.wrong:
            part[start] ^= 0xFF
        self.part, self.sent, self.error = bytes(part), 0, None
        self.sock = socket.socket()
        self.sock.bind((address, 0))
        self.sock.settimeout(60)
        self.sock.connect(daemon)
        # A LowID: the daemon takes no source with a loopback address as its HighID.
        send(self.sock, OP_HELLO, hello(b'bad-source', address, self.sock.getsockname()[1], version=VERSION,
                                        options=OPTIONS, lowid=LOWID))
        # A client that asks for a file the daemon downloads becomes a source of it. After the hash come
        # our part status, none, and our count of complete sources.
        send(self.sock, OP_REQUESTFILENAME, file_hash + bytes(4))
        self.start()

    def run(self):
        try:
            while True:
                _, opcode, body = packet(self.sock)
                if opcode == OP_REQUESTFILENAME:
                    send(self.sock, OP_REQFILENAMEANSWER,
                         self.file_hash + struct.pack('<H', len(NAME)) + NAME.encode())
                elif opcode == OP_SETREQFILEID:
                    # Two parts, and we have the first.
                    send(self.sock, OP_FILESTATUS, self.file_hash + struct.pack('<HB', 2, 1))
                elif opcode == OP_HASHSETREQUEST:
                    send(self.sock, OP_HASHSETANSWER, self.hashset)
                elif opcode == OP_STARTUPLOADREQ:
                    send(self.sock, OP_ACCEPTUPLOADREQ)
                elif opcode == OP_REQUESTPARTS:
                    offsets = struct.unpack_from('<6I', body, 16)
                    for start, end in zip(offsets[:3], offsets[3:]):
                        for at in range(start, end, CHUNK):
                            chunk = self.part[at:min(at + CHUNK, end)]
                            send(self.sock, OP_SENDINGPART,
                                 self.file_hash + struct.pack('<II', at, at + len(chunk)) + chunk)
                            self.sent += len(chunk)
        except (EOFError, OSError) as error:
            self.error = error

    def close(self):
        self.sock.close()


def hashset_of(address, port, file_hash):
    """OP_HASHSETANSWER's body, from the daemon that shares the file."""
    with socket.socket() as sock:
        sock.connect((address, port))
        send(sock, OP_HELLO, hello(b'hashset', address, sock.getsockname()[1]))
        assert wait_packet(sock, OP_HELLOANSWER, 10) is not None, 'no hello answer'
        send(sock, OP_HASHSETREQUEST, file_hash)
        body = wait_packet(sock, OP_HASHSETANSWER, 10)
        assert body is not None and body[:16] == file_hash, body
        return body


def file_fields(ec, opcode, kind):
    """The fields of the only file in a list."""
    _, tags = ec.call_list(opcode)
    files = [{key: value for key, value, _ in children} for name, _, children in tags if name == kind]
    assert len(files) == 1, files
    return files[0]


def run(binary):
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-corrupt-part-') as directory:
        roots = good_root, down_root = Path(directory) / 'good', Path(directory) / 'down'
        ports = [free_ports(3, udp_indices=(2,), peer_index=1) for _ in roots]
        for root, (ec_port, peer_port, udp_port), upload in zip(roots, ports, (5, 0), strict=True):
            for name in ('Incoming', 'Temp'):
                (root / name).mkdir(parents=True)
            # Below 10 kB/s the sharing daemon has two upload slots.
            write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                             FilterLanIPs=0, ConnectToED2K=1, MaxUpload=upload)
        data = os.urandom(SIZE)
        (good_root / 'Incoming' / NAME).write_bytes(data)
        # The downloader asks for sources only while it is connected.
        server = FakeServer(address, client_id=ipv4_int(address))
        holders, bad = [], None
        try:
            with running_daemon(binary, good_root, ports[0]) as (good, good_ec), \
                    running_daemon(binary, down_root, ports[1]) as (down, down_ec):
                file_hash = wait_shared(good, good_ec, [NAME], 60)[NAME]
                shared = file_fields(good_ec, C['EC_OP_GET_SHARED_FILES'], C['EC_TAG_KNOWNFILE'])
                aich_root = shared[C['EC_TAG_KNOWNFILE_AICH_MASTERHASH']].rstrip(b'\0').decode()
                good_port, down_port = ports[0][1], ports[1][1]
                hashset = hashset_of(address, good_port, file_hash)
                for index in (2, 3):
                    holders.append(Peer(f'127.0.0.{index}', address, good_port, f'holder-{index}',
                                        file_hash))
                    assert holders[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), 'a slot holder got no slot'
                log_in(down_ec, server, address)
                # A root from the link is trusted.
                assert add_link(down_ec, f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|h={aich_root}|/'
                                         f'|sources,{address}:{good_port}|/') == C['EC_OP_NOOP']
                bad = BadSource(BAD_ADDRESS, (address, down_port), file_hash, data, hashset)
                wrong = sum(min(BLOCK, PARTSIZE - start) for start in bad.wrong)

                def partfile(name):
                    fields = file_fields(down_ec, C['EC_OP_GET_DLOAD_QUEUE'], C['EC_TAG_PARTFILE'])
                    return number(fields, name)

                wait_for(down, lambda: f'the recovery: {partfile("EC_TAG_PARTFILE_SIZE_DONE")} bytes are '
                         f'there, of {bad.sent} that the bad source sent before {bad.error!r}',
                         lambda: partfile('EC_TAG_PARTFILE_LOST_CORRUPTION') == PARTSIZE
                         and partfile('EC_TAG_PARTFILE_SIZE_DONE') == PARTSIZE - wrong, 60)
                wait_for(down, 'the bad source banned', lambda: refused(BAD_ADDRESS, down_port, address), 10)
                # A slot for the downloader, and no limit.
                for holder in holders:
                    holder.close()
                no_limit = integer(C['EC_TAG_CONN_MAX_UL'], 0)
                assert good_ec.call(C['EC_OP_SET_PREFERENCES'], [
                    tag(C['EC_TAG_PREFS_CONNECTIONS'], children=[no_limit])])[0] == C['EC_OP_NOOP']
                received = down_root / 'Incoming' / NAME
                wait_for(down, 'the download', lambda: received.exists() and received.read_bytes() == data, 120)
                sent = number(file_fields(good_ec, C['EC_OP_GET_SHARED_FILES'], C['EC_TAG_KNOWNFILE']),
                              'EC_TAG_KNOWNFILE_XFERRED')
                assert sent == wrong + SIZE - PARTSIZE, (
                    f'{sent} bytes from the good source, for {wrong} wrong ones and a second part of '
                    f'{SIZE - PARTSIZE}')
        finally:
            server.close()
            for holder in holders:
                holder.close()
            if bad:
                bad.close()
    print(f'the bad source is banned, and only {wrong} of the {PARTSIZE} bytes of its part came again')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

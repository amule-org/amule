# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A second amuled, for the phases that need a connected client.

The tested amuled has the first part of DOWNLOAD and gets the rest from the second one, which gets
UPLOAD from it. At UPLOAD_LIMIT both transfers outlast the longest phase. A fake server introduces
them.
"""
import contextlib
import functools
from pathlib import Path
import random
import socket
import struct
import threading

from CompletedFiles import FIXTURES, seed_part
from DaemonConfig import write_amule_conf
from DaemonRunner import running_daemon, wait_for
from ECClient import C, EC
from Ed2kServer import (OP_FOUNDSOURCES, OP_GETSOURCES, OP_GETSOURCES_OBFU, OP_OFFERFILES, FakeServer,
                        id_change, packet)
from KadDaemon import kad_id, wait_ready, write_contacts
from SharedFiles import PARTSIZE, ZERO_PART_HASH, md4, part_met, seed_download, wait_shared

DOWNLOAD, UPLOAD = 'smoke half done.bin', 'smoke upload.bin'
TAIL_SIZE = 1500 * 1024
UPLOAD_LIMIT = 5  # kB/s
KAD_CONNECTED, KAD_FIREWALLED = 0x04, 0x08  # in EC_TAG_CONNSTATE
LOWID, UNREACHABLE_LOWID = 0x101, 0x202  # The server never answers a callback request for it.


@functools.cache
def contents():
    """Tail and part hashes of DOWNLOAD, whose first part is zeros, and content and hash of UPLOAD."""
    source = random.Random(1)
    tail, upload = source.randbytes(TAIL_SIZE), source.randbytes(TAIL_SIZE)
    return tail, (ZERO_PART_HASH, md4(tail)), upload, md4(upload)


def seed_half_done(root):
    """DOWNLOAD without its tail: a download that amuled also shares."""
    _, hashes, _, _ = contents()
    size = PARTSIZE + TAIL_SIZE
    seed_download(root, bytes(PARTSIZE),
                  part_met(md4(b''.join(hashes)), DOWNLOAD, size, [(PARTSIZE, size)], hashes))


def seed_finished(root):
    """A download that finishes when amuled starts."""
    seed_part(root, 1, *FIXTURES[0])


def found_sources(file_hash, *sources):
    return file_hash + bytes([len(sources)]) + b''.join(struct.pack('<IH', *source) for source in sources)


def introducing_server(address, port, second_port, handlers):
    """A fake server that names the amuled at each port as a source of the other's file."""
    ip = int.from_bytes(socket.inet_aton(address), 'little')
    _, hashes, _, upload_hash = contents()
    sources = {md4(b''.join(hashes)): (ip, second_port), upload_hash: (ip, port)}
    offered = threading.Event()

    def offer(_, body):
        if upload_hash in body:
            offered.set()

    def answer(session, body):
        file_hash = body[:16]
        if file_hash == upload_hash:
            offered.wait(60)  # A source that does not share the file yet is dropped for good.
        found = [sources[file_hash]] if file_hash in sources else []
        session.send(OP_FOUNDSOURCES, found_sources(file_hash, *found))

    return FakeServer(address, handlers={**handlers, OP_OFFERFILES: offer, OP_GETSOURCES: answer,
                                         OP_GETSOURCES_OBFU: answer})


@contextlib.contextmanager
def second_amule(amuled, root, ports, address, server, kad_core=None, lowid=False):
    """Starts it. Yields a function that takes the EC port of the tested amuled, and returns once both
    transfers run. With the directory of the tested amuled as kad_core, the two are also each other's only
    Kad contact. With lowid, the tested amuled ends up with a LowID."""
    root = Path(root)
    for folder in ('Incoming', 'Temp'):
        (root / folder).mkdir(parents=True)
    tail, hashes, upload, upload_hash = contents()
    (root / 'Incoming' / DOWNLOAD).write_bytes(bytes(PARTSIZE) + tail)
    seed_download(root, b'', part_met(upload_hash, UPLOAD, len(upload), [(0, len(upload))]))
    (root / 'staticservers.dat').write_text(f'{address}:{server.port},0,smoke fixture\n')
    write_amule_conf(root, ports[0], Address=address, Port=ports[1], UDPPort=ports[2], Autoconnect=1,
                     ConnectToED2K=1, ConnectToKad=int(kad_core is not None), FilterLanIPs=0,
                     MaxUpload=UPLOAD_LIMIT, SeeShare=0,  # to everybody
                     sections={'Obfuscation': {'IsClientCryptLayerSupported': 0}})
    with running_daemon(amuled, root, ports, stop_timeout=30) as (daemon, ec):
        wait_shared(daemon, ec, [DOWNLOAD], 60)
        if kad_core is not None:
            wait_ready(ec, daemon)
            write_contacts(kad_core, [(address, ports[2], ports[1], 8, kad_id(ec))])

        def total(opcode, kind, field):
            _, tags = ec.call_list(C[opcode])
            return sum(int.from_bytes(value, 'big') for name, _, children in tags if name == C[kind]
                       for key, value, _ in children if key == C[field])

        def wait_transfers(core_ec_port):
            wait_for(daemon, 'the upload to the tested amuled', lambda: total(
                'EC_OP_GET_SHARED_FILES', 'EC_TAG_KNOWNFILE', 'EC_TAG_KNOWNFILE_XFERRED'), 60)
            wait_for(daemon, 'the download from the tested amuled', lambda: total(
                'EC_OP_GET_DLOAD_QUEUE', 'EC_TAG_PARTFILE', 'EC_TAG_PARTFILE_SOURCE_COUNT_XFER'), 60)
            if kad_core is not None:
                core_ec = EC(core_ec_port)

                def kad_open():
                    state = core_ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][0]
                    return state & (KAD_CONNECTED | KAD_FIREWALLED) == KAD_CONNECTED

                # Until then, a tested amuled with a LowID drops the source below.
                with contextlib.closing(core_ec.sock):
                    wait_for(daemon, 'the open Kad of the tested amuled', kad_open, 60)
            if lowid:
                # Not at login: with a LowID, amuled drops a source at its own IP, such as the second one.
                server.send(id_change(LOWID))
            # Now, because with a HighID the tested amuled, which logged in last, forgets it after 40 s.
            server.send(packet(OP_FOUNDSOURCES, found_sources(md4(b''.join(hashes)), (UNREACHABLE_LOWID, 4662))))
        yield wait_transfers

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A peer that asks again while it waits keeps one place in the upload queue, even with no hash.

Two peers take both upload slots and a third waits. The third sends the marker-only user hash,
which counts as no hash, so it is not in the client list's hash index. It disconnects, connects
again and asks again: it must still be in the queue once, at rank 1. Then its file stops being
shared and a slot frees, so the queue is purged: the daemon must keep running and the queue
must empty.
"""
import argparse
import os
from pathlib import Path
import socket
import struct
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from DownloadDisplayRatesIntegrationTest import hello
from ECClient import C
from ShareWatcherMoveIntegrationTest import shared, wait_shared
from UploadRefillIntegrationTest import packet, send
from UploadSlotScopeIntegrationTest import (OP_ACCEPTUPLOADREQ, OP_CANCELTRANSFER, OP_HELLOANSWER,
                                            OP_STARTUPLOADREQ, Peer)

MARKER_ONLY_HASH = bytes.fromhex('00000000000E00000000000000006F00')
EMULE_050 = 50 << 10  # CT_EMULE_VERSION, so the daemon sends the queue rank
OP_EMULEPROT, OP_QUEUERANKING = 0xc5, 0x60
# The port the waiting peer says it listens on. The same on each connection, so the daemon
# matches the second connection to the client already queued.
WAITER_PORT = 4662


def queue_length(ec):
    op, tags = ec.call(C['EC_OP_STAT_REQ'])
    assert op == C['EC_OP_STATS'], op
    return tags[C['EC_TAG_STATS_UL_QUEUE_LEN']][0]


def ask(address, port, file_hash):
    """Connect as the waiting peer, ask for an upload, and return the socket and the rank given."""
    sock = socket.socket()
    try:
        sock.bind((address, 0))
        sock.connect((address, port))
        sock.settimeout(10)
        send(sock, 0x01, hello(b'reask-waiter', address, WAITER_PORT, user_hash=MARKER_ONLY_HASH,
                               version=EMULE_050))
        while packet(sock)[1] != OP_HELLOANSWER:
            pass
        send(sock, OP_STARTUPLOADREQ, file_hash)
        while True:
            proto, opcode, payload = packet(sock)
            assert opcode != OP_ACCEPTUPLOADREQ, 'the waiting peer got a slot while none was free'
            if (proto, opcode) == (OP_EMULEPROT, OP_QUEUERANKING):
                return sock, struct.unpack('<H', payload[:2])[0]
    except BaseException:
        sock.close()
        raise


def run(binary, address):
    with tempfile.TemporaryDirectory(prefix='amule-upload-queue-reask-') as directory:
        root = Path(directory)
        (root / 'Incoming').mkdir()
        (root / 'Temp').mkdir()
        shared_file = root / 'Incoming' / 'shared.bin'
        shared_file.write_bytes(os.urandom(1 << 20))
        ec_port, peer_port = free_ports(2, peer_index=1)
        # Below 10 kB/s the daemon offers its minimum of two upload slots.
        write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, FilterLanIPs=0, MaxUpload=5)
        holders = []
        with running_daemon(binary, root, (ec_port, peer_port)) as (proc, ec):
            try:
                file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
                for name in ('reask-holder-1', 'reask-holder-2'):
                    holder = Peer(address, address, peer_port, name, file_hash)
                    holders.append(holder)
                    assert holder.wait_for(OP_ACCEPTUPLOADREQ, 10), f'{name} got no slot'

                for attempt in (1, 2):
                    sock, rank = ask(address, peer_port, file_hash)
                    sock.close()
                    length = queue_length(ec)
                    assert (rank, length) == (1, 1), \
                        f'request {attempt}: rank {rank}, queue length {length}; expected 1 and 1'

                shared_file.unlink()
                wait_for(proc, 'shared.bin to stop being shared', lambda: 'shared.bin' not in shared(ec), 30)
                send(holders[0].sock, OP_CANCELTRANSFER)
                wait_for(proc, 'the purge to empty the queue', lambda: queue_length(ec) == 0, 10)
            finally:
                for holder in holders:
                    holder.close()
    print('the peer that asked again held one place in the queue, and its purge left the daemon running')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary')
    parser.add_argument('--address', default='127.0.0.1', help='local address for the peers')
    args = parser.parse_args()
    retry_port_collisions(run, str(Path(args.binary).resolve()), args.address)

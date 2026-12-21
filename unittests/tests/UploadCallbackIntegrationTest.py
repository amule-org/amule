#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A free upload slot goes to a waiting LowID peer that the uploader has to call back.

Two scripted peers take both upload slots of a daemon. A third one, a LowID on the daemon's server,
asks for a slot, gets its queue rank and disconnects. Then a slot frees. The argument after the
daemon picks the case:
- server: the daemon is a HighID. It asks its server for a callback (OP_CALLBACKREQUEST), the peer
  dials in and must get the slot without asking again. The daemon must report the server callback.
- punch: the daemon is a LowID, on a server that runs the hole punch. It asks for one
  (OP_LOWID_HOLEPUNCH_REQUEST).

The daemon must ask once, for that peer.
"""
import os
from pathlib import Path
import queue
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kPeer import Peer
from Ed2kServer import OP_CALLBACKREQUEST, OP_LOWID_HOLEPUNCH_REQUEST, FakeServer, HolePunchServer
from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_CANCELTRANSFER, OP_HELLOANSWER, OP_SETREQFILEID,
                      OP_STARTUPLOADREQ, hello, packet, send, wait_packet)
from HostAddresses import local_ipv4
from NatTRig import merge_clients, number
from SharedFiles import wait_shared

EMULE_050 = 50 << 10  # CT_EMULE_VERSION, so the daemon sends the queue rank
OP_EMULEPROT, OP_QUEUERANKING = 0xC5, 0x60
WAITER_ID, WAITER_PORT, WAITER_HASH = 0x10101, 4662, b'\x5a' * 16
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble; no transport bits for TCP.
SERVER_CALLBACK = 3
REPEAT_S = 5  # the queue is sorted for a free slot every second


class Waiter:
    """The LowID peer; each instance is one connection to the daemon."""

    def __init__(self, address, port, server):
        self.sock = socket.create_connection((address, port), 10)
        self.sock.settimeout(10)
        send(self.sock, 0x01, hello(b'upload-callback', address, WAITER_PORT, user_hash=WAITER_HASH,
                                    version=EMULE_050, lowid=WAITER_ID, server=server))
        while packet(self.sock)[1] != OP_HELLOANSWER:
            pass

    def ask(self, file_hash):
        """Asks for a slot; the queue rank."""
        send(self.sock, OP_SETREQFILEID, file_hash)
        send(self.sock, OP_STARTUPLOADREQ, file_hash)
        while True:
            protocol, opcode, payload = packet(self.sock)
            assert opcode != OP_ACCEPTUPLOADREQ, 'the peer got a slot while none was free'
            if (protocol, opcode) == (OP_EMULEPROT, OP_QUEUERANKING):
                return struct.unpack('<H', payload[:2])[0]


def route_of(ec):
    """The daemon's route to the waiting peer, if it lists it."""
    found = [fields for fields in merge_clients(ec, {}).values()
             if fields.get(C['EC_TAG_CLIENT_HASH']) == WAITER_HASH]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def run(binary, case):
    # The daemon adds no server on loopback.
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-upload-callback-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(1 << 20))
        ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Below 10 kB/s the daemon offers its minimum of two upload slots.
        write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                         ConnectToED2K=1, FilterLanIPs=0, MaxUpload=5)
        server, request = ((FakeServer(address), OP_CALLBACKREQUEST) if case == 'server'
                           else (HolePunchServer(address=address), OP_LOWID_HOLEPUNCH_REQUEST))
        holders = []
        with server, running_daemon(binary, root, (ec_port, peer_port, udp_port)) as (proc, ec):
            try:
                assert ec.call(C['EC_OP_SERVER_ADD'], [string(
                    C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert server.wait_login(30), 'the daemon did not log in'
                file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
                for name in ('callback-holder-1', 'callback-holder-2'):
                    holders.append(Peer(address, address, peer_port, name, file_hash))
                    assert holders[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), f'{name} got no slot'
                waiter = Waiter(address, peer_port, (address, server.port))
                assert waiter.ask(file_hash) == 1, 'the LowID peer is not first in the queue'
                waiter.sock.close()
                time.sleep(2)
                assert server.inbox[request].empty(), 'a callback went out with no free slot'

                send(holders[0].sock, OP_CANCELTRANSFER)
                body, _ = server.wait_request(request, 15)
                assert struct.unpack('<I', body[:4])[0] == WAITER_ID, body.hex()
                if case == 'server':
                    waiter = Waiter(address, peer_port, (address, server.port))
                    assert wait_packet(waiter.sock, OP_ACCEPTUPLOADREQ, 10) is not None, (
                        'the peer that answered the callback got no slot')
                    wait_for(proc, lambda: f'route {SERVER_CALLBACK}, not {route_of(ec)}',
                             lambda: route_of(ec) == SERVER_CALLBACK, 10)
                    waiter.sock.close()
                try:
                    server.wait_request(request, REPEAT_S)
                    raise AssertionError('the daemon asked twice')
                except queue.Empty:
                    pass
            finally:
                for holder in holders:
                    holder.close()
    print(f'{case}: the free slot brought one callback request for the waiting LowID peer')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in ('server', 'punch'):
        sys.exit(f'usage: {sys.argv[0]} <amuled> server|punch')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

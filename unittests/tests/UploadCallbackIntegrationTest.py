#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A free upload slot goes to a waiting LowID peer that the uploader has to call back.

Two scripted peers take both upload slots of a daemon. A third one, a LowID on the daemon's server,
asks for a slot, gets its queue rank and disconnects. Then a slot frees, and the daemon must ask once,
for that peer. The argument after the daemon picks the case:
- server: the daemon is a HighID and the third peer is scripted. The daemon asks its server for a
  callback (OP_CALLBACKREQUEST), the peer dials in and must get the slot without asking again. The
  daemon must report the server callback.
- refused: as server, but the server refuses the callback (OP_CALLBACK_FAIL). The daemon must count one
  turn failure, and none once the peer connects and gets the slot.
- punch: the daemon is a LowID and the third peer a daemon too, on a server that runs the hole punch.
  The peer's own punch brings it into the queue, and its connection there ends for lack of traffic.
  For the slot the uploader asks for a punch (OP_LOWID_HOLEPUNCH_REQUEST) and dials the peer, and the
  file must arrive. Both must report the server hole punch.
- buddy: the daemon is a HighID and the third peer is a LowID waiting on another server, but announcing a
  Kad buddy. The daemon keeps the connection alive for exactly two unasked rankings, then closes it.
"""
from contextlib import ExitStack
from functools import partial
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
from Ed2kPeer import SlotHolder
from Ed2kServer import OP_CALLBACK_FAIL, OP_CALLBACKREQUEST, FakeServer, packet as server_packet
from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_CANCELTRANSFER, OP_HELLOANSWER, OP_SETREQFILEID,
                      OP_STARTUPLOADREQ, hello, packet, send, wait_packet)
from HostAddresses import local_ipv4, private_address
from NatTRig import LOWIDS, Node, PunchServer, log_in, merge_clients, number, print_failure
from SharedFiles import wait_shared

EMULE_050 = 50 << 10  # CT_EMULE_VERSION, so the daemon sends the queue rank
OP_EMULEPROT, OP_QUEUERANKING = 0xC5, 0x60
WAITER_ID, WAITER_PORT, WAITER_HASH = 0x10101, 4662, b'\x5a' * 16
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble; no transport bits for TCP.
SERVER_CALLBACK, SERVER_HOLE_PUNCH = 3, 7
UPLOAD_LIMIT = 5  # kB/s: below 10 the daemon offers its minimum of two upload slots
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


def route_of(ec, clients):
    """The daemon's route to the waiting peer, if it lists it."""
    found = [fields for fields in merge_clients(ec, clients).values()
             if fields.get(C['EC_TAG_CLIENT_HASH']) == WAITER_HASH]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def failures_of(ec, clients):
    """The daemon's turn failure count for the waiting peer."""
    found = [fields for fields in merge_clients(ec, clients).values()
             if fields.get(C['EC_TAG_CLIENT_HASH']) == WAITER_HASH]
    return number(found[0], 'EC_TAG_CLIENT_UPLOAD_TURN_FAILURES') if len(found) == 1 else None


def take_slots(stack, address, peer_port, file_hash):
    """Two scripted peers that hold both upload slots of the daemon at peer_port."""
    holders = []
    for name in ('callback-holder-1', 'callback-holder-2'):
        holders.append(SlotHolder(address, address, peer_port, name, file_hash))
        stack.callback(holders[-1].close)
    return holders


def connected(node, other):
    """The routes, without the transport, of node's connected clients for other."""
    return [number(fields, 'EC_TAG_CLIENT_CONNECTION_ROUTE') & 0x0F for fields in node.peer_clients(other)
            if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]


def check_server_callback(binary, refuse=False):
    # The daemon adds no server on loopback.
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-upload-callback-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(1 << 20))
        ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                         ConnectToED2K=1, FilterLanIPs=0, MaxUpload=UPLOAD_LIMIT)
        server = FakeServer(address)
        with server, running_daemon(binary, root, (ec_port, peer_port, udp_port)) as (proc, ec), \
                ExitStack() as stack:
            assert ec.call(C['EC_OP_SERVER_ADD'], [string(
                C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30), 'the daemon did not log in'
            file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
            holders = take_slots(stack, address, peer_port, file_hash)
            waiter = Waiter(address, peer_port, (address, server.port))
            assert waiter.ask(file_hash) == 1, 'the LowID peer is not first in the queue'
            waiter.sock.close()
            time.sleep(2)
            assert server.inbox[OP_CALLBACKREQUEST].empty(), 'a callback went out with no free slot'

            clients = {}
            send(holders[0].sock, OP_CANCELTRANSFER)
            body, _ = server.wait_request(OP_CALLBACKREQUEST, 15)
            assert struct.unpack('<I', body[:4])[0] == WAITER_ID, body.hex()
            if refuse:
                server.send(server_packet(OP_CALLBACK_FAIL, struct.pack('<I', WAITER_ID)))
                wait_for(proc, lambda: f'turn failures 1, not {failures_of(ec, clients)}',
                         lambda: failures_of(ec, clients) == 1, 10)
            waiter = Waiter(address, peer_port, (address, server.port))
            assert wait_packet(waiter.sock, OP_ACCEPTUPLOADREQ, 10) is not None, (
                'the peer that answered the callback got no slot')
            if not refuse:
                wait_for(proc, lambda: f'route {SERVER_CALLBACK}, not {route_of(ec, clients)}',
                         lambda: route_of(ec, clients) == SERVER_CALLBACK, 10)
            wait_for(proc, lambda: f'turn failures 0, not {failures_of(ec, clients)}',
                     lambda: failures_of(ec, clients) == 0, 10)
            waiter.sock.close()
            try:
                server.wait_request(OP_CALLBACKREQUEST, REPEAT_S)
                raise AssertionError('the daemon asked twice')
            except queue.Empty:
                pass


def check_server_punch(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {}
    with tempfile.TemporaryDirectory(prefix='amule-upload-punch-') as directory, ExitStack() as stack:
        # Small files: the uploader sends 5 kB/s.
        a, b = nodes = [Node(Path(directory) / name, address, 50_001, 'quic', UPLOAD_LIMIT)
                        for name in ('a', 'b')]
        server = PunchServer(address, dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)), one_way=True)
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
            file_hash = a.hashes[a.files[0][0]]
            holders = take_slots(stack, address, a.ports[1], file_hash)
            b.download(a)
            wait_for(b.proc, 'b to be in the queue of a',
                     lambda: [number(fields, 'EC_TAG_CLIENT_REMOTE_QUEUE_RANK')
                              for fields in b.peer_clients(a)] == [1], 60)

            wait_for(a.proc, "b's connection to end", lambda: not connected(a, b) and not connected(b, a), 90,
                     interval=5)
            result['requests'] = set(server.requests)
            assert server.requests == {(LOWIDS[1], LOWIDS[0])}, 'a punch with no free slot'

            send(holders[0].sock, OP_CANCELTRANSFER)
            wait_for(b.proc, 'b to receive the file', lambda: b.received(a), 60)
            result['requests'] = set(server.requests)
            assert server.requests == {(LOWIDS[1], LOWIDS[0]), LOWIDS} and server.punch_requests == 2, (
                f'{server.punch_requests} punch requests')
            for node, other in ((a, b), (b, a)):
                wait_for(node.proc, lambda n=node, o=other: f'{n.root.name} to report the server hole punch, '
                                                            f'not {connected(n, o)}',
                         lambda n=node, o=other: connected(n, o) == [SERVER_HOLE_PUNCH], 10)
        except BaseException:
            print_failure(result, nodes)
            raise


def check_buddy_keepalive(binary):
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-upload-callback-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(1 << 20))
        ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                         ConnectToED2K=0, FilterLanIPs=0, MaxUpload=UPLOAD_LIMIT)
        with running_daemon(binary, root, (ec_port, peer_port, udp_port)) as (proc, ec), \
                ExitStack() as stack:
            file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
            take_slots(stack, address, peer_port, file_hash)

            sock = socket.create_connection((address, peer_port), 10)
            stack.callback(sock.close)
            sock.settimeout(10)
            other_server = (address, 4661)
            send(sock, 0x01, hello(b'upload-callback', address, WAITER_PORT, user_hash=WAITER_HASH,
                                   version=EMULE_050, lowid=WAITER_ID, server=other_server,
                                   buddy=(address, 4672)))
            while packet(sock)[1] != OP_HELLOANSWER:
                pass

            send(sock, OP_STARTUPLOADREQ, file_hash)
            protocol, opcode, payload = packet(sock)
            assert (protocol, opcode) == (OP_EMULEPROT, OP_QUEUERANKING), (protocol, opcode)
            assert struct.unpack('<H', payload[:2])[0] == 1, 'LowID peer is not first in queue'

            for i in (1, 2):
                body = wait_packet(sock, OP_QUEUERANKING, 35)
                assert body is not None, f'keep-alive ranking {i} did not arrive'

            try:
                p = wait_packet(sock, OP_QUEUERANKING, 55)
                if p is not None:
                    assert False, 'aMule sent a third keep-alive ranking'
                else:
                    assert False, 'aMule kept the connection open past the idle timeout'
            except (EOFError, ConnectionResetError):
                pass


CASES = {'server': check_server_callback, 'refused': partial(check_server_callback, refuse=True),
         'punch': check_server_punch, 'buddy': check_buddy_keepalive}


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} <amuled> {"|".join(CASES)}')
    retry_port_collisions(CASES[sys.argv[2]], sys.argv[1])
    if sys.argv[2] == 'buddy':
        print('buddy: the waiting LowID peer got exactly two keep-alive rankings before timeout')
    else:
        print(f'{sys.argv[2]}: the free slot brought one callback request for the waiting LowID peer')

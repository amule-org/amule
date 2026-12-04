#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A hello ends a NAT-T dial: the client that holds the stream is an ordinary one from then on.

A fake ed2k-server gives one daemon a LowID and names a scripted peer to it, which the daemon dials
over uTP. Three cases, by what starts the dial and which stream brings the peer's OP_HELLO:

- hole_punch: an OP_LOWID_HOLEPUNCH_INFO (0x61), and the peer's punch back. The peer leaves the
  dial's SYN unanswered and opens its own uTP stream from another UDP port. The dial is still in its
  handshake, so its client takes the peer's stream.
- hello_on_dial: as hole_punch, but the peer accepts the dial and sends OP_HELLO on it.
- nat_callback: an OP_NAT_CALLBACKREQUESTED (0x37), and the peer's own stream as in hole_punch.

In the hole punch cases we chat with the peer, so its client stays when the peer resets the stream.
The next chat dials the peer's TCP port. That is an ordinary dial: the Connection column must show
Dial (1), not ServerHolePunch (7). In nat_callback the reset is no failed callback: a second 0x37
from the same requester, after the duplicate window, makes the daemon dial the peer again.
"""
import contextlib
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from AllSearchIntegrationTest import C, exact, retry_port_collisions, running_daemon, string, tag
from CrossedDialIntegrationTest import (DUPLICATE_WINDOW_S, OP_LOWID_HOLEPUNCH_INFO,
                                        SRV_TCPFLG_LOWID_HOLEPUNCH, Node, PunchServer, merge_clients,
                                        number, packet, print_failure)
from DownloadDisplayRatesIntegrationTest import hello
from KadSourceBuddyIdIntegrationTest import private_address
from NatCallbackIntegrationTest import OP_NAT_CALLBACKREQUESTED, NatCallbackServer
from NatTFallbackIntegrationTest import OBFUSCATION_OFF
from UtpWire import ST_DATA, ST_RESET, ST_STATE, ST_SYN, ack_of, framed, parse, utp_packet, utp_syn

CASES = ('hole_punch', 'hello_on_dial', 'nat_callback')
LOWID = 0x1001
PEER_LOWID = 0x1003
PUNCH = bytes([0xC5, 0xA1])
OP_HELLO = 0x01
OP_HELLOANSWER = 0x4C
OP_MESSAGE = 0x4E
ROUTE_DIAL = 1
# kDialBackDelayMs, and some margin.
DIAL_S = 10
STEP_S = 5


class Server(NatCallbackServer):
    """Runs the hole punch as well as the NAT callback."""

    ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_LOWID_HOLEPUNCH


class Endpoint:
    """A UDP socket of the scripted peer, and the uTP packets that reach it."""

    def __init__(self, address):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.port = self.sock.getsockname()[1]
        self.packets = []
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        with contextlib.suppress(OSError):
            while True:
                found = parse(self.sock.recvfrom(65536)[0])
                if found:
                    self.packets.append(found)

    def wait(self, check, seconds, start=0):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            found = next((p for p in self.packets[start:] if check(p)), None)
            if found:
                return found
            time.sleep(0.05)
        return None


class Stream:
    """One uTP stream with the daemon, seen from the peer. It acks the daemon's data in order."""

    def __init__(self, endpoint, daemon, send_id, recv_id, seq, next_seq):
        self.endpoint, self.daemon = endpoint, daemon
        self.send_id, self.recv_id, self.seq, self.next_seq = send_id, recv_id, seq, next_seq
        self.read = len(endpoint.packets)
        self.data = b''
        self.opcodes = []

    @classmethod
    def open(cls, endpoint, daemon):
        connection = int.from_bytes(os.urandom(2), 'big') & 0x7FFF
        start = len(endpoint.packets)
        endpoint.sock.sendto(framed(utp_syn(connection)), daemon)
        syn_ack = endpoint.wait(lambda p: p[0] == ST_STATE and p[1] == connection, STEP_S, start)
        assert syn_ack, 'no SYN-ACK'
        # A STATE carries the seq its sender sends next.
        return cls(endpoint, daemon, connection + 1, connection, 2, syn_ack[2])

    @classmethod
    def accept(cls, endpoint, daemon, syn):
        stream = cls(endpoint, daemon, syn[1], syn[1] + 1, 1000, syn[2] + 1)
        stream.send(ST_STATE)
        return stream

    def send(self, kind, payload=b''):
        ack = ack_of(self.next_seq)
        self.endpoint.sock.sendto(framed(utp_packet(kind, self.send_id, self.seq, ack, payload)),
                                  self.daemon)
        if kind == ST_DATA:
            self.seq += 1

    def wait_packet(self, opcode, seconds):
        deadline = time.monotonic() + seconds
        while time.monotonic() < deadline:
            new = self.endpoint.packets[self.read:]
            self.read += len(new)
            data = [p for p in new if p[0] == ST_DATA and p[1] == self.recv_id]
            for _, _, seq, _, payload in data:
                if seq == self.next_seq:
                    self.data += payload
                    self.next_seq = (self.next_seq + 1) & 0xFFFF
            if data:
                self.send(ST_STATE)
            # Each ed2k packet: protocol, length, then the opcode and its body.
            while len(self.data) >= 6 and len(self.data) >= 5 + struct.unpack_from('<I', self.data, 1)[0]:
                self.opcodes.append(self.data[5])
                self.data = self.data[5 + struct.unpack_from('<I', self.data, 1)[0]:]
            if opcode in self.opcodes:
                return True
            time.sleep(0.05)
        return False


class Peer:
    """The scripted peer: what the server tells the daemon, and its sockets."""

    def __init__(self, address):
        self.ip = address
        self.main = Endpoint(address)
        self.own = Endpoint(address)
        self.listener = socket.socket()
        self.listener.bind((address, 0))
        self.listener.listen(1)
        self.listener.settimeout(STEP_S)
        self.udp_port = self.main.port
        self.tcp_port = self.listener.getsockname()[1]
        self.hash = os.urandom(16)
        self.lowid = PEER_LOWID
        self.crypt = 0

    def hello(self):
        return hello(b'peer', self.ip, self.tcp_port, user_hash=self.hash)

    def close(self):
        for sock in (self.main.sock, self.own.sock, self.listener):
            sock.close()


def read_packet(sock):
    _, length = struct.unpack('<BI', exact(sock, 5))
    return exact(sock, length)


def clients(node, peer):
    return [fields for fields in merge_clients(node.ec, node.cache).values()
            if fields.get(C['EC_TAG_CLIENT_HASH']) == peer.hash]


def connected(node, peer):
    return [fields for fields in clients(node, peer) if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]


def chat(node, peer, text):
    assert node.ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], peer.hash, 9),
                                               string(C['EC_TAG_CHAT'], text)])[0] == C['EC_OP_NOOP']


def wait(what, check, seconds=STEP_S):
    deadline = time.monotonic() + seconds
    while not check():
        assert time.monotonic() < deadline, f'timed out waiting for {what}'
        time.sleep(0.1)


def forward(session, peer):
    session.send(OP_NAT_CALLBACKREQUESTED, socket.inet_aton(peer.ip) +
                 struct.pack('<HI', peer.udp_port, peer.lowid) + bytes([peer.crypt]) + peer.hash)


def dials(node, peer):
    return node.log().count(f'NAT-T dial to {peer.ip}:{peer.udp_port} ')


def redial_over_tcp(node, peer, stream, result):
    """Chats over the stream, resets it, and chats again: the daemon dials the peer's TCP port."""
    chat(node, peer, 'over the stream')
    assert stream.wait_packet(OP_MESSAGE, STEP_S), 'no OP_MESSAGE over the stream'
    stream.send(ST_RESET)
    wait('the stream to close', lambda: clients(node, peer) and not connected(node, peer))
    chat(node, peer, 'over TCP')
    conn, _ = peer.listener.accept()
    with conn:
        conn.settimeout(STEP_S)
        assert read_packet(conn)[0] == OP_HELLO
        conn.sendall(packet(OP_HELLOANSWER, peer.hello()[1:]))
        while read_packet(conn)[0] != OP_MESSAGE:
            pass
        wait('the TCP connection', lambda: connected(node, peer))
        route = number(connected(node, peer)[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE')
        result['tcp_route'] = route & 0xF
        assert result['tcp_route'] == ROUTE_DIAL, result


def drive(binary, address, case):
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-natt-dial-end-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0, OBFUSCATION_OFF)
        server = Server(address, {node.ports[1]: LOWID}, 'tcp')
        stack.callback(server.close)
        peer = Peer(address)
        stack.callback(peer.close)
        try:
            node.proc, node.ec = stack.enter_context(running_daemon(binary, node.root, node.ports))
            assert node.ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
            assert node.ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            with server.lock:
                assert server.logged_in.wait_for(lambda: LOWID in server.sessions, 30), 'no login'
                session = server.sessions[LOWID]
            session.udp_port = session.udp_port or node.ports[2]
            daemon = (address, node.ports[2])
            if case == 'nat_callback':
                forwarded = time.monotonic()
                forward(session, peer)
            else:
                session.send(OP_LOWID_HOLEPUNCH_INFO, PunchServer.info(peer, session))
                time.sleep(1.0)
                peer.main.sock.sendto(PUNCH, daemon)
            syn = peer.main.wait(lambda p: p[0] == ST_SYN, DIAL_S)
            assert syn, 'the daemon did not dial the peer'
            if case == 'hello_on_dial':
                stream = Stream.accept(peer.main, daemon, syn)
            else:
                stream = Stream.open(peer.own, daemon)
            stream.send(ST_DATA, packet(OP_HELLO, peer.hello()))
            assert stream.wait_packet(OP_HELLOANSWER, STEP_S), 'no OP_HELLOANSWER'
            wait('one connected client for the peer', lambda: len(connected(node, peer)) == 1)
            if case != 'nat_callback':
                redial_over_tcp(node, peer, stream, result)
                return result
            stream.send(ST_RESET)
            wait('the stream to close', lambda: not connected(node, peer))
            time.sleep(max(0.0, forwarded + DUPLICATE_WINDOW_S - time.monotonic()))
            start = len(peer.main.packets)
            forward(session, peer)
            again = peer.main.wait(lambda p: p[0] == ST_SYN and p[1] != syn[1], STEP_S, start)
            result['dials'] = dials(node, peer)
            assert again, result
            return result
        except BaseException:
            print_failure(result, [node])
            raise


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its peer')
        sys.exit(77)
    print(retry_port_collisions(drive, sys.argv[1], address, sys.argv[2]))
    print(f'PASS: {sys.argv[2]}: the hello ended the NAT-T dial')


if __name__ == '__main__':
    main()

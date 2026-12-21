#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A hello ends a NAT-T dial: the client that holds the stream is an ordinary one from then on.

A fake ed2k-server gives one daemon a LowID and names a scripted peer to it, which the daemon dials.
Eight cases, by what starts the dial and which stream brings the peer's OP_HELLO, and one on how
the dial goes on without a CAPS answer:

- hole_punch: a 0x61 (OP_LOWID_HOLEPUNCH_INFO), and the peer's punch back. The daemon dials over
  uTP. The peer leaves the dial's SYN unanswered and opens its own uTP stream from another UDP port.
  The dial is still in its handshake, so its client takes the peer's stream.
- hello_on_dial: as hole_punch, but the peer accepts the dial and sends OP_HELLO on it.
- source_hello_on_dial: the server lists the peer as the LowID source of a file the daemon
  downloads, and answers the daemon's 0x60 (OP_LOWID_HOLEPUNCH_REQUEST) with the 0x61
  (OP_LOWID_HOLEPUNCH_INFO). The peer accepts the dial and sends OP_HELLO on it first, with its
  LowID and server, then answers the daemon's hello, as eMuleAI does. The dial's client is listed
  under the peer's address and hash, so the hello must not match it: the stream goes to the source,
  which asks for the file on it.
- nat_callback: a 0x37 (OP_NAT_CALLBACKREQUESTED), and the peer's own stream as in hole_punch.
- syn_winner: a 0x37 (OP_NAT_CALLBACKREQUESTED) with no requester ID. The peer sends its own SYN
  from the port the daemon dials. The server gave the daemon a public IP above the peer's, so the
  daemon keeps the peer's stream. We chatted with the peer's address before, so its OP_HELLO goes
  to that chat client, and the daemon deletes the dial's client.
- syn_winner_requester: as syn_winner, but the requester ID is the peer's LowID, which its OP_HELLO
  names too, and the 0x37 (OP_NAT_CALLBACKREQUESTED) carries no user hash. Only the hello's ID ties
  the dial to the peer.
- syn_winner_hash: as syn_winner, but the requester ID is the peer's LowID while its OP_HELLO names
  its address. Only the hello's user hash ties the dial to the peer.
- quic_dial: as hole_punch, but the daemon prefers QUIC, and the peer's OP_HELLO names its UDP port.
  The peer answers the daemon's CAPS with QUIC and uTP, then ignores the QUIC dial.
- quic_caps_deadline: as quic_dial, but the 0x61 names the peer as requiring obfuscation, which the
  daemon does not run, so no uTP dial to it would start. The peer never answers the CAPS. At the
  1.5 s deadline the dial must go on over QUIC, not give up on QUIC for that uTP dial and end.

The chat client has neither the peer's hash nor its LowID: in the syn_winner cases, only the hello
itself can show that the dial was to that peer.

In hole_punch and hello_on_dial we chat with the peer, so its client stays when the peer resets the
stream. The next chat dials the peer's TCP port. That is an ordinary dial: the Connection column
must show route 1 (Dial), not 7 (ServerHolePunch). In the NAT callback cases the peer closes the
stream. That is no failed callback, and no rendezvous runs on: after the duplicate window, a second
0x37 (OP_NAT_CALLBACKREQUESTED) from the same requester makes the daemon dial the peer again. In
quic_dial the QUIC dial times out after the reset. The hello ended that dial, so the daemon must
not go on with it over uTP.
"""
import contextlib
import ipaddress
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonRunner import retry_port_collisions, running_daemon
from ECClient import C, exact, string, tag
from CrossedDialIntegrationTest import (DUPLICATE_WINDOW_S, OP_LOWID_HOLEPUNCH_INFO,
                                        SRV_TCPFLG_LOWID_HOLEPUNCH, Node, PunchServer, merge_clients,
                                        number, packet, print_failure)
from DownloadDisplayRatesIntegrationTest import hello
from KadSourceBuddyIdIntegrationTest import private_address
from NatCallbackIntegrationTest import OP_NAT_CALLBACKREQUESTED, NatCallbackServer
from DotZeroPeerIntegrationTest import gui_id
from NatTFallbackIntegrationTest import CAP_UTP, CAPS, CAPS_ACK, CAPS_MAGIC, OBFUSCATION_OFF
from UtpWire import (FRAME_QUIC, NATT_FRAME, ST_DATA, ST_RESET, ST_STATE, ST_SYN, ack_of, framed,
                     parse, utp_packet, utp_syn)

CASES = ('hole_punch', 'hello_on_dial', 'source_hello_on_dial', 'nat_callback', 'syn_winner',
         'syn_winner_requester', 'syn_winner_hash', 'quic_dial', 'quic_caps_deadline')
QUIC_CASES = ('quic_dial', 'quic_caps_deadline')
NAT_CALLBACK_CASES = ('nat_callback', 'syn_winner', 'syn_winner_requester', 'syn_winner_hash')
CAP_QUIC = 0x40
LOWID = 0x1001
PEER_LOWID = 0x1003
PUNCH = bytes([0xC5, 0xA1])
OP_HELLO = 0x01
OP_HELLOANSWER = 0x4C
OP_MESSAGE = 0x4E
OP_REQUESTFILENAME = 0x58
# Under one part, so no hashset is asked for.
SOURCE_SIZE = 300_007
ROUTE_DIAL = 1
# kDialBackDelayMs, and some margin.
DIAL_S = 10
STEP_S = 5
# kHandshakeTimeoutMs, and some margin.
QUIC_HANDSHAKE_S = 14
# kQuicCapsHoldoffDeadlineMs.
CAPS_DEADLINE_S = 1.5
# Supports, requests and requires obfuscation.
CRYPT_REQUIRED = 0x07


class Server(NatCallbackServer):
    """Runs the hole punch as well as the NAT callback."""

    ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_LOWID_HOLEPUNCH
    public_ip = None
    # The scripted peer, when the server lists it as a source.
    source = None

    def __init__(self, *args):
        super().__init__(*args)
        self.punched = threading.Event()

    def reported_ip(self, session):
        return self.public_ip or session.ip

    def other(self, session):
        return self.source or super().other(session)

    def punch(self, requester, target_id, udp_port):
        if self.source is None or target_id != self.source.lowid:
            super().punch(requester, target_id, udp_port)
            return
        requester.udp_port = udp_port
        requester.send(OP_LOWID_HOLEPUNCH_INFO, self.info(self.source, requester))
        self.punched.set()


class Endpoint:
    """A UDP socket of the scripted peer, and the NAT-T frames and uTP packets that reach it."""

    def __init__(self, address):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.port = self.sock.getsockname()[1]
        self.frames = []
        self.packets = []
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        with contextlib.suppress(OSError):
            while True:
                datagram = self.sock.recvfrom(65536)[0]
                if len(datagram) >= 2 and datagram[0] == NATT_FRAME:
                    self.frames.append((time.monotonic(), datagram))
                found = parse(datagram)
                if found:
                    self.packets.append(found)

    def frames_of(self, kind):
        """(arrival, datagram) of each NAT-T frame of this type."""
        return [(at, datagram) for at, datagram in self.frames if datagram[1] == kind]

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
        self.announce_udp = False
        self.announce_lowid = False
        # The server the hello names, (IP, port), or None.
        self.server = None

    def hello(self):
        # The hello's ID field: a LowID, or the IP for a HighID.
        user_id = self.ip
        if self.announce_lowid:
            user_id = socket.inet_ntoa(struct.pack('<I', self.lowid))
        body = hello(b'peer', user_id, self.tcp_port, user_hash=self.hash,
                     udp_port=self.udp_port if self.announce_udp else None)
        if self.server:
            # It ends with the server's IP and port.
            body = body[:-6] + socket.inet_aton(self.server[0]) + struct.pack('<H', self.server[1])
        return body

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


def chat_by_address(node, peer):
    """A chat to the peer's TCP port. Nothing listens there, but the daemon keeps a chat client."""
    assert node.ec.call(C['EC_OP_CHAT_SEND'], [
        tag(C['EC_TAG_CHAT_CLIENT_ID'], struct.pack('!Q', gui_id(peer.ip, peer.tcp_port)), 5),
        string(C['EC_TAG_CHAT'], 'by address')])[0] == C['EC_OP_NOOP']
    wait('the chat client', lambda: any(
        number(fields, 'EC_TAG_CLIENT_USER_PORT') == peer.tcp_port
        for fields in merge_clients(node.ec, node.cache).values()))


def above(address):
    """An IPv4 above address, not a .0 or .255."""
    candidate = ipaddress.IPv4Address(address) + 1
    while candidate.packed[3] in (0, 255):
        candidate += 1
    return str(candidate)


def wait(what, check, seconds=STEP_S):
    deadline = time.monotonic() + seconds
    while not check():
        assert time.monotonic() < deadline, f'timed out waiting for {what}'
        time.sleep(0.1)


def forward(session, peer, requester, with_hash):
    """A 0x37 (OP_NAT_CALLBACKREQUESTED): 27 bytes with the crypt options and hash, else 10."""
    body = socket.inet_aton(peer.ip) + struct.pack('<HI', peer.udp_port, requester)
    if with_hash:
        body += bytes([peer.crypt]) + peer.hash
    session.send(OP_NAT_CALLBACKREQUESTED, body)


def answer_caps(peer, daemon):
    """Answers the daemon's CAPS with QUIC and uTP. Returns when the QUIC dial starts."""
    wait('a CAPS', lambda: peer.main.frames_of(CAPS), DIAL_S)
    request = peer.main.frames_of(CAPS)[0][1][2:]
    # EAQC, version 1, options, then the sender's user hash, the expected one and a file hash.
    answer = CAPS_MAGIC + bytes([1, CAP_QUIC | CAP_UTP]) + peer.hash + request[6:22] + request[38:54]
    peer.main.sock.sendto(bytes([NATT_FRAME, CAPS_ACK]) + answer, daemon)
    wait('the QUIC dial', lambda: peer.main.frames_of(FRAME_QUIC))
    return peer.main.frames_of(FRAME_QUIC)[0][0]


def dials(node, peer):
    return node.log().count(f'NAT-T dial to {peer.ip}:')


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


def redial_after_forward(node, peer, session, stream, forwarded, syn, result):
    """Closes the stream. A second forward after the duplicate window must make another dial."""
    stream.send(ST_RESET)
    wait('the stream to close', lambda: not connected(node, peer))
    time.sleep(max(0.0, forwarded + DUPLICATE_WINDOW_S - time.monotonic()))
    start = len(peer.main.packets)
    forward(session, peer, result['requester'], result['forward_hash'])
    again = peer.main.wait(lambda p: p[0] == ST_SYN and p[1] != syn[1], STEP_S, start)
    result['dials'] = dials(node, peer)
    result['repeats'] = node.log().count('while our rendezvous with it runs')
    assert again and result['dials'] == 2, result


def quic_timeout(node, peer, stream, quic_start, result):
    """Resets the stream, then waits out the QUIC dial: no uTP dial may follow it."""
    chat(node, peer, 'over the stream')
    assert stream.wait_packet(OP_MESSAGE, STEP_S), 'no OP_MESSAGE over the stream'
    stream.send(ST_RESET)
    wait('the stream to close', lambda: clients(node, peer) and not connected(node, peer))
    # wait() looks at every packet so far: after a slow setup, the floor still runs that check.
    remaining = max(quic_start + QUIC_HANDSHAKE_S - time.monotonic(), STEP_S)
    later = peer.main.wait(lambda p: p[0] == ST_SYN, remaining)
    result['quic_last_s'] = round(peer.main.frames_of(FRAME_QUIC)[-1][0] - quic_start, 2)
    result['dials'] = dials(node, peer)
    assert not later and result['dials'] == 1, result
    # The QUIC dial ended in that time.
    assert result['quic_last_s'] < QUIC_HANDSHAKE_S - 2, result


def caps_deadline(peer, result):
    """Leaves the daemon's CAPS unanswered: at the deadline the dial goes on over QUIC."""
    wait('a CAPS', lambda: peer.main.frames_of(CAPS), DIAL_S)
    caps_at = peer.main.frames_of(CAPS)[0][0]
    wait('the QUIC dial', lambda: peer.main.frames_of(FRAME_QUIC), DIAL_S)
    result['quic_after_s'] = round(peer.main.frames_of(FRAME_QUIC)[0][0] - caps_at, 2)
    result['syns'] = sum(1 for endpoint in (peer.main, peer.own)
                         for found in endpoint.packets if found[0] == ST_SYN)
    assert result['quic_after_s'] >= CAPS_DEADLINE_S - 0.1 and result['syns'] == 0, result


def drive(binary, address, case):
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-natt-dial-end-') as directory, \
            contextlib.ExitStack() as stack:
        transport = 'quic' if case in QUIC_CASES else 'utp'
        node = Node(Path(directory) / 'a', address, 1001, transport, 0, OBFUSCATION_OFF)
        server = Server(address, {node.ports[1]: LOWID}, 'tcp')
        stack.callback(server.close)
        if case == 'source_hello_on_dial':
            # The hole punch alone, so the daemon asks the server to punch its LowID source.
            server.ID_FLAGS = PunchServer.ID_FLAGS
        peer = Peer(address)
        stack.callback(peer.close)
        if case.startswith('syn_winner'):
            # The SYN tie-break needs our address to differ from the peer's.
            server.public_ip = above(address)
            # A TCP port where nothing listens.
            closed = socket.socket()
            stack.callback(closed.close)
            closed.bind((address, 0))
            peer.tcp_port = closed.getsockname()[1]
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
            if case == 'source_hello_on_dial':
                peer.announce_lowid = True
                peer.server = (address, server.port)
                server.source = peer
                link = f'ed2k://|file|source.bin|{SOURCE_SIZE}|{os.urandom(16).hex()}|/'
                assert node.ec.call(C['EC_OP_ADD_LINK'], [
                    string(C['EC_TAG_STRING'], link)])[0] == C['EC_OP_NOOP']
                assert server.punched.wait(30), 'no 0x60 (OP_LOWID_HOLEPUNCH_REQUEST)'
                time.sleep(1.0)
                peer.main.sock.sendto(PUNCH, daemon)
            elif case in NAT_CALLBACK_CASES:
                if case.startswith('syn_winner'):
                    chat_by_address(node, peer)
                peer.announce_lowid = case == 'syn_winner_requester'
                # The hello's user ID clears a callback's failure only if the requester had it.
                result['requester'] = 0 if case == 'syn_winner' else peer.lowid
                result['forward_hash'] = case != 'syn_winner_requester'
                forwarded = time.monotonic()
                forward(session, peer, result['requester'], result['forward_hash'])
            else:
                if case == 'quic_caps_deadline':
                    peer.crypt = CRYPT_REQUIRED
                session.send(OP_LOWID_HOLEPUNCH_INFO, PunchServer.info(peer, session))
                time.sleep(1.0)
                peer.main.sock.sendto(PUNCH, daemon)
            if case == 'quic_caps_deadline':
                caps_deadline(peer, result)
                return result
            if case == 'quic_dial':
                # So that a uTP dial after the QUIC one would reach the peer.
                peer.announce_udp = True
                quic_start = answer_caps(peer, daemon)
                syn = None
            else:
                syn = peer.main.wait(lambda p: p[0] == ST_SYN, DIAL_S)
                assert syn, 'the daemon did not dial the peer'
            if case in ('hello_on_dial', 'source_hello_on_dial'):
                stream = Stream.accept(peer.main, daemon, syn)
            elif case.startswith('syn_winner'):
                stream = Stream.open(peer.main, daemon)
            else:
                stream = Stream.open(peer.own, daemon)
            stream.send(ST_DATA, packet(OP_HELLO, peer.hello()))
            assert stream.wait_packet(OP_HELLOANSWER, STEP_S), 'no OP_HELLOANSWER'
            wait('one connected client for the peer', lambda: len(connected(node, peer)) == 1)
            if case == 'source_hello_on_dial':
                stream.send(ST_DATA, packet(OP_HELLOANSWER, peer.hello()[1:]))
                assert stream.wait_packet(OP_REQUESTFILENAME, STEP_S), 'no file request'
                result['clients'] = len(clients(node, peer))
                assert result['clients'] == 1, result
                return result
            if case.startswith('syn_winner'):
                kept = f'Simultaneous uTP open with {peer.ip}:{peer.udp_port}: '
                assert any(kept in line and 'keeping the incoming stream' in line
                           for line in node.log().splitlines()), 'the daemon did not keep our SYN'
            if case in NAT_CALLBACK_CASES:
                redial_after_forward(node, peer, session, stream, forwarded, syn, result)
            elif case == 'quic_dial':
                quic_timeout(node, peer, stream, quic_start, result)
            else:
                redial_over_tcp(node, peer, stream, result)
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
    if sys.argv[2] == 'quic_caps_deadline':
        print(f'PASS: {sys.argv[2]}: the CAPS wait went on over QUIC')
    else:
        print(f'PASS: {sys.argv[2]}: the hello ended the NAT-T dial')


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT-T punch goes obfuscated whenever the daemon can key it, and never plain under "require".

A fake ed2k-server, obfuscated as "require" needs, gives the daemon a LowID and the hole punch
(0x20000), reporting its own address as its IP, then sends it an OP_LOWID_HOLEPUNCH_INFO (0x61)
naming a scripted peer. The daemon punches the peer (OP_HOLEPUNCH, 0xA1). The peer decodes each
datagram with its own user hash and the daemon's address, the key IP a correct sender uses. Five
cases, by the crypt options the 0x61 gives the peer, by whether the daemon requires obfuscation,
and by the IP the server reports:

- peer supports, daemon supports: every punch is obfuscated.
- peer does not: the punches are plain.
- peer does not, daemon requires: no punch leaves, and the daemon logs why.
- peer supports, daemon requires: every punch is obfuscated.
- peer supports, and the server reports the daemon's IP as one ending in .0, as from behind a NAT:
  every punch is obfuscated, keyed with that IP. Its ed2k ID would be a LowID, but it is an address.

A peer that supports obfuscation then punches back, obfuscated and keyed with the daemon's hash.
The daemon must read it as a punch and dial back, obfuscated: that checks Ed2kObfuscation against
the daemon itself.

The server takes no wake keepalive, so the daemon can obfuscate no OP_NATT_KEEPALIVE (0x9F) to it:
the one it sends at login reaches the server's TCP port + 4 plain, or under "require" not at all.

With uTP built (a third argument, utp), a peer that does not obfuscate then opens a uTP stream to
the daemon in the clear and sends a plain OP_HELLO. The daemon answers it, but under "require"
refuses the stream at that hello, as it refuses a plain TCP connection.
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

from AllSearchIntegrationTest import PortCollision, retry_port_collisions, running_daemon
from CrossedDialIntegrationTest import Node, OP_LOWID_HOLEPUNCH_INFO, STATUS_PORT_OFFSET, PunchServer
from DownloadDisplayRatesIntegrationTest import hello
from Ed2kObfuscation import ServerStream, decode, encode
from KadSourceBuddyIdIntegrationTest import private_address
from UtpWire import ST_DATA, ST_FIN, ST_RESET, ST_STATE, ack_of, framed, parse, utp_packet, utp_syn

PUNCH = bytes([0xC5, 0xA1])
CRYPT_SUPPORTED = 0x01
# Not this host's address, so the peer decodes as one behind the daemon's NAT does.
DOT_ZERO_IP = '10.255.138.0'
LOWID = 0x1001
PEER_LOWID = 0x1003
TAGTYPE_UINT32 = 0x03
ST_UDPFLAGS = 0x92
ST_TCPPORTOBFUSCATION = 0x97
ST_UDPPORTOBFUSCATION = 0x98
SRV_UDPFLG_UDPOBFUSCATION = 0x200
SRV_UDPFLG_TCPOBFUSCATION = 0x400
OP_EDONKEYPROT = 0xE3
OP_HELLO = 0x01
OP_HELLOANSWER = 0x4C
OP_NATT_KEEPALIVE = 0x9F
# How long the daemon gets to answer each step of the plain uTP stream.
STREAM_WAIT_S = 3.0
# The punch schedule's first half second, every 100 ms, and some of its steps after.
COLLECT_S = 3.0
# kDialBackDelayMs, and some margin.
DIAL_BACK_S = 8.0
CASES = {
    'supported': {'peer_crypt': CRYPT_SUPPORTED, 'require': False, 'punches': 'obfuscated'},
    'unsupported': {'peer_crypt': 0, 'require': False, 'punches': 'plain'},
    'unsupported_required': {'peer_crypt': 0, 'require': True, 'punches': None},
    'supported_required': {'peer_crypt': CRYPT_SUPPORTED, 'require': True, 'punches': 'obfuscated'},
    'supported_dot_zero': {'peer_crypt': CRYPT_SUPPORTED, 'require': False, 'punches': 'obfuscated',
                           'reported_ip': DOT_ZERO_IP},
}


class ObfuscatedLogin:
    """Takes the login over an obfuscated TCP stream, as "require obfuscation" sends it."""

    def serve(self, peer):
        try:
            stream = ServerStream.accept(peer)
        except (EOFError, OSError):
            return
        super().serve(stream)


class ObfuscatedPunchServer(ObfuscatedLogin, PunchServer):
    """Takes obfuscated logins, and records the plain OP_NATT_KEEPALIVEs at its TCP port + 4.

    reported, when given, is the IP that OP_IDCHANGE gives the daemon.
    """

    def __init__(self, address, lowids, reported=None):
        self.reported = reported
        super().__init__(address, lowids)
        try:
            self.status = self.bind_udp(address, self.port + STATUS_PORT_OFFSET)
        except PortCollision:
            super().close()
            raise
        self.plain_keepalives = []
        threading.Thread(target=self.serve_status, daemon=True).start()

    def reported_ip(self, session):
        return self.reported or session.ip

    def serve_status(self):
        while True:
            try:
                datagram, _ = self.status.recvfrom(65536)
            except OSError:
                return
            if datagram[:2] == bytes([OP_EDONKEYPROT, OP_NATT_KEEPALIVE]):
                self.plain_keepalives.append(datagram[2:])

    def close(self):
        super().close()
        with contextlib.suppress(OSError):
            self.status.close()


class Peer:
    """The scripted peer: what PunchServer.info() reads, and the datagrams that reach it.

    key_ip, when given, is the daemon's IP as the peer sees it, in place of each datagram's source.
    """

    def __init__(self, address, crypt, key_ip=None):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.ip = address
        self.udp_port = self.sock.getsockname()[1]
        self.tcp_port = 1
        self.hash = os.urandom(16)
        self.lowid = PEER_LOWID
        self.crypt = crypt
        self.key_ip = key_ip
        self.received = []  # (form, payload)
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        try:
            while True:
                data, (ip, _port) = self.sock.recvfrom(65536)
                self.received.append(decode(data, self.hash, self.key_ip or ip))
        except OSError:
            pass

    def punches(self):
        return [form for form, payload in self.received if form == 'undecodable' or payload == PUNCH]

    def close(self):
        self.sock.close()


def write_server_met(root, address, port, udp_obfuscation_port=0):
    """The server, listed as taking obfuscated TCP on its one port: "require" connects to no other.

    With udp_obfuscation_port, also obfuscated UDP there, so the daemon knows it before any status.
    """
    udp_flags = SRV_UDPFLG_TCPOBFUSCATION | (SRV_UDPFLG_UDPOBFUSCATION if udp_obfuscation_port else 0)
    tags = (struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_UDPFLAGS, udp_flags) +
            struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_TCPPORTOBFUSCATION, port))
    count = 2
    if udp_obfuscation_port:
        tags += struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_UDPPORTOBFUSCATION, udp_obfuscation_port)
        count += 1
    (root / 'server.met').write_bytes(b'\xe0' + struct.pack('<I', 1) + socket.inet_aton(address) +
                                      struct.pack('<HI', port, count) + tags)


def log_in(binary, node, server, stack):
    # The daemon connects to the server.met's server on its own.
    node.proc, node.ec = stack.enter_context(running_daemon(binary, node.root, node.ports))
    with server.lock:
        assert server.logged_in.wait_for(lambda: LOWID in server.sessions, 30), 'no login'
        session = server.sessions[LOWID]
    # The recipient's own UDP endpoint in the 0x61.
    session.udp_port = session.udp_port or node.ports[2]
    return session


def wait_utp(peer, start, connection, seconds):
    """The daemon's uTP packets on this connection after received[start:], as soon as one comes."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        packets = [p for p in (parse(payload) for _form, payload in peer.received[start:] if payload)
                   if p and p[1] == connection]
        if packets:
            return packets
        time.sleep(0.1)
    return []


def plain_stream(peer, address, udp_port):
    """Opens a uTP stream to the daemon in the clear and sends a plain OP_HELLO: what came back."""
    connection = int.from_bytes(os.urandom(2), 'big') & 0x7FFF
    start = len(peer.received)
    peer.sock.sendto(framed(utp_syn(connection)), (address, udp_port))
    syn_ack = [p for p in wait_utp(peer, start, connection, STREAM_WAIT_S) if p[0] == ST_STATE]
    if not syn_ack:
        return 'no SYN-ACK'
    body = hello(b'peer', peer.ip, peer.tcp_port, user_hash=peer.hash)
    frame = struct.pack('<BIB', OP_EDONKEYPROT, len(body) + 1, OP_HELLO) + body
    start = len(peer.received)
    peer.sock.sendto(framed(utp_packet(ST_DATA, connection + 1, 2, ack_of(syn_ack[0][2]), frame)),
                     (address, udp_port))
    deadline = time.monotonic() + STREAM_WAIT_S
    while time.monotonic() < deadline:
        for kind, _connection, _seq, _ack, payload in wait_utp(peer, start, connection, 0.2):
            if kind in (ST_FIN, ST_RESET):
                return 'closed'
            if kind == ST_DATA and payload[:1] == bytes([OP_EDONKEYPROT]) \
                    and payload[5:6] == bytes([OP_HELLOANSWER]):
                return 'answered'
    return 'no answer'


def wait_log(node, cue, seconds):
    deadline = time.monotonic() + seconds
    while cue not in node.log() and time.monotonic() < deadline:
        time.sleep(0.2)
    return cue in node.log()


def drive(binary, address, case, utp):
    setup = CASES[case]
    sections = {'Obfuscation': {'IsClientCryptLayerRequired': int(setup['require'])}}
    with tempfile.TemporaryDirectory(prefix='amule-natt-obfuscation-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0, sections)
        server = ObfuscatedPunchServer(address, {node.ports[1]: LOWID}, setup.get('reported_ip'))
        stack.callback(server.close)
        write_server_met(node.root, address, server.port)
        peer = Peer(address, setup['peer_crypt'], setup.get('reported_ip'))
        stack.callback(peer.close)
        session = log_in(binary, node, server, stack)
        time.sleep(1.0)
        session.send(OP_LOWID_HOLEPUNCH_INFO, PunchServer.info(peer, session))
        time.sleep(COLLECT_S)
        punches = peer.punches()
        result = {'case': case, 'punches': punches, 'forms': sorted(set(punches))}
        if setup['punches'] is None:
            # The 0x61 was read, and its schedule refused.
            result['refused'] = f'No punches to {address}:{peer.udp_port}' in node.log()
        result['plain_keepalives'] = len(server.plain_keepalives)
        if utp and not setup['peer_crypt']:
            result['stream'] = plain_stream(peer, address, node.ports[2])
        if setup['peer_crypt']:
            # Keyed with our address, which the daemon reads as the source.
            sent = len(peer.received)
            peer.sock.sendto(encode(PUNCH, session.hash, address), (address, node.ports[2]))
            # The daemon is the 0x61's target, so it dials back only if no stream follows.
            result['answered'] = wait_log(node, f'NAT-T dial to {address}:{peer.udp_port}', DIAL_BACK_S)
            time.sleep(1.0)
            result['dial'] = sorted({(form, payload[:2].hex() if payload else None)
                                     for form, payload in peer.received[sent:] if payload != PUNCH})
        if not check(setup, result):
            print(result, file=sys.stderr)
            print(node.log()[-6000:], file=sys.stderr)
            return False
        return True


def check(setup, result):
    # The login's 0x9F: plain, or under "require" none at all.
    if (result['plain_keepalives'] > 0) == setup['require']:
        return False
    if 'stream' in result and result['stream'] != ('closed' if setup['require'] else 'answered'):
        return False
    if setup['punches'] is None:
        return not result['punches'] and result['refused']
    if result['forms'] != [setup['punches']]:
        return False
    if 'answered' not in result:
        return True
    return result['answered'] and result['dial'] and all(form == 'obfuscated' for form, _ in result['dial'])


def run(binary, case, utp=False):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its peer')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address, case, utp))
    print(('PASS' if ok else 'FAIL') + f': {case}')
    return ok


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or sys.argv[2] not in CASES or sys.argv[3:] not in ([], ['utp']):
        print(f'usage: {sys.argv[0]} <amuled> {{{"|".join(CASES)}}} [utp]', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1], sys.argv[2], sys.argv[3:] == ['utp']) else 1)

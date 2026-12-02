#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT-T punch goes obfuscated whenever the daemon can key it, and never plain under "require".

A fake ed2k-server, obfuscated as "require" needs, gives the daemon a LowID and the hole punch
(0x20000), reporting its own address as its IP, then sends it an OP_LOWID_HOLEPUNCH_INFO (0x61)
naming a scripted peer. The daemon punches the peer (OP_HOLEPUNCH, 0xA1). The peer decodes each
datagram with its own user hash and the daemon's address, the key IP a correct sender uses. Four
cases, by the crypt options the 0x61 gives the peer and by whether the daemon requires obfuscation:

- peer supports, daemon supports: every punch is obfuscated.
- peer does not: the punches are plain.
- peer does not, daemon requires: no punch leaves, and the daemon logs why.
- peer supports, daemon requires: every punch is obfuscated.

A peer that supports obfuscation then punches back, obfuscated and keyed with the daemon's hash.
The daemon must read it as a punch and dial back, obfuscated: that checks Ed2kObfuscation against
the daemon itself.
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

from AllSearchIntegrationTest import retry_port_collisions, running_daemon
from CrossedDialIntegrationTest import Node, OP_LOWID_HOLEPUNCH_INFO, PunchServer
from Ed2kObfuscation import ServerStream, decode, encode
from KadSourceBuddyIdIntegrationTest import private_address

PUNCH = bytes([0xC5, 0xA1])
CRYPT_SUPPORTED = 0x01
LOWID = 0x1001
PEER_LOWID = 0x1003
TAGTYPE_UINT32 = 0x03
ST_UDPFLAGS = 0x92
ST_TCPPORTOBFUSCATION = 0x97
SRV_UDPFLG_TCPOBFUSCATION = 0x400
# The punch schedule's first half second, every 100 ms, and some of its steps after.
COLLECT_S = 3.0
# kDialBackDelayMs, and some margin.
DIAL_BACK_S = 8.0
CASES = {
    'supported': {'peer_crypt': CRYPT_SUPPORTED, 'require': False, 'punches': 'obfuscated'},
    'unsupported': {'peer_crypt': 0, 'require': False, 'punches': 'plain'},
    'unsupported_required': {'peer_crypt': 0, 'require': True, 'punches': None},
    'supported_required': {'peer_crypt': CRYPT_SUPPORTED, 'require': True, 'punches': 'obfuscated'},
}


class ObfuscatedPunchServer(PunchServer):
    def serve(self, peer):
        try:
            stream = ServerStream.accept(peer)
        except (EOFError, OSError):
            return
        super().serve(stream)


class Peer:
    """The scripted peer: what PunchServer.info() reads, and the datagrams that reach it."""

    def __init__(self, address, crypt):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.ip = address
        self.udp_port = self.sock.getsockname()[1]
        self.tcp_port = 1
        self.hash = os.urandom(16)
        self.lowid = PEER_LOWID
        self.crypt = crypt
        self.received = []  # (form, payload)
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        try:
            while True:
                data, (ip, _port) = self.sock.recvfrom(65536)
                self.received.append(decode(data, self.hash, ip))
        except OSError:
            pass

    def punches(self):
        return [form for form, payload in self.received if form == 'undecodable' or payload == PUNCH]

    def close(self):
        self.sock.close()


def write_server_met(root, address, port):
    """The server, listed as taking obfuscated TCP on its one port: "require" connects to no other."""
    tags = (struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_UDPFLAGS, SRV_UDPFLG_TCPOBFUSCATION) +
            struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_TCPPORTOBFUSCATION, port))
    (root / 'server.met').write_bytes(b'\xe0' + struct.pack('<I', 1) + socket.inet_aton(address) +
                                      struct.pack('<HI', port, 2) + tags)


def log_in(binary, node, server, stack):
    # The daemon connects to the server.met's server on its own.
    node.proc, node.ec = stack.enter_context(running_daemon(binary, node.root, node.ports))
    with server.lock:
        assert server.logged_in.wait_for(lambda: LOWID in server.sessions, 30), 'no login'
        session = server.sessions[LOWID]
    # The recipient's own UDP endpoint in the 0x61.
    session.udp_port = session.udp_port or node.ports[2]
    return session


def wait_log(node, cue, seconds):
    deadline = time.monotonic() + seconds
    while cue not in node.log() and time.monotonic() < deadline:
        time.sleep(0.2)
    return cue in node.log()


def drive(binary, address, case):
    setup = CASES[case]
    sections = {'Obfuscation': {'IsClientCryptLayerRequired': int(setup['require'])}}
    with tempfile.TemporaryDirectory(prefix='amule-natt-obfuscation-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0, sections)
        server = ObfuscatedPunchServer(address, {node.ports[1]: LOWID})
        stack.callback(server.close)
        write_server_met(node.root, address, server.port)
        peer = Peer(address, setup['peer_crypt'])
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
    if setup['punches'] is None:
        return not result['punches'] and result['refused']
    if result['forms'] != [setup['punches']]:
        return False
    if 'answered' not in result:
        return True
    return result['answered'] and result['dial'] and all(form == 'obfuscated' for form, _ in result['dial'])


def run(binary, case):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its peer')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address, case))
    print(('PASS' if ok else 'FAIL') + f': {case}')
    return ok


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        print(f'usage: {sys.argv[0]} <amuled> {{{"|".join(CASES)}}}', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1], sys.argv[2]) else 1)

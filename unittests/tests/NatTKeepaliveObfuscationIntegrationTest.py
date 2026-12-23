#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Under "require obfuscation" no OP_NATT_KEEPALIVE (0x9F) goes plain, and one goes once the key arrives.

A LowID daemon logs in to a fake ed2k-server that runs the hole punch and waits for the wake
keepalive. Its OP_SERVERIDENT carries a session token (ST_NATT_TOKEN) and ST_NATT_PROOF, so every
0x9F after it is a proof. The server holds its status answers, which carry its UDP key, until a few
seconds after that ident, so the daemon has no key for its first 0x9Fs. It records every 0x9F:
plain at its TCP port + 4, or obfuscated the server way at + 12.

- supported: the 0x9Fs go plain, the proof among them. Once the daemon has the key, a second ident
  with a new token makes it send a fresh proof at once, and that proof is plain too.
- required: none goes plain. Once the key arrives, the proof goes obfuscated: the daemon checks for
  an owed 0x9F every 30 s.

With ipv6 as the third argument the server also has ::1 as its IPv6, which its ident announces, and the
daemon takes ::1 as its own (AMULE_TEST_LOOPBACK_IPV6). The daemon then asks for the server's status over
IPv6 too, obfuscated, and sends each proof a second time over IPv6, 3 s after the IPv4 one.
- supported: the server answers the obfuscated request, and the proofs go plain over IPv6 too.
- required: the server leaves that request unanswered, so a plain one follows after 20 s. Its answer
  carries another key and port than the IPv4 one, and the IPv6 proof uses these.
"""
import contextlib
import functools
import hashlib
import hmac
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonRunner import PortCollision, retry_port_collisions
from ECClient import C
from Ed2kObfuscation import decode_from_client, encode_to_client
from Ed2kServer import (SRV_TCPFLG_LOWID_HOLEPUNCH, SRV_TCPFLG_NAT_CALLBACK,
                        SRV_TCPFLG_TCPOBFUSCATION)
from HostAddresses import private_address
from NatTObfuscatedRig import (LOWID, OP_NATT_KEEPALIVE, TAGTYPE_UINT32, ObfuscatedLogin, log_in,
                               wait_log, write_server_met)
from NatTRig import (OBFUSCATED_PORT_OFFSET, OP_EDONKEYPROT, OP_GLOBSERVSTATREQ, STATUS_PORT_OFFSET,
                     NatCallbackServer, Node)

CASES = ('supported', 'required')
SRV_TCPFLG_PUNCH_WAKE = 0x100000
OP_SERVERIDENT = 0x41
TAGTYPE_HASH16 = 0x01
ST_NATT_IPV6 = 0xA7
ST_NATT_PROOF = 0xA9
ST_NATT_TOKEN = 0xAC
ST_IPV6 = 0xAE
# ST_NATT_IPV6: takes the proof over IPv6, and obfuscated UDP there.
NATT_IPV6_FLAGS = 0x01 | 0x02
# <user hash 16><counter u32><mac 16>
PROOF_SIZE = 36
# The ident's proof goes out at once; the key is held this long after it.
KEY_HOLD_S = 2.0
# The daemon looks for an owed 0x9F every 30 s (kAwaitedServerKeyCheckMs), and some margin.
OWED_KEEPALIVE_S = 40.0
# Time for the daemon to show it has the key, and to send the fresh proof a new token asks for.
STEP_S = 5.0
NOT_SENT = 'not sent, it cannot be obfuscated'
# What only the IPv6 status answer carries: the port of the obfuscated 0x9F, its key and a user count.
IPV6_PORT_OFFSET, IPV6_KEY, IPV6_USERS = 14, 0x64C0FFEE, 64
# The daemon waits 20 s for the answer to an obfuscated request, and looks every 5 s; and some margin.
PLAIN_STATUS_S = 35.0
# The IPv6 copy of a proof goes 3 s after it (kIPv6KeepaliveGapMs), and some margin.
IPV6_COPY_S = 10.0


class KeepaliveServer(ObfuscatedLogin, NatCallbackServer):
    """Waits for the wake keepalive, holds its UDP key back, and records each 0x9F."""

    ID_FLAGS = (SRV_TCPFLG_TCPOBFUSCATION | SRV_TCPFLG_LOWID_HOLEPUNCH | SRV_TCPFLG_NAT_CALLBACK |
                SRV_TCPFLG_PUNCH_WAKE)

    def __init__(self, address, lowids, ipv6, answers_obfuscated):
        self.keepalives = []  # (form, payload)
        self.keepalives6 = []
        # The form of each status request over IPv6.
        self.requests6 = []
        self.answers_obfuscated = answers_obfuscated
        self.key_released = threading.Event()
        # Set by the first datagram the daemon obfuscates with the key, OP_SERVER_DESC_REQ (0xA2),
        # which it sends as soon as it stores the key.
        self.key_known = threading.Event()
        super().__init__(address, lowids, 'tcp')
        self.sockets6 = {}
        try:
            for offset in (STATUS_PORT_OFFSET, OBFUSCATED_PORT_OFFSET, IPV6_PORT_OFFSET) if ipv6 else ():
                self.sockets6[offset] = self.bind_udp('::1', self.port + offset)
        except PortCollision:
            self.close()
            raise
        for offset, sock in self.sockets6.items():
            threading.Thread(target=self.serve_ipv6, args=(offset, sock), daemon=True).start()

    def answer_status(self, sock, answer, sender):
        def send():
            self.key_released.wait()
            with contextlib.suppress(OSError):
                sock.sendto(answer, sender)
        threading.Thread(target=send, daemon=True).start()

    def received(self, form, payload, sender):
        if form == 'obfuscated':
            self.key_known.set()
        if payload[:2] == bytes([OP_EDONKEYPROT, OP_NATT_KEEPALIVE]):
            self.keepalives.append((form, payload[2:]))
        else:
            super().received(form, payload, sender)

    def serve_ipv6(self, offset, sock):
        """Status requests at the TCP port + 4, plain, and + 12, obfuscated; the obfuscated 0x9F at + 14."""
        answer = functools.partial(self.status_answer, users=IPV6_USERS, port_offset=IPV6_PORT_OFFSET,
                                   key=IPV6_KEY)
        while True:
            try:
                datagram, sender = sock.recvfrom(65536)
            except OSError:
                return
            if offset == IPV6_PORT_OFFSET:
                payload = decode_from_client(datagram, IPV6_KEY)
                self.keepalives6.append(('unreadable', datagram) if payload is None else
                                        ('obfuscated', payload[2:]))
            elif offset == OBFUSCATED_PORT_OFFSET:
                self.requests6.append('obfuscated')
                # The IPv4 answer first, so the user count of this one stays.
                if self.answers_obfuscated and self.key_known.wait(STEP_S):
                    challenge = struct.unpack_from('<I', datagram)[0]
                    sock.sendto(encode_to_client(answer(challenge), challenge), sender)
            elif datagram[:2] == bytes([OP_EDONKEYPROT, OP_GLOBSERVSTATREQ]):
                self.requests6.append('plain')
                sock.sendto(answer(struct.unpack_from('<I', datagram, 2)[0]), sender)
            else:
                self.keepalives6.append(('plain', datagram[2:]))

    def close(self):
        super().close()
        for sock in getattr(self, 'sockets6', {}).values():
            sock.close()


def server_ident(address, port, token, ipv6):
    # <server hash 16><IP 4><port 2><tag count 4>, then the token and the proof tag.
    tags = [struct.pack('<BHB', TAGTYPE_HASH16, 1, ST_NATT_TOKEN) + token,
            struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_NATT_PROOF, 1)]
    if ipv6:
        tags += [struct.pack('<BHB', TAGTYPE_HASH16, 1, ST_IPV6) + socket.inet_pton(socket.AF_INET6, '::1'),
                 struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_NATT_IPV6, NATT_IPV6_FLAGS)]
    return (os.urandom(16) + socket.inet_aton(address) + struct.pack('<HI', port, len(tags)) +
            b''.join(tags))


def is_proof(payload, user_hash, token):
    """The first 16 bytes of HMAC-SHA256 keyed with the token, over the hash and the counter."""
    if len(payload) != PROOF_SIZE or payload[:16] != user_hash:
        return False
    mac = hmac.new(token, payload[:20], hashlib.sha256).digest()[:16]
    return hmac.compare_digest(mac, payload[20:])


def listed_users(ec):
    """The user count the daemon has for its only server."""
    _, tags = ec.call(C['EC_OP_GET_SERVER_LIST'])
    return tags[C['EC_TAG_SERVER']][1].get(C['EC_TAG_SERVER_USERS'], (0, {}))[0]


def drive(binary, address, case, ipv6):
    required = case == 'required'
    sections = {'Obfuscation': {'IsClientCryptLayerRequired': int(required)}}
    with tempfile.TemporaryDirectory(prefix='amule-natt-keepalive-') as directory, \
            contextlib.ExitStack() as stack:
        # Without an address it listens on [::].
        node = Node(Path(directory) / 'a', '' if ipv6 else address, 1001, 'utp', 0, sections)
        server = KeepaliveServer(address, {node.ports[1]: LOWID}, ipv6, answers_obfuscated=not required)
        stack.callback(server.close)
        write_server_met(node.root, address, server.port, server.port + OBFUSCATED_PORT_OFFSET)
        session = log_in(binary, node, server, stack, {'AMULE_TEST_LOOPBACK_IPV6': 1} if ipv6 else None)
        token = os.urandom(16)
        session.send(OP_SERVERIDENT, server_ident(address, server.port, token, ipv6))
        time.sleep(KEY_HOLD_S)
        server.key_released.set()

        def proofs(form, of=token, received=server.keepalives):
            return [p for f, p in received if f == form and is_proof(p, session.hash, of)]

        def wait(done, seconds):
            deadline = time.monotonic() + seconds
            while not (found := done()) and time.monotonic() < deadline:
                time.sleep(0.2)
            return bool(found)

        fresh = os.urandom(16)
        form = 'obfuscated' if required else 'plain'
        steps = {}
        if required:
            steps['obfuscated proof'] = wait(lambda: proofs('obfuscated'), OWED_KEEPALIVE_S)
            steps['a 0x9F held back'] = wait_log(node, NOT_SENT, 0)
        else:
            steps['plain proof'] = wait(lambda: proofs('plain'), STEP_S)
            steps['key known'] = server.key_known.wait(STEP_S)
        if ipv6:
            steps['status over IPv6'] = wait(lambda: listed_users(node.ec) == IPV6_USERS, PLAIN_STATUS_S)
            steps['forms of its requests'] = (
                server.requests6[:1] == ['obfuscated'] and ('plain' in server.requests6) == required)
        if ipv6 or not required:
            session.send(OP_SERVERIDENT, server_ident(address, server.port, fresh, ipv6))
            steps['fresh proof'] = wait(lambda: proofs(form, fresh), STEP_S)
        if ipv6:
            steps['fresh proof over IPv6'] = wait(
                lambda: proofs(form, fresh, server.keepalives6), IPV6_COPY_S)
        for name, received in (('IPv4', server.keepalives), ('IPv6', server.keepalives6)):
            steps[f'only {form} over {name}'] = all(got == form for got, _ in received)
        ok = all(steps.values())
        if not ok:
            print(steps, [(f, len(p)) for f, p in server.keepalives],
                  [(f, len(p)) for f, p in server.keepalives6], server.requests6, file=sys.stderr)
            print(node.log()[-6000:], file=sys.stderr)
        return ok


def run(binary, case, ipv6):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its server')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address, case, ipv6))
    print(('PASS' if ok else 'FAIL') + f': {case}')
    return ok


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or sys.argv[2] not in CASES or sys.argv[3:] not in ([], ['ipv6']):
        print(f'usage: {sys.argv[0]} <amuled> {{{"|".join(CASES)}}} [ipv6]', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1], sys.argv[2], bool(sys.argv[3:])) else 1)

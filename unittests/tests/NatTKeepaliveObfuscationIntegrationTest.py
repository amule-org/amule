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
"""
import contextlib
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

from AllSearchIntegrationTest import retry_port_collisions
from CrossedDialIntegrationTest import (OBFUSCATED_PORT_OFFSET, SRV_TCPFLG_LOWID_HOLEPUNCH,
                                        SRV_TCPFLG_TCPOBFUSCATION, Node)
from KadSourceBuddyIdIntegrationTest import private_address
from NatCallbackIntegrationTest import SRV_TCPFLG_NAT_CALLBACK, NatCallbackServer
from NatTObfuscationIntegrationTest import (LOWID, OP_EDONKEYPROT, OP_NATT_KEEPALIVE, TAGTYPE_UINT32,
                                            ObfuscatedLogin, log_in, wait_log, write_server_met)

CASES = ('supported', 'required')
SRV_TCPFLG_PUNCH_WAKE = 0x100000
OP_SERVERIDENT = 0x41
TAGTYPE_HASH16 = 0x01
ST_NATT_PROOF = 0xA9
ST_NATT_TOKEN = 0xAC
# <user hash 16><counter u32><mac 16>
PROOF_SIZE = 36
# The ident's proof goes out at once; the key is held this long after it.
KEY_HOLD_S = 2.0
# The daemon looks for an owed 0x9F every 30 s (kAwaitedServerKeyCheckMs), and some margin.
OWED_KEEPALIVE_S = 40.0
# Time for the daemon to show it has the key, and to send the fresh proof a new token asks for.
STEP_S = 5.0
NOT_SENT = 'not sent, it cannot be obfuscated'


class KeepaliveServer(ObfuscatedLogin, NatCallbackServer):
    """Waits for the wake keepalive, holds its UDP key back, and records each 0x9F."""

    ID_FLAGS = (SRV_TCPFLG_TCPOBFUSCATION | SRV_TCPFLG_LOWID_HOLEPUNCH | SRV_TCPFLG_NAT_CALLBACK |
                SRV_TCPFLG_PUNCH_WAKE)

    def __init__(self, address, lowids):
        self.keepalives = []  # (form, payload)
        self.key_released = threading.Event()
        # Set by the first datagram the daemon obfuscates with the key, OP_SERVER_DESC_REQ (0xA2),
        # which it sends as soon as it stores the key.
        self.key_known = threading.Event()
        super().__init__(address, lowids, 'tcp')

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


def server_ident(address, port, token):
    # <server hash 16><IP 4><port 2><tag count 4>, then the token and the proof tag.
    tags = (struct.pack('<BHB', TAGTYPE_HASH16, 1, ST_NATT_TOKEN) + token +
            struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_NATT_PROOF, 1))
    return os.urandom(16) + socket.inet_aton(address) + struct.pack('<HI', port, 2) + tags


def is_proof(payload, user_hash, token):
    """The first 16 bytes of HMAC-SHA256 keyed with the token, over the hash and the counter."""
    if len(payload) != PROOF_SIZE or payload[:16] != user_hash:
        return False
    mac = hmac.new(token, payload[:20], hashlib.sha256).digest()[:16]
    return hmac.compare_digest(mac, payload[20:])


def drive(binary, address, case):
    required = case == 'required'
    sections = {'Obfuscation': {'IsClientCryptLayerRequired': int(required)}}
    with tempfile.TemporaryDirectory(prefix='amule-natt-keepalive-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0, sections)
        server = KeepaliveServer(address, {node.ports[1]: LOWID})
        stack.callback(server.close)
        write_server_met(node.root, address, server.port, server.port + OBFUSCATED_PORT_OFFSET)
        session = log_in(binary, node, server, stack)
        token = os.urandom(16)
        session.send(OP_SERVERIDENT, server_ident(address, server.port, token))
        time.sleep(KEY_HOLD_S)
        server.key_released.set()

        def proofs(form, of=token):
            return [p for f, p in server.keepalives if f == form and is_proof(p, session.hash, of)]

        def wait(done, seconds):
            deadline = time.monotonic() + seconds
            while time.monotonic() < deadline and not done():
                time.sleep(0.2)

        fresh = os.urandom(16)
        if required:
            wait(lambda: proofs('obfuscated'), OWED_KEEPALIVE_S)
        elif server.key_known.wait(STEP_S):
            session.send(OP_SERVERIDENT, server_ident(address, server.port, fresh))
            wait(lambda: proofs('plain', fresh), STEP_S)
        result = {
            'case': case,
            'forms': [(form, len(payload)) for form, payload in server.keepalives],
            'plain_proofs': len(proofs('plain')),
            'obfuscated_proofs': len(proofs('obfuscated')),
            'key_known': server.key_known.is_set(),
            'fresh_plain_proofs': len(proofs('plain', fresh)),
            'not_sent_logged': wait_log(node, NOT_SENT, 0),
        }
        if required:
            ok = (result['obfuscated_proofs'] > 0 and result['not_sent_logged'] and
                  all(form == 'obfuscated' for form, _ in result['forms']))
        else:
            ok = (result['plain_proofs'] > 0 and result['key_known'] and result['fresh_plain_proofs'] > 0
                  and all(form == 'plain' for form, _ in result['forms']))
        if not ok:
            print(result, file=sys.stderr)
            print(node.log()[-6000:], file=sys.stderr)
        return ok


def run(binary, case):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its server')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address, case))
    print(('PASS' if ok else 'FAIL') + f': {case}')
    return ok


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        print(f'usage: {sys.argv[0]} <amuled> {{{"|".join(CASES)}}}', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1], sys.argv[2]) else 1)

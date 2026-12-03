#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT callback our server forwards makes its target dial the requester (DialNatCallbackPeer()).

Two LowID daemons log in to a fake ed2k-server that runs the NAT callback (TCP flag 0x1000 in a
24-byte OP_IDCHANGE) but not the hole punch, and lists each as the other's source. It answers the
status request, plain or obfuscated, with a UDP key and an obfuscation UDP port. Daemon a downloads
b's file, so it sends the server an obfuscated OP_NAT_CALLBACKREQUEST (0xA6) for b. The server
forwards it to b with a's endpoint as it saw it, and the requester's crypt options and user hash:

- tcp: as OP_NAT_CALLBACKREQUESTED (0x37) on b's server connection.
- udp: as OP_NAT_CALLBACKREQUESTED_UDP (0xA7), obfuscated with the server's UDP key.

b dials a over its preferred transport, QUIC, and sends its own 0xA6 back, which the server forwards
to a: the reverse callback. a takes b's dial, as one its own request invited, and the file arrives.
"""
import contextlib
import errno
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading

from AllSearchIntegrationTest import PortCollision, retry_port_collisions, wait_for
from CrossedDialIntegrationTest import LOWIDS, SRV_TCPFLG_TCPOBFUSCATION, Node, PunchServer, log_in, print_failure
from Ed2kObfuscation import decode_from_client, encode_to_client
from KadSourceBuddyIdIntegrationTest import private_address

CASES = ('tcp', 'udp')
SRV_TCPFLG_NAT_CALLBACK = 0x1000
SRV_UDPFLG_UDPOBFUSCATION = 0x200
OP_EDONKEYPROT = 0xE3
OP_NAT_CALLBACKREQUESTED = 0x37
OP_GLOBSERVSTATREQ = 0x96
OP_GLOBSERVSTATRES = 0x97
OP_NAT_CALLBACKREQUEST = 0xA6
OP_NAT_CALLBACKREQUESTED_UDP = 0xA7
SERVER_UDP_KEY = 0x5EEDC0DE
# A client sends a status request to the server's TCP port + 4, an obfuscated one to + 12.
STATUS_PORT_OFFSET = 4
OBFUSCATED_PORT_OFFSET = 12


class NatCallbackServer(PunchServer):
    """Runs the NAT callback for its two daemons; forwards each 0xA6 by TCP or by UDP."""

    ID_FLAGS = SRV_TCPFLG_TCPOBFUSCATION | SRV_TCPFLG_NAT_CALLBACK

    def __init__(self, address, lowids, delivery):
        super().__init__(address, lowids, one_way=True)
        self.delivery = delivery
        self.forwards = []
        try:
            self.status = self.bind_udp(address, self.port + STATUS_PORT_OFFSET)
            self.obfuscated = self.bind_udp(address, self.port + OBFUSCATED_PORT_OFFSET)
        except PortCollision:
            super().close()
            raise
        for sock in (self.status, self.obfuscated):
            threading.Thread(target=self.serve_udp, args=(sock,), daemon=True).start()

    @staticmethod
    def bind_udp(address, port):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind((address, port))
        except OSError as error:
            sock.close()
            if error.errno == errno.EADDRINUSE:
                raise PortCollision(f'server UDP port {port}') from error
            raise
        return sock

    def status_answer(self, challenge):
        # Users, files, max users, soft and hard file limits, UDP flags, LowID users, then the
        # obfuscation ports and the UDP key (src/ServerUDPSocket.cpp, OP_GLOBSERVSTATRES).
        return bytes([OP_EDONKEYPROT, OP_GLOBSERVSTATRES]) + struct.pack(
            '<8IHHI', challenge, len(LOWIDS), 2, 100, 0, 0, SRV_UDPFLG_UDPOBFUSCATION, len(LOWIDS),
            self.port + OBFUSCATED_PORT_OFFSET, 0, SERVER_UDP_KEY)

    def serve_udp(self, sock):
        while True:
            try:
                datagram, sender = sock.recvfrom(65536)
            except OSError:
                return
            if sock is self.status:
                if datagram[:2] == bytes([OP_EDONKEYPROT, OP_GLOBSERVSTATREQ]) and len(datagram) >= 6:
                    sock.sendto(self.status_answer(struct.unpack_from('<I', datagram, 2)[0]), sender)
                continue
            payload = decode_from_client(datagram, SERVER_UDP_KEY)
            if payload is None:
                # An obfuscated status request: its challenge, then random padding. The answer is
                # keyed with that challenge.
                if len(datagram) >= 4:
                    challenge = struct.unpack_from('<I', datagram)[0]
                    sock.sendto(encode_to_client(self.status_answer(challenge), challenge), sender)
            elif payload[:2] == bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST]) and len(payload) >= 10:
                self.forward(*struct.unpack_from('<II', payload, 2), sender)

    def forward(self, target_id, requester_id, sender):
        with self.lock:
            target = self.sessions.get(target_id)
            requester = self.sessions.get(requester_id)
            if target is None or requester is None:
                return
            self.forwards.append((requester_id, target_id))
        # The requester's endpoint as we saw it, its ID, crypt options and user hash: 27 bytes.
        body = (socket.inet_aton(sender[0]) + struct.pack('<HI', sender[1], requester_id) +
                bytes([requester.crypt]) + requester.hash)
        if self.delivery == 'tcp':
            target.send(OP_NAT_CALLBACKREQUESTED, body)
        else:
            datagram = bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUESTED_UDP]) + body
            self.obfuscated.sendto(encode_to_client(datagram, SERVER_UDP_KEY), (target.ip, target.udp_port))

    def close(self):
        super().close()
        for name in ('status', 'obfuscated'):
            with contextlib.suppress(AttributeError, OSError):
                getattr(self, name).close()


def lines_with(node, text):
    return [line for line in node.log().splitlines() if text in line]


def run(binary, delivery, timeout=120):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {'delivery': delivery}
    with tempfile.TemporaryDirectory(prefix='amule-nat-callback-') as directory, contextlib.ExitStack() as stack:
        a = Node(Path(directory) / 'a', address, 300_007, 'quic', 0)
        b = Node(Path(directory) / 'b', address, 300_007, 'quic', 0)
        nodes = [a, b]
        lowids = dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True))
        server = NatCallbackServer(address, lowids, delivery)
        stack.callback(server.close)
        a_id, b_id = LOWIDS
        try:
            log_in(binary, nodes, server, address, stack)
            a.download(b)
            wait_for(a.proc, 'a to receive b\'s file', lambda: a.received(b), timeout)
            opcode = 'OP_NAT_CALLBACKREQUESTED' + ('_UDP' if delivery == 'udp' else '')
            result.update(
                forwards=list(server.forwards),
                requested=lines_with(a, f'OP_NAT_CALLBACKREQUEST for source {b_id} '),
                forwarded=[line for line in lines_with(b, f'{opcode}: ') if f'requester ID {a_id}' in line],
                dialled=lines_with(b, f'NAT-T dial to {address}:{a.ports[2]} '),
            )
            assert (a_id, b_id) in result['forwards'], result
            assert result['requested'] and result['forwarded'] and result['dialled'], result
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the {sys.argv[2]} NAT callback made its target dial the requester, and the file arrived')


if __name__ == '__main__':
    main()

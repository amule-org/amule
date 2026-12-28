#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A status answer without ports keeps the server's TCP obfuscation port.

Lugdunum names the port only in the longer OP_GLOBSERVSTATRES that answers an obfuscated ping, not in
OP_IDCHANGE and not in its answer to a plain ping. The daemon must still connect to that port after a
shorter answer. A longer answer with another port, or with none (0), replaces it.
"""
from pathlib import Path
import queue
import socket
import struct
import sys
import tempfile
import threading

from DaemonConfig import write_amule_conf
from DaemonRunner import PortCollision, free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string
from Ed2kServer import OP_IDCHANGE, SRV_TCPFLG_TCPOBFUSCATION, FakeServer, packet

OP_GLOBSERVSTATREQ = 0x96
OP_GLOBSERVSTATRES = 0x97
LOWID = 0x101
SRV_UDPFLG_TCPOBFUSCATION = 0x400


def status(challenge, users, size, tcp_port=0):
    """An answer of size bytes: 12, 32 or 40."""
    body = struct.pack('<8I', challenge, users, 7, 100, 1000, 2000, SRV_UDPFLG_TCPOBFUSCATION, 1)
    return bytes([0xe3, OP_GLOBSERVSTATRES]) + (body + struct.pack('<HHI', 0, tcp_port, 0))[:size]


class Server(FakeServer):
    """Queues each port that the daemon dials in dialled. Only the plain one answers.

    challenge is that of the daemon's last ping, 0 before the first.
    """

    def __init__(self):
        self.dialled = queue.Queue()
        # Flags and reported IP, as Lugdunum's 16 bytes. It has no aux port, so the field repeats the port.
        super().__init__(client_id=LOWID, login_reply=b'')
        self.login_reply = packet(OP_IDCHANGE, struct.pack(
            '<4I', LOWID, SRV_TCPFLG_TCPOBFUSCATION, self.port, 0))
        self.obfuscated = [self.listen() for _ in range(2)]
        self.challenge = 0
        # The plain ping's port, and the obfuscated one's, whose ping starts with the challenge.
        self.udp = [self.listen_pings(self.port + 4, 2), self.listen_pings(self.port + 12, 0)]

    def listen_pings(self, port, offset):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind(('127.0.0.1', port))
        except OSError as error:
            raise PortCollision(f'UDP port {port} is taken') from error

        def receive():
            try:
                while True:
                    data = sock.recv(4096)
                    if offset == 0 or data[:2] == bytes([0xe3, OP_GLOBSERVSTATREQ]):
                        self.challenge = struct.unpack_from('<I', data, offset)[0]
            except OSError:
                pass
        threading.Thread(target=receive, daemon=True).start()
        return sock

    def listen(self):
        sock = socket.create_server(('127.0.0.1', 0))
        port = sock.getsockname()[1]

        def accept():
            try:
                while True:
                    sock.accept()[0].close()
                    self.dialled.put(port)
            except OSError:
                pass
        threading.Thread(target=accept, daemon=True).start()
        return sock, port

    def add_session(self, session):
        super().add_session(session)
        self.dialled.put(self.port)

    def close(self):
        super().close()
        for sock in (*self.udp, *(sock for sock, _ in self.obfuscated)):
            sock.close()


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-server-port-') as directory:
        root = Path(directory)
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToED2K=1, FilterLanIPs=0,
                         Reconnect=0)
        with Server() as server, running_daemon(binary, root, ports, server_udp=True) as (proc, ec):
            first, second = (port for _, port in server.obfuscated)

            def users():
                fields = ec.call(C['EC_OP_GET_SERVER_LIST'])[1][C['EC_TAG_SERVER']][1]
                return fields.get(C['EC_TAG_SERVER_USERS'], (0, {}))[0]

            def reconnect(expected, label):
                assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
                while not server.dialled.empty():
                    server.dialled.get()
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                dialled = server.dialled.get(timeout=30)
                names = {first: 'the first port', second: 'the second port', server.port: 'the plain port'}
                assert dialled == expected, f'{label}: dialled {names[dialled]}, expected {names[expected]}'
                # The daemon tries again without obfuscation, and that login makes the server the current one.
                while dialled != server.port:
                    dialled = server.dialled.get(timeout=30)

            def answer(size, tcp_port=0):
                """Sends an answer, with its own user count, until the daemon has read it."""
                count = users() + 1

                def read():
                    # An answered ping leaves the daemon waiting for challenge 0.
                    for challenge in {server.challenge, 0}:
                        server.udp[0].sendto(status(challenge, count, size, tcp_port), ('127.0.0.1', peer_port + 3))
                    return users() == count
                wait_for(proc, f'the daemon to read an answer of {size} bytes', read, 30)

            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')])[0] == C['EC_OP_NOOP']
            reconnect(server.port, 'no port known yet')
            answer(40, first)
            reconnect(first, 'a port in the status answer')
            for size in (32, 12):
                answer(size)
                reconnect(first, f'then an answer of {size} bytes')
            answer(40, second)
            reconnect(second, 'another port')
            answer(40, 0)
            reconnect(server.port, 'an answer with port 0')
    print('PASS: a shorter status answer keeps the TCP obfuscation port')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A SOCKS5 proxy for a daemon under test: CONNECT and UDP ASSOCIATE, IPv4 only, no login."""
import select
import socket
import struct
import threading

from ECClient import exact

CONNECT, UDP_ASSOCIATE = 1, 3
SUCCEEDED, REFUSED = 0, 5
# <reserved 2><fragment 1><address type 1>, for an unfragmented datagram and an IPv4 address.
UDP_HEADER = b'\x00\x00\x00\x01'


def endpoint(address, port):
    return socket.inet_aton(address) + struct.pack('>H', port)


class Socks5Proxy(threading.Thread):
    daemon = True

    def __init__(self, address):
        super().__init__()
        self.address = address
        self.listener = socket.create_server((address, 0))
        self.port = self.listener.getsockname()[1]
        self.start()

    def section(self):
        """The [Proxy] section of an amule.conf that uses it. Type 0 is SOCKS5."""
        return {'ProxyEnableProxy': 1, 'ProxyType': 0, 'ProxyName': self.address, 'ProxyPort': self.port}

    def run(self):
        while True:
            try:
                client = self.listener.accept()[0]
            except OSError:
                return
            threading.Thread(target=self.serve, args=(client,), daemon=True).start()

    def serve(self, client):
        with client:
            try:
                exact(client, exact(client, 2)[1])
                client.sendall(b'\x05\x00')
                command = exact(client, 4)[1]
                target = socket.inet_ntoa(exact(client, 4)), struct.unpack('>H', exact(client, 2))[0]
                if command == CONNECT:
                    self.connect(client, target)
                elif command == UDP_ASSOCIATE:
                    self.associate(client)
            except (EOFError, OSError):
                pass

    @staticmethod
    def reply(client, code, bound=('0.0.0.0', 0)):
        client.sendall(bytes([5, code, 0, 1]) + endpoint(*bound))

    def connect(self, client, target):
        try:
            peer = socket.create_connection(target, timeout=10)
        except OSError:
            self.reply(client, REFUSED)
            return
        with peer:
            peer.settimeout(None)
            self.reply(client, SUCCEEDED)
            other = {client: peer, peer: client}
            while True:
                for sock in select.select([client, peer], [], [])[0]:
                    data = sock.recv(65535)
                    if not data:
                        return
                    other[sock].sendall(data)

    def associate(self, client):
        """Relay until the client closes its TCP connection. Peers see the outer socket."""
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as inner, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as outer:
            for sock in (inner, outer):
                sock.bind((self.address, 0))
            self.reply(client, SUCCEEDED, inner.getsockname())
            sender = None
            while True:
                ready = select.select([client, inner, outer], [], [])[0]
                if client in ready:
                    return
                if inner in ready:
                    data, sender = inner.recvfrom(65535)
                    if data[:4] == UDP_HEADER:
                        outer.sendto(data[10:], (socket.inet_ntoa(data[4:8]),
                                                 struct.unpack_from('>H', data, 8)[0]))
                if outer in ready:
                    data, peer = outer.recvfrom(65535)
                    if sender:
                        inner.sendto(UDP_HEADER + endpoint(*peer) + data, sender)

    def close(self):
        self.listener.close()

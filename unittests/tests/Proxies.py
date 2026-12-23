# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Proxies for a daemon under test, IPv4 only and with no login: SOCKS5, SOCKS4, SOCKS4a and HTTP.

All of them serve CONNECT. SOCKS5 also serves UDP ASSOCIATE.
"""
import select
import socket
import struct
import threading

from ECClient import exact

CONNECT, UDP_ASSOCIATE = 1, 3
# <reserved 2><fragment 1><address type 1>, for an unfragmented datagram and an IPv4 address.
UDP_HEADER = b'\x00\x00\x00\x01'


def endpoint(address, port):
    return socket.inet_aton(address) + struct.pack('>H', port)


class Proxy(threading.Thread):
    """Listens on address. targets holds the (address, port) of each CONNECT it was asked for."""

    daemon = True
    proxy_type = None  # The CProxyType value in src/Proxy.h.
    granted = refused = None  # The replies to a CONNECT.

    def __init__(self, address='127.0.0.1'):
        super().__init__()
        self.address = address
        self.targets = []
        self.listener = socket.create_server((address, 0))
        self.port = self.listener.getsockname()[1]
        self.start()

    def section(self):
        """The [Proxy] section of an amule.conf that uses it."""
        return {'ProxyEnableProxy': 1, 'ProxyType': self.proxy_type, 'ProxyName': self.address,
                'ProxyPort': self.port}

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
                self.handle(client)
            except (EOFError, OSError):
                pass

    def handle(self, client):
        """Read the request on client and carry it out."""
        raise NotImplementedError

    def connect(self, client, target):
        self.targets.append(target)
        try:
            peer = socket.create_connection(target, timeout=10)
        except OSError:
            client.sendall(self.refused)
            return
        with peer:
            peer.settimeout(None)
            client.sendall(self.granted)
            other = {client: peer, peer: client}
            while True:
                for sock in select.select([client, peer], [], [])[0]:
                    data = sock.recv(65535)
                    if not data:
                        return
                    other[sock].sendall(data)

    def close(self):
        self.listener.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


class Socks5Proxy(Proxy):
    proxy_type = 0
    granted = b'\x05\x00\x00\x01' + bytes(6)
    refused = b'\x05\x05\x00\x01' + bytes(6)

    def handle(self, client):
        exact(client, exact(client, 2)[1])
        client.sendall(b'\x05\x00')
        command = exact(client, 4)[1]
        target = socket.inet_ntoa(exact(client, 4)), struct.unpack('>H', exact(client, 2))[0]
        if command == CONNECT:
            self.connect(client, target)
        elif command == UDP_ASSOCIATE:
            self.associate(client)

    def associate(self, client):
        """Relay until the client closes its TCP connection. Peers see the outer socket."""
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as inner, \
                socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as outer:
            for sock in (inner, outer):
                sock.bind((self.address, 0))
            client.sendall(self.granted[:4] + endpoint(*inner.getsockname()))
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


class Socks4Proxy(Proxy):
    proxy_type = 1
    # Port 0 and address 0.0.0.0, as Tor answers.
    granted = b'\x00\x5a' + bytes(6)
    refused = b'\x00\x5b' + bytes(6)

    def handle(self, client):
        version, command, port = struct.unpack('>BBH', exact(client, 4))
        assert (version, command) == (4, CONNECT), (version, command)
        address = socket.inet_ntoa(exact(client, 4))
        self.string(client)  # The user ID.
        self.connect(client, (self.host(client, address), port))

    def host(self, _client, address):
        return address

    @staticmethod
    def string(client):
        """The bytes up to the next NUL."""
        return b''.join(iter(lambda: exact(client, 1), b'\0'))


class Socks4aProxy(Socks4Proxy):
    proxy_type = 3

    def host(self, client, address):
        # An address 0.0.0.x, x not 0, says that a host name follows.
        assert address == '0.0.0.1', address
        return self.string(client).decode()


class HttpProxy(Proxy):
    proxy_type = 2
    granted = b'HTTP/1.1 200 Connection established\r\n\r\n'
    refused = b'HTTP/1.1 502 Bad Gateway\r\n\r\n'

    def handle(self, client):
        request = b''
        while not request.endswith(b'\r\n\r\n'):
            request += exact(client, 1)
        method, target, _ = request.split(b'\r\n', 1)[0].decode().split(' ')
        assert method == 'CONNECT', method
        address, port = target.split(':')
        self.connect(client, (address, int(port)))

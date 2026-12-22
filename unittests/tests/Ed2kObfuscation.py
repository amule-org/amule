#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""eD2k obfuscation for test peers and servers: client UDP, as src/EncryptedDatagramSocket.cpp does
it, and the called side of the TCP handshakes in src/EncryptedStreamSocket.cpp.

A client datagram is <marker 1><random key part 2>, then RC4 over <magic 4><pad length 1><padding>
<payload>. Its key is the MD5 of the receiver's user hash, the sender's key IPv4, 91 and the random
part, and skips RC4's usual 1024-byte discard. Over IPv6 the key holds the 16 bytes of that address. A datagram between a client and a server has the same
form, keyed with the MD5 of a 32-bit base key, 0x6B (client to server) or 0xA5 (server to client),
and the random part.
"""
import hashlib
import os
import socket
import struct

MAGICVALUE_UDP = 91
MAGICVALUE_UDP_SYNC_CLIENT = 0x395F2EC1
MAGICVALUE_UDP_SYNC_SERVER = 0x13EF24D5
MAGICVALUE_UDP_SERVERCLIENT = 0xA5
MAGICVALUE_UDP_CLIENTSERVER = 0x6B
MAGICVALUE_REQUESTER = 34
MAGICVALUE_SERVER = 203
MAGICVALUE_SYNC = 0x835E6FC4
# First bytes a receiver takes as plain; never a marker.
PLAIN_PROTOCOLS = frozenset((0xC5, 0xE5, 0xE4, 0xA3, 0xB2, 0xD4))
OP_EDONKEYPROT = 0xE3
DH768_P = int(
    'F2BF52C55F587ADD5371A936E886EB3C6217A33EC34CB40DC73A41A643AFFCE7'
    '21FC286366535BDBCE259F2286DA4A91B207CBAA5255D4F61CCEAED45AD5E074'
    '7DF7781828105F340F762387F88B289142FB42688F05150F548B5F436AF70DF3', 16)
PRIME_BYTES = 96


class RC4:
    def __init__(self, key, discard=0):
        self.state = list(range(256))
        j = 0
        for i in range(256):
            j = (j + self.state[i] + key[i % len(key)]) & 0xFF
            self.state[i], self.state[j] = self.state[j], self.state[i]
        self.i = self.j = 0
        self.crypt(bytes(discard))

    def crypt(self, data):
        state = self.state
        out = bytearray()
        for byte in data:
            self.i = (self.i + 1) & 0xFF
            self.j = (self.j + state[self.i]) & 0xFF
            state[self.i], state[self.j] = state[self.j], state[self.i]
            out.append(byte ^ state[(state[self.i] + state[self.j]) & 0xFF])
        return bytes(out)


def _key(receiver_hash, key_ip, random_part):
    family = socket.AF_INET6 if ':' in key_ip else socket.AF_INET
    return hashlib.md5(receiver_hash + socket.inet_pton(family, key_ip) + bytes([MAGICVALUE_UDP]) +
                       random_part).digest()


def decode(datagram, receiver_hash, sender_ip):
    """('plain', datagram), ('obfuscated', payload) or ('undecodable', None).

    sender_ip is where the datagram came from, the key IP a correct sender used.
    """
    if not datagram or datagram[0] in PLAIN_PROTOCOLS:
        return 'plain', datagram
    if len(datagram) <= 8:
        return 'undecodable', None
    clear = RC4(_key(receiver_hash, sender_ip, datagram[1:3])).crypt(datagram[3:])
    if struct.unpack_from('<I', clear)[0] != MAGICVALUE_UDP_SYNC_CLIENT:
        return 'undecodable', None
    padding = clear[4]
    if len(clear) <= 5 + padding:
        return 'undecodable', None
    return 'obfuscated', clear[5 + padding:]


def encode(payload, receiver_hash, key_ip):
    """payload obfuscated for receiver_hash, keyed with key_ip, our address as the receiver sees it."""
    while True:
        marker = os.urandom(1)[0] | 0x01  # the ed2k marker bit
        if marker not in PLAIN_PROTOCOLS:
            break
    random_part = os.urandom(2)
    body = struct.pack('<IB', MAGICVALUE_UDP_SYNC_CLIENT, 0) + payload
    return bytes([marker]) + random_part + RC4(_key(receiver_hash, key_ip, random_part)).crypt(body)


def _server_key(base_key, magic, random_part):
    return hashlib.md5(struct.pack('<I', base_key) + bytes([magic]) + random_part).digest()


def decode_from_client(datagram, base_key):
    """A client's datagram to a server, keyed with the server's UDP key: its payload, or None."""
    if len(datagram) <= 8 or datagram[0] == OP_EDONKEYPROT:
        return None
    key = _server_key(base_key, MAGICVALUE_UDP_CLIENTSERVER, datagram[1:3])
    clear = RC4(key).crypt(datagram[3:])
    if struct.unpack_from('<I', clear)[0] != MAGICVALUE_UDP_SYNC_SERVER:
        return None
    padding = clear[4]
    if len(clear) <= 5 + padding:
        return None
    return clear[5 + padding:]


def encode_to_client(payload, base_key):
    """payload from a server to a client, keyed with base_key: the server's UDP key, or the challenge
    of the obfuscated status request it answers."""
    while True:
        marker = os.urandom(1)[0]
        if marker != OP_EDONKEYPROT:
            break
    random_part = os.urandom(2)
    body = struct.pack('<IB', MAGICVALUE_UDP_SYNC_SERVER, 0) + payload
    return (bytes([marker]) + random_part +
            RC4(_server_key(base_key, MAGICVALUE_UDP_SERVERCLIENT, random_part)).crypt(body))


def _exact(sock, n):
    data = b''
    while len(data) < n:
        part = sock.recv(n - len(data))
        if not part:
            raise EOFError('connection closed')
        data += part
    return data


class _Stream:
    """An obfuscated connection after its handshake, with the socket calls the fakes use."""

    def recv_exact(self, n):
        return self.receive_rc4.crypt(_exact(self.sock, n))

    def recv(self, n):
        return self.receive_rc4.crypt(self.sock.recv(n))

    def sendall(self, data):
        self.sock.sendall(self.send_rc4.crypt(data))

    def getpeername(self):
        return self.sock.getpeername()

    def close(self):
        self.sock.close()


class ClientStream(_Stream):
    """The called end of an obfuscated connection between clients, for the user hash the caller dialled."""

    def __init__(self, sock, user_hash):
        self.sock = sock
        # <marker 1><random key part 4>, plain.
        random_part = _exact(sock, 5)[1:]
        self.receive_rc4, self.send_rc4 = (
            RC4(hashlib.md5(user_hash + bytes([magic]) + random_part).digest(), 1024)
            for magic in (MAGICVALUE_REQUESTER, MAGICVALUE_SERVER))
        # <magic 4><methods supported 1><method preferred 1><padding length 1><padding>.
        magic, _supported, _preferred, padding = struct.unpack('<IBBB', self.recv_exact(7))
        if magic != MAGICVALUE_SYNC:
            raise EOFError('not an obfuscated stream for this user hash')
        self.recv_exact(padding)
        # <magic 4><method selected 1><padding length 1>.
        self.sendall(struct.pack('<IBB', MAGICVALUE_SYNC, 0, 0))


class ServerStream(_Stream):
    """The server end of an obfuscated client connection."""

    def __init__(self, sock):
        self.sock = sock
        # <marker 1><G^A 96><padding length 1><padding>, all plain.
        g_a = int.from_bytes(_exact(sock, 1 + PRIME_BYTES)[1:], 'big')
        _exact(sock, _exact(sock, 1)[0])
        b = int.from_bytes(os.urandom(16), 'big')
        secret = pow(g_a, b, DH768_P).to_bytes(PRIME_BYTES, 'big')
        self.send_rc4 = RC4(hashlib.md5(secret + bytes([MAGICVALUE_SERVER])).digest(), 1024)
        self.receive_rc4 = RC4(hashlib.md5(secret + bytes([MAGICVALUE_REQUESTER])).digest(), 1024)
        # <G^B 96>, then <magic 4><methods supported 1><method preferred 1><padding length 1>.
        sock.sendall(pow(2, b, DH768_P).to_bytes(PRIME_BYTES, 'big') +
                     self.send_rc4.crypt(struct.pack('<IBBB', MAGICVALUE_SYNC, 0, 0, 0)))
        # <magic 4><method selected 1><padding length 1><padding>, ahead of the first payload.
        magic, _method, padding = struct.unpack('<IBB', self.recv_exact(6))
        if magic != MAGICVALUE_SYNC:
            raise EOFError('not an obfuscated eD2k stream')
        self.recv_exact(padding)

    @classmethod
    def accept(cls, sock):
        """sock as it is for a plain client, else its obfuscated stream."""
        first = sock.recv(1, socket.MSG_PEEK)
        return sock if not first or first[0] == OP_EDONKEYPROT else cls(sock)

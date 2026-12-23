# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""eD2k client packets over TCP: framing, the hello, and the upload opcodes."""
import hashlib
import socket
import struct
import time

from ECClient import exact


OP_HELLOANSWER = 0x4c
OP_SETREQFILEID = 0x4f
OP_STARTUPLOADREQ = 0x54
OP_ACCEPTUPLOADREQ = 0x55
OP_CANCELTRANSFER = 0x56
BLOCK = 184320


def send(sock, opcode, data=b''):
    sock.sendall(struct.pack('<BIB', 0xe3, len(data) + 1, opcode) + data)


def packet(sock):
    proto, size = struct.unpack('<BI', exact(sock, 5))
    data = exact(sock, size)
    return proto, data[0], data[1:]


def wait_packet(sock, opcode, seconds):
    """The payload of the first packet with opcode, or None if none arrives in time."""
    deadline = time.monotonic() + seconds
    while (remaining := deadline - time.monotonic()) > 0:
        sock.settimeout(remaining)
        try:
            _, received, payload = packet(sock)
        except TimeoutError:
            return None
        if received == opcode:
            return payload
    return None


def hello(name, address, port, *, user_hash=None, version=None, options=None, mod=None, udp_port=None,
          lowid=None, server=None, kad=None, buddy=None, ipv6=None):
    """OP_HELLO payload; optional version is the packed CT_EMULE_VERSION value, options the
    CT_EMULE_MISCOPTIONS1 one. lowid replaces the address as the client ID; server is the (address,
    port) of the peer's server; kad is the peer's (Kad version, Kad port); buddy is the (address, UDP
    port) of its Kad buddy; ipv6 is the address it advertises."""
    tags = [b'\x02\x01\x00\x01' + struct.pack('<H', len(name)) + name]
    if version is not None:
        tags.append(b'\x03\x01\x00\xfb' + struct.pack('<I', version))
    if options is not None:
        tags.append(b'\x03\x01\x00\xfa' + struct.pack('<I', options))
    if udp_port is not None:
        # 0xF9 (CT_EMULE_UDPPORTS): the Kad port, 0 here, then the UDP port.
        tags.append(b'\x03\x01\x00\xf9' + struct.pack('<I', udp_port))
    if kad is not None:
        # 0xFE (CT_EMULE_MISCOPTIONS2), with the Kad version in the low four bits.
        tags.append(b'\x03\x01\x00\xfe' + struct.pack('<I', kad[0]))
        tags.append(b'\x03\x01\x00\xf9' + struct.pack('<I', kad[1] << 16 | kad[1]))
    if buddy is not None:
        # 0xFC (CT_EMULE_BUDDYIP) and 0xFD (CT_EMULE_BUDDYUDP).
        tags.append(b'\x03\x01\x00\xfc' + socket.inet_aton(buddy[0]))
        tags.append(b'\x03\x01\x00\xfd' + struct.pack('<I', buddy[1]))
    if ipv6 is not None:
        tags.append(b'\x01\x01\x00\xae' + socket.inet_pton(socket.AF_INET6, ipv6))  # CT_MOD_IP_V6
    if mod is not None:
        tags.append(b'\x02\x01\x00\x55' + struct.pack('<H', len(mod)) + mod)
    identity = hashlib.md5(name).digest() if user_hash is None else user_hash
    client_id = socket.inet_aton(address) if lowid is None else struct.pack('<I', lowid)
    server_endpoint = bytes(6) if server is None else (
        socket.inet_aton(server[0]) + struct.pack('<H', server[1]))
    return (b'\x10' + identity + client_id + struct.pack('<HI', port, len(tags)) + b''.join(tags)
            + server_endpoint)


def receive_exact(peer, size):
    result = b''
    while len(result) < size:
        chunk = peer.recv(size - len(result))
        assert chunk, 'peer closed while receiving a packet'
        result += chunk
    return result


def expect_hello_answer(peer):
    protocol, length, opcode = struct.unpack('<BIB', receive_exact(peer, 6))
    assert (protocol, opcode) == (0xe3, 0x4c), 'expected OP_HELLOANSWER'
    assert 1 <= length <= 65536, f'unexpected HELLOANSWER length: {length}'
    receive_exact(peer, length - 1)


def send_hello(peer):
    # HELLO: hash size, hash, high ID, TCP port, no tags, no server.
    hello = (b'\x10' + bytes.fromhex('0123456789abcdef0123456789abcdef') +
             struct.pack('<IHI', 0x0100007f, peer.getsockname()[1], 0) + bytes(6))
    frame = struct.pack('<BIB', 0xe3, len(hello) + 1, 0x01) + hello
    peer.sendall(frame)
    expect_hello_answer(peer)
    return frame

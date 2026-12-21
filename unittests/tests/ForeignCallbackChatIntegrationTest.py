#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A chat to a LowID source whose cross-server NAT callback was held back keeps the source.

The daemon is a HighID on a fake server S1. A second fake server S2, in our list at this host's
private IPv4, announces the cross-server NAT callback (UDP flag SRV_UDPFLG_FOREIGN_NAT_CALLBACK,
0x100000) but no UDP key, so a request to it waits for the key. A HighID link source P declares
source exchange 2, queues us, and answers OP_REQUESTSOURCES2 with a LowID L on S2. L's contact meets
the missing key: L goes back to DS_ONQUEUE with its route untried. Then a chat to L: TryToContact()
takes the cross-server route only for the download queue's own contact, so the chat is declined and
L stays a source.

Pass: the download has two sources before the chat and after it.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from CrossedDialIntegrationTest import OBFUSCATED_PORT_OFFSET, STATUS_PORT_OFFSET
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, running_daemon
from ECClient import C, exact, integer, string, tag
from Ed2kObfuscation import encode_to_client
from KadSourceBuddyIdIntegrationTest import private_address
from ServerCallbackFailIntegrationTest import FakeServer

SRV_UDPFLG_UDPOBFUSCATION = 0x200
SRV_UDPFLG_FOREIGN_NAT_CALLBACK = 0x00100000
OP_GLOBSERVSTATREQ, OP_GLOBSERVSTATRES = 0x96, 0x97
EC_TAG_PARTFILE_SOURCE_COUNT = 0x030A
DS_ONQUEUE = 1
SIZE = 1000000
P_HASH = b'\x5f' * 16
L_ID, L_HASH = 0x10101, b'\x6b' * 16


def frame(opcode, body=b'', prot=0xE3):
    return struct.pack('<BIB', prot, len(body) + 1, opcode) + body


class KeylessServer:
    """S2: answers status requests with its UDP flags and no UDP key; takes no login."""

    def __init__(self, address):
        self.tcp = socket.socket()
        self.tcp.bind((address, 0))
        self.tcp.listen(1)
        self.port = self.tcp.getsockname()[1]
        self.status_requests = 0
        self.socks = []
        for offset in (STATUS_PORT_OFFSET, OBFUSCATED_PORT_OFFSET):
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.bind((address, self.port + offset))
            self.socks.append(sock)
            threading.Thread(target=self.serve, args=(sock,), daemon=True).start()

    def answer(self, challenge):
        return bytes([0xE3, OP_GLOBSERVSTATRES]) + struct.pack(
            '<8IHHI', challenge, 1, 2, 100, 0, 0, SRV_UDPFLG_UDPOBFUSCATION | SRV_UDPFLG_FOREIGN_NAT_CALLBACK, 1,
            self.port + OBFUSCATED_PORT_OFFSET, 0, 0)

    def serve(self, sock):
        while True:
            try:
                data, sender = sock.recvfrom(65536)
            except OSError:
                return
            if data[:2] == bytes([0xE3, OP_GLOBSERVSTATREQ]) and len(data) >= 6:
                self.status_requests += 1
                sock.sendto(self.answer(struct.unpack_from('<I', data, 2)[0]), sender)
            elif len(data) >= 4:
                # An obfuscated status request: its first four bytes are the challenge.
                self.status_requests += 1
                challenge = struct.unpack_from('<I', data)[0]
                sock.sendto(encode_to_client(self.answer(challenge), challenge), sender)

    def close(self):
        for sock in [self.tcp] + self.socks:
            sock.close()


def hello_answer(address, port):
    name = b'foreign-callback-chat'
    tags = [b'\x02\x01\x00\x01' + struct.pack('<H', len(name)) + name,
            b'\x03\x01\x00\xfb' + struct.pack('<I', 50 << 10),  # CT_EMULE_VERSION
            b'\x03\x01\x00\xfe' + struct.pack('<I', 1 << 10)]  # CT_EMULE_MISCOPTIONS2: source exchange 2
    return P_HASH + socket.inet_aton(address) + struct.pack('<HI', port, len(tags)) + b''.join(tags) + bytes(6)


def serve_link_source(sock, file_hash, address, port, s2):
    """P: answers the hello, gives L on S2 by source exchange, and queues us. Whether it queued us."""
    sock.settimeout(30)
    try:
        while True:
            prot, length = struct.unpack('<BI', exact(sock, 5))
            body = exact(sock, length)
            op = body[0]
            if prot == 0xC5 and op == 0x83:  # OP_REQUESTSOURCES2
                entry = (struct.pack('<IH', L_ID, 4662) + socket.inet_aton(s2[0]) + struct.pack('<H', s2[1])
                         + L_HASH + b'\x00')
                sock.sendall(frame(0x84, b'\x04' + file_hash + struct.pack('<H', 1) + entry, prot=0xC5))
            elif prot != 0xE3:
                continue
            elif op == 0x01:  # OP_HELLO
                sock.sendall(frame(0x4C, hello_answer(address, port)))
            elif op == 0x58:  # OP_REQUESTFILENAME
                sock.sendall(frame(0x59, file_hash + struct.pack('<H', 4) + b'f.fc'))
            elif op == 0x4F:  # OP_SETREQFILEID
                sock.sendall(frame(0x50, file_hash + struct.pack('<H', 0)))
            elif op == 0x54:  # OP_STARTUPLOADREQ
                sock.sendall(frame(0x60, struct.pack('<H', 5) + bytes(10), prot=0xC5))  # OP_QUEUERANKING
                time.sleep(2)
                return True
    except (EOFError, OSError):
        return False
    finally:
        sock.close()


def source_count(ec):
    _, files = ec.call_list(C['EC_OP_GET_DLOAD_QUEUE'])
    for _, _, children in files:
        for name, value, _ in children:
            if name == EC_TAG_PARTFILE_SOURCE_COUNT:
                return int.from_bytes(value, 'big')
    return None


def download_state(ec, clients, user_hash):
    """Merge one incremental EC update into clients (id -> fields); the state of user_hash's client."""
    _, tags = ec.call_list(C['EC_OP_GET_UPDATE'], [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
    for name, _, children in tags:
        if name == C['EC_TAG_CLIENT']:
            for _, client_id, fields in children:
                entry = clients.setdefault(int.from_bytes(client_id, 'big'), {})
                for key, data, _ in fields:
                    if key == C['EC_TAG_CLIENT_HASH']:
                        entry['hash'] = bytes(data)
                    elif key == C['EC_TAG_CLIENT_DOWNLOAD_STATE']:
                        entry['state'] = int.from_bytes(data, 'big')
    return next((c.get('state') for c in clients.values() if c.get('hash') == user_hash), None)


def wait_until(what, check, seconds):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        if check():
            return True
        time.sleep(0.5)
    print(f'FAIL: {what}')
    return False


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private IPv4 on this host (a loopback server address is refused)')
        return 77
    listener = socket.socket()
    listener.bind((address, 0))
    listener.listen(4)
    listener.settimeout(60)
    port = listener.getsockname()[1]
    file_hash = os.urandom(16)
    s2 = KeylessServer(address)
    try:
        with tempfile.TemporaryDirectory(prefix='foreign-callback-chat-') as directory:
            root = Path(directory)
            for name in ('Incoming', 'Temp'):
                (root / name).mkdir()
            ports = free_ports(3, udp_indices=(2,), peer_index=1)
            write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], Address='', ConnectToED2K=1,
                             FilterLanIPs=0)
            with running_daemon(binary, root, ports) as (proc, ec):
                s1 = FakeServer()
                ec.call(C['EC_OP_SERVER_ADD'], [string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{s1.port}')])
                ec.call(C['EC_OP_SERVER_CONNECT'])
                assert s1.logged_in.wait(30), 'no login to S1'
                ec.call(C['EC_OP_SERVER_ADD'], [string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{s2.port}')])
                # S2's flags come with its status answer.
                deadline = time.monotonic() + 60
                while s2.status_requests == 0 and time.monotonic() < deadline:
                    time.sleep(1)
                assert s2.status_requests, 'no status request to S2'
                time.sleep(3)
                link = f'ed2k://|file|foreign-callback-chat.bin|{SIZE}|{file_hash.hex()}|/|sources,{address}:{port}|/'
                ec.call(C['EC_OP_ADD_LINK'], [string(C['EC_TAG_STRING'], link)])
                conn, _ = listener.accept()
                assert serve_link_source(conn, file_hash, address, port, (address, s2.port)), 'P did not queue us'
                # L comes by source exchange, and its contact meets the missing key: held back.
                if not wait_until('L did not become a source', lambda: source_count(ec) == 2, 30):
                    return 1
                clients = {}
                if not wait_until('L was not held back (DS_ONQUEUE)',
                                  lambda: download_state(ec, clients, L_HASH) == DS_ONQUEUE, 30):
                    return 1
                # A refused chat (EC_OP_FAILED) never reaches TryToContact().
                reply = ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], L_HASH, 9),
                                                      string(C['EC_TAG_CHAT'], 'foreign callback chat')])[0]
                if reply != C['EC_OP_NOOP']:
                    print(f'FAIL: the chat was refused (EC reply 0x{reply:02x})')
                    return 1
                # The removal, if any, happens in the chat's own contact.
                deadline = time.monotonic() + 5
                while time.monotonic() < deadline and source_count(ec) == 2:
                    time.sleep(0.5)
                after = source_count(ec)
        print(f'sources after the chat {after}')
        if after != 2:
            print('FAIL: the chat removed L')
            return 1
        print('PASS')
        return 0
    finally:
        s2.close()
        listener.close()


def main():
    if len(sys.argv) != 2:
        print(f'usage: {sys.argv[0]} <amuled>')
        return 2
    return run(sys.argv[1])


if __name__ == '__main__':
    sys.exit(main())

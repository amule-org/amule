# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Fake eD2k peers: a downloader that asks for an upload slot, and sources that upload."""
import os
import select
import socket
import struct
import threading
import time
import zlib

from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_SETREQFILEID, OP_STARTUPLOADREQ, hello, packet,
                      send, wait_packet)
from HostAddresses import local_ipv4


class Peer:
    def __init__(self, address, target, port, name, file_hash):
        self.sock = socket.socket()
        try:
            self.sock.bind((address, 0))
            self.sock.connect((target, port))
            send(self.sock, 0x01, hello(name.encode(), address, self.sock.getsockname()[1]))
            self.wait_for(OP_HELLOANSWER, 10)
            send(self.sock, OP_SETREQFILEID, file_hash)
            send(self.sock, OP_STARTUPLOADREQ, file_hash)
        except BaseException:
            self.sock.close()
            raise

    def wait_for(self, opcode, seconds):
        """True once the opcode arrives, False if it does not within the time."""
        return wait_packet(self.sock, opcode, seconds) is not None

    def close(self):
        self.sock.close()


class SlotHolder(Peer):
    """A Peer that takes an upload slot and keeps it. The daemon closes a connection that gets nothing for
    40 seconds, and the slot goes with it."""

    TRAFFIC_S = 10

    def __init__(self, address, target, port, name, file_hash):
        super().__init__(address, target, port, name, file_hash)
        self.file_hash, self.closing = file_hash, threading.Event()
        if not self.wait_for(OP_ACCEPTUPLOADREQ, 10):
            self.close()
            raise AssertionError(f'{name} got no slot')
        threading.Thread(target=self._keep, daemon=True).start()

    def _keep(self):
        while not self.closing.wait(self.TRAFFIC_S):
            try:
                send(self.sock, OP_SETREQFILEID, self.file_hash)
            except OSError:
                return

    def close(self):
        self.closing.set()
        super().close()


class Sources:
    """Sources on this host that call the daemon and send the parts it requests."""

    def __init__(self, count, file_hash, name, compress=False):
        self.address = local_ipv4()
        self.file_hash, self.name, self.compress = file_hash, name, compress
        self.rate = 128 * 1024  # bytes per second, per source
        self.stopped, self.active = threading.Event(), threading.Event()
        self.active.set()
        self.ready = [threading.Event() for _ in range(count)]
        self.errors, self.connections, self.workers = [], [], []
        self.listeners = []
        for _ in range(count):
            listener = socket.socket()
            listener.bind((self.address, 0))
            self.listeners.append(listener)

    def link(self, size):
        addresses = ','.join(f'{s.getsockname()[0]}:{s.getsockname()[1]}' for s in self.listeners)
        return f'ed2k://|file|{self.name.decode()}|{size}|{self.file_hash.hex()}|sources,{addresses}|/'

    def start(self, peer_port):
        # Sources initiate the connection while the daemon stays offline. Their hello
        # attaches to the source identities in the link; no public network is joined.
        for index, listener in enumerate(self.listeners):
            worker = threading.Thread(target=self._serve, args=(listener, index, peer_port), daemon=True)
            worker.start()
            self.workers.append(worker)

    def wait_ready(self, log):
        deadline = time.monotonic() + 30
        while not all(event.is_set() for event in self.ready):
            assert time.monotonic() < deadline and not self.errors, (self.errors, log())
            time.sleep(0.05)

    def close(self):
        self.stopped.set()
        for sock in self.connections + self.listeners:
            sock.close()
        for worker in self.workers:
            worker.join(timeout=1)

    def _serve(self, listener, index, peer_port):
        try:
            sock = socket.socket()
            sock.bind((self.address, 0))
            sock.connect((self.address, peer_port))
            self.connections.append(sock)
            with sock:
                sock.settimeout(5)
                pending = []
                last_sent = 0
                send(sock, 0x01, hello(f'display-source-{index}'.encode(), self.address,
                                       listener.getsockname()[1]))
                while not self.stopped.is_set():
                    if select.select([sock], [], [], 0.005)[0]:
                        _, opcode, data = packet(sock)
                        if opcode in (0x4c, 0x58):  # OP_HELLOANSWER / OP_REQUESTFILENAME
                            send(sock, 0x59, self.file_hash + struct.pack('<H', len(self.name)) + self.name)
                        elif opcode == 0x4f:  # OP_SETREQFILEID
                            send(sock, 0x50, self.file_hash + bytes(2))
                        elif opcode == 0x54:  # OP_STARTUPLOADREQ
                            send(sock, 0x55)
                        elif opcode == 0x56:  # OP_CANCELTRANSFER
                            pending.clear()
                        elif opcode == 0x47:  # OP_REQUESTPARTS
                            offsets = struct.unpack_from('<6I', data, 16)
                            pending.extend([start, end, None, 0] for start, end in zip(offsets[:3], offsets[3:])
                                           if end > start)
                            self.ready[index].set()
                    now = time.monotonic()
                    if pending and self.active.is_set() and now - last_sent >= 0.04:
                        start, end, packed, offset = pending[0]
                        count = int(self.rate * 0.04)
                        if self.compress:
                            if packed is None:
                                # Exercise a real compression gain, so counting inflated
                                # bytes would visibly disagree with the total wire rate.
                                size = end - start
                                packed = zlib.compress(os.urandom(size // 2) + bytes(size - size // 2))
                                pending[0][2] = packed
                            chunk = packed[offset:offset + count]
                            data = self.file_hash + struct.pack('<II', start, len(packed)) + chunk
                            sock.sendall(struct.pack('<BIB', 0xc5, len(data) + 1, 0x40) + data)
                            pending[0][3] += len(chunk)
                            if pending[0][3] == len(packed):
                                pending.pop(0)
                        else:
                            count = min(count, end - start)
                            send(sock, 0x46, self.file_hash + struct.pack('<II', start, start + count) + b'x' * count)
                            pending[0][0] += count
                            if pending[0][0] == end:
                                pending.pop(0)
                        last_sent = now
        except (EOFError, OSError) as error:
            if not self.stopped.is_set():
                self.errors.append(repr(error))


def refused(address, port, target=None):
    """True if the daemon, at target or else at address, closes a new connection from address, False if it
    answers the hello."""
    with socket.socket() as sock:
        sock.bind((address, 0))
        sock.connect((target or address, port))
        sock.settimeout(10)
        try:
            send(sock, 0x01, hello(b'ban-probe', address, sock.getsockname()[1]))
            while packet(sock)[1] != OP_HELLOANSWER:
                pass
        except (ConnectionError, EOFError):
            return True
    return False

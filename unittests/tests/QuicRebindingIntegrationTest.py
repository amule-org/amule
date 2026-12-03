#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A QUIC connection follows its peer when the peer's NAT moves it to a new port mid-transfer.

Two LowID daemons log in to a fake ed2k-server that punches them to each other over QUIC. Daemon a
reaches b only through a relay that stands in for a's NAT: the server names the relay's ports to
each daemon, and the relay forwards between them. Once part of the file went over, the relay gives a
a new port toward b and drops whatever b still sends to the old one, as a NAT whose mapping moved.

- uploader_moves: b downloads a's file. a's next data comes from the new port, and b follows it.
- downloader_moves: a downloads b's file. b's data to the old port is lost; a's next acknowledgement,
  or its keep-alive PING, comes from the new port, and b follows it.

In both, the file arrives over the one QUIC connection, well before the 60 s idle timeout would end
it; b logs the move; and b's datagrams to the new port stay obfuscated (a plain one starts with
0xB2, OP_UDPRESERVEDPROT2).
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from AllSearchIntegrationTest import retry_port_collisions, wait_for
from CrossedDialIntegrationTest import LOWIDS, Node, PunchServer, log_in, print_failure
from KadSourceBuddyIdIntegrationTest import private_address

CASES = ('uploader_moves', 'downloader_moves')
SIZE = 4_000_007
MAX_UPLOAD_KBS = 250
# Bytes the relay forwards in the data direction before a's NAT moves.
MOVE_AFTER_BYTES = 512 * 1024
# Well under the idle timeout: a connection that did not follow would still be stalled.
RESUME_S = 45
OP_UDPRESERVEDPROT2 = 0xB2
OP_NATT_FRAME_QUIC = 0x01


class NatRelay:
    """a's NAT toward b: b sees a at facing_b's port, a sees b at facing_a's. rebind() moves the
    first, and from then on drops what b sends to the port it left."""

    def __init__(self, address, a_port, b_port):
        self.address = address
        self.a = (address, a_port)
        self.b = (address, b_port)
        self.lock = threading.Lock()
        self.facing_a = self.open()
        self.facing_b = self.open()
        self.old_ports = []
        self.to_b_bytes = self.to_a_bytes = 0
        self.dropped = 0
        self.moved = False
        self.plain = [0, 0]
        self.obfuscated = [0, 0]
        self.closed = False
        threading.Thread(target=self.pump_from_a, daemon=True).start()
        threading.Thread(target=self.pump_from_b, args=(self.facing_b,), daemon=True).start()

    def open(self):
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        sock.bind((self.address, 0))
        return sock

    def port_for_b(self):
        return self.facing_b.getsockname()[1]

    def port_for_a(self):
        return self.facing_a.getsockname()[1]

    def pump_from_a(self):
        while not self.closed:
            try:
                data, source = self.facing_a.recvfrom(65536)
            except OSError:
                return
            if source != self.a:
                continue
            with self.lock:
                out = self.facing_b
                self.to_b_bytes += len(data)
            out.sendto(data, self.b)

    def pump_from_b(self, sock):
        while not self.closed:
            try:
                data, source = sock.recvfrom(65536)
            except OSError:
                return
            if source != self.b:
                continue
            with self.lock:
                if sock is not self.facing_b:
                    self.dropped += 1
                    continue
                self.to_a_bytes += len(data)
                # [before the move, after it]
                if data[:2] == bytes([OP_UDPRESERVEDPROT2, OP_NATT_FRAME_QUIC]):
                    self.plain[self.moved] += 1
                elif data[0] != OP_UDPRESERVEDPROT2:
                    self.obfuscated[self.moved] += 1
            self.facing_a.sendto(data, self.a)

    def rebind(self):
        new = self.open()
        with self.lock:
            self.old_ports.append(self.port_for_b())
            self.facing_b = new
            self.moved = True
        threading.Thread(target=self.pump_from_b, args=(new,), daemon=True).start()
        return self.old_ports[-1], new.getsockname()[1]

    def close(self):
        self.closed = True
        for sock in (self.facing_a, self.facing_b):
            sock.close()


class RelayedPunchServer(PunchServer):
    """Names each daemon's relay port to the other, and answers each 0x60 at once."""

    def __init__(self, address, lowids, ports):
        super().__init__(address, lowids, one_way=True)
        self.ports = ports

    def info(self, peer, recipient):
        data = bytearray(PunchServer.info(peer, recipient))
        # After the peer's IP and TCP port: the UDP port the recipient punches and dials.
        struct.pack_into('<H', data, 6, self.ports[peer.lowid])
        return bytes(data)


def count(node, text):
    return sum(text in line for line in node.log().splitlines())


def run(binary, case, timeout=90, keep=None):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-quic-rebinding-') as directory, \
            contextlib.ExitStack() as stack:
        a_uploads = case == 'uploader_moves'
        a = Node(Path(directory) / 'a', address, SIZE, 'quic', MAX_UPLOAD_KBS if a_uploads else 0)
        b = Node(Path(directory) / 'b', address, SIZE, 'quic', 0 if a_uploads else MAX_UPLOAD_KBS)
        nodes = [a, b]
        relay = NatRelay(address, a.ports[2], b.ports[2])
        stack.callback(relay.close)
        lowids = dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True))
        server = RelayedPunchServer(address, lowids, {LOWIDS[0]: relay.port_for_b(),
                                                      LOWIDS[1]: relay.port_for_a()})
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
            downloader, uploader = (b, a) if a_uploads else (a, b)
            downloader.download(uploader)
            moved_bytes = (lambda: relay.to_b_bytes) if a_uploads else (lambda: relay.to_a_bytes)
            wait_for(downloader.proc, f'{MOVE_AFTER_BYTES} bytes of the file through the relay',
                     lambda: moved_bytes() >= MOVE_AFTER_BYTES, timeout)
            old_port, new_port = relay.rebind()
            moved_at = time.monotonic()
            result.update(old_port=old_port, new_port=new_port)
            wait_for(downloader.proc, f'{downloader.root.name} to receive the file after the move',
                     lambda: downloader.received(uploader), timeout)
            result['resumed_s'] = round(time.monotonic() - moved_at, 1)
            result['follow_lines'] = [line for line in b.log().splitlines()
                                      if 'QUIC: moved the connection to ' in line]
            result['accepted_quic'] = count(a, 'Accepted QUIC stream from ') + count(b, 'Accepted QUIC stream from ')
            result['relay'] = {'plain': relay.plain, 'obfuscated': relay.obfuscated,
                               'dropped': relay.dropped}
            expected = f'QUIC: moved the connection to {address} from port {old_port} to port {new_port}'
            assert any(expected in line for line in result['follow_lines']), result
            assert result['accepted_quic'] == 1, result
            assert result['resumed_s'] < RESUME_S, result
            assert relay.plain[1] == 0 and relay.obfuscated[1] > 0, result
        except BaseException:
            print_failure(result, nodes)
            raise
        finally:
            if keep is not None:
                for node in nodes:
                    if (node.root / 'logfile').exists():
                        Path(keep, f'{node.root.name}.logfile').write_bytes((node.root / 'logfile').read_bytes())
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the QUIC connection followed its peer to a new port ({sys.argv[2]})')


if __name__ == '__main__':
    main()

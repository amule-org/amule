#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon stops reading from a client that does not read its answers.

Two clients ask for the whole shared file list many times and read nothing. The daemon must leave most of
the requests unread, because every answer takes memory until the client reads it. When the first client
starts to read, it must get every answer. The second one never reads, so the daemon must close its
connection after the usual idle time.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer
from Ed2kWire import OP_HELLOANSWER, hello, packet, send, wait_packet
from SharedFiles import wait_shared

OP_HELLO, OP_ASKSHAREDFILES, OP_ASKSHAREDFILESANSWER = 0x01, 0x4A, 0x4B
# An answer has about 150 bytes for each file. The kernel can hold some 4 MB of answers, and the daemon
# stops at 2 MiB, so a third of the requests is more than it may handle at first.
FILES, REQUESTS = 2000, 100
NAME = 'shared-file-with-quite-a-long-name-so-that-the-list-of-all-of-them-is-long-too-{:04}.bin'
IDLE_S = 40


def client(address, port):
    sock = socket.socket()
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
    sock.bind((address, 0))
    sock.connect(('127.0.0.1', port))
    send(sock, OP_HELLO, hello(f'client-{address}'.encode(), address, sock.getsockname()[1]))
    assert wait_packet(sock, OP_HELLOANSWER, 10) is not None, 'no hello answer'
    sock.sendall(struct.pack('<BIB', 0xE3, 1, OP_ASKSHAREDFILES) * REQUESTS)
    return sock


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-unread-answers-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        names = [NAME.format(index) for index in range(FILES)]
        for name in names:
            (root / 'Incoming' / name).write_bytes(os.urandom(16))
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Everybody may see the shared files.
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, FilterLanIPs=0, SeeShare=0)
        with running_daemon(binary, root, ports) as (proc, ec):
            wait_shared(proc, ec, names, 60)

            def handled(sock):
                """How many requests of this client the daemon has read."""
                name = f'client-{sock.getsockname()[0]} '
                return sum(name in line and 'requested your sharedfiles-list' in line for line in
                           (root / 'logfile').read_text(errors='replace').splitlines())

            def connections():
                tags = ec.call(C['EC_OP_STAT_REQ'], [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_FULL'])])[1]
                return tags[C['EC_TAG_STATS_ACTIVE_CONNECTIONS']][0]

            with client('127.0.0.2', peer_port) as reader, client('127.0.0.3', peer_port) as silent:
                started = time.monotonic()
                for sock in (reader, silent):
                    wait_for(proc, 'a first answer', lambda sock=sock: handled(sock), 30)
                time.sleep(3)
                counts = [handled(sock) for sock in (reader, silent)]
                assert max(counts) < REQUESTS // 3, f'{counts} of {REQUESTS} requests handled with no answer read'
                assert connections() == 2, connections()
                reader.settimeout(20)
                for index in range(REQUESTS):
                    _, opcode, body = packet(reader)
                    assert opcode == OP_ASKSHAREDFILESANSWER, f'answer {index}: opcode {opcode:#x}'
                    assert struct.unpack_from('<I', body)[0] == FILES, f'answer {index}: {body[:4].hex()}'
                print(f'{counts} of {REQUESTS} requests handled at first; all answers read after '
                      f'{time.monotonic() - started:.1f} s')
                reader.close()
                wait_for(proc, lambda: f'the silent client to be dropped; {connections()} connections',
                         lambda: connections() == 0, IDLE_S + 30)
                waited = time.monotonic() - started
                assert waited > IDLE_S - 5, f'the silent client was dropped after {waited:.0f} s'


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

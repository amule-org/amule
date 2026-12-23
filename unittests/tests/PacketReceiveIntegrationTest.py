#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon rejects malformed headers and accepts a valid empty packet after HELLO.

It also handles every packet that an eD2k peer or an EC client sent before it reset the connection, although
the daemon cannot send its answers any more.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile

from DaemonRunner import free_ports, retry_port_collisions, start_daemon, stop_daemon, wait_for
from ECClient import C, EC
from ECWire import packet as ec_packet, tag as ec_tag
from Ed2kWire import OP_SETREQFILEID, OP_STARTUPLOADREQ, expect_hello_answer, send_hello
from ServerTrustIntegrationTest import configure
from SharedFiles import wait_shared

OP_REQUESTFILENAME = 0x58
NAME = 'requested.bin'
# More than the daemon handles before the first of its answers fails. A reset discards what the peer still
# has to send, so all of it must fit in the first 64 KiB TCP window.
FILE_NAME_REQUESTS, LINKS = 2500, 200


def send_and_reset(sock, data):
    sock.sendall(data)
    sock.setsockopt(socket.SOL_SOCKET, socket.SO_LINGER, struct.pack('ii', 1, 0))
    sock.close()


def requests(ec):
    """How many clients asked for a place in the queue, for the shared file."""
    files = ec.call_list(C['EC_OP_GET_SHARED_FILES'])[1]
    return sum(int.from_bytes(value, 'big') for _, _, fields in files for name, value, _ in fields
               if name == C['EC_TAG_KNOWNFILE_REQ_COUNT'])


def downloads(ec):
    return len(ec.call_list(C['EC_OP_GET_DLOAD_QUEUE'])[1])


def check_reset(proc, ec, ports):
    file_hash = wait_shared(proc, ec, [NAME], 30)[NAME]
    # Each file name request has an answer. The last packet is the only one that counts.
    burst = b''.join(struct.pack('<BIB', 0xe3, 17, opcode) + file_hash for opcode in
                     [OP_REQUESTFILENAME] * FILE_NAME_REQUESTS + [OP_SETREQFILEID, OP_STARTUPLOADREQ])
    assert requests(ec) == 0
    peer = socket.create_connection(('127.0.0.1', ports[1]), timeout=10)
    send_hello(peer)
    send_and_reset(peer, burst)
    wait_for(proc, 'the last packet of the peer', lambda: requests(ec) == 1, 30)

    client = EC(ports[0])
    links = [f'ed2k://|file|link-{i}.bin|1000|{os.urandom(16).hex()}|/' for i in range(LINKS)]
    send_and_reset(client.sock.sock, b''.join(
        client.sock.seal(ec_packet('EC_OP_ADD_LINK', [ec_tag('EC_TAG_STRING', link.encode() + b'\0', 6)]))
        for link in links))
    wait_for(proc, lambda: f'{LINKS} downloads from the EC client; {downloads(ec)}',
             lambda: downloads(ec) == LINKS, 30)


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-packet-receive-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / NAME).write_bytes(os.urandom(1000))
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        configure(root, ports, filter_lan=False)
        proc, ec = start_daemon(binary, root, ports, server_udp=True)
        try:
            for length in (0, 0x7ffffff0, 0xffffffff):
                with socket.create_connection(('127.0.0.1', ports[1]), timeout=10) as peer:
                    peer.settimeout(10)
                    # Send only the header: rejection must precede any payload read.
                    peer.sendall(struct.pack('<BIB', 0xe3, length, 0x01))
                    try:
                        assert peer.recv(1) == b'', f'header {length:#x} was not rejected'
                    except ConnectionResetError:
                        pass
                assert proc.poll() is None, f'header {length:#x} killed the daemon'
            # Before HELLO, master also drops malformed packets. Exercise an
            # established client so this catches the old length-underflow bug.
            for protocol, opcode in ((0xc5, 0x01), (0xe3, 0x4c)):
                with socket.create_connection(('127.0.0.1', ports[1]), timeout=10) as peer:
                    peer.settimeout(10)
                    send_hello(peer)
                    peer.sendall(struct.pack('<BIB', protocol, 0, opcode))
                    try:
                        assert peer.recv(1) == b'', 'post-HELLO length-0 packet was not rejected'
                    except socket.timeout as error:
                        raise AssertionError('post-HELLO length-0 packet left the peer open') from error
                    except ConnectionResetError:
                        pass
                assert proc.poll() is None, 'post-HELLO length-0 packet killed the daemon'
            with socket.create_connection(('127.0.0.1', ports[1]), timeout=10) as peer:
                peer.settimeout(10)
                frame = send_hello(peer)
                # Length 1 contains only an unused eMule opcode, with no payload.
                peer.sendall(struct.pack('<BIB', 0xc5, 1, 0xff))
                # A subsequent HELLO answer proves the empty packet was processed
                # without closing the connection (rather than merely timing out).
                peer.sendall(frame)
                expect_hello_answer(peer)
                assert proc.poll() is None, 'valid empty packet killed the daemon'
            check_reset(proc, ec, ports)
        finally:
            ec.sock.close()
            stop_daemon(proc)


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

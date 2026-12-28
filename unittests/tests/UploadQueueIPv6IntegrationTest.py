#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""An IPv6 peer that our dial cannot reach does not hold up the upload queue.

Two peers take both upload slots. A peer that asked over ::1 and refuses connections waits first, and one
that asked over IPv4 waits second. When the slots are free the daemon must get to the IPv4 peer. The IPv6
peer keeps its place: it is dialled again only after it asks again, here over UDP, and gets a slot when it
connects.

The argument after the daemon picks the ID in the IPv6 peer's hello: lowid or highid. A HighID is an IPv4
address, which the daemon does not take from a peer that it knows by IPv6.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from Ed2kPeer import SlotHolder
from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_STARTUPLOADREQ, hello, packet, send)
from SharedFiles import wait_shared

EMULE_050 = 50 << 10  # CT_EMULE_VERSION, so the daemon sends the queue rank
UDP_VERSION_4 = 4 << 24  # CT_EMULE_MISCOPTIONS1, so the daemon answers a UDP reask
OP_EMULEPROT, OP_QUEUERANKING, OP_REASKFILEPING, OP_REASKACK = 0xc5, 0x60, 0x90, 0x91


class Waiter:
    """A peer that asks for an upload and disconnects. It refuses the daemon's dials until listen()."""

    def __init__(self, address, daemon, ipv4, lowid=None):
        self.address, self.daemon, self.ipv4, self.lowid = address, daemon, ipv4, lowid
        self.hash = os.urandom(16)
        family = socket.AF_INET6 if ':' in address else socket.AF_INET
        self.listener = socket.socket(family)
        self.listener.bind((address, 0))
        self.udp = socket.socket(family, socket.SOCK_DGRAM)
        self.udp.bind((address, 0))
        self.udp.settimeout(10)

    def ask(self, file_hash):
        """Our rank in the queue, or 0 with a slot."""
        with socket.socket(self.listener.family) as sock:
            sock.settimeout(10)
            sock.bind((self.address, 0))
            sock.connect(self.daemon)
            send(sock, 0x01, hello(b'waiter', self.ipv4, self.listener.getsockname()[1], user_hash=self.hash,
                                   version=EMULE_050, options=UDP_VERSION_4,
                                   udp_port=self.udp.getsockname()[1], lowid=self.lowid))
            while packet(sock)[1] != OP_HELLOANSWER:
                pass
            send(sock, OP_STARTUPLOADREQ, file_hash)
            while True:
                proto, opcode, payload = packet(sock)
                if opcode == OP_ACCEPTUPLOADREQ:
                    return 0
                if (proto, opcode) == (OP_EMULEPROT, OP_QUEUERANKING):
                    return struct.unpack('<H', payload[:2])[0]

    def reask(self, file_hash, udp_port):
        """Our rank, asked over UDP."""
        # The part status: a part count of 0, then the complete sources.
        self.udp.sendto(bytes([OP_EMULEPROT, OP_REASKFILEPING]) + file_hash + struct.pack('<HH', 0, 1),
                        (self.daemon[0], udp_port))
        answer = self.udp.recv(4096)
        assert answer[:2] == bytes([OP_EMULEPROT, OP_REASKACK]), answer
        return struct.unpack('<H', answer[-2:])[0]

    def listen(self):
        self.listener.listen()

    def dialled(self, timeout):
        """Whether the daemon dials us in this time. We close the connection without a hello."""
        self.listener.settimeout(timeout)
        try:
            self.listener.accept()[0].close()
        except TimeoutError:
            return False
        return True


def run(binary, kind):
    with tempfile.TemporaryDirectory(prefix='amule-upload-queue-ipv6-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(1 << 20))
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Below 10 kB/s the daemon offers its minimum of two upload slots. It listens on [::] too.
        write_amule_conf(root, ec_port, Address='', Port=peer_port, UDPPort=udp_port, FilterLanIPs=0,
                         MaxUpload=5)
        holders = []
        with running_daemon(binary, root, ports,
                            env=daemon_env(root, AMULE_TEST_LOOPBACK_IPV6=1)) as (proc, ec):
            try:
                file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
                for index in (2, 3):
                    holders.append(SlotHolder(f'127.0.0.{index}', '127.0.0.1', peer_port, f'holder-{index}',
                                              file_hash))
                ipv6 = Waiter('::1', ('::1', peer_port), '203.0.113.9', 4321 if kind == 'lowid' else None)
                ipv4 = Waiter('127.0.1.1', ('127.0.0.1', peer_port), '127.0.1.1')
                ipv4.listen()
                ranks = [ipv6.ask(file_hash)]
                time.sleep(4)  # it must stay ahead: the score counts waiting time, in whole seconds
                ranks.append(ipv4.ask(file_hash))
                assert ranks == [1, 2], f'the peers got ranks {ranks}'
                for holder in holders:
                    holder.close()
                assert ipv4.dialled(10), 'the IPv4 peer got no slot: the unreachable IPv6 peer holds up the queue'
                ipv6.listen()
                assert not ipv6.dialled(3), 'the daemon still dials the unreachable peer'
                assert ipv6.reask(file_hash, udp_port) == 1, 'the IPv6 peer lost its place'
                assert ipv6.dialled(10), 'the daemon did not dial the peer after it asked again'
                rank = ipv6.ask(file_hash)
                assert rank == 0, f'the IPv6 peer connected again and got rank {rank}, not a slot'
            finally:
                for holder in holders:
                    holder.close()
    print(f'{kind}: the unreachable IPv6 peer was passed over until it asked again')


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in ('lowid', 'highid'):
        sys.exit(f'usage: {sys.argv[0]} <amuled> lowid|highid')
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

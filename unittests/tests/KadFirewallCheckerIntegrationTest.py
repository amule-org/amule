#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The firewall checks a daemon does for other Kad nodes.

TCP: a node that asks gets its public IP over UDP and a dial to its TCP port. A dial that gets
through is acknowledged over that connection, or over Kad UDP to a node of Kad version 6 or less. A
closed port gets no acknowledgement, and a node with a connection of its own to us gets no check.

UDP: a node that asks over its own TCP connection gets one test packet at each port it names,
encrypted with the key it gave. A node in our routing table is told that the result means nothing.
"""
import os
import select
import socket
import struct
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions
from Ed2kWire import OP_HELLOANSWER, hello, packet, send, wait_packet
from HostAddresses import private_address
from KadBuddySource import swap_words
from KadDaemon import UDP_KEY_SECRET, kad_id, running_kad_daemon, verify_key, write_private_contacts
from KadWire import (KADEMLIA2_FIREWALLUDP, KADEMLIA_FIREWALLED2_REQ, KADEMLIA_FIREWALLED_ACK_RES,
                     KADEMLIA_FIREWALLED_REQ, KADEMLIA_FIREWALLED_RES, SENDER_KEY, decrypted,
                     encrypted)

OP_HELLO = 0x01
OP_EMULEPROT = 0xC5
OP_FWCHECKUDPREQ = 0xA7
OP_KAD_FWTCPCHECK_ACK = 0xA8
DAEMON = '127.0.0.1'
# The key a node names in its UDP check request.
CHECK_KEY = 0x5EED0042
ANSWER = 15
# These log lines show why a check failed.
LOG_CATEGORIES = ('ED2k Client', 'Local Client Protocol', 'Remote Client Protocol',
                  'Client Kademlia UDP')
# How long to wait for a packet that must not come: a dial and its answer on one host take less.
QUIET = 4


class Node:
    """A Kad node of this Kad version, at a UDP port and, unless closed, a TCP port of its own."""

    def __init__(self, address, version=9, closed=False):
        self.address, self.version = address, version
        self.name = address.encode()
        self.user_hash = os.urandom(16)
        self.udp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.udp.bind((address, 0))
        self.udp_port = self.udp.getsockname()[1]
        self.listener = socket.socket()
        self.listener.bind((address, 0))
        self.tcp_port = self.listener.getsockname()[1]
        if not closed:
            self.listener.listen(1)
        self.listener.settimeout(ANSWER)

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.udp.close()
        self.listener.close()

    def hello(self):
        return hello(self.name, self.address, self.tcp_port, user_hash=self.user_hash,
                     kad=(self.version, self.udp_port))

    def ask_tcp_check(self, daemon_id, udp_port):
        body = struct.pack('<H', self.tcp_port)
        request = bytes([0xE4, KADEMLIA_FIREWALLED_REQ]) + body
        if self.version > 6:
            # No crypt options, so the dial comes plain.
            request = bytes([0xE4, KADEMLIA_FIREWALLED2_REQ]) + body + swap_words(self.user_hash) + bytes(1)
        self.udp.sendto(encrypted(request, daemon_id, verify_key(self.address)), (DAEMON, udp_port))

    def udp_packet(self, seconds):
        if not select.select([self.udp], [], [], seconds)[0]:
            return None
        return decrypted(self.udp.recv(65535), SENDER_KEY)

    def expect_public_ip(self):
        expected = bytes([0xE4, KADEMLIA_FIREWALLED_RES]) + socket.inet_aton(self.address)[::-1]
        got = self.udp_packet(ANSWER)
        assert got == expected, f'{self.name}: {got} instead of our public IP'

    def answer_dial(self):
        """The daemon's connection to our TCP port, after the hellos."""
        dial, _ = self.listener.accept()
        dial.settimeout(ANSWER)
        assert packet(dial)[1] == OP_HELLO, 'the dial did not start with a hello'
        # An answer has no hash size in front.
        send(dial, OP_HELLOANSWER, self.hello()[1:])
        return dial

    def connect(self, peer_port):
        """Our own connection to the daemon, after the hellos."""
        link = socket.socket()
        link.bind((self.address, 0))
        link.connect((DAEMON, peer_port))
        send(link, OP_HELLO, self.hello())
        assert wait_packet(link, OP_HELLOANSWER, ANSWER) is not None, 'no hello answer'
        return link


def check_tcp(daemon_id, udp_port, peer_port):
    with Node('127.0.0.2') as node:
        node.ask_tcp_check(daemon_id, udp_port)
        node.expect_public_ip()
        with node.answer_dial() as dial:
            assert wait_packet(dial, OP_KAD_FWTCPCHECK_ACK, ANSWER) == b'', 'no TCP acknowledgement'
        assert node.udp_packet(0) is None, 'a second acknowledgement over UDP'

    with Node('127.0.0.3', version=6) as node:
        node.ask_tcp_check(daemon_id, udp_port)
        node.expect_public_ip()
        with node.answer_dial() as dial:
            assert node.udp_packet(ANSWER) == bytes([0xE4, KADEMLIA_FIREWALLED_ACK_RES])
            assert wait_packet(dial, OP_KAD_FWTCPCHECK_ACK, 1) is None, 'also a TCP acknowledgement'

    with Node('127.0.0.4', closed=True) as closed, Node('127.0.0.5') as connected:
        closed.ask_tcp_check(daemon_id, udp_port)
        closed.expect_public_ip()
        with connected.connect(peer_port) as link:
            connected.ask_tcp_check(daemon_id, udp_port)
            assert wait_packet(link, OP_KAD_FWTCPCHECK_ACK, QUIET) is None, (
                'a connection the node opened proved its port')
        assert connected.udp_packet(0) is None, 'a check for a node already connected'
        assert closed.udp_packet(0) is None, 'an acknowledgement for a closed port'


def ask_udp_check(link, internal, external):
    """Ask over a node's own connection to test these two UDP ports."""
    body = struct.pack('<HHI', internal, external, CHECK_KEY)
    link.sendall(struct.pack('<BIB', OP_EMULEPROT, len(body) + 1, OP_FWCHECKUDPREQ) + body)


def expect_test_packets(sock, count, error=0):
    """Exactly count test packets on sock, each naming its port and this error code."""
    expected = bytes([0xE4, KADEMLIA2_FIREWALLUDP]) + struct.pack('<BH', error, sock.getsockname()[1])
    for _ in range(count):
        assert select.select([sock], [], [], ANSWER)[0], 'no test packet'
        data = sock.recv(65535)
        assert data[:1] != b'\xe4', 'a plain test packet, so nothing proves who sent it'
        assert decrypted(data, CHECK_KEY) == expected, decrypted(data, CHECK_KEY)
    assert not select.select([sock], [], [], 1)[0], 'one test packet too many'


def check_udp(peer_port, contact_address):
    with Node('127.0.0.6') as node, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as external:
        external.bind((node.address, 0))
        external_port = external.getsockname()[1]
        with node.connect(peer_port) as link:
            # Without an internal port there is no test, and two equal ports get one packet.
            ask_udp_check(link, 0, external_port)
            ask_udp_check(link, node.udp_port, external_port)
            ask_udp_check(link, node.udp_port, node.udp_port)
            expect_test_packets(node.udp, 2)
            expect_test_packets(external, 1)

    with Node(contact_address) as known, known.connect(peer_port) as link:
        ask_udp_check(link, known.udp_port, 0)
        expect_test_packets(known.udp, 1, error=1)


def run(binary, contact_address):
    with tempfile.TemporaryDirectory(prefix='amule-kad-checker-') as directory:
        root = Path(directory)
        write_private_contacts(root, address=contact_address)
        with running_kad_daemon(binary, root, FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                                sections={'Debug': {f'Cat_{name}': 1 for name in LOG_CATEGORIES},
                                          'Obfuscation': {'CryptoKadUDPKey': UDP_KEY_SECRET}}) as (
                                    _, ec, udp_port, peer_port):
            check_tcp(kad_id(ec), udp_port, peer_port)
            check_udp(peer_port, contact_address)
    print('PASS: an open TCP port is acknowledged over TCP, or over UDP to an old node; a closed port '
          'and a node that connected to us are not; the UDP test packets reach both ports, and a '
          'known node is told its result means nothing')


if __name__ == '__main__':
    contact = private_address()
    if contact is None:
        print('SKIP: this host has no private IPv4 address')
        sys.exit(77)
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()), contact)

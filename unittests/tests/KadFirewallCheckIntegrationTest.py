#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A daemon finds out whether other Kad nodes can reach its TCP and UDP ports.

Its Kad contacts tell it its IP and its outside UDP port, and connect to its TCP port. For UDP, a
search brings nodes it never sent a packet to. It connects to them and asks for a test packet. All
nodes have public addresses, so Kad is not in LAN mode, which would skip the checks.

- open: the nodes that connect back and the one that sends the test packets are daemons too.
- bootstrap: the daemon knows no contact until it bootstraps from a node the user names, and its
  search for UDP testers waits for that.
- firewalled: nobody connects back and no test packet comes. Acknowledgements that prove nothing do
  not count: from nodes it did not ask, and over a connection it opened itself.
- outside_port: the NAT gives the UDP port another number, and only that one gets a test packet.
"""
import hashlib
import os
import socket
import struct
import sys
import tempfile
import threading
import time
from contextlib import ExitStack
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, integer
from Ed2kWire import OP_HELLOANSWER, hello, packet, send, wait_packet
from KadBuddySource import FakeNode
from KadDaemon import kad_id, kad_stats, running_kad_daemon, write_contacts
from KadWire import (KADEMLIA2_BOOTSTRAP_REQ, KADEMLIA2_BOOTSTRAP_RES, KADEMLIA2_FIREWALLUDP,
                     KADEMLIA2_HELLO_REQ, KADEMLIA2_HELLO_RES, KADEMLIA2_PING, KADEMLIA2_PONG,
                     KADEMLIA2_REQ, KADEMLIA2_RES, KADEMLIA_FIREWALLED2_REQ, KADEMLIA_FIREWALLED_RES,
                     TAG_SOURCEUPORT, decrypted, kad2_hello, parse_tags, unpack_kad_packet)

SKIP = 77
OP_HELLO = 0x01
OP_EMULEPROT = 0xC5
OP_FWCHECKUDPREQ = 0xA7
OP_KAD_FWTCPCHECK_ACK = 0xA8
KAD_VERSION = 9
DAEMON = '203.0.113.1'
CONTACTS = ('203.0.113.10', '203.0.113.11')
CHECKERS = ('203.0.113.12', '203.0.113.13')
# Contacts of the daemons that do the checks. A daemon asks until four nodes have answered
# (KADEMLIAFIREWALLCHECKS).
OTHER_CONTACTS = tuple(f'203.0.113.{40 + index}' for index in range(4))
TESTERS = ('203.0.113.20', '203.0.113.21')
STRANGERS = ('203.0.113.30', '203.0.113.31')
# EC_TAG_CONNSTATE: not reachable over TCP, as far as Kad knows.
KAD_FIREWALLED = 0x08
# A daemon greets the contacts in its nodes.dat a minute after it starts.
CHECK_SECONDS = 100
LOG_CATEGORIES = ('ED2k Client', 'Local Client Protocol', 'Remote Client Protocol', 'ListenSocket',
                  'Client Kademlia UDP', 'Kademlia UDP Firewall Tester')


def kad_address(address):
    return socket.inet_aton(address)[::-1]


def peer_hello(address, tcp_port, kad_port=4672):
    return hello(address.encode(), address, tcp_port, kad=(KAD_VERSION, kad_port))


def send_acknowledgement(link):
    link.sendall(struct.pack('<BIB', OP_EMULEPROT, 1, OP_KAD_FWTCPCHECK_ACK))


def acknowledge(address, daemon_port):
    """Connect to the daemon as a node that checked its TCP port, and say so."""
    link = socket.socket()
    link.bind((address, 0))
    link.settimeout(15)
    link.connect((DAEMON, daemon_port))
    send(link, OP_HELLO, peer_hello(address, 4662))
    assert wait_packet(link, OP_HELLOANSWER, 15) is not None, 'no hello answer'
    send_acknowledgement(link)
    return link


class Contact(FakeNode):
    """A Kad contact of a daemon. It names testers in its search answers, and seen_port as the
    daemon's outside UDP port, or the real one. With confirms it connects back when asked."""

    def __init__(self, address, testers=(), seen_port=None, confirms=False):
        super().__init__(address, with_buddy_hash=False)
        self.address = address
        self.node_id = hashlib.md5(address.encode()).digest()
        self.testers = testers
        self.seen_port = seen_port
        self.confirms = confirms
        # The contact we name to a node that bootstraps from us.
        self.known = None
        # The daemons that asked us for a TCP check, by address.
        self.asked = set()
        self.links = []

    @property
    def endpoint(self):
        return self.address, self.port, 4662, KAD_VERSION, self.node_id

    def greet(self, daemon):
        """Greet the daemon, which then asks us to check it, and searches for UDP testers."""
        self.send_hello((daemon.address, daemon.udp_port), KADEMLIA2_HELLO_REQ)
        self.greeted = True

    def receive(self):
        data, peer = self.sock.recvfrom(65535)
        return unpack_kad_packet(decrypted(data, self.node_id)), peer

    def send_hello(self, peer, opcode):
        self.send(peer, opcode, kad2_hello(peer_id=self.node_id, version=KAD_VERSION))

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_PING:
            self.send(peer, KADEMLIA2_PONG, struct.pack('<H', self.seen_port or peer[1]))
        elif opcode == KADEMLIA2_BOOTSTRAP_REQ and self.known is not None:
            # <Kad ID 16><TCP port 2><version 1><contact count 2>, then each contact.
            address, udp_port, tcp_port, version, node_id = self.known.endpoint
            self.send(peer, KADEMLIA2_BOOTSTRAP_RES,
                      self.node_id + struct.pack('<HBH', 4662, KAD_VERSION, 1) + node_id
                      + kad_address(address) + struct.pack('<HHB', udp_port, tcp_port, version))
            self.send_hello(peer, KADEMLIA2_HELLO_REQ)
        elif opcode == KADEMLIA2_REQ:
            nodes = b''.join(os.urandom(16) + kad_address(address)
                             + struct.pack('<HHB', udp_port, tcp_port, KAD_VERSION)
                             for address, udp_port, tcp_port in self.testers)
            self.send(peer, KADEMLIA2_RES, body[1:17] + bytes([len(self.testers)]) + nodes)
        elif opcode == KADEMLIA_FIREWALLED2_REQ:
            # <TCP port 2><user hash 16><connect options 1>
            self.send(peer, KADEMLIA_FIREWALLED_RES, kad_address(peer[0]))
            if self.confirms and not self.links:
                self.links.append(acknowledge(self.address, struct.unpack_from('<H', body)[0]))
            self.asked.add(peer[0])
        else:
            super().handle(opcode, body, peer)

    def stop(self):
        super().stop()
        for link in self.links:
            link.close()


class Tester:
    """A node the daemon asks for a UDP test. It sends a test packet for each port in reached, as the
    NAT would let it through, or none, and then leaves."""

    def __init__(self, address, reached=()):
        self.address = address
        self.reached = reached
        self.request = None
        self.listener = socket.socket()
        self.listener.bind((address, 0))
        self.listener.listen(1)
        self.endpoint = (address, 4672, self.listener.getsockname()[1])
        self.daemon_udp_port = None
        threading.Thread(target=self.serve, daemon=True).start()

    def serve(self):
        link, _ = self.listener.accept()
        with link:
            link.settimeout(15)
            assert packet(link)[1] == OP_HELLO
            # An answer has no hash size in front.
            send(link, OP_HELLOANSWER, peer_hello(self.address, self.endpoint[2])[1:])
            self.request = wait_packet(link, OP_FWCHECKUDPREQ, 15)
            # The daemon opened this connection, so this says nothing about its TCP port.
            send_acknowledgement(link)
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
                udp.bind((self.address, 0))
                for port in self.reached:
                    udp.sendto(bytes([0xE4, KADEMLIA2_FIREWALLUDP, 0]) + struct.pack('<H', port),
                               (DAEMON, self.daemon_udp_port))
                # The daemon may only see the hang-up after the test packet.
                time.sleep(1)


class Daemon:
    """An amuled at this address, with these Kad contacts."""

    def __init__(self, stack, binary, address, contacts=()):
        self.address = address
        self.root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix='amule-kad-check-')))
        write_contacts(self.root, contacts)
        self.proc, self.ec, self.udp_port, self.peer_port = stack.enter_context(running_kad_daemon(
            binary, self.root, Address=address, VerboseDebug=1, VerboseDebugLogfile=1,
            sections={'Debug': {f'Cat_{name}': 1 for name in LOG_CATEGORIES}}))

    @property
    def endpoint(self):
        return self.address, self.udp_port, self.peer_port

    def log_count(self, line):
        return (self.root / 'logfile').read_text(errors='replace').count(line)

    def wait_log(self, line, count=1):
        wait_for(self.proc, f'{count} of {line!r} in the log', lambda: self.log_count(line) >= count, 30)

    def tcp_firewalled(self):
        state = self.ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][0]
        return bool(state & KAD_FIREWALLED)

    def udp_firewalled(self):
        # The daemon leaves the tag out until Kad is connected.
        state = kad_stats(self.ec).get(C['EC_TAG_STATS_KAD_FIREWALLED_UDP'])
        return state is None or bool(state[0])

    def wait_open(self):
        wait_for(self.proc, lambda: f'both ports to become open; firewalled: TCP {self.tcp_firewalled()}, '
                                    f'UDP {self.udp_firewalled()}',
                 lambda: not self.tcp_firewalled() and not self.udp_firewalled(), CHECK_SECONDS)

    def advertised_udp_port(self):
        """The internal UDP port in the daemon's Kad hello, or None if it leaves that to its NAT."""
        with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as udp:
            udp.bind((STRANGERS[0], 0))
            udp.settimeout(15)
            node_id = os.urandom(16)
            udp.sendto(bytes([0xE4, KADEMLIA2_HELLO_REQ])
                       + kad2_hello(peer_id=node_id, version=KAD_VERSION), (DAEMON, self.udp_port))
            while (answer := decrypted(udp.recv(65535), node_id))[1] != KADEMLIA2_HELLO_RES:
                pass
        # <Kad ID 16><TCP port 2><version 1><tag count 1><tags>
        return dict(parse_tags(answer, 22, answer[21])[0]).get(TAG_SOURCEUPORT)


def greet(stack, contacts, daemons):
    """Start these contacts, and let each greet all daemons, which then know their IP."""
    for contact in contacts:
        contact.start()
        stack.callback(contact.stop)
        for daemon in daemons:
            contact.greet(daemon)
    for daemon in daemons:
        wait_for(daemon.proc, f'{daemon.address} to ask all its contacts for a TCP check',
                 lambda: all(daemon.address in contact.asked for contact in contacts), 30)


def start(stack, binary, contacts, testers=()):
    """The daemon under test, greeted by its contacts."""
    daemon = Daemon(stack, binary, DAEMON, [contact.endpoint for contact in contacts])
    for tester in testers:
        tester.daemon_udp_port = daemon.udp_port
    greet(stack, contacts, [daemon])
    return daemon


def check_open(stack, binary):
    tester = Daemon(stack, binary, TESTERS[0])
    contacts = [Contact(address, [tester.endpoint]) for address in CONTACTS]
    daemon = Daemon(stack, binary, DAEMON, [contact.endpoint for contact in contacts])
    known = [(*daemon.endpoint, KAD_VERSION, kad_id(daemon.ec))]
    checkers = [Daemon(stack, binary, address, known) for address in CHECKERS]
    # Two nodes that check each other dial each other, and then one connection proves nothing. So
    # the others first get the answers they want elsewhere.
    greet(stack, [Contact(address) for address in OTHER_CONTACTS], [tester, *checkers])
    greet(stack, contacts, [daemon])
    daemon.wait_open()
    assert daemon.log_count('New Kad Firewallstate (UDP): Open, using intern port') == 1
    assert daemon.advertised_udp_port() == daemon.udp_port


def check_bootstrap(stack, binary):
    tester = Tester(TESTERS[0])
    # The first one is asked, and names the second.
    contacts = [Contact(address, [tester.endpoint]) for address in CONTACTS]
    contacts[0].known = contacts[1]
    # The daemon trusts the contacts in a bootstrap answer only as long as it has none, so that
    # answer comes before a greeting.
    contacts[0].greeted = True
    for contact in contacts:
        contact.start()
        stack.callback(contact.stop)
    daemon = Daemon(stack, binary, DAEMON)
    tester.daemon_udp_port = daemon.udp_port
    tester.reached = (daemon.udp_port,)
    assert daemon.ec.call(C['EC_OP_KAD_BOOTSTRAP_FROM_IP'], [
        integer(C['EC_TAG_BOOTSTRAP_IP'], int.from_bytes(socket.inet_aton(contacts[0].address), 'big')),
        integer(C['EC_TAG_BOOTSTRAP_PORT'], contacts[0].port)])[0] == C['EC_OP_NOOP']
    wait_for(daemon.proc, 'the UDP port to become open', lambda: not daemon.udp_firewalled(), 60)


def check_firewalled(stack, binary):
    testers = [Tester(address) for address in TESTERS]
    contacts = [Contact(address, [tester.endpoint for tester in testers]) for address in CONTACTS]
    daemon = start(stack, binary, contacts, testers)
    for address in STRANGERS:
        stack.enter_context(acknowledge(address, daemon.peer_port))
    daemon.wait_log('New KAD Firewallstate (UDP): Firewalled')
    daemon.wait_log('Received unrequested OP_KAD_FWTCPCHECK_ACK', 2)
    daemon.wait_log('Ignored OP_KAD_FWTCPCHECK_ACK', 2)
    for tester in testers:
        assert struct.unpack_from('<HH', tester.request) == (daemon.udp_port, daemon.udp_port)
    assert daemon.udp_firewalled() and daemon.tcp_firewalled()


def check_outside_port(stack, binary):
    # No port the system hands out, so never the daemon's own. The test packet names it, but comes to
    # the real port.
    outside_port = 20000
    tester = Tester(TESTERS[0], reached=(outside_port,))
    contacts = [Contact(address, [tester.endpoint], seen_port=outside_port, confirms=True)
                for address in CONTACTS]
    daemon = start(stack, binary, contacts, [tester])
    daemon.wait_open()
    assert struct.unpack_from('<HH', tester.request) == (daemon.udp_port, outside_port)
    assert daemon.log_count('New Kad Firewallstate (UDP): Open, using extern port') == 1
    assert daemon.advertised_udp_port() is None, 'peers were told the internal port'


CASES = {'open': check_open, 'bootstrap': check_bootstrap, 'firewalled': check_firewalled,
         'outside_port': check_outside_port}


def run(binary, case):
    with ExitStack() as stack:
        CASES[case](stack, binary)
    print(f'PASS: {case}')


if __name__ == '__main__':
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.bind((DAEMON, 0))
        except OSError:
            print(f'SKIP: {DAEMON} is not a local address; run it with own_network.sh')
            sys.exit(SKIP)
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()), sys.argv[2])

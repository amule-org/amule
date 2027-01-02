#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon asks its server to test the TCP port again, and keeps the session.

A server tests the port only at login, so a port that opens later leaves the daemon with a LowID. A server
with SRV_TCPFLG_FIREWALL_RECHECK takes OP_RECHECKFIREWALL and answers with a new OP_IDCHANGE.

- mapped: the router maps the port after the login, and the daemon gets a HighID.
- remapped: the same when the router restarts after the login, and the daemon maps the port again.
- kad: the same when Kad peers reach the port.
- refused: the server still cannot reach the port. The daemon says so once, and waits.
- silent: the server does not answer. The daemon stays.
- old: a server without the flag gets no request and no new login.
- high: with a HighID there is nothing to ask.
- port: a new port in the settings is a new login, as on any server.
- dropped: the session ends before the answer, and the next one starts clean.
- plain_test: with "require obfuscation" the server's plain test gets in only while it is expected.

Needs own_network.sh, where there is no real router and the Kad peers have public addresses.
"""
import socket
import struct
import subprocess
import sys
import tempfile
import time
from contextlib import ExitStack
from pathlib import Path

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string, tag
from Ed2kServer import (HIGH_ID, OP_IDCHANGE, OP_RECHECKFIREWALL, SRV_TCPFLG_FIREWALL_RECHECK,
                        SRV_TCPFLG_TCPOBFUSCATION, FakeServer)
from Ed2kWire import OP_HELLOANSWER, hello, send, wait_packet
from HostAddresses import private_address
from KadDaemon import running_kad_daemon, write_contacts
from KadFirewallCheckIntegrationTest import CONTACTS, DAEMON, Contact
from UPnPPortMappingIntegrationTest import FakeGateway

OP_HELLO = 0x01
LOWID = 0x101
SERVER = '203.0.113.50'
# The daemon looks for a reason to ask once a second.
QUIET_S = 4
# CServerPortRecheck::kAnswerTimeoutMs
ANSWER_S = 30


class RecheckServer(FakeServer):
    """Keeps the port of each OP_RECHECKFIREWALL, and answers with this client ID, if any."""

    def __init__(self, address, *, flags=SRV_TCPFLG_FIREWALL_RECHECK, client_id=LOWID, answer=None):
        self.flags = flags
        self.answer = answer
        self.asked = []
        super().__init__(address, client_id=client_id, tcp_flags=flags,
                         handlers={OP_RECHECKFIREWALL: self.recheck})

    def recheck(self, session, body):
        self.asked.append(struct.unpack('<H', body)[0])
        if self.answer is not None:
            self.send_id(session, self.answer)

    def send_id(self, session, client_id):
        session.send(OP_IDCHANGE, struct.pack('<II', client_id, self.flags))


class Daemon:
    """An amuled logged in to server, on a network whose router still has to map the port."""

    def __init__(self, stack, binary, server, router=None, **conf):
        self.server = server
        self.root = make_root(stack)
        self.ec_port, self.port = free_ports(2, peer_index=1)
        self.router = stack.enter_context(router or FakeGateway(services=('ip', 'ppp'), held='ppp'))
        conf = {'sections': {'Obfuscation': {'IsClientCryptLayerSupported': 0}}, **conf}
        write_amule_conf(self.root, self.ec_port, Address=None, Port=self.port, UDPEnable=0,
                         ConnectToED2K=1, Autoconnect=0, FilterLanIPs=0, UPnPEnabled=1, **conf)
        self.proc, self.ec = stack.enter_context(
            running_daemon(binary, self.root, (self.ec_port, self.port), stop_timeout=30))
        registered = self.router.first_registered if self.router.held else self.router.registered
        assert registered.wait(15), 'the daemon did not find the router'
        connect(self.ec, server)

    def map_port(self):
        """The router's second service maps the port, after the login."""
        self.router.release.set()
        wait_for(self.proc, 'the router', self.router.registered.is_set, 20)

    def wait_asked(self, times=1, timeout=15):
        wait_for(self.proc, f'request {times} for a port test, not {self.server.asked}',
                 lambda: len(self.server.asked) >= times, timeout)

    def log_count(self, line):
        return log_count(self.root, line)


def make_root(stack):
    root = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix='amule-port-recheck-')))
    for name in ('Incoming', 'Temp'):
        (root / name).mkdir()
    return root


def connect(ec, server):
    host = server.sock.getsockname()[0]
    assert ec.call(C['EC_OP_SERVER_ADD'], [
        string(C['EC_TAG_SERVER_ADDRESS'], f'{host}:{server.port}')])[0] == C['EC_OP_NOOP']
    assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
    assert server.wait_login(20), 'the daemon did not log in'


def client_id(ec):
    return ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][1][C['EC_TAG_ED2K_ID']][0]


def log_count(root, line):
    return (root / 'logfile').read_text(errors='replace').count(line)


def assert_same_session(server):
    assert server.logins == 1, f'{server.logins} logins'
    assert not server.last.ended, 'the daemon left the server'


def check_mapped(stack, binary):
    server = stack.enter_context(RecheckServer(private_address(), answer=HIGH_ID))
    daemon = Daemon(stack, binary, server)
    wait_for(daemon.proc, 'the LowID', lambda: client_id(daemon.ec) == LOWID, 10)
    time.sleep(QUIET_S)
    assert not server.asked, 'asked before the port was mapped'
    daemon.map_port()
    wait_for(daemon.proc, 'the HighID', lambda: client_id(daemon.ec) == HIGH_ID, 15)
    time.sleep(QUIET_S)
    assert server.asked == [daemon.port], server.asked
    assert_same_session(server)


def check_remapped(stack, binary):
    server = stack.enter_context(RecheckServer(private_address(), answer=HIGH_ID))
    # libupnp renews 2 seconds after each subscription.
    router = FakeGateway(subscription=12)
    daemon = Daemon(stack, binary, server, router)
    wait_for(daemon.proc, 'the LowID', lambda: client_id(daemon.ec) == LOWID, 10)
    time.sleep(QUIET_S)
    assert not server.asked, 'asked although the router kept the mapping'
    router.restarted.set()
    wait_for(daemon.proc, 'the HighID', lambda: client_id(daemon.ec) == HIGH_ID, 20)
    assert server.asked == [daemon.port], server.asked
    assert_same_session(server)


def check_kad(stack, binary):
    server = stack.enter_context(RecheckServer(SERVER, answer=HIGH_ID))
    contacts = [Contact(address, confirms=True) for address in CONTACTS]
    root = make_root(stack)
    write_contacts(root, [contact.endpoint for contact in contacts])
    proc, ec, udp_port, peer_port = stack.enter_context(running_kad_daemon(
        binary, root, Address=DAEMON, ConnectToED2K=1))
    connect(ec, server)
    wait_for(proc, 'the LowID', lambda: client_id(ec) == LOWID, 10)
    assert not server.asked, 'asked before Kad reached the port'
    for contact in contacts:
        contact.start()
        stack.callback(contact.stop)
        contact.send_hello((DAEMON, udp_port), 0x11)
        contact.greeted = True
    wait_for(proc, 'the HighID', lambda: client_id(ec) == HIGH_ID, 60)
    assert server.asked == [peer_port], server.asked
    assert_same_session(server)


def check_refused(stack, binary):
    server = stack.enter_context(RecheckServer(private_address(), answer=LOWID))
    daemon = Daemon(stack, binary, server)
    wait_for(daemon.proc, 'the LowID', lambda: client_id(daemon.ec) == LOWID, 10)
    daemon.map_port()
    wait_for(daemon.proc, 'the answer', lambda: daemon.log_count('The server still cannot reach'), 15)
    time.sleep(QUIET_S)
    assert server.asked == [daemon.port], server.asked
    assert client_id(daemon.ec) == LOWID
    assert daemon.log_count('You have received Low-ID') == 1, 'warned again about the same LowID'
    assert_same_session(server)


def check_silent(stack, binary):
    server = stack.enter_context(RecheckServer(private_address()))
    daemon = Daemon(stack, binary, server)
    daemon.map_port()
    daemon.wait_asked()
    time.sleep(ANSWER_S + QUIET_S)
    assert server.asked == [daemon.port], server.asked
    assert client_id(daemon.ec) == LOWID
    assert_same_session(server)


def check_unasked(stack, binary, **options):
    server = stack.enter_context(RecheckServer(private_address(), **options))
    daemon = Daemon(stack, binary, server)
    daemon.map_port()
    time.sleep(QUIET_S)
    assert not server.asked, f'asked for {server.asked}'
    assert_same_session(server)


def check_old(stack, binary):
    check_unasked(stack, binary, flags=SRV_TCPFLG_TCPOBFUSCATION)


def check_high(stack, binary):
    check_unasked(stack, binary, client_id=HIGH_ID)


def check_port(stack, binary):
    server = stack.enter_context(RecheckServer(private_address(), answer=LOWID))
    daemon = Daemon(stack, binary, server)
    daemon.map_port()
    daemon.wait_asked()
    first = daemon.port
    port, = free_ports(1, peer_index=0)
    change = tag(C['EC_TAG_PREFS_CONNECTIONS'], children=[integer(C['EC_TAG_CONN_TCP_PORT'], port)])
    assert daemon.ec.call(C['EC_OP_SET_PREFERENCES'], [change])[0] == C['EC_OP_NOOP']
    assert server.wait_login(20, 2), 'no login with the new port'
    assert server.last.tcp_port == port
    time.sleep(QUIET_S)
    assert server.asked == [first], f'asked for {server.asked}'


def check_dropped(stack, binary):
    server = stack.enter_context(RecheckServer(private_address()))
    daemon = Daemon(stack, binary, server, Reconnect=1)
    daemon.map_port()
    daemon.wait_asked()
    server.last.sock.shutdown(socket.SHUT_RDWR)
    assert server.wait_login(20, 2), 'the daemon did not log in again'
    wait_for(daemon.proc, 'a full login', lambda: daemon.log_count('You have received Low-ID') == 2, 10)
    time.sleep(QUIET_S)
    assert server.asked == [daemon.port], server.asked


def plain_test(address, port):
    """Whether the daemon answers a plain hello from address."""
    with socket.socket() as link:
        link.bind((address, 0))
        link.settimeout(5)
        link.connect((address, port))
        try:
            send(link, OP_HELLO, hello(b'server', address, 4661))
            return wait_packet(link, OP_HELLOANSWER, 5) is not None
        except (ConnectionError, EOFError, socket.timeout):
            return False


def check_plain_test(stack, binary):
    server = stack.enter_context(RecheckServer(private_address()))
    daemon = Daemon(stack, binary, server, sections={'Obfuscation': {
        'IsClientCryptLayerSupported': 1, 'IsCryptLayerRequested': 1}})
    wait_for(daemon.proc, 'the LowID', lambda: client_id(daemon.ec) == LOWID, 10)
    # Only now: the server takes no obfuscated login.
    require = tag(C['EC_TAG_PREFS_SECURITY'], children=[
        integer(C['EC_TAG_SECURITY_OBFUSCATION_REQUIRED'], 1)])
    assert daemon.ec.call(C['EC_OP_SET_PREFERENCES'], [require])[0] == C['EC_OP_NOOP']
    assert not plain_test(private_address(), daemon.port), 'took a plain connection that is no test'
    daemon.map_port()
    daemon.wait_asked()
    assert plain_test(private_address(), daemon.port), 'refused the test it asked for'


CASES = {name[6:]: check for name, check in globals().items()
         if name.startswith('check_') and name != 'check_unasked'}


def run(binary, case):
    with ExitStack() as stack:
        CASES[case](stack, binary)
    print(f'PASS: {case}')


if __name__ == '__main__':
    # libupnp takes no other interface.
    subprocess.run(['ip', 'link', 'set', 'private0', 'multicast', 'on'], check=True)
    retry_port_collisions(run, Path(sys.argv[1]), sys.argv[2])

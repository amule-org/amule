#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Our global IPv6 changes while the daemon runs, as when a provider hands out a new prefix.

On one server connection, advertising switched off withdraws the address (OP_IPV6_UPDATE with zeros),
and switched on sends it again. Then the address changes. The daemon looks at its addresses when it logs
in to a server, so the test makes it log in again: the login must carry the new address, and a client that
stayed connected must get it in an OP_CHANGE_CLIENT_IP before the daemon's next packet, and only once.

Needs own_network.sh, where it may set addresses.
"""
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, string
from Ed2kServer import OP_IPV6_UPDATE, SRV_TCPFLG_IPV6, SRV_TCPFLG_IPV6_UPDATE, FakeServer
from Ed2kWire import (OP_ACCEPTUPLOADREQ, OP_CANCELTRANSFER, OP_HELLOANSWER, OP_STARTUPLOADREQ, hello,
                      packet, send, wait_packet)
from HostAddresses import private_address
from IPv6AdvertisingStateIntegrationTest import set_mode
from SharedFiles import wait_shared

OLD, NEW = '2606:4700:a::1', '2606:4700:b::1'
PEER, PEER_IPV6 = '203.0.113.9', '2606:4700:c::1'
ALWAYS, NEVER = 1, 2  # EIPv6AdvertisingMode
OP_HELLO, OP_CHANGE_CLIENT_IP = 0x01, 0xAC
CT_MOD_IP_V6 = b'\xae'
NAME = 'shared.bin'


def set_ipv6(address):
    """The only global IPv6 of this network from now on."""
    for command in ('flush dev private0 scope global', f'add {address}/64 dev private0 nodad'):
        subprocess.run(['ip', '-6', 'address', *command.split()], check=True)


def skip_without_ipv6():
    if not Path('/proc/net/if_inet6').exists():
        print('SKIP: no IPv6 here')
        sys.exit(77)


def octets(ipv6):
    return socket.inet_pton(socket.AF_INET6, ipv6)


def ask_for_slot(peer, file_hash):
    """The opcodes and payloads up to the upload slot that the peer asks for."""
    send(peer, OP_STARTUPLOADREQ, file_hash)
    received = []
    while not received or received[-1][0] != OP_ACCEPTUPLOADREQ:
        received.append(packet(peer)[1:])
    send(peer, OP_CANCELTRANSFER)
    return received


def run(binary):
    set_ipv6(OLD)
    with tempfile.TemporaryDirectory(prefix='amule-ipv6-change-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / NAME).write_bytes(os.urandom(1000))
        ec_port, peer_port = free_ports(2, peer_index=1)
        # No Address: only a listener on [::] can take a connection to our IPv6.
        write_amule_conf(root, ec_port, Address=None, Port=peer_port, UDPEnable=0, ConnectToED2K=1,
                         FilterLanIPs=0, Autoconnect=0, AdvertiseIPv6Mode=ALWAYS)
        host = private_address()
        with FakeServer(host, tcp_flags=SRV_TCPFLG_IPV6 | SRV_TCPFLG_IPV6_UPDATE) as server, \
                running_daemon(binary, root, (ec_port, peer_port)) as (daemon, ec):
            file_hash = wait_shared(daemon, ec, [NAME], 30)[NAME]

            def log_in(logins):
                if logins > 1:
                    assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert server.wait_login(20, logins), f'no login {logins}'
                return server.last.tags.get(CT_MOD_IP_V6)

            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'{host}:{server.port}')])[0] == C['EC_OP_NOOP']
            assert log_in(1) == octets(OLD), 'the first login does not carry our IPv6'

            with socket.create_connection((host, peer_port), 20, (PEER, 0)) as peer:
                send(peer, OP_HELLO, hello(b'peer', PEER, 4662, ipv6=PEER_IPV6))
                answer = wait_packet(peer, OP_HELLOANSWER, 10)
                assert answer is not None and octets(OLD) in answer, 'the hello answer lacks our IPv6'
                peer.settimeout(20)

                for mode, expected in ((NEVER, bytes(16)), (ALWAYS, octets(OLD))):
                    set_mode(ec, mode)
                    update, _ = server.wait_request(OP_IPV6_UPDATE, 10)
                    assert update == expected, f'mode {mode}: OP_IPV6_UPDATE {update.hex()}'
                notices = [body for opcode, body in ask_for_slot(peer, file_hash) if opcode == OP_CHANGE_CLIENT_IP]
                assert not notices, f'the client was told {notices}, though our address is the same'

                set_ipv6(NEW)
                assert log_in(2) == octets(NEW), 'the login after the change does not carry the new IPv6'
                received = ask_for_slot(peer, file_hash)
                assert received[0] == (OP_CHANGE_CLIENT_IP, octets(NEW)), f'the client got {received}'
                again = ask_for_slot(peer, file_hash)
                assert OP_CHANGE_CLIENT_IP not in dict(again), f'the client was told twice: {again}'
            assert server.inbox[OP_IPV6_UPDATE].empty(), 'an update that repeats the login'


if __name__ == '__main__':
    skip_without_ipv6()
    retry_port_collisions(run, Path(sys.argv[1]))
    print('A changed IPv6 reaches the server and the connected client')

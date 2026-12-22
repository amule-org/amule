#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon reports why our IPv6 is or is not advertised, in EC_TAG_CONNSTATE.

The settings that stop advertising are checked on any host: IPv4 only, a proxy, and a listener
bound to an IPv4 address. With ::1 as a global IPv6 and a dual-stack listener, a fake server that
announces the dial-back probe then moves the state from waiting to verified to failed, and the
advertising mode changes it at once. amulecmd prints the same state.
"""
import argparse
import struct
import sys
import tempfile
import time
from pathlib import Path

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import amulecmd, free_ports, retry_port_collisions, running_daemon
from ECClient import C, integer, string, tag
from Ed2kServer import (OP_SERVERIDENT, SRV_TCPFLG_IPV6_PROBE, ST_IPV6_STATUS, ST_SERVERNAME,
                        FakeServer, packet)

# EIPv6AdvertisingState
IPV4_ONLY, PROXY_ENABLED, LISTENER_IPV4_ONLY, NO_GLOBAL_IP, NEVER = 0, 1, 2, 3, 4
PROBE_FAILED, VERIFIED_BY_SERVER, WAITING_FOR_PROBE, UNVERIFIED = 6, 7, 9, 10
ALWAYS_PROBE_FAILED = 11

OUR_LOWID = 0x100
PROBING, VERIFIED, FAILED = 0x01, 0x07, 0x05  # ST_IPV6_STATUS


def ident(status):
    tags = [b'\x02' + struct.pack('<H', 1) + bytes([ST_SERVERNAME]) + struct.pack('<H', 13) + b'probe fixture',
            b'\x03' + struct.pack('<H', 1) + bytes([ST_IPV6_STATUS]) + struct.pack('<I', status)]
    return packet(OP_SERVERIDENT, bytes(22) + struct.pack('<I', len(tags)) + b''.join(tags))


def ipv6(ec):
    op, tags = ec.call(C['EC_OP_GET_CONNSTATE'])
    assert op == C['EC_OP_MISC_DATA'], op
    children = tags[C['EC_TAG_CONNSTATE']][1]
    assert C['EC_TAG_IPV6_STATE'] in children, 'an IPv6 build sends EC_TAG_IPV6_STATE'
    return (children[C['EC_TAG_IPV6_STATE']][0],
            children[C['EC_TAG_IPV6_PUBLIC_IP']][0].rstrip(b'\0').decode())


def wait_state(ec, expected, what, timeout=15):
    deadline = time.monotonic() + timeout
    while True:
        state = ipv6(ec)[0]
        if state == expected:
            return
        assert time.monotonic() < deadline, f'{what}: state {state}, expected {expected}'
        time.sleep(0.2)


def set_mode(ec, mode):
    group = tag(C['EC_TAG_PREFS_CONNECTIONS'], children=[integer(C['EC_TAG_CONN_ADVERTISE_IPV6_MODE'], mode)])
    assert ec.call(C['EC_OP_SET_PREFERENCES'], [group])[0] == C['EC_OP_NOOP']


def state_at_start(binary, sections=None, **emule):
    with tempfile.TemporaryDirectory(prefix='amule-ipv6-state-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], sections=sections, **emule)
        with running_daemon(binary, root, ports) as (_, ec):
            return ipv6(ec)[0]


def check_closed_ways(binary):
    assert state_at_start(binary) == LISTENER_IPV4_ONLY, 'an IPv4 bind address keeps the listener on IPv4'
    assert state_at_start(binary, AddressFamilies=0) == IPV4_ONLY
    proxy = {'Proxy': {'ProxyEnableProxy': 1, 'ProxyName': '127.0.0.1', 'ProxyPort': 9}}
    assert state_at_start(binary, sections=proxy) == PROXY_ENABLED


def check_probe(binary, cmd):
    with tempfile.TemporaryDirectory(prefix='amule-ipv6-probe-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        # No Address gives the dual-stack listener. The fake server is on loopback, a LAN address.
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], Address=None, ConnectToED2K=1,
                         FilterLanIPs=0)
        # Logs the daemon in and announces the dial-back probe; idents are sent on demand.
        server = FakeServer(client_id=OUR_LOWID, tcp_flags=SRV_TCPFLG_IPV6_PROBE)
        # ::1 counts as the daemon's global IPv6.
        env = daemon_env(root, AMULE_TEST_LOOPBACK_IPV6=1)
        with running_daemon(binary, root, ports, env=env) as (proc, ec):
            state, address = ipv6(ec)
            if state == LISTENER_IPV4_ONLY:
                print('SKIP: this host has no IPv6, so the probe states are not checked')
                sys.exit(77)
            assert address == '::1', address
            assert state == UNVERIFIED, state

            assert ec.call(C['EC_OP_SERVER_ADD'], [
                string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30), 'the daemon did not log in'
            wait_state(ec, WAITING_FOR_PROBE, 'a probing server without a verdict')
            server.send(ident(PROBING))
            time.sleep(1)
            wait_state(ec, WAITING_FOR_PROBE, 'the probe still running')
            server.send(ident(VERIFIED))
            wait_state(ec, VERIFIED_BY_SERVER, 'the server reached us')
            server.send(ident(FAILED))
            wait_state(ec, PROBE_FAILED, 'the server could not reach us')
            set_mode(ec, 1)
            wait_state(ec, ALWAYS_PROBE_FAILED, 'Always despite the failed probe')
            set_mode(ec, 2)
            wait_state(ec, NEVER, 'Never')

            if cmd:
                out = amulecmd(cmd, ports[0], '-c', 'status', env=daemon_env(root)).stdout
                line = f'IPv6: {address} (Not advertised: set to Never)'
                assert line in out, out
            assert proc.poll() is None, 'the daemon exited'
    print('the probe verdicts and the advertising mode reach EC_TAG_IPV6_STATE')


def run(binary, cmd):
    check_closed_ways(binary)
    check_probe(binary, cmd)
    print('the IPv6 advertising state reaches EC')


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('amuled')
    parser.add_argument('--amulecmd')
    args = parser.parse_args()
    retry_port_collisions(run, args.amuled, args.amulecmd)

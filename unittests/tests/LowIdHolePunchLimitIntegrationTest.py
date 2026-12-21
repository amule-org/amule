#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Our own hole-punch requests spend a budget of their own, and their answers spend no other.

A fake ed2k-server logs the daemon in as a LowID and first sends 21 OP_LOWID_HOLEPUNCH_INFO (0x61)
that the daemon did not ask for, so the daemon is their target: the first 20 spend the 20
server-directed actions of the minute, and the 21st is dropped with one log line. Then it hands out
61 LowID sources and answers each OP_LOWID_HOLEPUNCH_REQUEST (0x60) at once with a 0x61 naming that
source. Every answer is punched, though the shared limit is still spent. The daemon sends 60
requests and holds the 61st back, with a log line, until a minute after the first.
"""
import os
from pathlib import Path
import queue
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, string
from Ed2kServer import packet
from LowIdHolePunchFailIntegrationTest import FakeServer

OP_LOWID_HOLEPUNCH_INFO = 0x61
# kMaxActionsPerWindow and its window, and kMaxRequestsPerWindow: our own 0x60 a minute.
ACTIONS, WINDOW_S, REQUESTS = 20, 60, 60
SOURCES = [0x30101 + 2 * i for i in range(REQUESTS + 1)]
# TEST-NET-2: good addresses to IsGoodIP() that never answer.
UNSOLICITED = [f'198.51.100.{1 + i}' for i in range(ACTIONS + 1)]
ANSWERED = [f'198.51.100.{101 + i}' for i in range(REQUESTS + 1)]
UDP_PORT = 4672


def info(peer_ip, peer_id):
    """A 30-byte 0x61: the peer's IPv4, TCP and UDP ports, user hash, role, server ID and crypt."""
    body = (socket.inet_aton(peer_ip) + struct.pack('<HH', 4662, UDP_PORT) + os.urandom(16)
            + struct.pack('<BIB', 0, peer_id, 0))
    return packet(OP_LOWID_HOLEPUNCH_INFO, body)


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-holepunch-limit-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ports = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPPort=ports[2], ConnectToED2K=1,
                         FilterLanIPs=0, VerboseDebug=1, VerboseDebugLogfile=1,
                         sections={'Debug': {'Cat_ED2k Client': 1, 'Cat_Servers': 1}})
        server = FakeServer()
        log = root / 'logfile'

        def logged(text):
            return log.read_text(errors='replace').count(text)

        def punched(address):
            return logged(f'OP_HOLEPUNCH every 100 ms, then the port sweep, to {address}:{UDP_PORT}')

        def wait_log(what, check, timeout):
            deadline = time.monotonic() + timeout
            while not check():
                assert time.monotonic() < deadline, f'timed out waiting for {what}'
                time.sleep(0.2)

        with running_daemon(binary, root, ports, console='stdout.log') as (proc, ec):
            try:
                assert ec.call(C['EC_OP_SERVER_ADD'], [
                    string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{server.port}')])[0] == C['EC_OP_NOOP']
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert server.logged_in.wait(30), 'the daemon did not log in'
                wait_log('the hole punch announcement',
                         lambda: logged('OP_IDCHANGE: server accepts LowID hole punch requests') > 0, 30)

                # As their target, the daemon spends the limit on the first 20 and drops the 21st.
                filled = time.monotonic()
                for i, address in enumerate(UNSOLICITED):
                    server.peer.sendall(info(address, 0x50101 + 2 * i))
                wait_log('the 21st unsolicited 0x61 to be dropped',
                         lambda: logged(f'Dropped OP_LOWID_HOLEPUNCH_INFO for {UNSOLICITED[-1]}:{UDP_PORT}') == 1, 10)
                assert [punched(a) for a in UNSOLICITED] == [1] * ACTIONS + [0], 'the limit is not 20 a minute'

                # Each answer to our own 0x60 is punched while the shared limit is still spent.
                file_hash = os.urandom(16)
                server.sources[file_hash] = SOURCES
                link = f'ed2k://|file|punch.bin|1048576|{file_hash.hex()}|/'
                assert ec.call(C['EC_OP_ADD_LINK'], [string(C['EC_TAG_STRING'], link)])[0] == C['EC_OP_NOOP']
                answered, deadline = {}, filled + WINDOW_S - 10

                def answer(target, at):
                    assert target in SOURCES and target not in answered, ('an unexpected 0x60', target)
                    answered[target] = at
                    server.peer.sendall(info(ANSWERED[SOURCES.index(target)], target))

                while len(answered) < REQUESTS:
                    assert time.monotonic() < deadline, f'{len(answered)} requests within the limit window'
                    try:
                        answer(*server.punches.get(timeout=1))
                    except queue.Empty:
                        continue
                first = min(answered.values())
                addresses = [ANSWERED[SOURCES.index(target)] for target in answered]
                wait_log('every answer to be punched', lambda: all(punched(a) == 1 for a in addresses), 10)
                assert time.monotonic() - filled < WINDOW_S, 'the answers came after the limit window'
                assert logged('Dropped OP_LOWID_HOLEPUNCH_INFO') == 1, 'an answer to our own 0x60 was dropped'

                # The 61st request waits for our own limit, a minute after the first.
                wait_log('the 61st request to be held back', lambda: logged('held back, our 60 a minute spent') > 0, 10)
                target, at = server.punches.get(timeout=WINDOW_S + 15)
                assert at - first >= WINDOW_S - 1, f'the 61st request went out {at - first:.1f} s after the first'
                answer(target, at)
                wait_log('the 61st answer to be punched', lambda: punched(ANSWERED[SOURCES.index(target)]) == 1, 10)
                assert proc.poll() is None, 'the daemon exited'
            except BaseException:
                print(log.read_text(errors='replace')[-8000:], file=sys.stderr)
                raise
    print('the 21st unsolicited 0x61 is dropped and logged; every answer to our own 0x60 is punched; '
          'the 61st 0x60 in a minute waits for the next')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

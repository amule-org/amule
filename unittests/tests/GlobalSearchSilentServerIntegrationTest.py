#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A global search asks the other servers when the connected one never answers.

Lugdunum servers send no OP_SEARCHRESULT when they have no match. The fake connected server
holds its answer past the daemon's timeout, then sends it while the UDP sweep runs: the late
answer must be filed without restarting the sweep, so each server is asked exactly once.
"""
from pathlib import Path
import select
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, string
from Ed2kServer import OP_SEARCHREQUEST, OP_SEARCHRESULT, FakeServer
from StoredSearch import search_record

OP_GLOBSEARCHREQS = (0x90, 0x92, 0x98)
QUERY = b'silentserver'
SERVERS = 6


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-global-search-') as directory:
        root = Path(directory)
        ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToED2K=1,
                         FilterLanIPs=0)
        listeners = []
        for _ in range(SERVERS):
            listener = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            listener.bind(('127.0.0.1', 0))
            listeners.append(listener)
        stop = threading.Event()
        searched = threading.Event()
        answer = threading.Event()
        asked = {listener.getsockname()[1] - 4: 0 for listener in listeners}

        def record():
            while not stop.is_set():
                for listener in select.select(listeners, [], [], 0.2)[0]:
                    data = listener.recv(4096)
                    if len(data) > 2 and data[0] == 0xe3 and data[1] in OP_GLOBSEARCHREQS and QUERY in data:
                        asked[listener.getsockname()[1] - 4] += 1

        def answer_search(session, _):
            searched.set()
            answer.wait()
            if not stop.is_set():
                session.send(OP_SEARCHRESULT, struct.pack('<I', 1) + search_record('late.bin'))

        # The connected server: a HighID login, and a search answer only when the test says so.
        login = FakeServer(handlers={OP_SEARCHREQUEST: answer_search})
        recorder = threading.Thread(target=record, daemon=True)
        recorder.start()
        try:
            with running_daemon(binary, root, (ec_port, peer_port, udp_port),
                                console='stdout.log', server_udp=True) as (_, ec):

                def add(address):
                    return ec.call(C['EC_OP_SERVER_ADD'], [string(C['EC_TAG_SERVER_ADDRESS'], address)])[0]

                assert add(f'localhost:{login.port}') == C['EC_OP_NOOP']
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert login.wait_login(30), 'the daemon did not log in'
                for port in asked:
                    assert add(f'localhost:{port}') == C['EC_OP_NOOP']
                # The daemon refuses an eD2k search until it has read OP_IDCHANGE.
                sid = ec.start(QUERY.decode(), kind=C['EC_SEARCH_GLOBAL'], wait=True)
                assert searched.wait(5), 'the connected server got no search request'
                deadline = time.monotonic() + 30
                while not any(asked.values()):
                    assert time.monotonic() < deadline, 'no other server was asked after the timeout'
                    time.sleep(0.1)
                answer.set()
                deadline = time.monotonic() + 30
                while True:
                    state = ec.progress(sid)
                    if state[C['EC_TAG_SEARCH_LIFECYCLE_STATE']][0] == 2:
                        break
                    assert time.monotonic() < deadline, f'the sweep did not finish: {state}'
                    time.sleep(0.2)
                time.sleep(1.5)
                assert all(count == 1 for count in asked.values()), f'each server must be asked once: {asked}'
                assert state[C['EC_TAG_SEARCH_RESULT_COUNT']][0] == 1, state
        finally:
            stop.set()
            answer.set()
            recorder.join()
            login.close()
            for sock in listeners:
                sock.close()
        print('the silent server timed out, every other server was asked once, the late answer was kept')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

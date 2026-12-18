#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Keep the cached lists when a refresh fails while the EC connection stays up."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import signal
import sys
import tempfile
import time

from AllSearchIntegrationTest import (configure_amuleapi, free_ports, http, print_console,
                                      retry_port_collisions, running_amuleapi, spawn_daemon,
                                      stop_daemon, wait_daemon_started, wait_for)
from DaemonConfig import daemon_env, write_amule_conf

NAMES = {f'shared-{number}.bin' for number in range(5)}
LINK = 'ed2k://|file|active.bin|100|0123456789abcdef0123456789abcdef|/'
SERVER = '1.2.3.4:4661'
# One request in flight and 8 queued fill amuleapi's EC queue; its 16 handler threads must
# still have room for /health.
REQUESTS = 12


def lists(base, token):
    """What each list shows, without the figures that move by themselves."""
    def rows(path, *keys):
        status, body = http(base, path, token)
        assert status == 200, (path, status, body)
        return {tuple(row[key] for key in keys) for row in body[path.strip('/')]}
    return {'shared': rows('/shared', 'hash', 'name', 'size_bytes'),
            'downloads': rows('/downloads', 'hash', 'name', 'size_bytes'),
            'servers': rows('/servers', 'ecid', 'address', 'name')}


def connected(base):
    return http(base, '/health')[1]['ec_connected']


def fail_refresh(core, base, token):
    """Pause amuled behind a full EC queue until amuleapi reports a failed refresh."""
    for _ in range(10):
        # A refresh already waiting for amuled holds its own place in the queue and fails
        # nothing, so start again when that happens.
        with ThreadPoolExecutor(REQUESTS) as pool:
            os.kill(core.pid, signal.SIGSTOP)
            try:
                for _ in range(REQUESTS):
                    pool.submit(http, base, '/share_directories', token)
                deadline = time.monotonic() + 3
                while time.monotonic() < deadline:
                    if not connected(base):
                        return
                    time.sleep(.05)
            finally:
                os.kill(core.pid, signal.SIGCONT)
    raise AssertionError('no refresh failed behind a full EC queue')


def run(daemon, api, root):
    incoming, api_dir = root / 'Incoming', root / 'api'
    for directory in (incoming, root / 'Temp', api_dir):
        directory.mkdir()
    for name in NAMES:
        (incoming / name).write_bytes(name.encode() * 64)
    ec_port, peer_port, http_port = free_ports(3, peer_index=1)
    write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0)
    env = daemon_env(root)
    core = spawn_daemon(daemon, root, env=env)
    passed = False
    try:
        wait_daemon_started(core, ec_port, root, peer_port)
        with (root / 'api.log').open('a') as log:
            configure_amuleapi(api, api_dir, env, log)
            with running_amuleapi(api, api_dir, ec_port, http_port, env, log) as (server, base, token):
                assert http(base, '/downloads', token, 'POST', {'links': [LINK]})[0] == 202
                status, body = http(base, '/servers', token, 'POST', {'address': SERVER, 'name': 'fixture'})
                assert status < 300, (status, body)

                def complete():
                    now = lists(base, token)
                    return now if (NAMES <= {row[1] for row in now['shared']} and
                                   now['downloads'] and now['servers']) else None
                before = wait_for(core, 'amuleapi to list the fixture', complete, timeout=60)

                fail_refresh(core, base, token)
                wait_for(server, 'amuleapi to refresh again', lambda: connected(base), timeout=30)
                after = lists(base, token)
                assert after == before, ('a failed refresh changed the lists', before, after)
                print('PASS: a failed refresh keeps the shared, download and server lists')

                # The stream goes on from the same point: a removal still arrives.
                gone = min(NAMES)
                (incoming / gone).unlink()
                assert http(base, '/shared_reload', token, 'POST')[0] < 300
                wait_for(server, f'{gone} to leave /shared', lambda: NAMES - {gone} ==
                         {row[1] for row in lists(base, token)['shared']} & NAMES, timeout=30)
                print('PASS: a later removal still reaches the kept list')
        passed = True
    finally:
        if not passed:
            print_console(root / 'api.log')
        stop_daemon(core, check=passed, console=root / 'console.log')


def main():
    daemon, api = (str(Path(arg).resolve()) for arg in sys.argv[1:3])

    def attempt():
        with tempfile.TemporaryDirectory(prefix='amule-refresh-backlog-') as tmp:
            run(daemon, api, Path(tmp))
    retry_port_collisions(attempt)


if __name__ == '__main__':
    main()

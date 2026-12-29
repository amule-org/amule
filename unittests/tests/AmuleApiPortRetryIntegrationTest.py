#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amuleapi reports a failed start, so amuled starts it again until its HTTP port is free."""
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

from AmuleApiClient import configure_amuleapi, http
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for

BIND_FAILED = 'HTTP server failed to start:'


def check_exit_status(api, root, ec_port, taken_port, env):
    root.mkdir()
    with (root / 'setup.log').open('w') as log:
        configure_amuleapi(api, root, env, log, admin=None)
    core, web = f'--port={ec_port}', f'--http-port={taken_port}'
    for options, message in (((core, web), BIND_FAILED),
                             ((core, web, '--bind=0.0.0.0'), 'refusing to start'),
                             # Nothing listens on the taken port.
                             ((f'--port={taken_port}', web), 'Connection Failed')):
        result = subprocess.run([api, f'--config-dir={root}', '--host=127.0.0.1', *options],
                                env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=60)
        assert message in result.stdout, result.stdout
        assert result.returncode == 1, (message, result.returncode)
        print(f'PASS: exit status 1 after "{message}"')


def run(daemon_binary, api_binary):
    with tempfile.TemporaryDirectory(prefix='amule-api-port-') as temporary, socket.socket() as holder:
        root = Path(temporary)
        holder.bind(('127.0.0.1', 0))
        http_port = holder.getsockname()[1]
        ec_port, peer_port = free_ports(2, peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, sections={'AmuleApi': {
            'Enabled': 1, 'Path': api_binary, 'BindAddress': '127.0.0.1', 'HttpPort': http_port}})
        env = daemon_env(root, AMULE_TEST_FAST_API_RESTART=1)
        with running_daemon(daemon_binary, root, (ec_port, peer_port), env=env) as (daemon, _):
            def api_log():
                path = root / 'amuleapi.log'
                return path.read_text(errors='replace') if path.exists() else ''

            def serving():
                try:
                    return (f'listening on http://127.0.0.1:{http_port}/' in api_log() and
                            http(f'http://127.0.0.1:{http_port}/api/v1', '/health')[0] == 200)
                except OSError:
                    return False

            wait_for(daemon, 'a second start while the port is taken',
                     lambda: api_log().count(BIND_FAILED) > 1, timeout=60)
            check_exit_status(api_binary, root / 'manual', ec_port, http_port, env)
            holder.close()
            wait_for(daemon, 'amuleapi on the free port', serving, timeout=60)
            print('PASS: amuled started amuleapi again, and it serves HTTP')


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(binary).resolve()) for binary in sys.argv[1:]))

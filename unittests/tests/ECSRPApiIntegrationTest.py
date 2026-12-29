#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team. SPDX-License-Identifier: GPL-2.0-or-later
"""The amuleapi that amuled starts logs in with its spawned token, against an offline core."""
import hashlib
import json
from pathlib import Path
import sys
import tempfile
import time
import urllib.request

from DaemonConfig import write_amule_conf
from DaemonRunner import (PortCollision, free_ports, retry_port_collisions, start_daemon,
                          stop_daemon)


def run(daemon_binary, api_binary):
    with tempfile.TemporaryDirectory(prefix='amule-srp-api-') as temporary:
        root = Path(temporary)
        port, http, peer = free_ports(3, peer_index=2)
        sections = {'AmuleApi': {'Enabled': 1, 'Path': api_binary,
                                'BindAddress': '127.0.0.1', 'HttpPort': http}}
        write_amule_conf(root, port, Port=peer, UDPEnable=0, sections=sections)
        # The wrong configured password proves the child uses its token instead of falling back.
        (root / 'amuleapi.conf').write_text(
            '[Server]\nBindAddress=127.0.0.1\nPort=' + str(http) + '\n'
            '[EC]\nHost=127.0.0.1\nPort=' + str(port) + '\nPasswordMD5=' +
            hashlib.md5(b'wrong-password').hexdigest() +
            '\nEncryption=0\n')
        (root / 'amuleapi.conf').chmod(0o600)
        daemon, ec = start_daemon(daemon_binary, root, (port, peer), console='console')
        try:
            ec.sock.close()
            opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
            log_path = root / 'amuleapi.log'
            deadline = time.monotonic() + 30
            while True:
                assert daemon.poll() is None, (root / 'console').read_text()
                try:
                    with opener.open(f'http://127.0.0.1:{http}/api/v1/health', timeout=2) as response:
                        assert response.status == 200
                        json.load(response)
                    break
                except OSError:
                    if log_path.exists() and 'HTTP server failed to start:' in log_path.read_text():
                        raise PortCollision('amuleapi could not bind its HTTP port')
                    assert time.monotonic() < deadline, (root / 'console').read_text()
                    time.sleep(0.05)
            api_log = log_path.read_text()
            assert 'Succeeded!' in api_log, api_log
            assert 'using the ephemeral EC token' in api_log, api_log
            assert not (root / 'amuleapi-ec-token').exists(), 'token not consumed'
            assert '\nECPassword=' not in (root / 'amule.conf').read_text()
            print('PASS: production amuleapi SRP login with the spawned token')
        finally:
            stop_daemon(daemon, check=sys.exc_info()[0] is None)


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(binary).resolve()) for binary in sys.argv[1:]))

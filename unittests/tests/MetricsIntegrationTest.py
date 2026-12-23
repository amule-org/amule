#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Offline metrics HTTP checks, including an EC fixture that stalls the refresher."""
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import threading

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C
# Preflight in the parent before starting fixtures.
from FakeCore import TOKEN, Core, StatsCoreHandler, api_fixture, eventually, request

# A shared-format warning record in the Metrics category.
WARN_METRICS = r'^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}[+-]\d{2}:\d{2} WARN  \[Metrics\] '


def fake_core_checks(binary):
    with tempfile.TemporaryDirectory(prefix='amule-metrics-fake-') as directory:
        check_fake_core(binary, Path(directory))


def check_fake_core(binary, root):
    with Core(('127.0.0.1', 0), StatsCoreHandler) as core:
        core.ops = []
        core.populated = False
        core.fail_opcode = None
        core.hold, core.entered, core.release = threading.Event(), threading.Event(), threading.Event()
        threading.Thread(target=core.serve_forever, daemon=True).start()
        core.hold.set()
        try:
            with api_fixture(binary, root / 'cached', core.server_address[1]) as (base, _):
                code, headers, text = request(base, token=TOKEN)
                assert code == 200 and 'amule_ec_connected 0\n' in text, (code, text)
                assert 'amule_snapshot_timestamp_seconds' not in text, text
                core.hold.clear()
                core.release.set()
                eventually(lambda: 'amule_ec_connected 1\n' in request(base, token=TOKEN)[2])
                text = request(base, token=TOKEN)[2]
                assert 'amule_lifetime_transferred_bytes_total' not in text, text
                assert 'amule_transferred_bytes_total' not in text, text
                assert 'amule_uptime_seconds' not in text, text
                assert 'amule_active_connections' not in text, text
                assert 'amule_cpu_seconds_total' not in text, text
                assert 'amule_resident_memory_bytes' not in text, text
                assert 'daemon_version="metrics-fixture"' in text, text
                assert 'amule_speed_limit_bytes_per_second' not in text, text
                assert 'amule_shared_files' not in text, text
                print('PASS: startup and older-daemon missing values are omitted')

                core.release.clear()
                core.entered.clear()
                core.hold.set()
                assert core.entered.wait(5), 'refresher did not reach the EC barrier'
                before = len(core.ops)
                for _ in range(25):
                    code, headers, text = request(base, '/amule/metrics', TOKEN)
                    assert code == 200 and 'amule_ec_connected 1\n' in text
                assert len(core.ops) == before, (before, len(core.ops))
                core.hold.clear()
                core.release.set()
                print('PASS: 25 scrapes complete while EC is blocked, with zero extra EC requests')

                core.populated = True
                expected = ('amule_active_uploads 1\n',
                            'amule_transferred_bytes_total{direction="upload"} 1234567890123\n',
                            'amule_transferred_bytes_total{direction="download"} 9876543210123\n',
                            'amule_active_connections 7\n', 'amule_uptime_seconds 42\n',
                            'amule_cpu_seconds_total 1.234\n', 'amule_resident_memory_bytes 5000000000\n',
                            'amule_servers 1\n', 'amule_connected_server_users 12345\n')
                # A fixture transition may occur between STAT_REQ and GET_UPDATE.
                # Wait for a complete tick with the new data in both replies.
                def populated_snapshot():
                    text = request(base, token=TOKEN)[2]
                    return text if all(sample in text for sample in expected) else None
                eventually(populated_snapshot)
                core.populated = False
                def cleared_snapshot():
                    text = request(base, token=TOKEN)[2]
                    return ('amule_active_uploads 0\n' in text and 'amule_servers 0\n' in text
                            and all(name not in text for name in ('amule_connected_server_users',
                                    'amule_transferred_bytes_total', 'amule_uptime_seconds',
                                    'amule_cpu_seconds_total', 'amule_resident_memory_bytes')))
                eventually(cleared_snapshot)
                print('PASS: nonzero cached counts and 64-bit session tags; omissions and removals clear values')


                code, headers, body = request(base, token=TOKEN, method='HEAD')
                assert code == 200 and body == '' and int(headers['Content-Length']) > 0
                assert headers['Cache-Control'] == 'no-store' and 'ETag' not in headers
                assert headers['Content-Type'] == 'text/plain; version=0.0.4; charset=utf-8'
                assert request(base, token=TOKEN, headers={'If-None-Match': '*'})[0] == 200
                assert request(base, token=TOKEN, method='POST')[0] == 405
                assert request(base, headers={'authorization': 'bEaReR ' + TOKEN})[0] == 200
                code, headers, _ = request(base)
                assert code == 401 and headers['WWW-Authenticate'] == 'Bearer realm="metrics"'
                login = request(base, '/api/v1/auth/login?include_token=true', method='POST',
                                body={'password': 'adminpass'})
                jwt = json.loads(login[2])['token']
                assert request(base, token=jwt)[0] == 401
                assert request(base, headers={'Cookie': 'amuleapi_token=' + jwt})[0] == 401
                assert request(base, '/api/v1/status', TOKEN)[0] == 401
                code, api_headers, _ = request(base, '/api/v1/status', jwt)
                assert code == 200 and 'ETag' in api_headers
                assert request(base, '/api/v1/status',
                               headers={'Cookie': 'amuleapi_token=' + jwt})[0] == 200
                print('PASS: BasePath, methods, HEAD, cache policy and dedicated bearer authentication')

                for failed_request in ('EC_OP_STAT_REQ', 'EC_OP_GET_UPDATE', 'EC_OP_GET_PREFERENCES'):
                    core.fail_opcode = C[failed_request]
                    def failed_snapshot():
                        text = request(base, token=TOKEN)[2]
                        return text if 'amule_ec_connected 0\n' in text else None
                    failed = eventually(failed_snapshot, seconds=5)
                    assert 'amule_snapshot_timestamp_seconds ' in failed, failed
                    assert 'amule_transfer_rate_bytes_per_second' not in failed, failed
                    assert 'amule_downloads{' not in failed, failed
                    core.fail_opcode = None
                    eventually(lambda: 'amule_ec_connected 1\n' in request(base, token=TOKEN)[2])
                print('PASS: rejected EC refreshes suppress daemon metrics and recover')

                for _ in range(30):
                    request(base, token='bad')
                code, retry_headers, _ = request(base, token=TOKEN)
                assert code == 429 and int(retry_headers['Retry-After']) > 0
                assert request(base, '/api/v1/status', jwt)[0] == 200
                print('PASS: metrics lockout does not lock out JWT clients')
            with api_fixture(binary, root / 'custom-limit', core.server_address[1], threshold=4) as (base, _):
                for _ in range(4):
                    assert request(base, token='bad')[0] == 401
                code, headers, _ = request(base, token=TOKEN)
                assert code == 429 and 0 < int(headers['Retry-After']) <= 25
                assert request(base, '/api/v1/status', 'invalid-jwt')[0] == 401
                print('PASS: configurable metrics limiter retains independent state')
            with api_fixture(binary, root / 'invalid-token', core.server_address[1], token='bad token') as (base, _):
                assert request(base, '/metrics')[0] == 404
                assert request(base, '/api/v1/health')[0] == 200
                diagnostic = (root / 'invalid-token' / 'api.log').read_text()
                assert re.search(WARN_METRICS + r'invalid \[Metrics\]/Token', diagnostic, re.M), diagnostic
                assert 'bad token' not in diagnostic
                print('PASS: malformed optional credential disables metrics without stopping API')
            with api_fixture(binary, root / 'reverse', core.server_address[1]) as (base, _):
                eventually(lambda: 'amule_ec_connected 1\n' in request(base, token=TOKEN)[2])
                for _ in range(30):
                    request(base, '/api/v1/status', 'invalid-jwt')
                assert request(base, '/api/v1/status', 'invalid-jwt')[0] == 429
                assert request(base, token=TOKEN)[0] == 200
                print('PASS: JWT lockout does not lock out metrics clients')
            with api_fixture(binary, root / 'disabled', core.server_address[1], enabled=False) as (base, _):
                assert request(base, '/')[2] == 'fixture SPA'
                assert request(base, '/metrics')[0] == 404
                assert request(base, '/amule/metrics')[0] == 404
                print('PASS: disabled metrics stays 404 with SPA fallback and BasePath')
            with api_fixture(binary, root / 'unconfigured', core.server_address[1], configured=False) as (base, _):
                assert request(base, '/metrics')[0] == 404
                assert request(base, '/amule/metrics', TOKEN)[0] == 404
                assert request(base, '/api/v1/health')[0] == 200
                diagnostic = (root / 'unconfigured' / 'api.log').read_text()
                assert re.search(WARN_METRICS + r'\[Metrics\]/Enabled=1 but \[Metrics\]/Token is empty', diagnostic, re.M), diagnostic
                print('PASS: enabled without a token starts normally, warns and exposes no metrics')
        finally:
            core.release.set()
            core.shutdown()


def real_daemon_checks(daemon, binary):
    with tempfile.TemporaryDirectory(prefix='amule-metrics-') as directory:
        check_real_daemon(daemon, binary, Path(directory))


def check_real_daemon(daemon, binary, root):
    core_dir = root / 'core'
    core_dir.mkdir()
    ec, peer, udp = free_ports(3, udp_indices=(2,), peer_index=1)
    write_amule_conf(core_dir, ec, Port=peer, UDPPort=udp, UDPEnable=0)
    with running_daemon(daemon, core_dir, (ec, peer), env=daemon_env(root),
                        console='core.log', stop_timeout=15) as (_, client):
        client.sock.close()
        with api_fixture(binary, root / 'real-api', ec) as (base, _):
            eventually(lambda: 'amule_ec_connected 1\n' in request(base, token=TOKEN)[2])
            code, _, text = request(base, token=TOKEN)
            for expected in ('amule_lifetime_transferred_bytes_total{direction="upload"}',
                             'amule_lifetime_transferred_bytes_total{direction="download"}',
                             'amule_transferred_bytes_total{direction="upload"} 0\n',
                             'amule_transferred_bytes_total{direction="download"} 0\n',
                             'amule_active_connections 0\n', 'amule_uptime_seconds ',
                             'amule_active_uploads 0\n', 'amule_servers 0\n',
                             'daemon_version="',
                             'amule_speed_limit_bytes_per_second{direction="upload"}',
                             'amule_shared_files 0\n', 'amule_banned_clients 0\n',
                             'amule_network_connected{network="ed2k"} 0\n',
                             'amule_network_connected{network="kad"} 0\n'):
                assert expected in text, (expected, text)
            samples = dict(line.rsplit(' ', 1) for line in text.splitlines() if not line.startswith('#'))
            assert float(samples['amule_cpu_seconds_total']) > 0, text
            assert int(samples['amule_resident_memory_bytes']) > 0, text
            assert 'amule_kad_network_users' not in text
            assert 'amule_ed2k_network_users' not in text
            promtool = shutil.which('promtool')
            if promtool:
                subprocess.run([promtool, 'check', 'metrics', '--lint=none', '--extended'], input=text,
                               text=True, check=True, capture_output=True)
                lint = subprocess.run([promtool, 'check', 'metrics'], input=text,
                                      text=True, capture_output=True)
                assert lint.returncode == 0, (lint.returncode, lint.stdout, lint.stderr)
                print('PASS: promtool parses and lints real-daemon output cleanly')
            else:
                print('LIMITATION: promtool unavailable; exposition validator not run')
            print('PASS: existing real-daemon EC statistics without joining public networks')


if __name__ == '__main__':
    amuled, amuleapi = (str(Path(argument).resolve()) for argument in sys.argv[1:3])
    retry_port_collisions(fake_core_checks, amuleapi)
    retry_port_collisions(real_daemon_checks, amuled, amuleapi)

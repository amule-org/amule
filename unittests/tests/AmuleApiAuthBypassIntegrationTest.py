#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise passwordless requests against an isolated, offline amuled and amuleapi."""
from http.client import HTTPConnection
import json
from pathlib import Path
import sys
import tempfile

from AmuleApiClient import configure_amuleapi, http, running_amuleapi
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-bypass-') as directory:
        root = Path(directory)
        core, web = root / 'core', root / 'web'
        core.mkdir()
        web.mkdir()
        ec, port, peer, udp = free_ports(4, udp_indices=(3,), peer_index=2)
        env = daemon_env(root)
        write_amule_conf(core, ec, Port=peer, UDPEnable=1, UDPPort=udp)

        def request(path, status, method='GET', headers=None):
            conn = HTTPConnection('127.0.0.1', port, timeout=10)
            try:
                conn.request(method, '/api/v1' + path, headers=headers or {})
                response = conn.getresponse()
                assert response.status == status, (path, response.status, status)
                assert not response.getheader('Set-Cookie')
                if status == 200:
                    assert 'no-store' in response.getheader('Cache-Control', ''), path
                if method != 'HEAD' and status == 200:
                    return json.load(response)
            finally:
                conn.close()

        with running_daemon(daemon, core, (ec, peer, udp), env=env), (root / 'api.log').open('w') as log:
            configure_amuleapi(api, web, env, log, guest='guestpass')
            config = web / 'amuleapi.conf'
            defaults = config.read_text()
            # Each connection comes from 127.0.0.1, including the IPv6-only case.
            cases = [
                (0, '*', False, None),
                (1, '', False, None),
                (1, '192.0.2.0/24', False, 'listed clients'),
                (1, '127.0.0.0/8', True, 'listed clients'),
                (1, '::/0', False, 'ALL IPv6 clients'),
                (1, '0.0.0.0/0', True, 'ALL IPv4 clients'),
                (1, '0.0.0.0/0, ::/0', True, 'ALL IPv4 and IPv6 clients'),
                (1, '*', True, 'ALL IPv4 and IPv6 clients'),
            ]
            for index, (enabled, peers, allowed, scope) in enumerate(cases):
                log.seek(0)
                log.truncate()
                config.write_text(defaults.replace('AuthBypassEnabled=0', f'AuthBypassEnabled={enabled}')
                                  .replace('AuthBypassHost=', 'AuthBypassHost=web.example:4443')
                                  .replace('AuthBypassAllowlist=', f'AuthBypassAllowlist={peers}'))
                with running_amuleapi(api, web, ec, port, env, log, password=None) as (_, base, _):
                    output = Path(log.name).read_text(errors='replace')
                    if scope:
                        assert f'AuthBypassAllowlist grants {scope} passwordless admin access' in output, output
                    else:
                        assert 'AuthBypassAllowlist grants' not in output, output
                    if not allowed:
                        request('/status', 401, headers={'X-Forwarded-For': '192.0.2.1',
                                                         'Forwarded': 'for=192.0.2.1'})
                        request('/auth/session', 401)
                        request('/events', 401, 'HEAD')
                        continue
                    session = request('/auth/session?include_token=true', 200)
                    assert session['role'] == 'admin' and session['auth_bypassed'] is True
                    assert session['session_id'] is None and session['expires_at'] is None
                    assert 'token' not in session
                    request('/status', 200)
                    request('/auth/passwords', 200)
                    request('/events', 200, 'HEAD')
                    request('/status', 401, headers={'Authorization': 'Bearer invalid'})
                    request('/status', 200, headers={'Host': 'web.example:4443',
                                                     'Origin': 'https://web.example:4443'})
                    request('/status', 401, headers={'Host': 'unexpected.example'})
                    request('/status', 401, headers={'Origin': 'https://other.example'})
                    request('/events', 401, 'HEAD', {'Sec-Fetch-Site': 'cross-site'})
                    request('/auth/passwords', 403, 'PATCH', {'Origin': 'https://other.example'})
                    status, _ = http(base, '/categories', method='POST', body={'name': f'bypass-{index}'})
                    assert status == 202, status
                    status, login = http(base, '/auth/login?include_token=true', method='POST',
                                         body={'password': 'guestpass'})
                    assert status == 200
                    request('/auth/passwords', 403, headers={'Authorization': 'Bearer ' + login['token']})
                    request('/auth/passwords', 403, headers={'Cookie': 'amuleapi_token=' + login['token']})


if __name__ == '__main__':
    retry_port_collisions(run, *sys.argv[1:])

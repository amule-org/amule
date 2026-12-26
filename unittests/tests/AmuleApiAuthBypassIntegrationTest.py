#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise address sessions against an isolated, offline amuled and amuleapi."""
from base64 import urlsafe_b64encode
import hmac
from http.client import HTTPConnection
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from AmuleApiClient import configure_amuleapi, http, running_amuleapi
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon


def address_cookie(web, issued, expires):
    """Sign a short-lived test session with the temporary daemon's own key."""
    def encode(data):
        return urlsafe_b64encode(data).rstrip(b'=')

    key = bytes.fromhex((web / 'amuleapi-jwt-secret').read_text())
    claims = {'role': 'admin', 'address_session': True, 'jti': 'expiry-test',
              'iat': issued, 'exp': expires}
    payload = encode(b'{"alg":"HS256","typ":"JWT"}') + b'.' + encode(json.dumps(claims).encode())
    token = payload + b'.' + encode(hmac.digest(key, payload, 'sha256'))
    return {'Cookie': 'amuleapi_token=' + token.decode('ascii')}


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-bypass-') as directory:
        root = Path(directory)
        core, web = root / 'core', root / 'web'
        core.mkdir()
        web.mkdir()
        ec, port, peer, udp = free_ports(4, udp_indices=(3,), peer_index=2)
        env = daemon_env(root)
        write_amule_conf(core, ec, Port=peer, UDPEnable=1, UDPPort=udp)

        def request(path, status, method='GET', headers=None, *, source='127.0.0.1', new_cookie=False):
            conn = HTTPConnection('127.0.0.1', port, timeout=10, source_address=(source, 0))
            try:
                if method == 'HEAD':
                    headers = {**(headers or {}), 'Connection': 'close'}
                conn.request(method, '/api/v1' + path, headers=headers or {})
                response = conn.getresponse()
                assert response.status == status, (path, tuple(headers or ()), response.status, status)
                cookie = response.getheader('Set-Cookie')
                assert bool(cookie) == new_cookie, path
                if path.startswith('/auth/session') and status == 200:
                    assert 'no-store' in response.getheader('Cache-Control', '')
                if new_cookie:
                    assert 'HttpOnly' in cookie and 'SameSite=Strict' in cookie
                if method == 'HEAD':
                    # HTTPResponse.read() always returns empty for HEAD. Check
                    # for EOF immediately after the headers on the wire.
                    assert response.fp.read(1) == b'', f'HEAD {path} returned a body'
                    return
                if status != 200:
                    return
                data = json.load(response)
                if path.startswith('/auth/session'):
                    assert 'address_session' not in data
                if new_cookie:
                    assert data['role'] == 'admin' and data['allowlisted'] is True
                    assert data['session_id'] and data['expires_at'] > time.time()
                    assert data['user'] is None and data['logout_url'] is None
                    if 'token' in data:
                        assert cookie.startswith('amuleapi_token=' + data['token'] + ';')
                return data
            finally:
                conn.close()

        with running_daemon(daemon, core, (ec, peer, udp), env=env), (root / 'api.log').open('w') as log:
            configure_amuleapi(api, web, env, log, guest='guestpass')
            config = web / 'amuleapi.conf'
            defaults = config.read_text()

            def start(enabled, peers):
                log.seek(0)
                log.truncate()
                config.write_text(defaults.replace('AuthBypassEnabled=0', f'AuthBypassEnabled={enabled}')
                                  .replace('AuthBypassHost=', 'AuthBypassHost=Web.Example:4443')
                                  .replace('AuthBypassAllowlist=', f'AuthBypassAllowlist={peers}'))
                return running_amuleapi(api, web, ec, port, env, log, password=None)

            for enabled, peers, allowed, scope in [
                (0, '127.0.0.1', False, None),
                (1, '', False, None),
                (1, '192.0.2.0/24', False, 'configured IP addresses and subnets'),
                (1, '127.0.0.0/8', True, 'configured IP addresses and subnets'),
                (1, '::/0', False, 'all IPv6 addresses'),
                (1, '0.0.0.0/0', True, 'all IPv4 addresses'),
                (1, '0.0.0.0/0, ::/0', True, 'all IPv4 and IPv6 addresses'),
                (1, '0.0.0.0/0, fd00::/8', True,
                 'all IPv4 addresses and configured IPv6 addresses and subnets'),
                (1, '192.0.2.0/24, ::/0', False,
                 'all IPv6 addresses and configured IPv4 addresses and subnets'),
            ]:
                with start(enabled, peers):
                    output = Path(log.name).read_text(errors='replace')
                    warnings = [line for line in output.splitlines() if 'AuthBypassAllowlist' in line]
                    if scope:
                        expected = (f'[Auth] AuthBypassAllowlist enables passwordless admin sign-in for {scope}. '
                                    'Clients behind a listed proxy may inherit this access.')
                        assert len(warnings) == 1 and warnings[0].endswith(expected), output
                    else:
                        assert not warnings, output
                    request('/status', 401)
                    request('/events', 401, 'HEAD')
                    if allowed:
                        session = request('/auth/session', 200, new_cookie=True)
                        assert 'token' not in session
                    else:
                        request('/auth/session', 401, headers={'X-Forwarded-For': '192.0.2.1',
                                                              'Forwarded': 'for=192.0.2.1'})

            # Both cookies postdate the credentials. Only their expiry differs.
            now = int(time.time())
            os.utime(web / 'amuleapi-passwords', (now - 180, now - 180))
            with start(1, '127.0.0.1') as (_, base, _):
                request('/auth/session', 200, 'HEAD', new_cookie=True)
                valid = address_cookie(web, now - 120, now + 60)
                expired = address_cookie(web, now - 120, now - 60)
                current = request('/auth/session', 200, headers=valid)
                assert current['session_id'] == 'expiry-test' and current['allowlisted'] is True
                request('/status', 401, headers=expired)
                renewed = request('/auth/session', 200, headers=expired, new_cookie=True)
                assert renewed['session_id'] != current['session_id']

                request('/auth/session', 401, headers={'Host': 'unexpected.example'})
                request('/auth/session', 401, headers={'Origin': 'https://other.example'})
                request('/auth/session', 401, headers={'Sec-Fetch-Site': 'cross-site'})
                session = request('/auth/session?include_token=true', 200, new_cookie=True,
                                  headers={'Host': 'web.example:4443', 'Origin': 'https://web.example:4443',
                                           'Cookie': 'amuleapi_token=invalid'})
                bearer = {'Authorization': 'Bearer ' + session['token']}
                cookie = {'Cookie': 'amuleapi_token=' + session['token']}
                current = request('/auth/session', 200, headers=cookie)
                assert current['allowlisted'] and current['session_id'] == session['session_id']
                request('/status', 200, headers=bearer)
                request('/auth/passwords', 200, headers=cookie)
                request('/events', 200, 'HEAD', cookie)

                # A proxy on loopback must not grant or use an address session.
                # Any one header is enough, even with mixed case or an empty value.
                for name, value in (
                    ('Forwarded', 'for=127.0.0.1'),
                    ('Via', '1.1 proxy'),
                    ('X-Forwarded-For', '127.0.0.1'),
                    ('X-Forwarded-Host', 'localhost'),
                    ('X-Forwarded-Proto', 'https'),
                    ('X-Forwarded-Port', '443'),
                    ('X-Real-IP', '127.0.0.1'),
                    ('x-FoRwArDeD-hOsT', ''),
                ):
                    forwarded = {name: value}
                    request('/auth/session?include_token=true', 401, headers=forwarded)
                    request('/auth/session', 401, headers={**cookie, **forwarded})
                    request('/status', 401, headers={**bearer, **forwarded})
                    request('/auth/logout', 401, 'POST', {**cookie, **forwarded})
                    # A refused logout must not revoke the direct client's token.
                    request('/status', 200, headers=bearer)
                request('/events', 401, 'HEAD', dict(bearer, Via='1.1 proxy'))

                request('/status', 401, headers={'Authorization': 'Bearer invalid'})
                # A rejected cookie cannot start a new session on other routes.
                request('/status', 401, headers={'Cookie': 'amuleapi_token=invalid'})
                request('/auth/passwords', 403, 'PATCH', dict(cookie, Origin='https://other.example'))
                status, _ = http(base, '/categories', session['token'], 'POST', {'name': 'address'})
                assert status == 202, status

                status, guest = http(base, '/auth/login?include_token=true', method='POST',
                                     body={'password': 'guestpass'})
                assert status == 200 and guest['allowlisted'] is False
                for headers in ({'Authorization': 'Bearer ' + guest['token']},
                                {'Cookie': 'amuleapi_token=' + guest['token']},
                                {'Cookie': 'amuleapi_token=' + guest['token'], 'X-Forwarded-Host': 'localhost'}):
                    current = request('/auth/session', 200, headers=headers)
                    assert current['role'] == 'guest' and current['allowlisted'] is False
                    request('/auth/passwords', 403, headers=headers)

                # Logging out revokes this token. Only the session endpoint can
                # sign the still-listed peer back in.
                status, _ = http(base, '/auth/logout', session['token'], 'POST')
                assert status == 204
                request('/status', 401, headers=bearer)
                revoked = session
                session = request('/auth/session?include_token=true', 200, headers=cookie, new_cookie=True)
                assert session['session_id'] != revoked['session_id']
                cookie = {'Cookie': 'amuleapi_token=' + session['token']}

                # A second client changes the password after the first session's
                # issue time. The credential file's timestamp has second precision.
                other = request('/auth/session?include_token=true', 200, new_cookie=True)
                time.sleep(1.1)
                status, changed = http(base, '/auth/passwords?include_token=true', other['token'], 'PATCH',
                                       {'current_password': 'adminpass', 'admin_password': 'newpass'})
                assert status == 200 and changed['allowlisted'] is True
                replacement = {'Authorization': 'Bearer ' + changed['token']}
                request('/status', 200, headers=replacement)
                request('/status', 401, headers=cookie)
                renewed = request('/auth/session', 200, headers=cookie, new_cookie=True)
                assert renewed['session_id'] != session['session_id']

                # Linux routes the whole 127/8 to loopback without extra aliases.
                if sys.platform.startswith('linux'):
                    request('/status', 401, headers=replacement, source='127.0.0.2')
                    request('/events', 401, 'HEAD', replacement, source='127.0.0.2')
                    request('/auth/session', 401, headers=replacement, source='127.0.0.2')

                status, login = http(base, '/auth/login?include_token=true', method='POST',
                                     body={'password': 'newpass'})
                assert status == 200 and login['allowlisted'] is False

            # Same signing key and credentials. Only the allowed network changed.
            with start(1, '192.0.2.0/24'):
                request('/status', 401, headers=replacement)
                request('/auth/session', 401, headers=replacement)
                request('/status', 200, headers={'Authorization': 'Bearer ' + login['token']})


if __name__ == '__main__':
    retry_port_collisions(run, *sys.argv[1:])

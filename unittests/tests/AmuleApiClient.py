# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Configure, start and call the amuleapi that fronts a fixture amuled."""
from contextlib import contextmanager
import json
from pathlib import Path
import subprocess
import time
import urllib.error
import urllib.request

from DaemonConfig import EC_PASSWORD
from DaemonRunner import PortCollision, stop_daemon


# Loopback calls must not go through a proxy set in the caller's environment.
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def http(base, path, token=None, method='GET', body=None):
    headers = {'Content-Type': 'application/json'}
    if token:
        headers['Authorization'] = 'Bearer ' + token
    request = urllib.request.Request(base + path,
        None if body is None else json.dumps(body).encode(), headers, method=method)
    try:
        response = opener.open(request, timeout=10)
    except urllib.error.HTTPError as error:
        response = error
    with response:
        data = response.read()
        return response.status, json.loads(data) if data else None


def configure_amuleapi(api, config_dir, env, log, *, admin='adminpass', guest=None):
    """Set amuleapi's role passwords, and its EC password to the fixture core's."""
    command = [str(api), f'--config-dir={config_dir}']
    for role, password in (('admin', admin), ('guest', guest)):
        if password is not None:
            subprocess.run(command + [f'--set-{role}-pass-stdin'], input=(password + '\n').encode(),
                           env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=20)
    subprocess.run(command + ['--set-ec-pass-stdin'], input=(EC_PASSWORD + '\n').encode(),
                   env=env, check=True, stdout=log, stderr=subprocess.STDOUT, timeout=20)


def start_amuleapi(api, config_dir, ec_port, http_port, env, log):
    return subprocess.Popen([str(api), f'--config-dir={config_dir}', '--host=127.0.0.1',
                             f'--port={ec_port}', f'--http-port={http_port}'],
                            env=env, stdout=log, stderr=subprocess.STDOUT)


def wait_amuleapi(proc, base, log_path, *, password='adminpass', timeout=60):
    """Wait until amuleapi reaches the core over EC, then log in; returns the token."""
    # Only trust /health once this amuleapi says it owns the port, not whoever took it.
    listening = 'listening on ' + base.rsplit('/api/', 1)[0] + '/'
    deadline = time.monotonic() + timeout
    while True:
        text = Path(log_path).read_text(errors='replace')
        if proc.poll() is not None:
            if 'HTTP server failed to start:' in text:
                raise PortCollision('amuleapi could not bind its HTTP port')
            raise AssertionError(f'amuleapi exited with {proc.returncode}:\n{text[-4000:]}')
        try:
            if listening in text and http(base, '/health')[1].get('ec_connected'):
                break
        except OSError:
            pass
        assert time.monotonic() < deadline, f'amuleapi did not reach the core:\n{text[-4000:]}'
        time.sleep(0.1)
    if password is None:
        return None
    status, body = http(base, '/auth/login?include_token=true', method='POST',
                        body={'password': password})
    assert status == 200, (status, body)
    return body['token']


@contextmanager
def running_amuleapi(api, config_dir, ec_port, http_port, env, log, **wait_kwargs):
    """start_amuleapi and wait_amuleapi as a context that yields (proc, base, token)."""
    base = f'http://127.0.0.1:{http_port}/api/v1'
    proc = start_amuleapi(api, config_dir, ec_port, http_port, env, log)
    failed = True
    try:
        yield proc, base, wait_amuleapi(proc, base, log.name, **wait_kwargs)
        failed = False
    finally:
        stop_daemon(proc, timeout=15, check=not failed)

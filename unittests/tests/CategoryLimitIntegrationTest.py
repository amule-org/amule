#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amuled holds CPreferences::MaxCategories categories and refuses one more.

amule.conf starts one short of the limit, which creating them one by one would take too long
for. The last category is created through amuleapi, the next one is refused with the limit in
the message, and the full table survives a restart.
"""
import argparse
from pathlib import Path
import re
import tempfile

from AmuleApiClient import configure_amuleapi, http, start_amuleapi, wait_amuleapi
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import (DAEMON_ARGS, free_ports, retry_port_collisions, running_daemon,
                          stop_daemon, wait_for)

PREFERENCES_H = Path(__file__).resolve().parents[2] / 'src' / 'Preferences.h'
LIMIT = int(re.search(r'MaxCategories = (\d+);', PREFERENCES_H.read_text()).group(1))


def categories(base, token):
    status, body = http(base, f'/categories?limit={LIMIT + 10}', token)
    assert status == 200, (status, body)
    return body['categories']


def session(daemon, api, root, ports, check):
    """Start amuled and amuleapi on root, then call check(proc, base, token)."""
    ec_port, peer_port, http_port = ports
    env = daemon_env(root)
    api_dir = root / 'api'
    api_dir.mkdir(exist_ok=True)
    log_path = root / 'amuleapi.log'
    base = f'http://127.0.0.1:{http_port}/api/v1'
    with running_daemon(daemon, root, (ec_port, peer_port), args=(*DAEMON_ARGS, '-o'),
                        env=env) as (proc, _), log_path.open('w') as log:
        configure_amuleapi(api, api_dir, env, log)
        web = start_amuleapi(api, api_dir, ec_port, http_port, env, log)
        try:
            token = wait_amuleapi(web, base, str(log_path), timeout=300)
            check(proc, base, token)
        finally:
            stop_daemon(web, timeout=15)


def first(proc, base, token):
    assert len(categories(base, token)) == LIMIT - 1
    status, body = http(base, '/categories', token, 'POST', {'name': 'last'})
    assert status == 202, (status, body)
    wait_for(proc, 'the last category',
             lambda: any(c['name'] == 'last' for c in categories(base, token)), 60)
    listed = categories(base, token)
    assert len(listed) == LIMIT and listed[-1]['index'] == LIMIT - 1, listed[-1]
    print(f'PASS: the {LIMIT}th category, index {LIMIT - 1}, is created')

    status, body = http(base, '/categories', token, 'POST', {'name': 'over'})
    assert status == 400 and body['error']['code'] == 'amuled_rejected', (status, body)
    assert f'Only {LIMIT} categories are supported.' in body['error']['message'], body
    assert len(categories(base, token)) == LIMIT
    print('PASS: one more is refused, and the refusal names the limit')


def second(proc, base, token):
    listed = categories(base, token)
    assert len(listed) == LIMIT and listed[-1]['name'] == 'last', listed[-1]
    print('PASS: the full table survives a restart')


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-category-limit-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        # One short of the limit, the default category counted: too many to create one by one.
        count = LIMIT - 2
        for i in range(1, count + 1):
            (root / 'cats' / f'c{i}').mkdir(parents=True)
        ports = free_ports(3, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, sections=dict(
            General={'Count': count},
            **{f'Cat#{i}': {'Title': f'c{i}', 'Incoming': root / 'cats' / f'c{i}'}
               for i in range(1, count + 1)}))
        (root / 'amule.conf').chmod(0o600)
        # The second start reads the amule.conf the first one saved, last category included.
        session(daemon, api, root, ports, first)
        session(daemon, api, root, ports, second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--amuled', type=Path, required=True)
    parser.add_argument('--amuleapi', type=Path, required=True)
    args = parser.parse_args()
    retry_port_collisions(run, str(args.amuled.resolve()), str(args.amuleapi.resolve()))

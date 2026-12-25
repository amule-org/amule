#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A category index past 255 keeps its value from part.met to EC to the API and back.

amule.conf can hold more categories than EC lets a client create, so it lists 300 here. A
download saved in category 257 must load in 257, not in 1, and keep a category set past 255
through a restart. Links queued in ED2KLinks with a category past 255 must land in it.
amuleapi must accept such an index in its routes and filters, and refuse one
past the category list or past 32 bits. When a category is removed, by amuleapi or by another
EC client, amuleapi must report the new index of every download.
"""
import argparse
from pathlib import Path
import struct
import tempfile

from AmuleApiClient import configure_amuleapi, http, start_amuleapi, wait_amuleapi
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import (DAEMON_ARGS, free_ports, retry_port_collisions, running_daemon,
                          stop_daemon, wait_for)
from ECClient import C, EC, integer
from SharedFiles import part_met

CATEGORIES = 300
SIZE = 1 << 20
SAVED_HASH = bytes(range(16, 32))
ADDED_HASH = bytes(range(32, 48))
ADDED_LINK = f'ed2k://|file|added.bin|{SIZE}|{ADDED_HASH.hex()}|/'
# Two categories past 255 that a byte would turn into 1 and 34.
QUEUED = {bytes(range(48, 64)).hex(): 257, bytes(range(64, 80)).hex(): 290}


def with_category(met, category):
    """met, which has no part hashes, with an FT_CATEGORY tag added."""
    count = struct.unpack_from('<I', met, 23)[0]
    return (met[:23] + struct.pack('<I', count + 1) + met[27:]
            + bytes([0x83, 0x53]) + struct.pack('<I', category))


def wait_category(proc, base, token, file_hash, wanted):
    """Wait for the refresher to report file_hash in category wanted."""
    return wait_for(proc, f'{file_hash} in category {wanted}',
                    lambda: (downloads(base, token).get(file_hash) or {}).get('category_index') == wanted, 30)


def downloads(base, token, query=''):
    status, body = http(base, '/downloads' + query, token)
    assert status == 200, (status, body)
    return {row['hash']: row for row in body['downloads']}


def session(daemon, api, root, check):
    """Start amuled and amuleapi on root, then call check(proc, base, token, root, ec_port)."""
    ec_port, peer_port, http_port = free_ports(3, peer_index=1)
    write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, sections=dict(
        General={'Count': CATEGORIES},
        **{f'Cat#{i}': {'Title': f'c{i}', 'Incoming': root / 'cats' / f'c{i}'}
           for i in range(1, CATEGORIES + 1)}))
    (root / 'amule.conf').chmod(0o600)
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
            token = wait_amuleapi(web, base, str(log_path))
            wait_for(proc, 'the downloads in amuleapi', lambda: SAVED_HASH.hex() in downloads(base, token), 30)
            check(proc, base, token, root, ec_port)
        finally:
            stop_daemon(web, timeout=15)


def first(proc, base, token, root, _ec_port):
    saved = SAVED_HASH.hex()
    assert downloads(base, token)[saved]['category_index'] == 257, downloads(base, token)[saved]
    assert list(downloads(base, token, '?category_index=257')) == [saved]
    status, body = http(base, '/categories/257', token)
    assert status == 200 and body['name'] == 'c257', (status, body)
    print('PASS: a download saved in category 257 loads in 257, and the category is found by its index')

    assert http(base, f'/downloads/{saved}', token, 'PATCH', {'category_index': 280})[0] == 200
    wait_category(proc, base, token, saved, 280)
    status, body = http(base, '/downloads', token, 'POST', {'links': [ADDED_LINK], 'category_index': 290})
    assert status == 202 and body['results'][0]['ok'], (status, body)
    wait_category(proc, base, token, ADDED_HASH.hex(), 290)

    status, body = http(base, f'/downloads/{saved}', token, 'PATCH', {'category_index': CATEGORIES + 1})
    assert status == 400 and body['error']['code'] == 'amuled_rejected', (status, body)
    status, body = http(base, f'/downloads/{saved}', token, 'PATCH', {'category_index': 1 << 32})
    assert status == 400 and body['error']['code'] == 'bad_request', (status, body)
    assert http(base, f'/categories/{1 << 32}', token)[0] == 400
    assert downloads(base, token)[saved]['category_index'] == 280
    print('PASS: amuleapi sets and adds downloads past 255, and refuses an index past the list or 32 bits')

    (root / 'ED2KLinks').write_text(''.join(
        f'ed2k://|file|{h}.bin|{SIZE}|{h}|/:{category}\n' for h, category in QUEUED.items()))
    for file_hash, category in QUEUED.items():
        wait_category(proc, base, token, file_hash, category)
    print('PASS: links queued in ED2KLinks land in their category past 255')


def second(proc, base, token, _root, ec_port):
    rows = wait_for(proc, 'every download',
                    lambda: len(downloads(base, token)) == 2 + len(QUEUED) and downloads(base, token), 30)
    assert rows[SAVED_HASH.hex()]['category_index'] == 280, rows
    assert rows[ADDED_HASH.hex()]['category_index'] == 290, rows
    for file_hash, category in QUEUED.items():
        assert rows[file_hash]['category_index'] == category, rows
    print('PASS: categories past 255 survive a restart')

    indexes = {file_hash: row['category_index'] for file_hash, row in rows.items()}

    def removed(category):
        for file_hash, index in indexes.items():
            indexes[file_hash] = 0 if index == category else index - (index > category)
            wait_category(proc, base, token, file_hash, indexes[file_hash])

    op, tags = EC(ec_port).call(C['EC_OP_DELETE_CATEGORY'], [integer(C['EC_TAG_CATEGORY'], 280)])
    assert op == C['EC_OP_NOOP'], (op, tags)
    removed(280)
    print('PASS: a category removed by another EC client moves its downloads in amuleapi')

    assert http(base, '/categories/257', token, 'DELETE')[0] == 204
    removed(257)
    print('PASS: a category removed by amuleapi moves its downloads once')


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-category-width-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp', 'cats'):
            (root / name).mkdir()
        (root / 'Temp' / '001.part').write_bytes(b'')
        (root / 'Temp' / '001.part.met').write_bytes(
            with_category(part_met(SAVED_HASH, 'saved.bin', SIZE, [(0, SIZE)]), 257))
        session(daemon, api, root, first)
        session(daemon, api, root, second)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--amuled', type=Path, required=True)
    parser.add_argument('--amuleapi', type=Path, required=True)
    args = parser.parse_args()
    retry_port_collisions(run, str(args.amuled.resolve()), str(args.amuleapi.resolve()))

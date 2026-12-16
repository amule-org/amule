#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""POST and DELETE /clients/{ecid}/ban ban and unban a connected peer in a real core.

A peer says hello and shows up in GET /clients. Banning it turns its upload_state into banned, counts one
banned address and makes the core refuse that address. Unbanning undoes all three. Both calls are
repeatable, and unbanning a peer that is not banned changes nothing.

A peer that holds an upload slot loses it when it is banned, so the peer that waits for a slot gets it.
"""
import argparse
import os
from pathlib import Path
import socket
import struct
import tempfile

from AllSearchIntegrationTest import (C, DAEMON_ARGS, configure_amuleapi, free_ports, http,
                                      retry_port_collisions, running_daemon, start_amuleapi,
                                      stop_daemon, wait_amuleapi, wait_for)
from ClientBanLifetimeIntegrationTest import refused
from DaemonConfig import daemon_env, write_amule_conf
from DownloadDisplayRatesIntegrationTest import hello
from ShareWatcherMoveIntegrationTest import wait_shared
from UploadSlotScopeIntegrationTest import OP_ACCEPTUPLOADREQ, Peer

ADDRESS = '127.0.0.1'


def banned_count(ec):
    op, tags = ec.call(C['EC_OP_STAT_REQ'])
    assert op == C['EC_OP_STATS'], op
    return tags[C['EC_TAG_STATS_BANNED_COUNT']][0]


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-client-ban-') as directory:
        root = Path(directory)
        ec_port, peer_port, http_port = free_ports(3, peer_index=1)
        (root / 'Incoming').mkdir()
        (root / 'Temp').mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(1 << 20))
        # Below 10 kB/s the daemon offers its minimum of two upload slots.
        write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, FilterLanIPs=0, MaxUpload=5,
                         Address=ADDRESS)
        (root / 'amule.conf').chmod(0o600)
        env = daemon_env(root)
        base = f'http://127.0.0.1:{http_port}/api/v1'
        api_dir = root / 'api'
        api_dir.mkdir()
        log_path = root / 'amuleapi.log'
        with running_daemon(daemon, root, (ec_port, peer_port), args=(*DAEMON_ARGS, '-o'),
                            env=env) as (proc, ec), log_path.open('w') as log:
            configure_amuleapi(api, api_dir, env, log)
            web = start_amuleapi(api, api_dir, ec_port, http_port, env, log)
            try:
                token = wait_amuleapi(web, base, str(log_path))
                with socket.create_connection((ADDRESS, peer_port), timeout=5) as peer:
                    payload = hello(b'ban-target', ADDRESS, peer_port)
                    peer.sendall(bytes([0xe3]) + struct.pack('<I', len(payload) + 1) + b'\x01' + payload)

                    def row():
                        _, body = http(base, '/clients', token)
                        return next((r for r in body['clients'] if r['name'] == 'ban-target'), None)

                    target = wait_for(proc, 'the peer in /clients', row, 30)
                    path, before = f"/clients/{target['ecid']}/ban", target['upload_state']
                    assert before != 'banned' and banned_count(ec) == 0

                    # Not banned: lifting the ban must leave the client as it was.
                    assert http(base, path, token, 'DELETE')[0] == 204
                    assert row()['upload_state'] == before and banned_count(ec) == 0

                    for _ in range(2):
                        assert http(base, path, token, 'POST')[0] == 204
                        assert row()['upload_state'] == 'banned', row()
                        assert banned_count(ec) == 1
                    assert refused(ADDRESS, peer_port), 'a banned address was accepted'

                    for _ in range(2):
                        assert http(base, path, token, 'DELETE')[0] == 204
                        assert row()['upload_state'] != 'banned', row()
                        assert banned_count(ec) == 0
                    assert not refused(ADDRESS, peer_port), 'an unbanned address was refused'

                    status, body = http(base, f"/clients/{target['ecid'] + 1000}/ban", token, 'POST')
                    assert status == 404 and body['error']['code'] == 'not_found', (status, body)
                print('a peer is banned and unbanned through the API, with the count and the refusal following')

                # A ban follows the address, so each peer has its own: banning the one that holds a
                # slot must not refuse the one that waits.
                file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
                peers = []
                try:
                    for name, address in (('slot-holder', '127.0.0.2'), ('slot-other', '127.0.0.3')):
                        peers.append(Peer(address, ADDRESS, peer_port, name, file_hash))
                        assert peers[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), f'{name} got no slot'
                    peers.append(Peer('127.0.0.4', ADDRESS, peer_port, 'slot-waiter', file_hash))
                    assert not peers[-1].wait_for(OP_ACCEPTUPLOADREQ, 4), 'the waiter got a slot of its own'
                    holder = next(r for r in http(base, '/clients', token)[1]['clients']
                                  if r['name'] == 'slot-holder')
                    assert http(base, f"/clients/{holder['ecid']}/ban", token, 'POST')[0] == 204
                    assert peers[-1].wait_for(OP_ACCEPTUPLOADREQ, 10), 'a banned client kept its slot'
                finally:
                    for peer in peers:
                        peer.close()
                print('a client banned while it holds an upload slot gives the slot to the one that waits')
            finally:
                stop_daemon(web, timeout=15)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--amuled', type=Path, required=True)
    parser.add_argument('--amuleapi', type=Path, required=True)
    args = parser.parse_args()
    retry_port_collisions(run, str(args.amuled.resolve()), str(args.amuleapi.resolve()))

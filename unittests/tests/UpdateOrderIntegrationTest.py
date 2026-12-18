#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two GET_UPDATE replies must reach the cache in the order the daemon sent them.

The refresher loop and a POST handler each run a tick. ApplyGate holds the loop between its reply
and its apply, while the POST asks for the next reply. The daemon sends each change only once, so
a reply applied late leaves a removed file and an old name in the cache for good.
"""
import os
from pathlib import Path
import socketserver
import struct
import sys
import tempfile
import threading

from AllSearchIntegrationTest import (C, configure_amuleapi, free_ports, http, integer,
                                      retry_port_collisions, running_amuleapi, string, tag)
from CompletedFileDeleteIntegrationTest import eventually
from DaemonConfig import daemon_env
# Preflight in the parent before starting fixtures.
from ECWire import accept, read_request, send_reply

REMOVED, RENAMED = 7, 8


def shared_file(ecid, name, *extra):
    return tag(C['EC_TAG_KNOWNFILE'], struct.pack('!I', ecid), 4,
               [string(C['EC_TAG_PARTFILE_NAME'], name), *extra])


def new_file(ecid, name):
    return shared_file(ecid, name, tag(C['EC_TAG_PARTFILE_HASH'], bytes([ecid]) * 16, 9),
                       integer(C['EC_TAG_PARTFILE_SIZE_FULL'], 3))


class CoreHandler(socketserver.BaseRequestHandler):
    """A daemon that sends each queued update once, as the differential stream does."""

    def handle(self):
        try:
            peer = accept(self.request, server_version=b'update-order-fixture')
            while True:
                op = read_request(peer)[0]
                tags = []
                if op == C['EC_OP_GET_UPDATE']:
                    self.server.polls += 1
                    if self.server.updates:
                        tags = self.server.updates.pop(0)
                        # Only the loop runs now, and it waits for this reply.
                        if self.server.gate:
                            self.server.gate.touch()
                            self.server.gate = None
                send_reply(peer, C['EC_OP_NOOP'], tags)
        except (EOFError, OSError):
            pass


class Core(socketserver.ThreadingTCPServer):
    daemon_threads = True


def run(binary, shim):
    with tempfile.TemporaryDirectory(prefix='amule-update-order-') as directory, \
            Core(('127.0.0.1', 0), CoreHandler) as core:
        root = Path(directory)
        gate, held = root / 'gate', root / 'gate.held'
        core.polls, core.updates, core.gate = 0, [], None
        threading.Thread(target=core.serve_forever, daemon=True).start()
        preload = ':'.join(filter(None, [os.environ.get('AMULE_TEST_PRELOAD_RUNTIME'), shim]))
        env = daemon_env(root, LD_PRELOAD=preload, AMULE_TEST_APPLY_GATE=str(gate))
        with (root / 'api.log').open('w') as log:
            configure_amuleapi(binary, root, env, log)
            with running_amuleapi(binary, root, core.server_address[1], free_ports(1)[0],
                                  env, log) as (_, base, token):
                core.gate = gate
                core.updates = [
                    [new_file(REMOVED, 'removed'), new_file(RENAMED, 'old name')],
                    [integer(C['EC_TAG_FILE_REMOVED'], REMOVED), shared_file(RENAMED, 'new name')]]
                eventually(held.exists)
                assert len(core.updates) == 1, 'the gate held the wrong tick'

                status = []
                post = threading.Thread(
                    target=lambda: status.append(http(base, '/shared_reload', token, 'POST')[0]))
                post.start()
                # Out of order, the POST ends while the loop is held; in order, it waits for it.
                post.join(2)
                held.unlink()
                post.join()
                assert status == [202], status

                polls = core.polls
                eventually(lambda: core.polls >= polls + 2)
                names = sorted(row['name'] for row in http(base, '/shared', token)[1]['shared'])
                assert names == ['new name'], f'an older reply was applied last: {names}'
        core.shutdown()
    print('PASS: an update is applied before the next one is asked for')


if __name__ == '__main__':
    retry_port_collisions(lambda: run(str(Path(sys.argv[1]).resolve()),
                                      str(Path(sys.argv[2]).resolve())))

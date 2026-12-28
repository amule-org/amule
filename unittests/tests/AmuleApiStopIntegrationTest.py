#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Stop amuleapi during a request: its EC connection stays open until the core has answered."""
import json
from pathlib import Path
import signal
import socketserver
import sys
import tempfile
import threading
import time

from DaemonRunner import retry_port_collisions
from ECClient import C, tag
from ECWire import accept, read_request, send_reply
from FakeCore import Core, api_fixture, eventually, request


class CoreHandler(socketserver.BaseRequestHandler):
    def handle(self):
        core = self.server
        try:
            peer = accept(self.request, server_version=b'stop-fixture')
            while True:
                op = read_request(peer)[0]
                if op == C['EC_OP_GET_STATSTREE']:
                    core.asked.set()
                    core.answer.wait(30)
                    if core.stops:
                        return
                if op == C['EC_OP_STAT_REQ']:
                    send_reply(peer, C['EC_OP_STATS'], [])
                elif op == C['EC_OP_GET_UPDATE']:
                    send_reply(peer, C['EC_OP_NOOP'], [tag(C['EC_TAG_CLIENT']), tag(C['EC_TAG_SERVER'])])
                else:
                    send_reply(peer, C['EC_OP_NOOP'], [])
        except (EOFError, OSError) as error:
            core.ended = type(error).__name__


def ask(base, token):
    try:
        request(base, '/api/v1/stats/tree', token)
    except OSError:
        pass  # the HTTP server stops without an answer


def run(binary, core_stops):
    with tempfile.TemporaryDirectory(prefix='amule-api-stop-') as directory, \
            Core(('127.0.0.1', 0), CoreHandler) as core:
        core.asked, core.answer, core.ended = threading.Event(), threading.Event(), None
        core.stops = core_stops
        threading.Thread(target=core.serve_forever, daemon=True).start()
        with api_fixture(binary, Path(directory) / 'api', core.server_address[1]) as (base, proc):
            code, _, text = request(base, '/api/v1/auth/login?include_token=true', method='POST',
                                    body={'password': 'adminpass'})
            assert code == 200, text
            threading.Thread(target=ask, args=(base, json.loads(text)['token']), daemon=True).start()
            assert core.asked.wait(20), 'the request did not reach the core'
            proc.send_signal(signal.SIGTERM)
            time.sleep(1)  # the main thread has left its loop
            core.answer.set()
            assert proc.wait(20) == 0, proc.returncode
            if core_stops:
                print('PASS: a core that stops too does not turn the stop into a failure')
                return
            eventually(lambda: core.ended, 5)
            # A reset means that the answer met a closed socket.
            assert core.ended == 'EOFError', core.ended
            print('PASS: amuleapi read the answer before it closed the EC connection')


if __name__ == '__main__':
    if sys.platform == 'win32':
        print('SKIP: SIGTERM ends a Windows process at once')
        sys.exit(77)
    for stops in (False, True):
        retry_port_collisions(run, sys.argv[1], stops)

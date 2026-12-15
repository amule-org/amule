#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""client_upload_ended must follow the real refresher: channel routing, order, payload, resume."""
import json
import os
from pathlib import Path
import shutil
import socketserver
import struct
import subprocess
import sys
import tempfile
import threading
import time

if shutil.which('curl') is None:
    print('SKIP: upload end integration requires curl')
    sys.exit(77)

from AllSearchIntegrationTest import C, integer, string, tag
from ECWire import accept, read_request, send_reply
from MetricsIntegrationTest import api_fixture, eventually, request
from StatusEventsIntegrationTest import Events

UPLOADING, QUEUED = 0, 1
PEER_HASH = bytes(range(16))


def client_row(ecid, state, session):
    return tag(C['EC_TAG_CLIENT'], struct.pack('!I', ecid), 4, [
        string(C['EC_TAG_CLIENT_NAME'], 'peer-%d' % ecid),
        tag(C['EC_TAG_CLIENT_HASH'], PEER_HASH, 9),
        integer(C['EC_TAG_CLIENT_USER_IP'], 0x0A000005),
        tag(C['EC_TAG_CLIENT_USER_PORT'], struct.pack('!H', 4662), 3),
        tag(C['EC_TAG_CLIENT_UPLOAD_STATE'], bytes([state]), 2),
        tag(C['EC_TAG_CLIENT_UPLOAD_SESSION'], struct.pack('!Q', session), 5)])


class CoreHandler(socketserver.BaseRequestHandler):
    """A daemon that answers every refresh with the clients the test has set."""

    def handle(self):
        try:
            peer = accept(self.request, server_version=b'upload-end-fixture')
            while True:
                op = read_request(peer)[0]
                self.server.ops.append(op)
                reply, tags = C['EC_OP_NOOP'], []
                if op == C['EC_OP_STAT_REQ']:
                    reply = C['EC_OP_STATS']
                if op == C['EC_OP_GET_UPDATE']:
                    tags = [tag(C['EC_TAG_CLIENT'], children=[
                        client_row(ecid, state, session)
                        for ecid, (state, session) in sorted(self.server.clients.items())]),
                        tag(C['EC_TAG_SERVER'])]
                send_reply(peer, reply, tags)
        except (EOFError, OSError):
            pass


class Core(socketserver.ThreadingTCPServer):
    daemon_threads = True


class Stream(Events):
    """An SSE stream restricted to some channels; the reading helpers are Events'."""

    def __init__(self, base, token, channels=None):
        query = '?channels=' + channels if channels else ''
        self.proc = subprocess.Popen([
            'curl', '--silent', '--show-error', '--no-buffer', '--noproxy', '*',
            '-H', 'Authorization: Bearer ' + token,
            '-H', 'Last-Event-ID: 0', base + '/api/v1/events' + query],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.pending = b''
        self.seen = []

    def names(self):
        return [name for name, _ in self.seen]

    def payloads(self, event, cursor=0):
        return [json.loads(data) for name, data in self.seen[cursor:] if name == event]


def login(base):
    code, _, text = request(base, '/api/v1/auth/login?include_token=true', method='POST',
                            body={'password': 'adminpass'})
    assert code == 200, text
    return json.loads(text)['token']


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-upload-ended-') as directory, \
            Core(('127.0.0.1', 0), CoreHandler) as core:
        core.ops = []
        core.clients = {7: (UPLOADING, 5000)}
        threading.Thread(target=core.serve_forever, daemon=True).start()
        with api_fixture(binary, Path(directory) / 'api', core.server_address[1]) as (base, _):
            token, all_token, clients_token, status_token = (login(base) for _ in range(4))
            streams = [Stream(base, all_token), Stream(base, clients_token, 'clients'),
                       Stream(base, status_token, 'status')]
            everything, clients_only, status_only = streams
            try:
                everything.wait(lambda seen: any(name == 'client_added' for name, _ in seen))
                for stream in streams:
                    stream.collect(1.5)
                assert not any('upload_ended' in name for stream in streams for name in stream.names()), \
                    [stream.names() for stream in streams]
                print('PASS: a client that holds its slot ends nothing')

                started_after = int(time.time())
                core.clients = {7: (QUEUED, 5000)}
                everything.wait(lambda seen: any(name == 'client_upload_ended' for name, _ in seen))
                for stream in streams:
                    stream.collect(2.5)
                ended_at_most = int(time.time())
                ended = everything.payloads('client_upload_ended')
                assert len(ended) == 1, everything.seen
                assert len(clients_only.payloads('client_upload_ended')) == 1, clients_only.seen
                assert not any(name == 'client_upload_ended' for name in status_only.names()), status_only.seen
                print('PASS: one event per slot, on the clients channel and not on status')

                event = ended[0]
                assert event['ecid'] == 7 and event['name'] == 'peer-7', event
                assert event['user_hash'] == PEER_HASH.hex() and event['port'] == 4662, event
                assert event['uploaded_bytes_session'] == 5000, event
                assert started_after - 5 <= event['started_at'] <= event['ended_at'] <= ended_at_most, event
                row = next(r for r in json.loads(request(base, '/api/v1/clients', token)[2])['clients']
                           if r['ecid'] == 7)
                for key in ('ecid', 'name', 'user_hash', 'ip', 'ipv6', 'port', 'country_code', 'software',
                            'software_version'):
                    assert event[key] == row[key], (key, event, row)
                print('PASS: the payload carries the client as GET /clients reports it, with the slot bytes and times')

                names = everything.names()
                assert names.index('client_updated') < names.index('client_upload_ended'), names
                print('PASS: client_updated comes before client_upload_ended in the same tick')

                # A client that holds a slot again, then is gone: the row is removed.
                core.clients = {7: (UPLOADING, 100)}
                everything.wait(lambda seen: len([n for n, _ in seen if n == 'client_updated']) >= 2)
                core.clients = {}
                everything.wait(lambda seen: len([n for n, _ in seen if n == 'client_upload_ended']) >= 2)
                assert everything.payloads('client_upload_ended')[1]['uploaded_bytes_session'] == 100
                print('PASS: a client that disconnects while uploading ends its slot')

                # Resume after the idle suspension. The slot is taken again while nobody
                # listens, so the resume tick, not the old start, is when it began.
                core.clients = {7: (UPLOADING, 0)}
                everything.wait(lambda seen: len([n for n, _ in seen if n == 'client_added']) >= 2)
                for stream_token in (all_token, clients_token, status_token):
                    assert request(base, '/api/v1/auth/logout', stream_token, method='POST')[0] == 204
                # Wake the workers so that they find their token revoked and leave.
                core.clients = {7: (UPLOADING, 0), 8: (QUEUED, 0)}
                for stream in streams:
                    stream.wait_closed()
                ticks = core.ops.count(C['EC_OP_STAT_REQ'])
                eventually(lambda: core.ops.count(C['EC_OP_STAT_REQ']) >= ticks + 9, seconds=20)
                # One slot ends and another begins while nobody listens, so the client is uploading again.
                core.clients = {7: (QUEUED, 40), 8: (QUEUED, 0)}
                ticks = core.ops.count(C['EC_OP_STAT_REQ'])
                eventually(lambda: core.ops.count(C['EC_OP_STAT_REQ']) >= ticks + 3)
                core.clients = {7: (UPLOADING, 0), 8: (QUEUED, 0)}
                ticks = core.ops.count(C['EC_OP_STAT_REQ'])
                eventually(lambda: core.ops.count(C['EC_OP_STAT_REQ']) >= ticks + 3)
                before_resume = int(time.time())
                with_token = login(base)
                resumed = Stream(base, with_token)
                streams.append(resumed)
                resumed.wait(lambda seen: any(name == 'resync' for name, _ in seen))
                # The stream replays what the bus still holds; only what follows the resync counts.
                cursor = len(resumed.seen)
                resumed.collect(1.5)
                assert not resumed.payloads('client_upload_ended', cursor), resumed.seen[cursor:]
                core.clients = {7: (QUEUED, 900), 8: (QUEUED, 0)}
                resumed.wait(lambda seen: any(name == 'client_upload_ended' for name, _ in seen[cursor:]))
                event = resumed.payloads('client_upload_ended', cursor)[0]
                assert event['uploaded_bytes_session'] == 900, event
                assert before_resume - 1 <= event['started_at'] <= event['ended_at'], (before_resume, event)
                print('PASS: after an idle suspension the resume tick is the start of a slot already running')
            finally:
                for stream in streams:
                    stream.close()
                core.shutdown()


if __name__ == '__main__':
    run(str(Path(sys.argv[1]).resolve()))

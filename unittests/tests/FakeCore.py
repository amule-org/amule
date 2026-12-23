# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A fake aMule core that amuleapi reaches over EC, and the amuleapi in front of it."""
from contextlib import contextmanager
import json
import socketserver
import struct
import sys
import time
import urllib.error
import urllib.request

from AmuleApiClient import configure_amuleapi, start_amuleapi
from DaemonConfig import daemon_env
from DaemonRunner import PortCollision, free_ports, stop_daemon
from ECClient import C, integer, tag
from ECWire import accept, read_request, send_reply


TOKEN = '0123456789abcdef' * 4
LIMIT_TAG = C['EC_TAG_CORETW_WRITE_BUFFER_LIMIT_MIB']
opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))


def request(base, path='/metrics', token=None, method='GET', body=None, headers=None):
    fields = dict(headers or {})
    if token is not None:
        fields['Authorization'] = 'Bearer ' + token
    if body is not None:
        fields['Content-Type'] = 'application/json'
    req = urllib.request.Request(base + path, headers=fields, method=method,
        data=None if body is None else json.dumps(body).encode())
    try:
        reply = opener.open(req, timeout=5)
    except urllib.error.HTTPError as error:
        reply = error
    with reply:
        return reply.status, reply.headers, reply.read().decode()


def eventually(fn, seconds=30):
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        try:
            value = fn()
            if value:
                return value
        except OSError:
            pass
        time.sleep(.05)
    raise AssertionError('timed out waiting for fixture')


def stop(proc, check=False):
    stop_daemon(proc, timeout=15, check=check)


@contextmanager
def api_fixture(binary, root, ec_port, enabled=True, configured=True, token=TOKEN, threshold=30):
    root.mkdir()
    env = daemon_env(root)
    with (root / 'api.log').open('w') as log:
        configure_amuleapi(binary, root, env, log)
        config = root / 'amuleapi.conf'
        static = root / 'static'
        static.mkdir()
        (static / 'index.html').write_text('fixture SPA')
        text = config.read_text().replace('FailureWindowSeconds=60\nFailureThreshold=30\nLockoutSeconds=300\n', '')
        text = text.replace('StaticRoot=', f'StaticRoot={static}', 1)
        text = text.replace('BasePath=', 'BasePath=/amule', 1)
        # Explicit opt-in; omission must retain the default-off behavior.
        metrics = '[Metrics]\n' + ('Enabled=1\n' if enabled else '')
        metrics += f'FailureThreshold={threshold}\nFailureWindowSeconds=60\nLockoutSeconds=25\n'
        text = text.replace('[Metrics]\nEnabled=0\nToken=',
                            metrics + 'Token=' + (token if configured else ''))
        config.write_text(text)
        port = free_ports(1)[0]
        base = f'http://127.0.0.1:{port}'
        proc = start_amuleapi(binary, root, ec_port, port, env, log)
        try:
            # Not wait_amuleapi: the fake core may hold EC, so wait for HTTP only.
            def listening():
                if proc.poll() is not None:
                    text = (root / 'api.log').read_text()
                    if 'HTTP server failed to start:' in text:
                        raise PortCollision('amuleapi could not bind its HTTP port')
                    raise AssertionError(text)
                return request(base, '/api/v1/health')[0] == 200
            eventually(listening)
            yield base, proc
        except BaseException:
            log.flush()
            print((root / 'api.log').read_text(), file=sys.stderr)
            raise
        finally:
            stop(proc, check=sys.exc_info()[0] is None)


class StatsCoreHandler(socketserver.BaseRequestHandler):
    def handle(self):
        try:
            peer = accept(self.request, server_version=b'metrics-fixture')
            while True:
                op = read_request(peer)[0]
                self.server.ops.append(op)
                if self.server.hold.is_set():
                    self.server.entered.set()
                    if not self.server.release.wait(15):
                        return
                reply, tags = C['EC_OP_NOOP'], []
                if op == C['EC_OP_STAT_REQ']:
                    reply = C['EC_OP_STATS']
                    if self.server.populated:
                        tags = [tag(C['EC_TAG_STATS_SESSION_SENT_BYTES'], struct.pack('!Q', 1234567890123), 5),
                                tag(C['EC_TAG_STATS_SESSION_RECEIVED_BYTES'], struct.pack('!Q', 9876543210123), 5),
                                integer(C['EC_TAG_STATS_ACTIVE_CONNECTIONS'], 7),
                                integer(C['EC_TAG_STATS_UPTIME_SECONDS'], 42),
                                integer(C['EC_TAG_STATS_CPU_MILLISECONDS'], 1234),
                                tag(C['EC_TAG_STATS_RESIDENT_MEMORY_BYTES'], struct.pack('!Q', 5000000000), 5),
                                tag(C['EC_TAG_CONNSTATE'], b'\x01', 2, [
                                    tag(C['EC_TAG_SERVER'], bytes([1, 2, 3, 4]) + struct.pack('!H', 4661), 8)])]
                if op == C['EC_OP_GET_UPDATE']:
                    if self.server.populated:
                        tags = [tag(C['EC_TAG_CLIENT'], children=[
                            tag(C['EC_TAG_CLIENT'], struct.pack('!I', 1), 4,
                                [tag(C['EC_TAG_CLIENT_UPLOAD_STATE'], b'\x00', 2)]),
                            tag(C['EC_TAG_CLIENT'], struct.pack('!I', 2), 4,
                                [tag(C['EC_TAG_CLIENT_UPLOAD_STATE'], b'\x01', 2)])]),
                            tag(C['EC_TAG_SERVER'], children=[
                                tag(C['EC_TAG_SERVER'], struct.pack('!I', 1), 4, [
                                    integer(C['EC_TAG_SERVER_IP'], 0x04030201),
                                    tag(C['EC_TAG_SERVER_PORT'], struct.pack('!H', 4661), 3),
                                    integer(C['EC_TAG_SERVER_USERS'], 12345)])])]
                    else:
                        tags = [tag(C['EC_TAG_CLIENT']), tag(C['EC_TAG_SERVER'])]
                if op == self.server.fail_opcode:
                    reply = C['EC_OP_FAILED']
                send_reply(peer, reply, tags)
        except (EOFError, OSError):
            pass


class PreferencesCoreHandler(socketserver.BaseRequestHandler):
    def handle(self):
        try:
            self.request = accept(self.request)
            while True:
                body = read_request(self.request)
                op = body[0]
                reply, tags = C['EC_OP_NOOP'], []
                if op == C['EC_OP_GET_PREFERENCES']:
                    fields = [integer(C['EC_TAG_CORETW_MAX_CONN_PER_FIVE'], self.server.connections)]
                    if self.server.supported:
                        fields.append(integer(LIMIT_TAG, self.server.limit))
                    reply = C['EC_OP_SET_PREFERENCES']
                    tags = [tag(C['EC_TAG_PREFS_CORETWEAKS'], children=fields)]
                elif op == C['EC_OP_SET_PREFERENCES']:
                    self.server.writes.append(body)
                send_reply(self.request, reply, tags)
        except (EOFError, OSError):
            pass


class Core(socketserver.ThreadingTCPServer):
    daemon_threads = True

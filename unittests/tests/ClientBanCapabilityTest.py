#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Check what amuleapi sends to a core for POST and DELETE /clients/{ecid}/ban.

A core that does not echo EC_TAG_CAN_CLIENT_BAN gets no EC_OP_CLIENT_BAN, because an older daemon asserts on
the unknown opcode. A core that does is sent the client's ECID, and its answer decides the status.
"""
from pathlib import Path
import socketserver
import struct
import sys
import tempfile
import threading

from ECWire import accept, read_request, send_reply
from AmulecmdSearchTest import expand_numbers
from AllSearchIntegrationTest import (C, configure_amuleapi, free_ports, http,
                                      parse_tags, retry_port_collisions, start_amuleapi,
                                      stop_daemon, string, tag, wait_amuleapi)
from DaemonConfig import daemon_env

ECID = 4242


class Core(socketserver.BaseRequestHandler):
    def handle(self):
        try:
            caps = [tag(0x002A)]
            if self.server.capable:
                caps.append(tag(C['EC_TAG_CAN_CLIENT_BAN']))
            self.request = accept(self.request, capabilities=caps)
            while True:
                body = read_request(self.request, expand_numbers)
                op = body[0]
                reply, tags = C['EC_OP_NOOP'], []
                if op in (C['EC_OP_CLIENT_BAN'], C['EC_OP_CLIENT_UNBAN']):
                    count = struct.unpack_from('!H', body, 1)[0]
                    target = parse_tags(body, 3, count)[0][C['EC_TAG_CLIENT']][0]
                    self.server.requests.append((op, target))
                    if target != ECID:
                        reply = C['EC_OP_FAILED']
                        tags = [string(C['EC_TAG_STRING'], 'Client not found.')]
                send_reply(self.request, reply, tags)
        except (EOFError, OSError):
            pass


class Server(socketserver.ThreadingTCPServer):
    daemon_threads = True


def run(api, capable):
    with tempfile.TemporaryDirectory(prefix='amule-client-ban-capability-') as tmp:
        root = Path(tmp)
        env = daemon_env(root)
        with Server(('127.0.0.1', 0), Core) as core, (root / 'api.log').open('w') as log:
            core.capable, core.requests = capable, []
            threading.Thread(target=core.serve_forever, daemon=True).start()
            configure_amuleapi(api, root, env, log, guest='guestpass')
            hp = free_ports(1)[0]
            base = f'http://127.0.0.1:{hp}/api/v1'
            proc = start_amuleapi(api, root, core.server_address[1], hp, env, log)
            try:
                token = wait_amuleapi(proc, base, log.name)
                ban = f'/clients/{ECID}/ban'
                if not capable:
                    for method in ('POST', 'DELETE'):
                        status, body = http(base, ban, token, method)
                        assert status == 503 and body['error']['code'] == 'ec_unsupported', (method, status, body)
                    assert not core.requests, core.requests
                    print('PASS: a core without the capability is sent no ban request')
                    return
                status, body = http(base, '/auth/login?include_token=true', method='POST',
                                    body={'password': 'guestpass'})
                assert status == 200, (status, body)
                guest = body['token']
                for method in ('POST', 'DELETE'):
                    status, body = http(base, ban, guest, method)
                    assert status == 403 and body['error']['code'] == 'forbidden', (method, status, body)
                assert not core.requests, core.requests
                assert http(base, ban, token, 'POST')[0] == 204
                assert http(base, ban, token, 'DELETE')[0] == 204
                # The same request twice is the same answer: there is no flip to undo.
                assert http(base, ban, token, 'POST')[0] == 204
                assert core.requests == [(C['EC_OP_CLIENT_BAN'], ECID), (C['EC_OP_CLIENT_UNBAN'], ECID),
                                         (C['EC_OP_CLIENT_BAN'], ECID)], core.requests
                for method in ('POST', 'DELETE'):
                    status, body = http(base, f'/clients/{ECID + 1}/ban', token, method)
                    assert status == 404 and body['error']['code'] == 'not_found', (method, status, body)
                    status, body = http(base, '/clients/abc/ban', token, method)
                    assert status == 400 and body['error']['code'] == 'bad_request', (method, status, body)
                status, body = http(base, ban, token, 'GET')
                assert status == 405, (status, body)
                assert len(core.requests) == 5, core.requests
                print('PASS: ban and unban send the ECID, answer 204 twice, map a refusal to 404 and refuse a guest')
            except Exception:
                print((root / 'api.log').read_text(), file=sys.stderr)
                raise
            finally:
                stop_daemon(proc, timeout=15, check=sys.exc_info()[0] is None)
                core.shutdown()


if __name__ == '__main__':
    for capable in (False, True):
        retry_port_collisions(run, sys.argv[1], capable)

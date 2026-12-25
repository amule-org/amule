#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A search asks the connected server for its next pages of results.

The last byte of an OP_SEARCHRESULT says whether the server has more. The daemon then asks for up to
two more pages, one at a time and not at once after an answer. A local search runs until the last page,
or until a page request gets no answer. A global search, and one on all networks, asks the other
servers meanwhile. A page that comes after a new search started is dropped.
"""
from pathlib import Path
import os
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string
from Ed2kServer import OP_QUERY_MORE_RESULT, OP_SEARCHREQUEST, OP_SEARCHRESULT, FakeServer
from StoredSearch import search_record

OP_GLOBSEARCHREQS = (0x90, 0x92, 0x98)
PAGE = 3  # Results on each page.
FINISHED = 2
# Below the pause of 2 s, so that a slow machine cannot fail the check.
MIN_PAUSE_S = 1.9
ANSWER_TIMEOUT_S = 12


class PagedServer(FakeServer):
    """Answers a search and each page request with the next of pages: the bytes after its results, or
    None for no answer. It answers one request at a time, and a page request only while free is set."""

    def __init__(self):
        self.free = threading.Event()
        self.free.set()
        super().__init__(handlers={OP_SEARCHREQUEST: self.search, OP_QUERY_MORE_RESULT: self.more})
        self.prepare([b''])

    def prepare(self, pages):
        self.pages = iter(pages)
        self.answered, self.asked = [], []

    def search(self, session, _):
        self.answer(session, next(self.pages, None))

    def more(self, session, body):
        assert body == b'', body
        tail = next(self.pages, None)
        self.asked.append(time.monotonic())
        self.free.wait()
        self.answer(session, tail)

    def answer(self, session, tail):
        if tail is not None:
            records = [os.urandom(16) + search_record(f'page{len(self.answered)}-{n}.bin')[16:] for n in range(PAGE)]
            self.answered.append(time.monotonic())
            session.send(OP_SEARCHRESULT, struct.pack('<I', PAGE) + b''.join(records) + tail)


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-search-pages-') as directory:
        root = Path(directory)
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToED2K=1, FilterLanIPs=0)
        with PagedServer() as server, socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as other, \
                running_daemon(binary, root, ports, server_udp=True) as (proc, ec):
            other.bind(('127.0.0.1', 0))
            other.settimeout(10)

            def add(port):
                assert ec.call(C['EC_OP_SERVER_ADD'], [
                    string(C['EC_TAG_SERVER_ADDRESS'], f'localhost:{port}')])[0] == C['EC_OP_NOOP']

            def state(sid):
                """(whether the search ended, its results)"""
                fields = ec.progress(sid)
                return (fields[C['EC_TAG_SEARCH_LIFECYCLE_STATE']][0] == FINISHED,
                        fields[C['EC_TAG_SEARCH_RESULT_COUNT']][0])

            def search(pages, kind='EC_SEARCH_LOCAL'):
                server.prepare(pages)
                return ec.start('pages', kind=C[kind], wait=True)

            def ended(sid, results, requests, label):
                wait_for(proc, f'the end of the search: {label}', lambda: state(sid)[0], 30, 0.05)
                at = time.monotonic()
                assert state(sid) == (True, results), f'{label}: {state(sid)}, expected {results} results'
                assert len(server.asked) == requests, f'{label}: {len(server.asked)} page requests'
                for answer, request in zip(server.answered, server.asked):
                    assert request - answer >= MIN_PAUSE_S, f'{label}: asked {request - answer:.2f} s after an answer'
                return at

            add(server.port)
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30), 'the daemon did not log in'

            for tail in (b'', b'\x00', b'\x01\x01'):
                sid = search([tail, b'\x00'])
                ended(sid, PAGE, 0, f'one page that ends with {tail.hex() or "its results"}')

            sid = search([b'\x01', b'\x00', b'\x00'])
            wait_for(proc, 'the first page', lambda: state(sid)[1] == PAGE, 10, 0.05)
            assert not state(sid)[0], 'the search ended before the second page'
            ended(sid, 2 * PAGE, 1, 'two pages')

            ended(search([b'\x01'] * 5), 3 * PAGE, 2, 'more pages than we ask for')

            sid = search([b'\x01', None])
            at = ended(sid, PAGE, 1, 'no answer to a page request')
            assert at - server.asked[0] >= ANSWER_TIMEOUT_S - 0.5, 'the search did not wait for the page'

            sid = search([b'\x01', b'\x00'])
            wait_for(proc, 'the first page', lambda: state(sid)[1] == PAGE, 10, 0.05)
            ec.call(C['EC_OP_SEARCH_STOP'], [integer(C['EC_TAG_SEARCH_ID'], sid)])
            time.sleep(MIN_PAUSE_S + 1)
            assert not server.asked, 'a stopped search asked for a page'

            def wait_page_request():
                """A search whose page request the server holds."""
                server.free.clear()
                sid = search([b'\x01', b'\x00'])
                wait_for(proc, 'a page request', lambda: server.asked, 10, 0.05)
                return sid

            for stop in (False, True):
                old = wait_page_request()
                if stop:
                    ec.call(C['EC_OP_SEARCH_STOP'], [integer(C['EC_TAG_SEARCH_ID'], old)])
                new = search([b'\x00'])
                time.sleep(0.5)
                assert state(new) == (False, 0), state(new)
                server.free.set()
                ended(new, PAGE, 0, f'a search after one that waited for a page, stopped: {stop}')

            # The page request ends with its connection: the first answer on the next one counts.
            wait_page_request()
            assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30, 2), 'the daemon did not log in again'
            ended(search([b'\x00']), PAGE, 0, 'a search on a new connection')
            server.free.set()

            add(other.getsockname()[1] - 4)
            for kind in ('EC_SEARCH_GLOBAL', 'EC_SEARCH_ALL'):
                sid = search([b'\x01'] * 5, kind)
                while other.recv(4096)[1] not in OP_GLOBSEARCHREQS:
                    pass
                assert not server.asked, f'{kind}: the other server was asked only after a page request'
                ended(sid, 3 * PAGE, 2, kind)
        print('asked for the next pages, with a pause and up to the limit')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

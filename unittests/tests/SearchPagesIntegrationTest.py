#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A search asks the connected server for its next pages of results.

The last byte of an OP_SEARCHRESULT says whether the server has more. The daemon then asks for up to
two more pages, one at a time and not at once after an answer. A local search runs until the last page,
or until a page request gets no answer. A global search, and one on all networks, asks the other
servers meanwhile. An answer carries no search ID, so a new search goes out only once the server
answered the last request, or its time ran out, and 1 s after an answer.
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
# Below the pauses of 2 s and 1 s, so that a slow machine cannot fail the checks.
MIN_PAUSE_S = 1.9
MIN_GAP_S = 0.9
ANSWER_TIMEOUT_S = 12


class PagedServer(FakeServer):
    """Answers a search and each page request with the next of pages: the bytes after its results, or
    None for no answer. It answers one request at a time, a page request only while free is set, and a
    search only while searching is set."""

    def __init__(self):
        self.free = threading.Event()
        self.free.set()
        self.searching = threading.Event()
        self.searching.set()
        super().__init__(handlers={OP_SEARCHREQUEST: self.search, OP_QUERY_MORE_RESULT: self.more})
        self.prepare([b''])

    def prepare(self, pages):
        self.pages = iter(pages)
        self.answered, self.asked, self.searched = [], [], []

    def search(self, session, _):
        tail = next(self.pages, None)
        self.searched.append(time.monotonic())
        self.searching.wait()
        self.answer(session, tail)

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

            def start():
                return ec.start('pages', kind=C['EC_SEARCH_LOCAL'], wait=True)

            def held_first_answer(pages):
                """A search whose first answer the server holds."""
                server.prepare(pages)
                server.searching.clear()
                sid = start()
                wait_for(proc, 'a search request', lambda: server.searched, 10, 0.05)
                return sid

            first = held_first_answer([b'\x00', b'\x01', b'\x00'])
            second = start()
            time.sleep(0.5)
            assert len(server.searched) == 1, 'a search went out before the answer to the last one'
            server.searching.set()
            ended(second, 2 * PAGE, 1, 'a search started before the last answer')
            gap = server.searched[1] - server.answered[0]
            assert gap >= MIN_GAP_S, f'a search went out {gap:.2f} s after an answer'
            assert state(first) == (True, 0), f'the earlier search: {state(first)}'

            stopped = held_first_answer([b'\x00', b'\x00'])
            ec.call(C['EC_OP_SEARCH_STOP'], [integer(C['EC_TAG_SEARCH_ID'], stopped)])
            after = start()
            time.sleep(0.5)
            server.searching.set()
            ended(after, PAGE, 0, 'a search after a stopped one')
            gap = server.searched[1] - server.answered[0]
            assert gap >= MIN_GAP_S, f'a search went out {gap:.2f} s after the answer to a stopped one'

            # The wait ends with its connection.
            held_first_answer([b'\x00'])
            assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
            assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
            assert server.wait_login(30, 3), 'the daemon did not log in a third time'
            server.searching.set()
            asked = time.monotonic()
            ended(search([b'\x00']), PAGE, 0, 'a search on a new connection, with an answer due on the old one')
            assert server.searched[0] - asked < ANSWER_TIMEOUT_S / 2, 'a search on a new connection waited'

            def reconnect():
                logins = server.logins
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                assert server.wait_login(30, logins + 1), 'the daemon did not log in again'
                return time.monotonic()

            held_first_answer([b'\x00', b'\x00'])
            waiting = start()
            assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
            login = reconnect()
            server.searching.set()
            ended(waiting, PAGE, 0, 'a search that waited across a reconnect')
            assert server.searched[1] - login < ANSWER_TIMEOUT_S / 2, 'a waiting search waited out the old connection'

            held_first_answer([b'\x00'])
            waiting = start()
            assert ec.call(C['EC_OP_SERVER_DISCONNECT'])[0] == C['EC_OP_NOOP']
            wait_for(proc, 'the end of a search that waited offline', lambda: state(waiting)[0], 30, 0.05)
            took = time.monotonic() - server.searched[0]
            assert took < ANSWER_TIMEOUT_S + 3, f'a search that could not go out ended after {took:.1f} s'
            assert state(waiting) == (True, 0), state(waiting)
            server.searching.set()
            reconnect()

            held_first_answer([b'\x00', b'\x00'])
            replaced = start()
            last = start()
            server.searching.set()
            ended(last, PAGE, 0, 'the last of three searches')
            time.sleep(MIN_GAP_S + 0.5)
            assert len(server.searched) == 2, f'{len(server.searched)} search requests, a replaced one went out'
            assert state(replaced) == (True, 0), f'the replaced search: {state(replaced)}'

            server.prepare([None, b'\x00'])
            start()
            wait_for(proc, 'a search request', lambda: server.searched, 10, 0.05)
            ended(start(), PAGE, 0, 'a search after one that got no answer')
            wait = server.searched[1] - server.searched[0]
            assert wait >= ANSWER_TIMEOUT_S - 0.5, f'a search went out {wait:.2f} s after one with no answer'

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

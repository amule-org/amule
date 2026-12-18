#!/usr/bin/env python3
# Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
# SPDX-License-Identifier: GPL-2.0-or-later
"""The first EC_OP_GET_UPDATE of a connection, for clients with and without EC_TAG_CAN_PAGED_UPDATE.

A paging client gets a big library in several replies: downloads first, clients, servers and
friends last, every file once. Any other client gets one reply. amuleapi has to end up with the
whole library too.
"""
from contextlib import closing
from pathlib import Path
import sys
import tempfile

from AllSearchIntegrationTest import (C, EC, configure_amuleapi, free_ports, http, integer,
                                      retry_port_collisions, running_amuleapi, running_daemon,
                                      string, tag, wait_for)
from DaemonConfig import daemon_env, write_amule_conf

PAGE = 1000  # FIRST_UPDATE_PAGE in ExternalConn.cpp
SHARED = 1100
DOWNLOADS = [bytes([n]) * 16 for n in (0xa1, 0xa2)]
ADDED_DOWNLOAD = bytes([0xa3]) * 16
PARTIAL, PAGED = 'EC_TAG_CAN_PARTIAL_UPDATE', 'EC_TAG_CAN_PAGED_UPDATE'
CONTAINERS = {C[name] for name in ('EC_TAG_CLIENT', 'EC_TAG_SERVER', 'EC_TAG_FRIEND')}


class Update:
    """One GET_UPDATE reply."""

    def __init__(self, ec):
        op, tags = ec.call_list(C['EC_OP_GET_UPDATE'],
                                [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
        assert op == C['EC_OP_SHARED_FILES'], op
        files = [(name, int.from_bytes(value, 'big'), {n: v for n, v, _ in children})
                 for name, value, children in tags
                 if name in (C['EC_TAG_KNOWNFILE'], C['EC_TAG_PARTFILE'])]
        # A file the client does not have comes with its hash, an update of a known one without.
        full = [file for file in files if C['EC_TAG_PARTFILE_HASH'] in file[2]]
        self.updated = [ecid for _, ecid, fields in files if C['EC_TAG_PARTFILE_HASH'] not in fields]
        self.ids = [ecid for _, ecid, _ in full]
        self.downloads = [ecid for name, ecid, _ in full if name == C['EC_TAG_PARTFILE']]
        self.names = {fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode(): ecid
                      for _, ecid, fields in full}
        self.hashes = {ecid: fields[C['EC_TAG_PARTFILE_HASH']] for _, ecid, fields in full}
        self.removed = [int.from_bytes(value, 'big') for name, value, _ in tags
                        if name == C['EC_TAG_FILE_REMOVED']]
        self.containers = CONTAINERS & {name for name, _, _ in tags}
        self.more = C['EC_TAG_UPDATE_MORE'] in {name for name, _, _ in tags}


def connect(port, *capabilities):
    return EC(port, capabilities=[tag(C[name]) for name in capabilities])


def check_pages(port):
    ec = connect(port, PARTIAL, PAGED)
    with closing(ec.sock):
        first, last, idle = Update(ec), Update(ec), Update(ec)
    total = SHARED + len(DOWNLOADS)
    assert first.more and len(first.ids) == PAGE, (first.more, len(first.ids))
    assert len(first.downloads) == len(DOWNLOADS), first.downloads
    assert not first.containers, first.containers
    assert not last.more and last.containers == CONTAINERS, (last.more, last.containers)
    assert len(last.ids) == total - PAGE and not last.downloads, (len(last.ids), last.downloads)
    assert len(set(first.ids + last.ids)) == total, 'a file was sent twice'
    assert not first.removed and not last.removed, (first.removed, last.removed)
    assert not idle.ids and not idle.removed and not idle.more, vars(idle)
    print('PASS: two pages, downloads first, clients last, every file once')


def check_one_reply(port):
    for capabilities in ((), (PARTIAL,), (PAGED,)):
        ec = connect(port, *capabilities)
        with closing(ec.sock):
            update = Update(ec)
        assert len(set(update.ids)) == SHARED + len(DOWNLOADS), (capabilities, len(update.ids))
        assert not update.more and update.containers == CONTAINERS, (capabilities, vars(update))
    print('PASS: a client that does not page gets one reply')


def check_changes_between_pages(proc, control, port, incoming):
    ec = connect(port, PARTIAL, PAGED)
    with closing(ec.sock):
        first = Update(ec)
        sent = sorted(name for name, ecid in first.names.items() if ecid not in first.downloads)
        unsent = sorted({path.name for path in incoming.iterdir()} - set(sent))
        assert first.more and len(sent) == PAGE - len(DOWNLOADS) and unsent, (len(sent), len(unsent))
        prio = integer(C['EC_TAG_PARTFILE_PRIO'], 2)
        changed = first.names[sent[1]]
        assert control.call(C['EC_OP_SHARED_SET_PRIO'], [
            tag(C['EC_TAG_PARTFILE'], first.hashes[changed], 9, [prio])])[0] == C['EC_OP_NOOP']
        for name in (sent[0], unsent[0]):
            (incoming / name).unlink()
        assert control.call(C['EC_OP_SHAREDFILES_RELOAD'])[0] == C['EC_OP_NOOP']
        wait_for(proc, 'both files to be unshared', lambda: shared_count(control) == SHARED - 2)
        (incoming / 'added.bin').write_bytes(b'added')
        assert control.call(C['EC_OP_SHAREDFILES_RELOAD'])[0] == C['EC_OP_NOOP']
        wait_for(proc, 'the new file to be shared', lambda: shared_count(control) == SHARED - 1)
        add_downloads(control, [ADDED_DOWNLOAD])
        last = Update(ec)
    assert last.removed == [first.names[sent[0]]], last.removed
    assert unsent[0] not in last.names, 'a file that is gone was sent'
    expected = {*unsent[1:], 'added.bin', download_name(ADDED_DOWNLOAD)}
    assert set(last.names) == expected, set(last.names) ^ expected
    assert last.downloads == [last.names[download_name(ADDED_DOWNLOAD)]], last.downloads
    assert changed in last.updated and not last.more, (changed, last.more)
    print('PASS: files added, removed or changed between two pages are reported on the next one')


def check_amuleapi(api, root, ec_port, http_port):
    api_dir = root / 'api'
    api_dir.mkdir()
    env = daemon_env(root)
    with (root / 'api.log').open('a') as log:
        configure_amuleapi(api, api_dir, env, log)
        with running_amuleapi(api, api_dir, ec_port, http_port, env, log) as (proc, base, token):
            wait_for(proc, 'amuleapi to list the library', lambda: [
                http(base, f'/{name}?limit=1', token)[1]['total'] for name in ('shared', 'downloads')
            ] == [SHARED, len(DOWNLOADS)], timeout=30)
    print('PASS: amuleapi loads every page')


def download_name(file_hash):
    return f'{file_hash.hex()}.bin'


def add_downloads(ec, hashes):
    links = [string(C['EC_TAG_STRING'], f'ed2k://|file|{download_name(h)}|4096|{h.hex()}|/')
             for h in hashes]
    assert ec.call(C['EC_OP_ADD_LINK'], links)[0] == C['EC_OP_NOOP']


def shared_count(ec):
    return ec.call(C['EC_OP_STAT_REQ'])[1][C['EC_TAG_STATS_SHARED_FILE_COUNT']][0]


def run(daemon, api):
    with tempfile.TemporaryDirectory(prefix='amule-paged-update-') as scratch:
        root = Path(scratch)
        incoming = root / 'Incoming'
        incoming.mkdir()
        for i in range(SHARED):
            (incoming / f'shared-{i:04}.bin').write_bytes(b'%04d' % i)
        port, peer_port, http_port = free_ports(3, peer_index=1)
        write_amule_conf(root, port, Port=peer_port, UDPEnable=0)
        with running_daemon(daemon, root, (port, peer_port)) as (proc, ec):
            wait_for(proc, 'the library to be shared', lambda: shared_count(ec) == SHARED)
            add_downloads(ec, DOWNLOADS)
            check_pages(port)
            check_one_reply(port)
            check_amuleapi(api, root, port, http_port)
            check_changes_between_pages(proc, ec, port, incoming)


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(arg).resolve()) for arg in sys.argv[1:3]))

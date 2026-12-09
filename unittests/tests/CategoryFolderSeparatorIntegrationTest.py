#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A category folder read from amule.conf can end in "//". Moving or deleting that category
stops sharing the files of its folder, without a full reload.

EC stores a category folder in its canonical form, so only amule.conf or the local category
dialog give a folder that ends in extra separators.
"""
from pathlib import Path
import sys
import tempfile
import time

from AllSearchIntegrationTest import (C, free_ports, retry_port_collisions, running_daemon,
                                      string, tag, wait_for)
from DaemonConfig import write_amule_conf
from ShareWatcherMoveIntegrationTest import shared


def category(index, title, path):
    return tag(C['EC_TAG_CATEGORY'], bytes([index]), 2, [
        string(C['EC_TAG_CATEGORY_PATH'], str(path)),
        string(C['EC_TAG_CATEGORY_COMMENT'], ''),
        tag(C['EC_TAG_CATEGORY_COLOR'], bytes(4), 4),
        tag(C['EC_TAG_CATEGORY_PRIO'], bytes(1), 2),
        string(C['EC_TAG_CATEGORY_TITLE'], title),
    ])


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-cat-separator-') as scratch:
        root = Path(scratch).resolve()
        for name in ('Incoming', 'Temp', 'moved', 'dest', 'gone'):
            (root / name).mkdir()
            if name not in ('Incoming', 'Temp'):
                (root / name / f'{name}.bin').write_bytes(name.encode() * 4096)
        (root / 'allowed-remote-dirs.dat').write_text(f'{root}\n')
        ports = free_ports(2, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, AutoRescanSharedDirs=0,
                         sections={
                             'General': {'Count': 2},
                             'Cat#1': {'Title': 'moved', 'Incoming': f'{root / "moved"}//'},
                             'Cat#2': {'Title': 'gone', 'Incoming': f'{root / "gone"}//'},
                         })
        logfile = root / 'logfile'

        def reloads():
            return logfile.read_text(errors='replace').count('Reloading shared files')

        with running_daemon(binary, root, ports) as (proc, ec):
            def expect(what, names):
                want = {f'{n}.bin' for n in names}
                wait_for(proc, lambda: f'{what}: shared {sorted(shared(ec))}',
                         lambda: set(shared(ec)) == want, timeout=30)

            expect('startup', ['moved', 'gone'])
            # Let the startup reload finish logging before the count starts.
            time.sleep(1)
            before = reloads()

            op, tags = ec.call(C['EC_OP_UPDATE_CATEGORY'], [category(1, 'moved', root / 'dest')])
            assert op == C['EC_OP_NOOP'], (op, tags)
            expect('category 1 moved from "moved//" to "dest"', ['dest', 'gone'])

            op, tags = ec.call(C['EC_OP_DELETE_CATEGORY'],
                               [tag(C['EC_TAG_CATEGORY'], bytes([2]), 2)])
            assert op == C['EC_OP_NOOP'], (op, tags)
            expect('category 2 on "gone//" deleted', ['dest'])

            # A full reload would also have dropped the files: make sure none ran.
            time.sleep(2)
            assert reloads() == before, logfile.read_text(errors='replace')[-4000:]
    print('PASS: a category folder ending in "//" stops being shared on a move and a delete')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

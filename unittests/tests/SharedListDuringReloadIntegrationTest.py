#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amuled keeps its shared files shared while a reload walks the shared folders.

The daemon answers EC clients and peers during the walk. A file the walk has not reached yet
must still be listed, and a file that is gone must be dropped when the walk ends.
"""
from pathlib import Path
import sys
import tempfile

from AllSearchIntegrationTest import C, free_ports, retry_port_collisions, running_daemon, wait_for
from CompletedFileDeleteIntegrationTest import EC
from DaemonConfig import write_amule_conf
from ShareWatcherMoveIntegrationTest import shared

# Walked before 'last', one yield each: enough for a walk of a few seconds.
EMPTY_FOLDERS = 20000


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-shared-reload-') as scratch:
        root = Path(scratch).resolve()
        (root / 'Incoming').mkdir()
        share = root / 'share'
        for i in range(EMPTY_FOLDERS):
            (share / 'empty' / f'{i:05d}').mkdir(parents=True)
        last = share / 'last'
        last.mkdir()
        (last / 'kept.bin').write_bytes(b'kept' * 64)
        (last / 'gone.bin').write_bytes(b'gone' * 64)
        (root / 'shareddir-recursive.dat').write_text(f'{share / "empty"}\n')
        (root / 'shareddir-explicit.dat').write_text(f'{last}\n')
        ports = free_ports(2, peer_index=1)
        # No watcher, so only the walk can drop gone.bin.
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, AutoRescanSharedDirs=0)

        def log_count(text):
            return (root / 'logfile').read_text(errors='replace').count(text)

        with running_daemon(binary, root, ports, ec_class=EC) as (proc, ec):
            wait_for(proc, 'both files shared', lambda: set(shared(ec)) == {'kept.bin', 'gone.bin'})
            starts, ends = log_count('Reloading shared files'), log_count('known shared file')
            (last / 'gone.bin').unlink()
            assert ec.call('EC_OP_SHAREDFILES_RELOAD')[0] == C['EC_OP_NOOP']
            wait_for(proc, 'the reload to start', lambda: log_count('Reloading shared files') > starts,
                     interval=0.01)
            during = 0
            while True:
                files = shared(ec)
                if log_count('known shared file') > ends:
                    break
                assert 'kept.bin' in files, (f'answer {during + 1} during the walk', sorted(files))
                during += 1
            # Fewer and the walk proves nothing.
            assert during >= 5, f'only {during} answers during the walk; add folders'
            assert set(shared(ec)) == {'kept.bin'}, sorted(shared(ec))
    print(f'PASS: kept.bin listed in all {during} answers during the walk, gone.bin dropped after it')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

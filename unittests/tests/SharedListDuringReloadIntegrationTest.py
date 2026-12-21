#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amuled keeps its shared files shared while a reload walks the shared folders.

The daemon answers EC clients and peers during the walk. A file the walk has not reached yet
must still be listed, and a file in a folder that is no longer shared must not be. When the walk
ends, a file that is gone is dropped, a file in two folders is shared from the one walked first,
and the share count matches the list.
"""
import os
from pathlib import Path
import sys
import tempfile

from CompletedFileDeleteIntegrationTest import EC
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C

# Walked before 'first' and 'last', one yield each: enough for a walk of a few seconds. Listed one
# by one: reading a shared tree yields too, before the walk drops what is no longer shared.
EMPTY_FOLDERS = 20000


def shared(ec):
    """Map each shared file name to the folder it is shared from."""
    opcode, tags = ec.call_list(C['EC_OP_GET_SHARED_FILES'])
    assert opcode == C['EC_OP_SHARED_FILES'], opcode
    files = {}
    for name, _, children in tags:
        if name == C['EC_TAG_KNOWNFILE']:
            fields = {child: value for child, value, _ in children}
            folder = fields[C['EC_TAG_KNOWNFILE_FILENAME']].rstrip(b'\0').decode()
            files[fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode()] = Path(folder)
    return files


def shared_count(ec):
    opcode, tags = ec.call_list(C['EC_OP_STAT_REQ'])
    assert opcode == C['EC_OP_STATS'], opcode
    return next(int.from_bytes(value, 'big') for name, value, _ in tags
                if name == C['EC_TAG_STATS_SHARED_FILE_COUNT'])


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-shared-reload-') as scratch:
        root = Path(scratch).resolve()
        (root / 'Incoming').mkdir()
        share = root / 'share'
        empty = [share / 'empty' / f'{i:05d}' for i in range(EMPTY_FOLDERS)]
        for folder in empty:
            folder.mkdir(parents=True)
        first, last, dropped = share / 'first', share / 'last', share / 'dropped'
        for folder in first, last, dropped:
            folder.mkdir()
        (last / 'kept.bin').write_bytes(b'kept' * 64)
        (last / 'gone.bin').write_bytes(b'gone' * 64)
        (dropped / 'dropped.bin').write_bytes(b'dropped' * 64)
        # One known file: same name, size and time in both folders.
        for folder in first, last:
            (folder / 'twin.bin').write_bytes(b'twin' * 64)
            os.utime(folder / 'twin.bin', (1700000000, 1700000000))
        explicit = root / 'shareddir-explicit.dat'
        explicit.write_text(''.join(f'{d}\n' for d in [*empty, last, dropped]))
        ports = free_ports(2, peer_index=1)
        # No watcher, so only the walk can drop gone.bin.
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, AutoRescanSharedDirs=0)

        def log_count(text):
            return (root / 'logfile').read_text(errors='replace').count(text)

        with running_daemon(binary, root, ports, ec_class=EC) as (proc, ec):
            before = {'kept.bin': last, 'gone.bin': last, 'twin.bin': last, 'dropped.bin': dropped}
            wait_for(proc, 'four files shared', lambda: shared(ec) == before and shared_count(ec) == 4)
            starts, ends = log_count('Reloading shared files'), log_count('known shared file')
            (last / 'gone.bin').unlink()
            explicit.write_text(''.join(f'{d}\n' for d in [*empty, first, last]))
            assert ec.call('EC_OP_SHAREDFILES_RELOAD')[0] == C['EC_OP_NOOP']
            wait_for(proc, 'the reload to start', lambda: log_count('Reloading shared files') > starts,
                     interval=0.01)
            during = 0
            while True:
                files = set(shared(ec))
                if log_count('known shared file') > ends:
                    break
                during += 1
                assert {'kept.bin', 'twin.bin'} <= files and 'dropped.bin' not in files, (
                    f'answer {during} during the walk', sorted(files))
            # Fewer and the walk proves nothing.
            assert during >= 5, f'only {during} answers during the walk; add folders'
            after = shared(ec)
            assert after == {'kept.bin': last, 'twin.bin': first}, after
            assert shared_count(ec) == 2, shared_count(ec)
    print(f'PASS: {during} answers during the walk listed kept.bin and twin.bin, not dropped.bin; '
          'after it gone.bin was dropped, twin.bin moved to the folder walked first, count 2')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

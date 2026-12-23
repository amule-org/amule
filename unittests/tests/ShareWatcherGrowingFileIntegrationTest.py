#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A shared file that another program keeps writing is hashed again only once it stops growing.

Each hash reads the whole file, so one after every write kept the disk busy all day.
"""
import os
from pathlib import Path
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C
from SharedFiles import md4, shared, wait_shared


def log_count(ec, line):
    op, tags = ec.call(C['EC_OP_GET_LOG'])
    assert op == C['EC_OP_LOG'], op
    return tags[C['EC_TAG_STRING']][0].decode(errors='replace').count(line)


def run(binary, root):
    incoming = root / 'Incoming'
    incoming.mkdir()
    movie = incoming / 'movie.bin'
    movie.write_bytes(os.urandom(300_000))
    hashing = f'Hashing file: {movie}'
    waiting = f'File changed, not shared until it stays unchanged: {movie}'
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        wait_shared(proc, ec, ['movie.bin'], 60)
        assert log_count(ec, hashing) == 1

        # Longer than the watcher's 5 s for events to settle, so each write is handled alone, and
        # shorter than the 10 s the file has to stay unchanged.
        for _ in range(5):
            with movie.open('ab') as out:
                out.write(os.urandom(10_000))
            time.sleep(7)
        assert log_count(ec, hashing) == 1, 'hashed again while it was still being written'
        assert log_count(ec, waiting) == 1, 'the wait is not logged once'
        assert 'movie.bin' not in shared(ec), 'still shared under the hash of its old content'

        assert wait_shared(proc, ec, ['movie.bin'], 60)['movie.bin'] == md4(movie.read_bytes())
        assert log_count(ec, hashing) == 2


def main():
    binary = str(Path(sys.argv[1]).resolve())

    def attempt():
        with tempfile.TemporaryDirectory(prefix='amule-share-growing-') as scratch:
            # Resolved: macOS FSEvents reports /private/var for /var.
            run(binary, Path(scratch).resolve())
    retry_port_collisions(attempt)
    print('Growing shared file checks passed')


if __name__ == '__main__':
    main()

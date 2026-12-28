#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Start with two .part.met files of the same download: the second one is skipped."""
from pathlib import Path
import sys
import tempfile

from CompletedFiles import EC, FIXTURES, eventually, seed_part
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from HashingCancelIntegrationTest import seed_rehash
from SharedFiles import md4, part_met

PARTSIZE = 9728000


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-duplicate-part-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        # Hashed first: it keeps the queue busy until all downloads are loaded.
        seed_rehash(root)
        # Both are finished, so the start checks their data.
        content, file_hash = FIXTURES[2]
        for number in (2, 3):
            seed_part(root, number, content, file_hash)
        # Both are unfinished, with a .part that is newer than the .part.met says: to be checked too.
        hashes = [bytes([part]) * 16 for part in (1, 2)]
        unfinished = part_met(md4(b''.join(hashes)), 'unfinished.bin', PARTSIZE + 1000,
                              gaps=[(PARTSIZE, PARTSIZE + 1000)], part_hashes=hashes)
        for number in (4, 5):
            (root / f'Temp/{number:03}.part').write_bytes(bytes(PARTSIZE + 1000))
            (root / f'Temp/{number:03}.part.met').write_bytes(unfinished)
        skipped = [root / 'Temp/003.part.met', root / 'Temp/005.part.met']
        before = [met.read_bytes() for met in skipped]
        ports = free_ports(2, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0)
        # MALLOC_PERTURB_: freed memory changes, so its use shows.
        env = daemon_env(root, MALLOC_PERTURB_=165)
        with running_daemon(binary, root, ports, env=env, ec_class=EC):
            eventually(lambda: (root / 'Incoming/completed-2.txt').exists(), timeout=240)
            assert (root / 'Incoming/completed-2.txt').read_bytes() == content
        assert (root / 'logfile').read_text(errors='replace').count('Duplicate partfile') == 2
        # An up-to-date one would not be checked at the next start.
        assert [met.read_bytes() for met in skipped] == before, 'the .part.met of a skipped download changed'
    print('PASS: a duplicate download is skipped, and the first one completes')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

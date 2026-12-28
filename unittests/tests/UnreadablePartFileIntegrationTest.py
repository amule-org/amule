#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A download whose data cannot be read to check it is reported and paused.

A finished one is checked before it completes, and an unfinished one before its data is trusted, after
a resume or a restart.
"""
from pathlib import Path
import sys
import tempfile

from CompletedFiles import EC, FIXTURES, eventually, field, seed_part
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, tag
from HashingCancelIntegrationTest import seed_rehash
from SharedFiles import md4, part_met

PS_READY, PS_ERROR, PS_COMPLETING = 0, 4, 8
PARTSIZE = 9728000


def seed_unfinished(root, number):
    """Its first part is there, with wrong data, and the .part is newer than the .part.met says."""
    hashes = [bytes([number]) * 16, bytes([number + 1]) * 16]
    file_hash = md4(b''.join(hashes))
    part = root / f'Temp/{number:03}.part'
    part.write_bytes(bytes(PARTSIZE + 1000))
    part.with_suffix('.part.met').write_bytes(part_met(
        file_hash, f'unfinished-{number}.bin', PARTSIZE + 1000, gaps=[(PARTSIZE, PARTSIZE + 1000)],
        part_hashes=hashes))
    return part, file_hash.hex()


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-unreadable-part-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        # Hashed first: it keeps the queue busy while the test moves the other files away.
        seed_rehash(root)
        (good, good_hash), (bad, bad_hash) = FIXTURES[1:3]
        seed_part(root, 2, good, good_hash)
        seed_part(root, 3, bad, bad_hash)
        parts = [root / 'Temp/002.part', root / 'Temp/003.part']
        resumed, resumed_hash = seed_unfinished(root, 4)
        restarted, restarted_hash = seed_unfinished(root, 5)
        unfinished = [resumed, restarted]
        ports = free_ports(2, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0)
        with running_daemon(binary, root, ports, ec_class=EC) as (_, ec):
            def status(file_hash):
                row = ec.files().get(file_hash)
                return row and field(row[1], 'EC_TAG_PARTFILE_STATUS')

            assert status(good_hash) == status(bad_hash) == PS_COMPLETING, 'hashed too early'
            for part in parts + unfinished:
                part.rename(part.with_suffix('.away'))
            eventually(lambda: all(status(file_hash) == PS_ERROR for file_hash in (
                good_hash, bad_hash, resumed_hash, restarted_hash)), timeout=240)
            print('PASS: a download that cannot be read is in the error state')
            for part in unfinished:
                part.with_suffix('.away').rename(part)

            parts[0].with_suffix('.away').rename(parts[0])
            parts[1].write_bytes(bytes(len(bad)))
            for file_hash in (good_hash, bad_hash, resumed_hash):
                assert ec.call('EC_OP_PARTFILE_RESUME', [
                    tag(C['EC_TAG_PARTFILE'], bytes.fromhex(file_hash), 9)])[0] == C['EC_OP_NOOP']
            eventually(lambda: (root / 'Incoming/completed-2.txt').exists())
            assert (root / 'Incoming/completed-2.txt').read_bytes() == good
            eventually(lambda: status(bad_hash) == PS_READY)
            assert not (root / 'Incoming/completed-3.txt').exists()
            print('PASS: resumed, the good file completes, and the wrong data does not')
            eventually(lambda: status(resumed_hash) == PS_READY)
        # The check opened the bad part again, which the next start shows.
        with running_daemon(binary, root, ports, ec_class=EC) as (_, ec):
            def done(file_hash):
                return field(ec.files()[file_hash][1], 'EC_TAG_PARTFILE_SIZE_DONE')

            eventually(lambda: done(resumed_hash) == 0)
            eventually(lambda: status(restarted_hash) == PS_READY, timeout=240)
        with running_daemon(binary, root, ports, ec_class=EC) as (_, ec):
            eventually(lambda: done(restarted_hash) == 0)
            print('PASS: unfinished, the wrong data does not count after a resume or a restart')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

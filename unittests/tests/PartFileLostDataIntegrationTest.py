#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Data that is not on the disk must not count as downloaded after a restart."""
import os
from pathlib import Path
import struct
import sys
import tempfile
import threading

from CorruptPartIntegrationTest import file_fields
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, integer, tag
from NatTRig import number
from SharedFiles import md4, part_met
from WriteBackpressureIntegrationTest import Source

PARTSIZE = 9728000
SIZE = 64 * 1024 * 1024  # the file of a Source


def done(ec):
    fields = file_fields(ec, C['EC_OP_GET_DLOAD_QUEUE'], C['EC_TAG_PARTFILE'])
    return number(fields, 'EC_TAG_PARTFILE_SIZE_DONE')


def profile(directory, name, **conf):
    root, ports = Path(directory) / name, free_ports(2, peer_index=1)
    for folder in ('Incoming', 'Temp'):
        (root / folder).mkdir(parents=True)
    write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, FilterLanIPs=0, **conf)
    return root, ports


def seed(root, content, met):
    """A download whose .part.met carries the date of its .part, so the daemon trusts it."""
    part = root / 'Temp/001.part'
    part.write_bytes(content)
    part.with_suffix('.part.met').write_bytes(met[:1] + struct.pack('<I', int(part.stat().st_mtime)) + met[5:])


def quit_with_unwritten_data(binary, shim, directory, full_disk):
    """The daemon receives data and cannot write it, until it quits."""
    answer = threading.Event()
    source = Source(0, False, answer)
    root, ports = profile(directory, 'full' if full_disk else 'error', Address=source.address)
    # An empty download whose .part has its full size: what lies past its end is always a gap.
    hashes = [source.hashes[i:i + 16] for i in range(0, len(source.hashes), 16)]
    seed(root, bytes(SIZE), part_met(source.file_hash, source.name.decode(), SIZE, gaps=[(0, SIZE)],
                                     part_hashes=hashes))
    env = {}
    if not full_disk:
        failure = root / 'fail-writes'
        failure.touch()
        preload = ':'.join(filter(None, [os.environ.get('AMULE_TEST_PRELOAD_RUNTIME'), shim]))
        env = {'LD_PRELOAD': preload, 'AMULE_TEST_WRITE_GATE': root / 'no-gate',
               'AMULE_TEST_WRITE_ERROR': failure}
    try:
        with running_daemon(binary, root, ports, env=daemon_env(root, **env)) as (proc, ec):
            assert add_link(ec, source.link()) == C['EC_OP_NOOP']
            source.start(ports[1])
            wait_for(proc, 'a block request', lambda: source.requested, 30)
            if full_disk:
                # More than any test disk has free, in MiB.
                assert ec.call(C['EC_OP_SET_PREFERENCES'], [tag(C['EC_TAG_PREFS_FILES'], children=[
                    integer(C['EC_TAG_FILES_CHECK_FREE_SPACE'], 1),
                    integer(C['EC_TAG_FILES_MIN_FREE_SPACE'], 0x7fffffff)])])[0] == C['EC_OP_NOOP']
            answer.set()
            wait_for(proc, 'the data', lambda: done(ec) > 0, 30)
    finally:
        source.close()
    with running_daemon(binary, root, ports) as (_, ec):
        assert done(ec) == 0, f'{done(ec)} bytes count as downloaded, and none was written'
    print(f'PASS: quit with {"a full disk" if full_disk else "write errors"}: the lost data is a gap again')


def cut_part_met(binary, directory):
    """The end of the .part.met is lost, and with it the gap of the second part."""
    root, ports = profile(directory, 'cut')
    good = os.urandom(PARTSIZE)
    hashes = [md4(good), md4(b'second'), md4(b'third')]
    size = 2 * PARTSIZE + 1000
    met = part_met(md4(b''.join(hashes)), 'cut.bin', size,
                   gaps=[(2 * PARTSIZE, size), (PARTSIZE, 2 * PARTSIZE)], part_hashes=hashes)
    seed(root, good + bytes(size - PARTSIZE), met[:-3])
    with running_daemon(binary, root, ports) as (proc, ec):
        wait_for(proc, 'the check of the parts', lambda: done(ec) == PARTSIZE, 30)
    print('PASS: a cut .part.met: only the part that is on the disk counts')


def run(binary, shim):
    with tempfile.TemporaryDirectory(prefix='amule-part-lost-') as directory:
        cut_part_met(binary, directory)
        for full_disk in (False, True):
            quit_with_unwritten_data(binary, shim, directory, full_disk)


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(arg).resolve()) for arg in sys.argv[1:3]))

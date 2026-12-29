#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A write that a full disk cuts short must not damage the files aMule keeps.

A file size limit stands in for the full disk: writes up to it succeed, and then they fail.
"""
import os
from pathlib import Path
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C


def profile(directory, name):
    root, ports = Path(directory) / name, free_ports(2, peer_index=1)
    for folder in ('Incoming', 'Temp'):
        (root / folder).mkdir(parents=True)
    write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0)
    return root, ports


def limited(binary, root, size):
    """amuled that can let no file grow past size."""
    script = root / 'limited.py'
    script.write_text(f'#!{sys.executable}\n'
                      'import os, resource, signal, sys\n'
                      'signal.signal(signal.SIGXFSZ, signal.SIG_IGN)\n'
                      f'resource.setrlimit(resource.RLIMIT_FSIZE, ({size}, {size}))\n'
                      f'os.execv({str(binary)!r}, [{str(binary)!r}, *sys.argv[1:]])\n')
    script.chmod(0o755)
    return script


def aich_entry(count):
    """A hash set of known2_64.met, without its count hashes."""
    return os.urandom(20) + struct.pack('<I', count)


def lists(binary, directory):
    """The daemon loads its lists, and cannot save them when it quits."""
    root, ports = profile(directory, 'lists')
    credit = struct.Struct('<16s5IHB80s')  # a client of clients.met
    clients = [credit.pack(os.urandom(16), 1000, 2000, int(time.time()), 0, 0, 0, 0, bytes(80))
               for _ in range(700)]
    credits = root / 'clients.met'
    credits.write_bytes(b'\x12' + struct.pack('<I', len(clients)) + b''.join(clients))
    folders = [root / 'shared' / f'{i:03}{"x" * 180}' for i in range(400)]
    for folder in folders:
        folder.mkdir(parents=True)
    saved = root / 'shareddir-explicit.dat'
    saved.write_text('\n'.join(map(str, folders)))
    limit = 65536
    before = {path: path.read_bytes() for path in (saved, credits)}
    assert all(len(data) > limit for data in before.values())
    with running_daemon(limited(binary, root, limit), root, ports):
        pass
    left = saved.read_bytes()
    left_credits = (credits.stat().st_size - 5) // credit.size
    assert left == before[saved] and credits.read_bytes() == before[credits], \
        (f'{len(left.splitlines())} of {len(folders)} shared folders and '
         f'{left_credits} of {len(clients)} clients are left')
    assert not (root / 'shareddir-explicit.dat.new').exists()
    assert f'Could not save {saved}' in (root / 'logfile').read_text(errors='replace')
    print('PASS: the shared folders and the credits are kept')


def hash_set(binary, directory):
    root, ports = profile(directory, 'aich')
    count = 52427  # leaves 11 bytes below the limit
    known = root / 'known2_64.met'
    known.write_bytes(b'\x02' + aich_entry(count) + os.urandom(count * 20))
    before = known.read_bytes()
    with running_daemon(limited(binary, root, 1 << 20), root, ports) as (proc, ec):
        (root / 'Incoming/new.bin').write_bytes(os.urandom(400000))
        assert ec.call(C['EC_OP_SHAREDFILES_RELOAD'])[0] == C['EC_OP_NOOP']
        # amuled hashes the file again when the save fails. Each try leaves half a hash set in the
        # file for a moment, so look at it after the last one.
        wait_for(proc, 'the second failed save', lambda: (root / 'logfile').read_text(
            errors='replace').count('failed to save AICH hashset for file: new.bin') == 2, 60)
        after = known.read_bytes()
        assert after == before, f'{len(after) - len(before)} bytes of half a hash set are left'
    print('PASS: no half hash set is left behind')


def large_hash_file(binary, directory):
    """Not about a full disk: the check cuts half an entry off a file of more than 4 GiB."""
    root, ports = profile(directory, 'large')
    count = 215000000
    whole = 1 + 24 + count * 20
    known = root / 'known2_64.met'
    with known.open('wb') as file:
        file.write(b'\x02' + aich_entry(count))
        file.seek(whole)  # a sparse file
        file.write(aich_entry(5) + bytes(10))
    with running_daemon(binary, root, ports) as (proc, _):
        wait_for(proc, 'the cut', lambda: known.stat().st_size != whole + 34, 60)
        size = known.stat().st_size
        assert size == whole, f'{size} of {whole} bytes are left'
    print('PASS: a hash file of more than 4 GiB is cut at the right place')


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-full-disk-') as directory:
        lists(binary, directory)
        hash_set(binary, directory)
        large_hash_file(binary, directory)


if __name__ == '__main__':
    if os.name == 'nt':
        print('SKIP: no file size limit')
        sys.exit(77)
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

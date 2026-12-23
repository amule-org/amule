#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Move files into, out of and within a watched shared dir, against an isolated daemon.

inotify reports a move from or to an unwatched dir as a lone IN_MOVED_TO or IN_MOVED_FROM. A
completed download takes that path from Temp into Incoming, after it is already shared under the
Incoming path.
"""
import os
from pathlib import Path
import shutil
import signal
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C
from SharedFiles import shared, wait_shared


def log(ec):
    op, tags = ec.call(C['EC_OP_GET_LOG'])
    assert op == C['EC_OP_LOG'], op
    return tags[C['EC_TAG_STRING']][0].decode(errors='replace')


def wait_for(proc, what, check):
    # The watcher waits 5 s for events to settle before it acts. No deadline here: ctest or the
    # caller owns it, as in the other integration tests.
    while not check():
        if proc.poll() is not None:
            raise AssertionError(f'daemon exited while waiting for {what}')
        time.sleep(0.2)


def run(binary, root):
    incoming, outside = root / 'Incoming', root / 'outside'
    for d in (incoming, outside, root / 'Temp'):
        d.mkdir()
    for name, size in (('a.bin', 300_000), ('c.bin', 150_000), ('d.bin', 140_000), ('e.bin', 130_000)):
        (incoming / name).write_bytes(os.urandom(size))
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        before = wait_shared(proc, ec, ['a.bin', 'c.bin', 'd.bin', 'e.bin'], 60)
        original, c_hash = before['a.bin'], before['c.bin']

        # The completion shape: a byte-identical file with the same mtime arrives over the
        # shared path. b.bin moves in alongside it; once b.bin is being hashed, the watcher has
        # handled both moves.
        shutil.copy2(incoming / 'a.bin', outside / 'a.bin')
        (outside / 'b.bin').write_bytes(os.urandom(200_000))
        os.replace(outside / 'a.bin', incoming / 'a.bin')
        os.replace(outside / 'b.bin', incoming / 'b.bin')
        wait_for(proc, 'b.bin hashing', lambda: f'Hashing file: {incoming / "b.bin"}' in log(ec))
        lines = [l for l in log(ec).splitlines() if 'a.bin' in l]
        assert f'Stopped sharing removed file: {incoming / "a.bin"}' not in '\n'.join(lines), lines
        assert shared(ec).get('a.bin') == original
        wait_for(proc, 'b.bin shared', lambda: 'b.bin' in shared(ec))

        # Moved out of the watched set: no longer shared.
        os.replace(incoming / 'b.bin', outside / 'b.bin')
        wait_for(proc, 'b.bin unshared', lambda: 'b.bin' not in shared(ec))
        assert f'Stopped sharing removed file: {incoming / "b.bin"}' in log(ec)

        # A file each: one that changes again waits longer for its next hash.
        # Moved in over a shared file with different content: re-hashed.
        (outside / 'a.bin').write_bytes(os.urandom(250_000))
        os.replace(outside / 'a.bin', incoming / 'a.bin')
        # Renamed over another shared file: that path now shares the renamed file's content.
        os.replace(incoming / 'c.bin', incoming / 'd.bin')
        # Deleted and written again within one watcher window: shared with the new content.
        os.remove(incoming / 'e.bin')
        (incoming / 'e.bin').write_bytes(os.urandom(120_000))
        wait_for(proc, 'a.bin re-hashed', lambda: shared(ec).get('a.bin') not in (None, original))
        wait_for(proc, 'c.bin content shared as d.bin',
                 lambda: shared(ec).get('d.bin') == c_hash and 'c.bin' not in shared(ec))
        wait_for(proc, 'e.bin re-hashed after delete and rewrite',
                 lambda: shared(ec).get('e.bin') not in (None, before['e.bin']))


def run_into_tree(binary, root):
    """A shared file moved from Incoming into a recursive share stays shared.

    The new path is seen while the old one is still shared, so the file looks like a duplicate.
    """
    incoming, tv = root / 'Incoming', root / 'tv'
    for d in (incoming, tv / 'show'):
        d.mkdir(parents=True)
    names = [f'm{i}.bin' for i in range(8)]
    for name in names + ['new.bin', 'renamed.bin']:
        (incoming / name).write_bytes(os.urandom(100_000))
    (root / 'shareddir-recursive.dat').write_text(f'{tv}\n')
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        before = wait_shared(proc, ec, names + ['new.bin', 'renamed.bin'], 60)

        # Into a folder made just before: the move lands before the folder is watched.
        (tv / 'new').mkdir()
        os.replace(incoming / 'new.bin', tv / 'new' / 'new.bin')
        # Copy and delete, as a move across filesystems does. Eight files, because the old and
        # new path are applied in no fixed order.
        for name in names:
            shutil.copy2(incoming / name, tv / 'show' / name)
            os.remove(incoming / name)
        os.replace(incoming / 'renamed.bin', tv / 'show' / 'renamed.bin')
        # Written in the same watcher window, so once it is shared that window has been applied.
        (incoming / 'barrier.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier.bin'], 60)
        time.sleep(1)

        after = shared(ec)
        lost = sorted(n for n in before if after.get(n) != before[n])
        assert not lost, f'no longer shared after the move: {lost}'


def run_recreated_dir(binary, root):
    """A shared folder deleted and made again is shared again, at once or later.

    The delete must take the folder off the shared list, or the new one looks known and gets no
    watch.
    """
    incoming, show = root / 'Incoming', root / 'tv' / 'show'
    for d in (incoming, show):
        d.mkdir(parents=True)
    (show / 'old.bin').write_bytes(os.urandom(100_000))
    (root / 'shareddir-recursive.dat').write_text(f'{show.parent}\n')
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        wait_shared(proc, ec, ['old.bin'], 60)

        shutil.rmtree(show)
        # Written in the same watcher window, so once it is shared that window has been applied.
        (incoming / 'barrier.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier.bin'], 60)
        assert 'old.bin' not in shared(ec), 'old.bin still shared after its folder was deleted'

        show.mkdir()
        (show / 'new.bin').write_bytes(os.urandom(100_000))
        wait_shared(proc, ec, ['new.bin'], 60)

        # The share root, within one watcher window. Nothing watches its parent.
        shutil.rmtree(show.parent)
        show.mkdir(parents=True)
        (incoming / 'barrier2.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier2.bin'], 60)
        (show.parent / 'root.bin').write_bytes(os.urandom(100_000))
        (show / 'sub.bin').write_bytes(os.urandom(100_000))
        wait_shared(proc, ec, ['root.bin', 'sub.bin'], 60)


def run_renamed_tree(binary, root):
    """A file put in a subfolder of a renamed shared folder is shared.

    inotify keeps the subfolder's watch under its old path, so the rename must drop that watch
    before the new path can be watched.
    """
    incoming, tv = root / 'Incoming', root / 'tv'
    for d in (incoming, tv / 'show' / 'season'):
        d.mkdir(parents=True)
    (tv / 'show' / 'season' / 'old.bin').write_bytes(os.urandom(100_000))
    (root / 'shareddir-recursive.dat').write_text(f'{tv}\n')
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        wait_shared(proc, ec, ['old.bin'], 60)

        os.replace(tv / 'show', tv / 'renamed')
        # Once it is shared, the rename has been applied, so only a watch can report new.bin.
        (incoming / 'barrier.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier.bin'], 60)
        (tv / 'renamed' / 'season' / 'new.bin').write_bytes(os.urandom(100_000))
        wait_shared(proc, ec, ['new.bin'], 60)


def run_moved_and_replaced_dirs(binary, root):
    """Shared folders moved or made again within one watcher window are all watched.

    inotify refuses a second watch on a folder, so a moved one needs its old watch dropped first,
    even when its new path is seen before the event for the old one. A folder made again at a
    shared path has no watch. amuled is stopped meanwhile, so it reads all the events at once.
    """
    incoming, tv = root / 'Incoming', root / 'tv'
    incoming.mkdir()
    # Eight, because the watcher applies the two renames of each in no fixed order.
    twice = [f'twice{i}' for i in range(8)]
    names = ['split', 'nested', 'linked', 'swapped', 'again', *twice]
    for name in names:
        (tv / name / 'season').mkdir(parents=True)
        (tv / name / 'season' / f'{name}-old.bin').write_bytes(os.urandom(10_000))
    (root / 'shareddir-recursive.dat').write_text(f'{tv}\n')
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        before = wait_shared(proc, ec, [f'{n}-old.bin' for n in names], 60)

        os.kill(proc.pid, signal.SIGSTOP)
        try:
            assert os.WIFSTOPPED(os.waitpid(proc.pid, os.WUNTRACED)[1]), 'daemon exited'
            # wx reads 2048 bytes at a time, and each of these events takes 32: the two halves of
            # the first rename come in separate reads, which wx reports as a delete and a create.
            for i in range(63):
                (incoming / f'fill{i:02}').touch()
            os.replace(tv / 'split', tv / 'split-new')
            # Found by the scan of a new folder.
            (tv / 'new').mkdir()
            os.replace(tv / 'nested', tv / 'new' / 'nested')
            for name in twice:
                os.replace(tv / name, tv / f'{name}-tmp')
                os.replace(tv / f'{name}-tmp', tv / f'{name}-new')
            # Not moved: a second path to a watched folder.
            (tv / 'link').symlink_to(tv / 'linked')
            os.replace(tv / 'swapped', tv / 'swapped-away')
            (tv / 'swapped' / 'season').mkdir(parents=True)
            shutil.rmtree(tv / 'again')
            (tv / 'again' / 'season').mkdir(parents=True)
            # Another size: aMule takes a file with the same name, size and date for the known one.
            (tv / 'again' / 'season' / 'again-old.bin').write_bytes(os.urandom(20_000))
        finally:
            os.kill(proc.pid, signal.SIGCONT)
        # Once it is shared, the changes have been applied, so only a watch can report new files.
        (incoming / 'barrier.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier.bin'], 60)
        after = shared(ec)
        old_again = before.pop('again-old.bin')
        lost = sorted(n for n in before if after.get(n) != before[n])
        assert not lost, f'no longer shared after the move: {lost}'

        folders = {'split': tv / 'split-new', 'nested': tv / 'new' / 'nested', 'linked': tv / 'linked',
                   'swapped': tv / 'swapped', 'away': tv / 'swapped-away', 'again': tv / 'again',
                   **{name: tv / f'{name}-new' for name in twice}}
        for name, folder in folders.items():
            (folder / f'{name}-top.bin').write_bytes(os.urandom(10_000))
            (folder / 'season' / f'{name}-sub.bin').write_bytes(os.urandom(10_000))
        files = wait_shared(proc, ec, ['again-old.bin', *(f'{n}-{part}.bin' for n in folders
                                                          for part in ('top', 'sub'))], 60)
        assert files['again-old.bin'] != old_again, 'the file made again kept its old hash'


def run_missing_root(binary, root):
    """A shared folder missing at start, or renamed away and back, is shared once it is there.

    Nothing reports a missing folder's return; the watcher checks for it every 30 s.
    """
    incoming, music = root / 'Incoming', root / 'music'
    incoming.mkdir()
    (root / 'shareddir-recursive.dat').write_text(f'{music}\n')
    port, peer_port = free_ports(2)
    write_amule_conf(root, port, Port=peer_port, UDPEnable=0, IncomingDir=incoming,
                     AutoRescanSharedDirs=1)
    with running_daemon(binary, root, (port, peer_port)) as (proc, ec):
        (music / 'album').mkdir(parents=True)
        (music / 'album' / 'first.bin').write_bytes(os.urandom(100_000))
        wait_shared(proc, ec, ['first.bin'], 90)

        os.replace(music, root / 'away')
        # Written in the same watcher window, so once it is shared that window has been applied.
        (incoming / 'barrier.bin').write_bytes(os.urandom(50_000))
        wait_shared(proc, ec, ['barrier.bin'], 60)
        assert 'first.bin' not in shared(ec), 'first.bin still shared after its folder was renamed'

        os.replace(root / 'away', music)
        (music / 'album' / 'second.bin').write_bytes(os.urandom(100_000))
        wait_shared(proc, ec, ['first.bin', 'second.bin'], 90)


def main():
    binary = str(Path(sys.argv[1]).resolve())
    for test in (run, run_into_tree, run_recreated_dir, run_renamed_tree,
                 run_moved_and_replaced_dirs, run_missing_root):
        def attempt(test=test):
            with tempfile.TemporaryDirectory(prefix='amule-share-watcher-') as scratch:
                # Resolved: macOS FSEvents reports /private/var for /var.
                test(binary, Path(scratch).resolve())
        retry_port_collisions(attempt)
    print('Shared-dir watcher move checks passed')


if __name__ == '__main__':
    main()

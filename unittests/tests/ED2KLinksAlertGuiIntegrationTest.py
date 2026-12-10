#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The GUI's core must keep running while the alert for a failed ED2KLinks link is open.

The alert used to open inside the core tick, so the core stood still until it was closed: the
upload and download queues were not processed, and ED2KLinks was neither removed nor read again.
"""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from AllSearchIntegrationTest import free_ports, retry_port_collisions, start_daemon, stop_daemon
from DaemonConfig import daemon_env, write_amule_conf


def wait(predicate, seconds, failure):
    deadline = time.monotonic() + seconds
    while not predicate():
        assert time.monotonic() < deadline, failure()
        time.sleep(0.05)


def run(gui, daemon, root):
    (root / 'Incoming').mkdir()
    (root / 'Temp').mkdir()
    ports = free_ports(2, peer_index=1)
    write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, ConfirmExit=0, StartupMinimized=1)
    env = daemon_env(root, LANG='C.UTF-8')
    # Seed version notices and the user hash, so no first-run dialog opens.
    seed, ec = start_daemon(daemon, root, ports, env=env, console='seed-console.log')
    ec.sock.close()
    stop_daemon(seed)
    console_file = root / 'gui-console.log'
    links = root / 'ED2KLinks'
    with console_file.open('w') as console:
        proc = subprocess.Popen([gui, '-c', str(root), '--disable-fatal', '-o'],
                                env=env, stdout=console, stderr=subprocess.STDOUT)

        def text():
            return console_file.read_text(errors='replace')

        try:
            wait(lambda: 'Found 0 known shared files' in text() or proc.poll() is not None, 25, text)
            assert proc.poll() is None, text()
            # An invalid hash: the link fails and the alert opens.
            links.write_text('ed2k://|file|bad.bin|1000|zz|/\n')
            wait(lambda: not links.exists(), 10,
                 lambda: 'ED2KLinks was not consumed after a failed link\n' + text())
            assert 'Invalid eD2k link' in text(), text()
            links.write_text(f'ed2k://|file|next.bin|1000|{hashlib.md5(b"next").hexdigest()}|/\n')
            wait(lambda: 'Downloading next.bin' in text(), 10,
                 lambda: 'the next link was not read while the alert was open\n' + text())
            assert proc.poll() is None, text()
        finally:
            stop_daemon(proc, check=sys.exc_info()[0] is None)


def main():
    if not (os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY') or
            os.environ.get('GDK_BACKEND') == 'broadway'):
        print('SKIP: GUI startup needs a display (use xvfb-run).')
        return 77
    gui, daemon = (str(Path(arg).resolve()) for arg in sys.argv[1:3])

    def attempt():
        with tempfile.TemporaryDirectory(prefix='amule-links-alert-') as temporary:
            run(gui, daemon, Path(temporary))

    retry_port_collisions(attempt)
    print('The core kept reading ED2KLinks while the failed-link alert was open')
    return 0


if __name__ == '__main__':
    sys.exit(main())

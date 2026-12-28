#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Cancel a download whose data is in the batch that the write thread works through."""
import os
from pathlib import Path
import sys
import tempfile
import threading
import time

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, tag
from WriteBackpressureIntegrationTest import Source

LIMIT = 64 << 20


def run(binary, shim):
    with tempfile.TemporaryDirectory(prefix='amule-cancel-write-') as directory:
        root, ports = Path(directory), free_ports(2, peer_index=1)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        answer = threading.Event()
        answer.set()
        sources = [Source(index, False, answer) for index in range(2)]
        write_amule_conf(root, ports[0], Address=sources[0].address, Port=ports[1], UDPEnable=0,
                         FilterLanIPs=0, MaxDownload=8192, WriteBufferLimitMiB=LIMIT >> 20)
        gate = root / 'hold-writes'
        gate.touch()
        preload = ':'.join(filter(None, [os.environ.get('AMULE_TEST_PRELOAD_RUNTIME'), shim]))
        # MALLOC_PERTURB_: freed memory changes, so its use shows.
        env = daemon_env(root, LD_PRELOAD=preload, AMULE_TEST_WRITE_GATE=gate, MALLOC_PERTURB_=165)
        try:
            with running_daemon(binary, root, ports, env=env) as (proc, ec):
                # Once an eighth of the buffer limit is full, aMule hands data to the write thread:
                # that is the first batch. The next one has more of the first download, and then
                # both, as the second starts late.
                for source, received in zip(sources, (20 << 20, 6 << 20)):
                    assert add_link(ec, source.link()) == C['EC_OP_NOOP']
                    source.start(ports[1])
                    wait_for(proc, 'the data', lambda: source.requested > received, 60)
                parts = [root / 'Temp/001.part', root / 'Temp/002.part']
                # Hold the write thread again in the next batch.
                gate.unlink()
                deadline = time.monotonic() + 20
                while parts[0].stat().st_blocks * 512 < LIMIT // 8 + (1 << 20):
                    assert time.monotonic() < deadline, 'nothing was written'
                gate.touch()
                time.sleep(0.5)
                assert parts[1].stat().st_blocks == 0, 'the batch was over too soon'
                # The cancel of the second waits for the write of the first, which is held.
                threading.Timer(1, lambda: gate.unlink(missing_ok=True)).start()
                assert ec.call(C['EC_OP_PARTFILE_DELETE'], [
                    tag(C['EC_TAG_PARTFILE'], sources[1].file_hash, 9)])[0] == C['EC_OP_NOOP']
                time.sleep(2)
                assert proc.poll() is None, f'the daemon ended: {proc.returncode}'
                assert parts[0].exists() and not parts[1].exists()
        finally:
            gate.unlink(missing_ok=True)
            for source in sources:
                if hasattr(source, 'worker'):
                    source.close()
                else:
                    source.identity.close()
    print('PASS: the daemon runs on after a cancel during a write')


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(arg).resolve()) for arg in sys.argv[1:3]))

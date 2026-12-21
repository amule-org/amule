#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Download display snapshots must follow two local sources, including idle expiry."""
import hashlib
from pathlib import Path
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, start_daemon, stop_daemon
from DisplayRatesIntegrationTest import DisplayRateMirror, PartialUpdateEC
from ECClient import C, tag
from ED2KLinkIntegrationTest import add_link
from Ed2kPeer import Sources


def run(binary, compress=False):
    with tempfile.TemporaryDirectory(prefix='amule-download-rates-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        ec_port, peer_port = free_ports(2, peer_index=1)
        sources = Sources(2, hashlib.md5(b'display download fixture').digest(), b'display.bin', compress)
        write_amule_conf(root, ec_port, Address=sources.address, Port=peer_port, UDPEnable=0, FilterLanIPs=0,
                         MaxDownload=0, MaxUpload=0)

        ec = partial = proc = None
        try:
            proc, ec = start_daemon(binary, root, (ec_port, peer_port))
            assert add_link(ec, sources.link(8388608)) == C['EC_OP_NOOP']
            sources.start(peer_port)

            partial = PartialUpdateEC(ec_port)
            mirrors = [DisplayRateMirror(ec), DisplayRateMirror(partial)]
            sources.wait_ready(lambda: (root / 'logfile').read_text()[-4000:])
            for speed in (128 * 1024, 256 * 1024):
                sources.rate = speed
                time.sleep(1.3)
                for mirror in mirrors:
                    total, peers, files, downloading = mirror.poll_downloads()
                    assert downloading == 2 and peers > speed, (total, peers, files, downloading)
                    assert abs(peers - files) < speed * 0.25, ('file/peer rates disagree', peers, files)
                    assert abs(total - peers) < speed * 0.5, ('total/peer rates disagree', total, peers)
                    assert all(fields[C['EC_TAG_PARTFILE_SPEED_SMOOTHED']] > 0
                               for fields in mirror.files.values()), 'missing smoothed ETA rate'
            sources.active.clear()
            time.sleep(1.5)
            for mirror in mirrors:
                total, peers, files, downloading = mirror.poll_downloads()
                assert downloading == 2, 'idle expiry lost the source connections'
                assert sum(peer.get(C['EC_TAG_CLIENT_DOWNLOAD_STATE']) == 0
                           for peer in mirror.peers.values()) == 2, 'sources left DS_DOWNLOADING'
                assert total < 4096 and peers == files == 0, ('stale download rates', total, peers, files)
                assert all(fields[C['EC_TAG_PARTFILE_SPEED_SMOOTHED']] > 0
                           for fields in mirror.files.values()), 'idle display overwrote the smoothed ETA rate'
            # Pause clears both rates even though no further partfile Process ticks run.
            assert ec.call(C['EC_OP_PARTFILE_PAUSE'], [tag(C['EC_TAG_PARTFILE'], sources.file_hash, 9)])[0] == C['EC_OP_NOOP']
            for mirror in mirrors:
                _, peers, files, downloading = mirror.poll_downloads()
                assert peers == files == downloading == 0, (peers, files, downloading)
                assert all(fields[C['EC_TAG_PARTFILE_SPEED_SMOOTHED']] == 0
                           for fields in mirror.files.values()), 'paused ETA rate did not reset'
            assert not sources.errors, sources.errors
            print(f'PASS (compressed={compress}): one-second total, two-source and file download rates, step change and idle expiry; legacy/partial EC')
        finally:
            sources.close()
            if partial:
                partial.sock.close()
            if ec:
                ec.sock.close()
            if proc:
                stop_daemon(proc, check=sys.exc_info()[0] is None)


if __name__ == '__main__':
    for compressed in (False, True):
        retry_port_collisions(lambda: run(str(Path(sys.argv[1]).resolve()), compressed))

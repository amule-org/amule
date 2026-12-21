#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Private Kad contacts reach the routing table, and LAN mode starts, only with the LAN filter off."""
import socket
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C
from KadDaemon import (LAN_MODE_TIMEOUT, kad_stats, running_kad_daemon, wait_stat,
                       write_private_contacts)
from KadWire import KADEMLIA2_HELLO_REQ, kad2_hello


def run_daemon(binary, filter_lan):
    with tempfile.TemporaryDirectory(prefix='amule-kad-lan-mode-') as directory:
        root = Path(directory)
        write_private_contacts(root)
        with running_kad_daemon(binary, root, FilterLanIPs=int(filter_lan)) as (proc, ec, udp_port, _):
            # The Kad stats need a first packet. A loopback sender never becomes a contact.
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
                peer.sendto(bytes([0xE4, KADEMLIA2_HELLO_REQ]) + kad2_hello(), ('127.0.0.1', udp_port))
            wait_for(proc, 'Kad to see the first packet',
                     lambda: C['EC_TAG_STATS_KAD_IN_LAN_MODE'] in kad_stats(ec), LAN_MODE_TIMEOUT)
            if not filter_lan:
                wait_stat(proc, ec, 'EC_TAG_STATS_KAD_IN_LAN_MODE', 1, LAN_MODE_TIMEOUT)
            stats = kad_stats(ec)
            expected = 0 if filter_lan else 1
            assert stats[C['EC_TAG_STATS_KAD_NODES']][0] == expected, f'contacts with filter_lan={filter_lan}'
            assert stats[C['EC_TAG_STATS_KAD_IN_LAN_MODE']][0] == expected, f'LAN mode with filter_lan={filter_lan}'


def run(binary):
    run_daemon(binary, filter_lan=False)
    run_daemon(binary, filter_lan=True)
    print('PASS: the private contact loads and LAN mode starts only with the LAN filter off')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

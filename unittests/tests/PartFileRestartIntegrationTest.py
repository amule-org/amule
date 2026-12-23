#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A restart keeps a partial download, and its source seeds lead back to the source.

The source comes from a link, which is not added again after the restart, and the server knows no
sources. So only the seeds can name it.
"""
import os
from pathlib import Path
import sys
import tempfile

from CorruptPartIntegrationTest import file_fields
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, add_link, integer, tag
from Ed2kServer import FakeServer
from HostAddresses import local_ipv4
from NatTRig import merge_clients, number
from PartialUpdatePollingIntegrationTest import PR_HIGH, raise_priority
from SharedFiles import wait_shared
from UdpReaskIntegrationTest import ipv4_int, log_in

NAME = 'restart.bin'
BLOCK = 184320
SIZE = 6 * BLOCK
# In kB/s. The download takes over 8 s, so the daemon stops in the middle of it.
MAX_DOWNLOAD = 128
SF_SOURCE_SEEDS = 7


def run(binary):
    address = local_ipv4()
    with tempfile.TemporaryDirectory(prefix='amule-part-file-restart-') as directory:
        good_root, down_root = Path(directory) / 'good', Path(directory) / 'down'
        good_ports, down_ports = (free_ports(3, udp_indices=(2,), peer_index=1) for _ in range(2))
        # Without Autoconnect, the restarted daemon asks no source before the test has read the file.
        for root, (ec_port, peer_port, udp_port), conf in (
                (good_root, good_ports, {}),
                (down_root, down_ports, {'Autoconnect': 0, 'MaxDownload': MAX_DOWNLOAD})):
            for name in ('Incoming', 'Temp'):
                (root / name).mkdir(parents=True)
            write_amule_conf(root, ec_port, Address=address, Port=peer_port, UDPPort=udp_port,
                             FilterLanIPs=0, ConnectToED2K=1, **conf)
        data = os.urandom(SIZE)
        (good_root / 'Incoming' / NAME).write_bytes(data)

        def partfile(ec):
            return file_fields(ec, C['EC_OP_GET_DLOAD_QUEUE'], C['EC_TAG_PARTFILE'])

        def done(ec):
            return number(partfile(ec), 'EC_TAG_PARTFILE_SIZE_DONE')

        with FakeServer(address, client_id=ipv4_int(address)) as server, \
                running_daemon(binary, good_root, good_ports) as (good, good_ec):
            file_hash = wait_shared(good, good_ec, [NAME], 60)[NAME]
            with running_daemon(binary, down_root, down_ports) as (down, ec):
                save_sources = integer(C['EC_TAG_FILES_SAVE_SOURCES'], 1)
                assert ec.call(C['EC_OP_SET_PREFERENCES'], [
                    tag(C['EC_TAG_PREFS_FILES'], children=[save_sources])])[0] == C['EC_OP_NOOP']
                log_in(ec, server, address)
                assert add_link(ec, f'ed2k://|file|{NAME}|{SIZE}|{file_hash.hex()}|/'
                                    f'|sources,{address}:{good_ports[1]}|/') == C['EC_OP_NOOP']
                raise_priority(ec, 'EC_OP_PARTFILE_PRIO_SET', file_hash)
                wait_for(down, 'the first block', lambda: done(ec) >= BLOCK, 60)
                before = done(ec)

            with running_daemon(binary, down_root, down_ports) as (down, ec):
                fields = partfile(ec)
                assert fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode() == NAME, fields
                assert fields[C['EC_TAG_PARTFILE_HASH']] == file_hash, fields
                assert number(fields, 'EC_TAG_PARTFILE_SIZE_FULL') == SIZE, fields
                assert number(fields, 'EC_TAG_PARTFILE_PRIO') == PR_HIGH, fields
                assert before <= done(ec) < SIZE, (before, done(ec))
                wait_for(down, 'the source from the seeds', lambda: [
                    (number(client, 'EC_TAG_CLIENT_FROM'), number(client, 'EC_TAG_CLIENT_USER_PORT'))
                    for client in merge_clients(ec, {}).values()
                ] == [(SF_SOURCE_SEEDS, good_ports[1])], 30)
                assert ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
                received = down_root / 'Incoming' / NAME
                wait_for(down, 'the download', lambda: received.exists() and received.read_bytes() == data,
                         90)
    print('PASS: the partial download came back after a restart, and finished from its source seeds')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

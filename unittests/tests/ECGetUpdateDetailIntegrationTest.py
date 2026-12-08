#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""GET_UPDATE rejects unsupported detail levels without aborting the daemon."""
from pathlib import Path
import sys
import tempfile

from AllSearchIntegrationTest import C, free_ports, integer, retry_port_collisions, running_daemon
from DaemonConfig import write_amule_conf


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-ec-update-detail-') as scratch:
        root = Path(scratch)
        ports = free_ports(2, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0)
        with running_daemon(binary, root, ports) as (proc, ec):
            for detail in (None, C['EC_DETAIL_CMD'], C['EC_DETAIL_WEB'], C['EC_DETAIL_FULL'],
                           C['EC_DETAIL_UPDATE'], 255):
                tags = [] if detail is None else [integer(C['EC_TAG_DETAIL_LEVEL'], detail)]
                op, reply = ec.call(C['EC_OP_GET_UPDATE'], tags)
                assert op == C['EC_OP_FAILED'], (detail, op, reply)
                assert C['EC_TAG_STRING'] in reply, (detail, reply)
                assert proc.poll() is None
                op, _ = ec.call(C['EC_OP_GET_UPDATE'],
                                [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
                assert op == C['EC_OP_SHARED_FILES'], (detail, op)


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

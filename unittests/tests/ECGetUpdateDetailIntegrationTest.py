#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""File-list requests reject unsupported detail levels without aborting the daemon."""
from pathlib import Path
import sys
import tempfile

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, integer


INVALID_OPCODE = b'Invalid opcode (wrong protocol version?)\0'


def run(binary):
    with tempfile.TemporaryDirectory(prefix='amule-ec-update-detail-') as scratch:
        root = Path(scratch)
        ports = free_ports(2, peer_index=1)
        write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0)
        inc = [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])]
        rejected = [(C['EC_OP_GET_UPDATE'], detail)
                    for detail in (None, C['EC_DETAIL_CMD'], C['EC_DETAIL_WEB'], C['EC_DETAIL_FULL'],
                                   C['EC_DETAIL_UPDATE'], 255)]
        rejected += [(C['EC_OP_GET_SHARED_FILES'], C['EC_DETAIL_INC_UPDATE']),
                     (C['EC_OP_GET_DLOAD_QUEUE'], C['EC_DETAIL_INC_UPDATE'])]
        with running_daemon(binary, root, ports) as (proc, ec):
            for opcode, detail in rejected:
                tags = [] if detail is None else [integer(C['EC_TAG_DETAIL_LEVEL'], detail)]
                op, reply = ec.call(opcode, tags)
                assert op == C['EC_OP_FAILED'], (opcode, detail, op, reply)
                assert C['EC_TAG_STRING'] in reply, (opcode, detail, reply)
                assert reply[C['EC_TAG_STRING']][0] != INVALID_OPCODE, (opcode, detail)
                assert proc.poll() is None
                op, _ = ec.call(C['EC_OP_GET_UPDATE'], inc)
                assert op == C['EC_OP_SHARED_FILES'], (opcode, detail, op)


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

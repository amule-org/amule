# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The daemon's shared files, as EC lists them."""
import DaemonRunner
from ECClient import C


def shared(ec):
    """Map each shared file name to its eD2k hash."""
    opcode, tags = ec.call_list(C['EC_OP_GET_SHARED_FILES'])
    assert opcode == C['EC_OP_SHARED_FILES'], opcode
    files = {}
    for name, _, children in tags:
        if name == C['EC_TAG_KNOWNFILE']:
            fields = {child: value for child, value, _ in children}
            files[fields[C['EC_TAG_PARTFILE_NAME']].rstrip(b'\0').decode()] = fields[C['EC_TAG_PARTFILE_HASH']]
    return files


def wait_shared(proc, ec, names, timeout):
    """shared() once it lists every file in names."""
    def listed():
        files = shared(ec)
        return files if set(names) <= files.keys() else None
    return DaemonRunner.wait_for(proc, f'{", ".join(names)} to be shared', listed, timeout)

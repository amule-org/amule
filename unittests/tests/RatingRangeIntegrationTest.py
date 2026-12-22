#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reject out-of-range file ratings at EC, while preserving valid partial-file ratings."""
from pathlib import Path
import struct
import sys
import tempfile

from AmuleApiClient import configure_amuleapi, http, running_amuleapi
from CompletedFiles import EC, FIXTURES, eventually, field
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, integer, string, tag
from OfferFilesInteropPeer import CompletionSource


def set_rating(ec, digest, text, score):
    return ec.call('EC_OP_SHARED_FILE_SET_COMMENT', [
        tag(C['EC_TAG_KNOWNFILE'], bytes.fromhex(digest), 9),
        string(C['EC_TAG_KNOWNFILE_COMMENT'], text),
        tag(C['EC_TAG_KNOWNFILE_RATING'], struct.pack('!Q', score), 5)])[0]


def run(daemon, api, root):
    (root / 'Incoming').mkdir()
    # Synthetic partially shared download (valid first part and missing tail).
    partial = CompletionSource(root).file_hash.hex()
    local_content, local = FIXTURES[1]
    (root / 'Incoming' / 'local.txt').write_bytes(local_content)
    ec_port, peer_port, udp_port, http_port = free_ports(4, udp_indices=(2,), peer_index=1)
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port)
    env = daemon_env(root)
    with running_daemon(daemon, root, (ec_port, peer_port, udp_port), env=env, ec_class=EC) as (_, ec):
        eventually(lambda: partial in ec.files() and
                   field(ec.files()[partial][1], 'EC_TAG_PARTFILE_SHARED') == 1)
        eventually(lambda: local in ec.files(True))
        for digest, shared in ((partial, False), (local, True)):
            assert set_rating(ec, digest, 'preview warning', 1) == C['EC_OP_NOOP']

            def check(text, rating):
                row = ec.files(shared)[digest][1]
                return (field(row, 'EC_TAG_KNOWNFILE_COMMENT').rstrip(b'\0') == text.encode()
                        and field(row, 'EC_TAG_KNOWNFILE_RATING') == rating)

            eventually(lambda: check('preview warning', 1))
            for invalid in (6, 255, 256, 2**32 + 1, 2**64 - 1):
                assert set_rating(ec, digest, 'must not be saved', invalid) == C['EC_OP_FAILED'], invalid
                assert check('preview warning', 1), ('invalid rating changed an existing review', invalid)

            for valid in (2, 3, 4, 5, 0, 1):
                text = 'valid rating ' + str(valid)
                assert set_rating(ec, digest, text, valid) == C['EC_OP_NOOP'], valid
                eventually(lambda: check(text, valid))
        print('PASS: EC rejects all out-of-range scores without touching the old review; accepts 0-5 including shared partial files')

        api_dir = root / 'api'
        api_dir.mkdir()
        with (root / 'api.log').open('w') as log:
            configure_amuleapi(api, api_dir, env, log)
            with running_amuleapi(api, api_dir, ec_port, http_port, env, log) as (_, base, token):
                for kind in ('downloads', 'shared'):
                    path = '/' + kind + '/' + partial
                    eventually(lambda: http(base, path, token)[0] == 200)
                    for text, value in (('fake preview', 1), ('updated warning', 1), ('comment only', 0)):
                        status, row = http(base, path, token, 'PATCH', {'my_comment': text, 'my_rating': value})
                        assert status == 200, row
                        status, row = http(base, path, token)
                        assert status == 200 and row['my_rating'] == value and row['my_comment'] == text, row
        print('PASS: API v1 still accepts partial-file warnings, changes and unrated comments on both routes')


def main():
    daemon, api = (str(Path(arg).resolve()) for arg in sys.argv[1:3])
    def attempt():
        with tempfile.TemporaryDirectory(prefix='amule-rating-range-') as tmp:
            run(daemon, api, Path(tmp))
    retry_port_collisions(attempt)


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Reject all scores on uploadable incomplete files through real offline EC/REST."""
import os
from pathlib import Path
import sys
import tempfile

from AmuleApiClient import configure_amuleapi, http, running_amuleapi
from CompletedFiles import EC, FIXTURES, eventually, field, seed_part
from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C, integer, string, tag
from OfferFilesInteropPeer import CompletionSource


def set_rating(ec, digest, text, score):
    return ec.call('EC_OP_SHARED_FILE_SET_COMMENT', [
        tag(C['EC_TAG_KNOWNFILE'], bytes.fromhex(digest), 9),
        string(C['EC_TAG_KNOWNFILE_COMMENT'], text),
        integer(C['EC_TAG_KNOWNFILE_RATING'], score)])[0]


def run(daemon, api, root):
    (root / 'Incoming').mkdir()
    # Writes a two-part file with a valid first part and a missing tail.
    partial = CompletionSource(root).file_hash.hex()
    content, completed = FIXTURES[0]
    seed_part(root, 2, content, completed)
    local_content, local = FIXTURES[1]
    (root / 'Incoming' / 'local.txt').write_bytes(local_content)
    ec_port, peer_port, udp_port, http_port = free_ports(4, udp_indices=(2,), peer_index=1)
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, AutoRescanSharedDirs=0)
    env = daemon_env(root)
    with running_daemon(daemon, root, (ec_port, peer_port, udp_port), env=env, ec_class=EC) as (_, ec):
        eventually(lambda: partial in ec.files() and
                   field(ec.files()[partial][1], 'EC_TAG_PARTFILE_SHARED') == 1)
        eventually(lambda: completed in ec.files() and
                   field(ec.files()[completed][1], 'EC_TAG_PARTFILE_STATUS') == 9)
        eventually(lambda: local in ec.files(True))
        for score in range(1, 6):
            assert set_rating(ec, partial, 'must not be saved', score) == C['EC_OP_FAILED']
        assert set_rating(ec, partial, 'unrated warning', 0) == C['EC_OP_NOOP']
        assert set_rating(ec, completed, 'completed', 1) == C['EC_OP_NOOP']
        assert set_rating(ec, local, 'already local', 5) == C['EC_OP_NOOP']
        assert set_rating(ec, local, 'must not be saved', 256) == C['EC_OP_FAILED']
        print('PASS: EC rejects all five scores for a partially shared file; permits comment-only and complete scores')

        api_dir = root / 'api'
        api_dir.mkdir()
        with (root / 'api.log').open('w') as log:
            configure_amuleapi(api, api_dir, env, log)
            with running_amuleapi(api, api_dir, ec_port, http_port, env, log) as (_, base, token):
                def state(path):
                    code, row = http(base, path, token)
                    return row if code == 200 else None

                for kind in ('downloads', 'shared'):
                    path = '/' + kind + '/' + partial
                    row = eventually(lambda: state(path))
                    assert row['rating_allowed'] is False, row
                    assert row['my_rating'] == 0 and row['my_comment'] == 'unrated warning', row
                    for score in range(1, 6):
                        code, error = http(base, path, token, 'PATCH',
                                           {'my_rating': score, 'my_comment': 'must not be saved'})
                        assert code == 409 and error['error']['code'] == 'rating_requires_complete', error
                        row = state(path)
                        assert row['my_rating'] == 0 and row['my_comment'] == 'unrated warning', row
                    assert http(base, path, token, 'PATCH',
                                {'my_rating': 0, 'my_comment': 'unrated warning'})[0] == 200

                for path, old in (('/downloads/' + completed, 1), ('/shared/' + completed, 1),
                                  ('/shared/' + local, 5)):
                    row = eventually(lambda: state(path))
                    assert row['rating_allowed'] is True and row['my_rating'] == old, row
                for path in ('/downloads/' + completed, '/shared/' + local):
                    for score in (1, 5, 0):
                        code, row = http(base, path, token, 'PATCH',
                                         {'my_rating': score, 'my_comment': 'synthetic comment'})
                        assert code == 200, row
                        eventually(lambda: state(path)['my_rating'] == score)
                print('PASS: REST guards both partial routes while allowing completed and already-local scores and reset')

                # A known-complete file whose integrity subsequently fails must hide its
                # previously saved rating and reject new scores, without losing the text.
                path = '/shared/' + local
                assert http(base, path, token, 'PATCH',
                            {'my_rating': 4, 'my_comment': 'previously rated'})[0] == 200
                local_file = root / 'Incoming' / 'local.txt'
                stamp = local_file.stat()
                local_file.write_bytes(b'zzz')
                os.utime(local_file, ns=(stamp.st_atime_ns, stamp.st_mtime_ns))
                assert ec.call('EC_OP_VERIFY_LOCAL_DATA', [
                    tag(C['EC_TAG_KNOWNFILE'], bytes.fromhex(local), 9)])[0] == C['EC_OP_NOOP']
                eventually(lambda: not state(path)['rating_allowed'])
                # GET_SHARED_FILES is full-detail, including the actual effective score.
                row = ec.files(True)[local][1]
                assert field(row, 'EC_TAG_KNOWNFILE_RATING') == 0, row
                assert field(row, 'EC_TAG_KNOWNFILE_COMMENT').rstrip(b'\0') == b'previously rated'
                assert set_rating(ec, local, 'must not be saved', 1) == C['EC_OP_FAILED']
                code, error = http(base, path, token, 'PATCH',
                                   {'my_rating': 1, 'my_comment': 'must not be saved'})
                assert code == 409 and error['error']['code'] == 'rating_requires_complete', error
                assert http(base, path, token, 'PATCH',
                            {'my_rating': 0, 'my_comment': 'unrated corruption warning'})[0] == 200
                print('PASS: known corruption suppresses an existing score and blocks further ratings')



def main():
    daemon, api = (str(Path(arg).resolve()) for arg in sys.argv[1:3])
    def attempt():
        with tempfile.TemporaryDirectory(prefix='amule-complete-rating-') as tmp:
            run(daemon, api, Path(tmp))
    retry_port_collisions(attempt)


if __name__ == '__main__':
    main()

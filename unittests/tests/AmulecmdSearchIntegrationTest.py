#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""The real command client records media filters and stops only its named daemon search."""
from pathlib import Path
import sys
import tempfile

from DaemonConfig import daemon_env
from DaemonRunner import amulecmd, retry_port_collisions, running_daemon
from ECClient import C, integer
from SearchParamsRestoreIntegrationTest import configure, search_list
from StoredSearch import stored_result, stored_search

FIRST_KAD_SEARCH = 0x80000001  # the id a fresh daemon gives its first Kad search


def run(daemon, client):
    with tempfile.TemporaryDirectory(prefix='amulecmd-search-daemon-') as directory:
        root = Path(directory)
        (root / 'StoredSearches.met').write_bytes(stored_search([stored_result('retained.bin')]))
        ports = configure(root)

        def command(text, expected):
            result = amulecmd(client, ports[0], '-c', text, env=daemon_env(directory))
            output = result.stdout + result.stderr
            assert expected in output, (text, result.returncode, output)
            return output

        def session(*lines):
            """Runs lines in one amulecmd login. A Kad search without contacts stops itself within
            2 s and is gone 15 s later, and on a busy host one login can take over a second."""
            result = amulecmd(client, ports[0], env=daemon_env(directory),
                              script='\n'.join((*lines, 'quit', '')))
            assert result.returncode == 0, (lines, result.returncode, result.stdout + result.stderr)
            return result.stdout + result.stderr

        with running_daemon(daemon, root, ports, server_udp=True) as (_, ec):
            command('search list', '123\t')
            before = ec.call_list(C['EC_OP_SEARCH_RESULTS'], [integer(C['EC_TAG_SEARCH_ID'], 123)])
            assert before[1], before
            command('search stop 123', 'retained results were not removed')
            assert ec.call_list(C['EC_OP_SEARCH_RESULTS'], [integer(C['EC_TAG_SEARCH_ID'], 123)]) == before
            assert ec.call(C['EC_OP_KAD_START'])[0] == C['EC_OP_NOOP']
            sid = FIRST_KAD_SEARCH
            output = session('search kad cmdmetadata --min-bitrate 320 --min-duration 3723 '
                '--codec FLAC --artist "Test Artist" --album "Test Album" --title "曲 Title"',
                f'search more {sid}')
            assert f'Search started (id {sid})' in output, output
            assert 'More-results request processed' in output, output
            fields = search_list(ec)[sid]
            for name, expected in {'MIN_BITRATE': 320, 'MIN_LENGTH': 3723}.items():
                assert int.from_bytes(fields[C['EC_TAG_SEARCH_' + name]], 'big') == expected
            for name, expected in {'CODEC': 'FLAC', 'ARTIST': 'Test Artist',
                                   'ALBUM': 'Test Album', 'TITLE': '曲 Title'}.items():
                assert fields[C['EC_TAG_SEARCH_' + name]].rstrip(b'\0').decode() == expected
            other = ec.start('unaffectedquery', kind=C['EC_SEARCH_KAD'])
            assert ec.progress(sid)[C['EC_TAG_SEARCH_KAD_ACTIVE']][0] == 1
            command(f'search stop {sid}', 'retained results were not removed')
            assert ec.progress(sid)[C['EC_TAG_SEARCH_KAD_ACTIVE']][0] == 0
            assert ec.progress(other)[C['EC_TAG_SEARCH_KAD_ACTIVE']][0] == 1
            assert sid in search_list(ec)
            output = session(f'search more {sid}', f'search stop {sid}',
                             'search stop 4294967295', 'search more 4294967295')
            assert output.count('No further results') == 2, output
            assert output.count('retained results were not removed') == 2, output
            assert ec.progress(other)[C['EC_TAG_SEARCH_KAD_ACTIVE']][0] == 1
            command('search kad invalid --min-bitrate 1000001', 'Invalid search filter syntax')
            assert set(search_list(ec)) == {123, sid, other}

            command('search stop 123', 'retained results were not removed')
            assert ec.call_list(C['EC_OP_SEARCH_RESULTS'], [integer(C['EC_TAG_SEARCH_ID'], 123)]) == before
            print('PASS: real daemon records all media filters; stop retains results and leaves other searches active')

        # Restart the same configuration: the command client's recorded form and the
        # pre-existing retained result must survive, not only its immediate EC reply.
        ports = configure(root)
        with running_daemon(daemon, root, ports, server_udp=True) as (_, ec):
            command('search list', str(sid) + '\tcmdmetadata')
            fields = search_list(ec)[sid]
            assert int.from_bytes(fields[C['EC_TAG_SEARCH_MIN_LENGTH']], 'big') == 3723
            assert int.from_bytes(fields[C['EC_TAG_SEARCH_MIN_BITRATE']], 'big') == 320
            for name, expected in {'CODEC': 'FLAC', 'ARTIST': 'Test Artist',
                                   'ALBUM': 'Test Album', 'TITLE': '曲 Title'}.items():
                assert fields[C['EC_TAG_SEARCH_' + name]].rstrip(b'\0').decode() == expected
            results = ec.call_list(C['EC_OP_SEARCH_RESULTS'], [integer(C['EC_TAG_SEARCH_ID'], 123)])
            assert results[1], results


if __name__ == '__main__':
    retry_port_collisions(run, *(str(Path(arg).resolve()) for arg in sys.argv[1:]))

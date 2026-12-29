#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the offline amuleapi curl phases side by side, each on an amuled of its own.

Every phase gets a fresh amuled with its own ports and directory, and one run-all.sh that
runs only that phase against it. So phases share no state, and a phase that needs another
one's leftovers fails here.

Usage: run-parallel.py [--jobs N] [phase...]
Without a phase it runs every [0-9]*.sh in this directory except NEEDS_NETWORK. AMULEAPI_BIN
and AMULED_BIN name the binaries; the default is the newest build tree, as for run-all.sh.
"""
import argparse
import contextlib
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import itertools
import os
from pathlib import Path
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import traceback

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[1] / 'tests'))

from DaemonConfig import EC_PASSWORD, write_amule_conf  # noqa: E402
from DaemonRunner import spawn_daemon, stop_daemon, wait_daemon_started  # noqa: E402
from Ed2kServer import (OP_SEARCHREQUEST, OP_SEARCHRESULT, OP_SERVERSTATUS, FakeServer,  # noqa: E402
                        packet)
from HostAddresses import private_address  # noqa: E402
from StoredSearch import search_record  # noqa: E402
import second_amule  # noqa: E402

# Phases an offline amuled cannot serve. A phase that is not here runs, so a new one needs no
# entry; if it needs the network it fails, and gets a line here with the reason.
#
# 00 and 99 bracket the full suite with a peer fixture built from a real search hit.
NEEDS_NETWORK = (
    '00-peer-fixture.sh',
    '99-peer-fixture-teardown.sh',
)

# Phases that search, or change a connection: their amuled logs in to a fake ed2k server, and runs Kad.
# Without contacts, unless the phase is in NEEDS_CLIENT too.
NEEDS_SERVER = (
    '05-read-servers-kad-categories-prefs.sh',
    '07-read-stats-and-search-results.sh',
    '10-refresher-lazy-ondemand.sh',
    '14-servers-mutations.sh',
    '16-networks-connect.sh',
    '19-search.sh',
    '20-etag-conditional-get.sh',
    '22-sse-diff-emission.sh',
    '24-sse-resync.sh',
    '26-rfc-followup-endpoints.sh',
    '28-list-pagination-sort.sh',
    '40-http-conformance.sh',
    '44-base-path.sh',
)

# Phases that look at a connected client: these also get a second amuled, see second_amule.py.
NEEDS_CLIENT = (
    '04-read-downloads-shared.sh',
    '08-read-download-parts.sh',
    '09-refresher-consolidation.sh',
    '10-refresher-lazy-ondemand.sh',
    '19-search.sh',
    '22-sse-diff-emission.sh',
    '26-rfc-followup-endpoints.sh',
    '33-known-clients.sh',
    '42-path-and-body-contracts.sh',
    '43-client-protocol-extensions.sh',
)

# Of those, the ones that need a client amuled can't contact: amuled gets a LowID.
NEEDS_LOWID = ('19-search.sh',)

# Phases that look at a download in a given state.
NEEDS_HALF_DONE = (
    '17-shared-priority-patch.sh',
    '30-shared-verify.sh',
    '41-shared-content.sh',
)
NEEDS_FINISHED = (
    '11-downloads-default-filter.sh',
    '13-downloads-delete-clear.sh',
)

# Phases that need a shared audio file.
NEEDS_AUDIO = (
    '04-read-downloads-shared.sh',
    '22-sse-diff-emission.sh',
    '39-shared-media-refresh.sh',
)
# Silence: 100 frames of MPEG-1 Layer III at 128 kbit/s and 44.1 kHz.
MP3 = (bytes.fromhex('fffb9000') + bytes(413)) * 100

# 24 waits for amuleapi to notice that a subscriber is gone, which it does when a write fails.
NEEDS_EVENTS = ('24-sse-resync.sh',)

# amule.conf keys a phase needs on top of DaemonConfig.OFFLINE, which has every startup download
# off. POST /version/check answers 409 while the update check is off.
AMULE_CONF = {'01-version-and-errors.sh': {'NewVersionCheck': 1}}

# Started first, longest first, so that no long phase runs alone at the end. Only the total time
# depends on this list.
LONGEST = (
    '19-search.sh',
    '52-category-folder-shares.sh',
    '24-sse-resync.sh',
    '21-sse-heartbeat.sh',
    '40-http-conformance.sh',
    '26-rfc-followup-endpoints.sh',
    '45-all-search.sh',
    '46-sse-session-end.sh',
    '22-sse-diff-emission.sh',
    '23-sse-replay.sh',
)

# Of one phase, in the report at the end. The output has them all.
MAX_FAILED_CHECKS = 10

# A hung phase fails with its output instead of running into the CI job's timeout.
PHASE_TIMEOUT = 300

# Below the ephemeral ranges, so no client socket holds a port a phase restarts amuleapi on.
# 15-preferences-patch.sh occupies one from 20000 up.
PORTS = iter(range(14000, 20000, 10))
PORTS_LOCK = threading.Lock()

# The same choice run-all.sh makes.
FIND_BINARIES = """. "$1/lib/amuleapi-bin.sh"
api=${AMULEAPI_BIN:-$(_find_amuleapi_bin "$2")}
echo "$api"
echo "${AMULED_BIN:-$(_find_amuled_bin "$api")}"
"""


def phase_ports():
    """Free (EC, HTTP, ed2k TCP, ed2k UDP) ports. amuled also binds UDP at ed2k TCP + 3."""
    with PORTS_LOCK:
        for base in PORTS:
            try:
                for kind, port in ((socket.SOCK_STREAM, base), (socket.SOCK_STREAM, base + 1),
                                   (socket.SOCK_STREAM, base + 2), (socket.SOCK_DGRAM, base + 5),
                                   (socket.SOCK_DGRAM, base + 6)):
                    with socket.socket(socket.AF_INET, kind) as sock:
                        sock.bind(('', port))
            except OSError:
                continue
            return base, base + 1, base + 2, base + 6
    raise RuntimeError('no free ports between 14000 and 20000')


def search(session, body):
    """Finds a few files, one of them under two names. 19 has a keyword that must find none."""
    records = []
    if b'nosuchkeyword' not in body:
        for name, content in (('smoke one.iso', b'1'), ('smoke two.avi', b'2'), ('smoke 2.avi', b'2'),
                              ('smoke three.mp3', b'3')):
            records.append(hashlib.md5(content).digest() + search_record(name)[16:])
    session.send(OP_SEARCHRESULT, struct.pack('<I', len(records)) + b''.join(records))


def report_users(server):
    """The user count of the server changes every second, so amuleapi always has an event to send."""
    try:
        server.wait_login(60)
        for users in itertools.count(1):
            server.send(packet(OP_SERVERSTATUS, struct.pack('<II', users, 1000)))
            time.sleep(1)
    except (AttributeError, OSError):
        pass  # The phase is over, or amuled never logged in.


def run_phase(phase, amuled, amuleapi):
    """Run one phase; returns (error, seconds, output). error is None when it passed."""
    start = time.monotonic()
    # Under /tmp, which allowed-remote-dirs.dat opens to the phases that create folders.
    with tempfile.TemporaryDirectory(prefix='amuleapi-smoke-', dir='/tmp') as temporary:
        root = Path(temporary)
        core = root / 'core'
        incoming = core / 'Incoming'
        incoming.mkdir(parents=True)
        (core / 'Temp').mkdir()
        (core / 'allowed-remote-dirs.dat').write_text(f'/tmp\n{tempfile.gettempdir()}\n')
        ec_port, http_port, peer_port, udp_port = phase_ports()
        conf = dict(UDPEnable=0, Autoconnect=0, **AMULE_CONF.get(phase, {}))
        servers, sections = [], {}
        if phase in NEEDS_SERVER + NEEDS_HALF_DONE:
            for name in ('one', 'two', 'three'):  # 28 walks the shared files page by page.
                (incoming / f'shared {name}.bin').write_bytes(name.encode() * 100)
        if phase in NEEDS_CLIENT + NEEDS_HALF_DONE:
            second_amule.seed_half_done(core)
        if phase in NEEDS_AUDIO:
            (incoming / 'smoke.mp3').write_bytes(MP3)
        if phase in NEEDS_FINISHED:
            second_amule.seed_finished(core)
        if phase in NEEDS_SERVER + NEEDS_CLIENT:
            # amuled connects to the first. 14 adds the second to the list, and connects to it.
            # Not on loopback, which amuled refuses for a server.
            address = private_address()
            if address is None:
                return 'this host has no private IPv4 for the fake server', 0, ''
            handlers = {OP_SEARCHREQUEST: search}
            servers = [FakeServer(address, handlers=handlers) for _ in range(2)]
            if phase in NEEDS_CLIENT:
                second_ec, _, second_port, second_udp = phase_ports()
                servers.insert(0, second_amule.introducing_server(address, peer_port, second_port, handlers))
                (incoming / second_amule.UPLOAD).write_bytes(second_amule.contents()[2])
                conf['MaxUpload'] = second_amule.UPLOAD_LIMIT
            (core / 'staticservers.dat').write_text(f'{address}:{servers[0].port},0,smoke fixture\n')
            (core / 'nodes.dat').write_bytes(struct.pack('<III', 0, 1, 0))
            if phase in NEEDS_EVENTS:
                threading.Thread(target=report_users, args=servers[:1], daemon=True).start()
            conf.update(UDPEnable=1, Autoconnect=1, ConnectToED2K=1, FilterLanIPs=0,
                        ConnectToKad=int(phase in NEEDS_SERVER))
            # Or amuled tries servers with an obfuscation port first, and these have none.
            sections = {'Obfuscation': {'IsClientCryptLayerSupported': 0}}
            if phase in NEEDS_LOWID:
                conf['SmartIdCheck'] = 0  # Or amuled ignores a LowID that follows a HighID.
        write_amule_conf(core, ec_port, Address=None, Port=peer_port, UDPPort=udp_port,
                         sections=sections, **conf)
        output = root / 'output'
        daemon = error = None
        second = contextlib.ExitStack()
        try:
            if phase in NEEDS_CLIENT:
                wait_transfers = second.enter_context(second_amule.second_amule(
                    amuled, root / 'second', (second_ec, second_port, second_udp), address, servers[0],
                    core if phase in NEEDS_SERVER else None, phase in NEEDS_LOWID))
            daemon = spawn_daemon(amuled, core)
            wait_daemon_started(daemon, ec_port, core, peer_port)
            if servers and not servers[0].wait_login(30, logins=2 if phase in NEEDS_CLIENT else 1):
                raise RuntimeError('amuled did not log in to the fake server')
            if phase in NEEDS_CLIENT:
                wait_transfers(ec_port)
            with output.open('w') as log:
                env = dict(os.environ, AMULEAPI_BIN=str(amuleapi), AMULED_BIN=str(amuled),
                           EC_HOST='127.0.0.1', EC_PORT=str(ec_port), EC_PASSWORD=EC_PASSWORD,
                           HTTP_PORT=str(http_port), SMOKE_DIR=str(root),
                           AMULE_SHARED_DIR=str(incoming), AMULE_CONFIG_DIR=str(core),
                           SMOKE_FIXTURE='1')
                if servers:
                    env['SMOKE_SERVER'] = f'{address}:{servers[-1].port}'
                run_all = subprocess.Popen([str(HERE / 'run-all.sh'), phase], env=env, stdout=log,
                                           stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL)
                try:
                    run_all.wait(PHASE_TIMEOUT)
                except subprocess.TimeoutExpired:
                    # Ends the phase script; run-all.sh then cleans up and fails.
                    subprocess.run(['pkill', '-P', str(run_all.pid)], check=False)
                    run_all.wait()
                    error = f'no result after {PHASE_TIMEOUT} s'
            if error is None and run_all.returncode != 0:
                error = f'run-all.sh exited with {run_all.returncode}'
        except (AssertionError, EOFError, OSError, RuntimeError) as exception:
            error = str(exception) or repr(exception)
        finally:
            # First: every other error follows from this one.
            if daemon and daemon.poll() is not None:
                error = f'amuled exited with {daemon.returncode} during the phase'
            for name, stop in (('second amuled', second.close), ('amuled', lambda: daemon and stop_daemon(
                    daemon, timeout=30, check=error is None))):
                try:
                    stop()
                except AssertionError as exception:
                    error = f'{error}; {name}: {exception}' if error else f'{name}: {exception}'
            for server in servers:
                server.close()
        text = output.read_text(errors='replace') if output.exists() else ''
        if error is not None:
            for path in (root / 'amuleapi.log', core / 'console.log', core / 'logfile',
                         root / 'second' / 'logfile'):
                if path.exists():
                    tail = path.read_text(errors='replace').splitlines()[-200:]
                    text += '\n'.join(['', f'----- {path.relative_to(root)} -----', *tail])
            text += f'\n{phase}: {error}\n'
    return error, time.monotonic() - start, text


def failed_checks(text):
    """The failed checks in the output of a phase, each with the start of its details. Without any, the
    end of the output: a few phases do not use lib/common.sh."""
    lines = text.split('\n----- ', 1)[0].splitlines()  # not the logs after it
    # "FAIL: 1/95 failed" is only the count.
    found = [n for n, line in enumerate(lines)
             if re.match(r'  FAIL  |FATAL: |FAIL: (?!\d+/\d+ failed)', line)]
    report = []
    for n in found[:MAX_FAILED_CHECKS]:
        report.append(f'  {lines[n].removeprefix("  FAIL  ")[:200]}')
        details = itertools.takewhile(lambda line: line.startswith(' ' * 8), lines[n + 1:n + 4])
        report += [f'    {detail.strip()[:200]}' for detail in details]
    if len(found) > MAX_FAILED_CHECKS:
        report.append(f'  and {len(found) - MAX_FAILED_CHECKS} more')
    return report or [f'  {line.strip()[:200]}' for line in lines
                      if line.strip(' ^') and not line.startswith('OVERALL: ')][-5:]


def main():
    parser = argparse.ArgumentParser(description=__doc__.split('\n', 1)[0])
    parser.add_argument('--jobs', type=int, default=6, help='phases at a time (default: 6)')
    parser.add_argument('phases', nargs='*', metavar='phase')
    args = parser.parse_args()

    found = subprocess.run(['bash', '-c', FIND_BINARIES, 'find', HERE, HERE.parents[2]],
                           stdout=subprocess.PIPE, text=True, check=True).stdout.splitlines()
    for name, binary in zip(('amuleapi', 'amuled'), found):
        if not (Path(binary).is_file() and os.access(binary, os.X_OK)):
            parser.error(f'no {name} binary found; build one or set {name.upper()}_BIN')
    amuleapi, amuled = (Path(binary).resolve() for binary in found)

    on_disk = sorted(path.name for path in HERE.glob('[0-9]*.sh'))
    # A stale name here would quietly shrink what runs.
    unknown = {*NEEDS_NETWORK, *NEEDS_SERVER, *NEEDS_CLIENT, *NEEDS_LOWID, *NEEDS_HALF_DONE, *NEEDS_FINISHED,
               *NEEDS_AUDIO, *NEEDS_EVENTS, *AMULE_CONF, *LONGEST, *args.phases}.difference(on_disk)
    if unknown:
        parser.error('no such phase: ' + ', '.join(sorted(unknown)))
    phases = args.phases or [name for name in on_disk if name not in NEEDS_NETWORK]
    phases.sort(key=lambda name: LONGEST.index(name) if name in LONGEST else len(LONGEST))

    print(f'running {len(phases)} phases, {args.jobs} at a time: {" ".join(phases)}', flush=True)
    start = time.monotonic()
    errors, failures, skips = {}, {}, []
    pool = ThreadPoolExecutor(args.jobs)
    try:
        running = {pool.submit(run_phase, phase, amuled, amuleapi): phase for phase in phases}
        for future in as_completed(running):
            phase = running[future]
            try:
                errors[phase], seconds, text = future.result()
            except Exception as exception:  # Or the other phases, and the report, are lost.
                errors[phase], seconds, text = repr(exception), 0, traceback.format_exc()
            failures[phase] = failed_checks(text)
            skips += [f'{phase}: {line[8:]}' for line in text.splitlines() if line.startswith('  SKIP  ')]
            print(f'{text}\n{phase}: {"passed" if errors[phase] is None else "FAILED"} in '
                  f'{seconds:.1f} s\n', flush=True)
    finally:
        pool.shutdown(cancel_futures=True)
    failed = [phase for phase in phases if errors[phase] is not None]
    report = [f'{len(phases) - len(failed)} of {len(phases)} phases passed in {time.monotonic() - start:.0f} s']
    for phase in failed:
        report += [f'FAILED: {phase}: {errors[phase].splitlines()[0][:200]}', *failures[phase]]
    report += [f'{len(skips)} checks skipped', *(f'  {skip}' for skip in sorted(skips))]
    print('\n'.join(report))
    if summary := os.environ.get('GITHUB_STEP_SUMMARY'):  # the page of a CI run
        with open(summary, 'a', encoding='utf-8') as page:
            page.write('\n'.join(['### amuleapi curl phases', '```', *report, '```', '']))
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())

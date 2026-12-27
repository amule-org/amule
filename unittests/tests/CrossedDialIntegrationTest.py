#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two LowID daemons punched to each other by their server keep one stream between them.

Two real daemons log in to a fake ed2k-server that gives both a LowID, announces the hole punch
(0x20000) and lists each as the other's source, with its user hash as ed2k-server does. Each shares
two files and downloads the other's first one, so each asks the server to punch the other
(OP_LOWID_HOLEPUNCH_REQUEST, 0x60). The server answers only once both requests are in, with one
OP_LOWID_HOLEPUNCH_INFO (0x61) to each: both are requesters, so both dial. When two streams cross,
CClientList::AttachToAlreadyKnown() has to keep the same one on both sides.

Four cases:
- simultaneous: both 0x61s at once. A first hello over QUIC ends the other side's dial while that is
  still in its handshake, so one stream opens. Not in mixed, where that side prefers uTP. One stream
  opens too when a SYN comes once the peer's own dial is connected: the peer refuses it. Else both
  open, and each side's hello answer decides.
- idle: the second daemon's own 0x61 once both files went over the first stream, to the daemon with
  the larger user hash. The first dialler keeps its stream when the second one's hello comes.
- mid_transfer: the second daemon's own 0x61 while the files are on their way, to the daemon with
  the smaller user hash. Both sides move to the second stream, and both transfers start over on it.
- second_file: only b downloads, so one stream opens. Once a's first file came over it, b downloads
  a's second file, which must take the same stream: no new 0x60, no new dial.

In idle and mid_transfer the server names the first dialler to the second daemon at once, as a real
server sends both sides a 0x61: a 25-byte one, with no peer ID, which leaves the second daemon the
target, so it takes the stream and does not dial. Its own 0x61 comes after the 10 s in which a 0x61
for the same peer is taken as a duplicate.

In the first three, a side logs at most one tie-break and, when both do, they keep the same stream.
In all four, each side ends with one connected, identified client for the other on its only client
socket, over the transport expected, and every file arrives.

The second argument picks the transports: utp, or quic with QUIC NAT-T on in both daemons, and every
dial goes over it: each peer was named to the other first, so it answers the dialler's CAPS and takes
its stream. Or mixed: a prefers QUIC and b uTP, so each dials its own (all cases but second_file).
Idle keeps the first dialler's transport and mid_transfer the second's; simultaneous may keep either,
since a dial still in its handshake loses to the stream that already brought a hello, but both sides
keep the same one.

The daemons listen on a private non-loopback IPv4: a rendezvous never dials a loopback address.
"""
import contextlib
from pathlib import Path
import sys
import tempfile
import threading
import time

from DaemonRunner import retry_port_collisions, wait_for
from HostAddresses import private_address
from NatTRig import ACCEPTED, LOWIDS, Node, PunchServer, log_in, number, print_failure

# Each mode's preferred transport for daemons a and b.
PREFERENCES = {'utp': ('utp', 'utp'), 'quic': ('quic', 'quic'), 'mixed': ('quic', 'utp')}
STABLE_S = 1
# A dial whose SYN the peer refused ends after about 21 s.
SETTLE_S = 40
TIE_BREAK = 'Hello tie-break with '
# Odd sizes under one part, so no hashset is asked for. In mid_transfer, an upload limit (KB/s) keeps
# them on their way for some 20 s, so the second dial comes during the transfer.
CASES = {
    'simultaneous': {'sizes': (300_007, 200_003), 'second': 0.0, 'first': None, 'max_upload': 0},
    'idle': {'sizes': (300_007, 200_003), 'second': 'received', 'first': 'smaller', 'max_upload': 0},
    'mid_transfer': {'sizes': (5_000_011, 4_000_007), 'second': 0.3, 'first': 'larger', 'max_upload': 250},
    'second_file': {'sizes': (300_007, 200_003), 'second': 0.0, 'first': None, 'max_upload': 0,
                    'one_way': True},
}


def plan(case):
    setup = dict(CASES[case])
    setup.setdefault('one_way', False)
    return setup


def plan_dials(case, setup, prefs, early):
    """The transports of the first and the second dial, and of the stream both sides keep (None: either,
    the same on both), once the user hashes say which daemon dials first."""
    late = 'b' if early == 'a' else 'a'
    first, second = setup['dials'] = (prefs[early], prefs[late])
    if case == 'second_file':
        setup['kept'] = prefs['b']
    elif case == 'mid_transfer':
        setup['kept'] = second
    elif case == 'idle' or first == second:
        setup['kept'] = first
    else:
        setup['kept'] = None


def streams(node):
    """What node's log says about the streams to the other daemon and the tie-break between them."""
    lines = node.log().splitlines()
    tie_breaks = [n for n, line in enumerate(lines) if TIE_BREAK in line]
    parts = [n for n, line in enumerate(lines) if 'Remote Client: OP_SENDINGPART from ' in line]
    return {
        'dialled': sum('Local Client: OP_HELLO to ' in line for line in lines),
        'accepted': {name: sum(f'Accepted {label} stream from ' in line for line in lines)
                     for name, label in ACCEPTED.items()},
        'syns_crossed': sum('Simultaneous uTP open with ' in line for line in lines),
        'kept': [lines[n].rsplit(' ', 2)[-2] for n in tie_breaks],
        'parts_around_tie_break': (sum(n < tie_breaks[0] for n in parts),
                                   sum(n > tie_breaks[0] for n in parts)) if tie_breaks else None,
    }


def exchange(a, b, timeout):
    """Each daemon downloads the other's file; returns the seconds it took."""
    started = time.monotonic()
    for node, other in ((a, b), (b, a)):
        node.download(other)
    for node, other in ((a, b), (b, a)):
        wait_for(node.proc, f'{node.root.name} to receive {other.files[0][0]}',
                 lambda n=node, o=other: n.received(o), timeout)
    return round(time.monotonic() - started, 2)


def wait_streams(a, b, timeout):
    for node in (a, b):
        wait_for(node.proc, lambda n=node: f'{n.root.name} to dial and take a stream: {streams(n)}',
                 lambda n=node: streams(n)['dialled'] and sum(streams(n)['accepted'].values()), timeout)


def wait_settled(a, b, transport):
    """Both sides settle on one stream over transport, or over one transport the two agree on when
    None, and stay there; returns that transport."""
    for node, other in ((a, b), (b, a)):
        wait_for(node.proc, lambda n=node, o=other: f'{n.root.name} to hold one {transport or "NAT-T"} '
                 f'client and one socket for the other: {n.peer_clients(o)}, {n.sockets()} sockets',
                 lambda n=node, o=other: n.settled(o, transport), SETTLE_S)
    kept = transport or a.transport_to(b)
    deadline = time.monotonic() + STABLE_S
    while time.monotonic() < deadline:
        for node, other in ((a, b), (b, a)):
            assert node.settled(other, kept), (f'{node.root.name} lost the {kept} stream both kept: '
                                         f'{node.peer_clients(other)}, {node.sockets()} sockets')
        time.sleep(0.2)
    return kept


def check_one_stream(setup, early, result):
    """One side dialled and the other took that stream: no tie-break."""
    a, b = result['a'], result['b']
    dialler, taker = (a, b) if a['dialled'] else (b, a)
    transport = setup['dials'][0 if dialler is early else 1]
    # It may have accepted the other's stream, which the peer then ended before its hello.
    assert dialler['dialled'] == 1 and sum(dialler['accepted'].values()) <= 1, result
    assert taker['accepted'] == {name: int(name == transport) for name in ACCEPTED}, result
    assert result['kept'] == transport and not a['kept'] and not b['kept'], result


def check_tie_break(case, setup, early, result):
    a, b = result['a'], result['b']
    # In mixed, neither hello ends the other side's dial.
    if case == 'simultaneous' and result['mode'] != 'mixed' and a['dialled'] + b['dialled'] == 1:
        check_one_stream(setup, early, result)
        return
    for side in (a, b):
        assert side['dialled'] == 1 and sum(side['accepted'].values()) == 1, result
        assert len(side['kept']) <= 1, result
    # Each side took the other's dial.
    first, second = setup['dials']
    late = b if early is a else a
    assert early['accepted'][second] == 1 and late['accepted'][first] == 1, result
    # Both sides keep the same stream: what one opened, the other took.
    if a['kept'] and b['kept']:
        assert {a['kept'][0], b['kept'][0]} == {'incoming', 'outgoing'}, result
    assert a['kept'] or b['kept'], result
    if case == 'mid_transfer':
        # Both moved while parts were coming in, and parts came in on the stream kept.
        assert a['kept'] and b['kept'], result
        for side in (a, b):
            before, after = side['parts_around_tie_break']
            assert before and after, result


def second_file(server, a, b, setup, timeout):
    """b downloads a's first file over the one stream it dials, then a's second over that stream."""
    started = time.monotonic()
    b.download(a)
    wait_for(b.proc, f'b to receive {a.files[0][0]}', lambda: b.received(a), timeout)
    first = time.monotonic()
    before = {'a': streams(a), 'b': streams(b), 'requests': server.punch_requests}
    b.download(a, 1)
    wait_for(b.proc, f'b to receive {a.files[1][0]}', lambda: b.received(a, 1), timeout)
    result = {'first_s': round(first - started, 2), 'second_s': round(time.monotonic() - first, 2)}
    wait_settled(a, b, setup['kept'])
    result.update(a=streams(a), b=streams(b))
    # One 0x60, b's dial and a's accept, and no tie-break, before the second file and after it.
    after = {'a': result['a'], 'b': result['b'], 'requests': server.punch_requests}
    assert before == after, (before, after)
    assert after['requests'] == 1, after
    assert after['b']['dialled'] == 1 and sum(after['b']['accepted'].values()) == 0, after
    assert after['a']['dialled'] == 0 and after['a']['accepted'][setup['kept']] == 1, after
    assert not after['a']['kept'] and not after['b']['kept'], after
    return result


def run(binary, case='simultaneous', mode='utp', timeout=90, keep=None):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    began = time.monotonic()
    setup = plan(case)
    prefs = dict(zip(('a', 'b'), PREFERENCES[mode], strict=True))
    result = {'case': case, 'mode': mode}
    with tempfile.TemporaryDirectory(prefix='amule-crossed-dial-') as directory, contextlib.ExitStack() as stack:
        nodes = [Node(Path(directory) / name, address, size, prefs[name], setup['max_upload'])
                 for name, size in zip(('a', 'b'), setup['sizes'], strict=True)]
        a, b = nodes
        gate = threading.Event() if setup['second'] == 'received' else None
        server = PunchServer(address, dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True)),
                             setup['first'], gate or setup['second'], setup['one_way'])
        stack.callback(server.close)
        try:
            log_in(binary, nodes, server, address, stack)
            early = 'a' if (a.user_hash < b.user_hash) == (setup['first'] == 'smaller') else 'b'
            plan_dials(case, setup, prefs, early)
            result.update(dials=setup['dials'], expected_kept=setup['kept'])
            if setup['one_way']:
                result.update(second_file(server, a, b, setup, timeout))
            else:
                result['transfer_s'] = exchange(a, b, timeout)
                if gate is not None:
                    gate.set()
                if case != 'simultaneous':
                    wait_streams(a, b, timeout)
                result['kept'] = wait_settled(a, b, setup['kept'])
                result.update(a=streams(a), b=streams(b))
                check_tie_break(case, setup, result[early], result)
        except BaseException:
            if a.user_hash and b.user_hash:
                result.update(a=streams(a), b=streams(b))
                for node, other in ((a, b), (b, a)):
                    with contextlib.suppress(Exception):
                        result[node.root.name]['clients'] = [
                            {name: number(fields, f'EC_TAG_CLIENT_{name}') for name in
                             ('DOWNLOAD_STATE', 'UPLOAD_STATE', 'CONNECTED', 'IDENT_STATE')}
                            for fields in node.peer_clients(other)]
                        result[node.root.name]['sockets'] = node.sockets()
            print_failure(result, nodes)
            raise
        finally:
            if keep is not None:
                for node in nodes:
                    for name in ('logfile', 'console.log'):
                        if (node.root / name).exists():
                            Path(keep, f'{node.root.name}.{name}').write_bytes((node.root / name).read_bytes())
    result['total_s'] = round(time.monotonic() - began, 2)
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in PREFERENCES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(PREFERENCES)}')
    mode = sys.argv[2]
    # second_file opens one stream: no transports to mix.
    for case in (c for c in CASES if mode != 'mixed' or c != 'second_file'):
        print(retry_port_collisions(run, sys.argv[1], case, mode, 90, None))
    print(f'PASS: crossed {mode} dials settle on one stream on both sides, and every file arrives')


if __name__ == '__main__':
    main()

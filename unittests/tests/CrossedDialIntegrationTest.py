#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Two LowID daemons punched to each other by their server keep one stream between them.

Two real daemons log in to a fake ed2k-server that gives both a LowID, announces the hole punch
(0x20000) and lists each as the other's source, with its user hash as ed2k-server does. Each shares
two files and downloads the other's first one, so each asks the server to punch the other
(OP_LOWID_HOLEPUNCH_REQUEST, 0x60). The server answers only once both requests are in, with one
OP_LOWID_HOLEPUNCH_INFO (0x61) to each: both are requesters, so both dial and two streams cross.
CClientList::AttachToAlreadyKnown() then has to keep the same stream on both sides.

Four cases:
- simultaneous: both 0x61s at once. The SYNs usually cross while both handshakes are open, and each
  side's hello answer decides; a few ms apart, the first hello may decide alone.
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
its stream. Or mixed: a prefers QUIC and b uTP, so each dials its own, and a QUIC and a uTP stream
cross (all cases but second_file). Idle keeps the first dialler's transport and mid_transfer the
second's; simultaneous may keep either, since a dial still in its handshake loses to the stream that
already brought a hello, but both sides keep the same one.

The daemons listen on a private non-loopback IPv4: a rendezvous never dials a loopback address.
"""
import contextlib
import errno
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from AllSearchIntegrationTest import (C, PortCollision, exact, free_ports, integer,
                                      retry_port_collisions, running_daemon, string, wait_for)
from DaemonConfig import write_amule_conf
from KadSourceBuddyIdIntegrationTest import private_address
from OfferFilesInteropPeer import login_tags
from ShareWatcherMoveIntegrationTest import wait_shared

OP_LOGINREQUEST = 0x01
OP_GETSOURCES = 0x19
OP_GETSOURCES_OBFU = 0x23
OP_IDCHANGE = 0x40
OP_FOUNDSOURCES = 0x42
OP_FOUNDSOURCES_OBFU = 0x44
OP_LOWID_HOLEPUNCH_REQUEST = 0x60
OP_LOWID_HOLEPUNCH_INFO = 0x61
SRV_TCPFLG_TCPOBFUSCATION = 0x400
SRV_TCPFLG_LOWID_HOLEPUNCH = 0x20000
# A client sends a status request to the server's TCP port + 4, an obfuscated one to + 12.
STATUS_PORT_OFFSET = 4
OBFUSCATED_PORT_OFFSET = 12
CT_SERVER_FLAGS = b'\x20'
CT_EMULE_UDPPORTS = b'\xf9'
LOWIDS = (0x1001, 0x1003)
IS_IDENTIFIED = 2
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionTransport in bits 4-5.
TRANSPORTS = {'utp': 1, 'quic': 2}
# Each mode's preferred transport for daemons a and b.
PREFERENCES = {'utp': ('utp', 'utp'), 'quic': ('quic', 'quic'), 'mixed': ('quic', 'utp')}
ACCEPTED = {'utp': 'uTP', 'quic': 'QUIC'}
STABLE_S = 1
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
# The daemon takes a second 0x61 for the same peer within kDuplicateWindowMs as a duplicate.
DUPLICATE_WINDOW_S = 10.5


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


def packet(opcode, body=b''):
    return struct.pack('<BIB', 0xe3, len(body) + 1, opcode) + body


class Session:
    """One daemon's login, as the server saw it."""

    def __init__(self, sock, lowid, body):
        self.sock = sock
        self.ip = sock.getpeername()[0]
        self.lowid = lowid
        self.hash = body[:16]
        self.tcp_port = struct.unpack_from('<H', body, 20)[0]
        fields = login_tags(body)
        self.udp_port = fields.get(CT_EMULE_UDPPORTS, 0) & 0xffff
        self.crypt = (fields[CT_SERVER_FLAGS] >> 9) & 7
        self.send_lock = threading.Lock()

    def send(self, opcode, body=b''):
        with self.send_lock:
            self.sock.sendall(packet(opcode, body))


class PunchServer:
    """Gives each daemon a LowID and the other as the source of every file, and punches them.

    The 0x61s wait until both daemons asked for each other, unless one_way, which answers each 0x60
    at once, to its requester and its target. With first 'smaller' or 'larger', the daemon with that
    user hash gets the first one. The second waits for second, an Event, when one is given, else for
    second seconds. They are 36 bytes, as ed2k-server sends them with the recipient's own UDP
    endpoint.
    """

    # OP_IDCHANGE's TCP flags.
    ID_FLAGS = SRV_TCPFLG_TCPOBFUSCATION | SRV_TCPFLG_LOWID_HOLEPUNCH

    def __init__(self, address, lowids, first=None, second=0.0, one_way=False):
        self.lowids = lowids
        self.first = first
        self.second = second
        self.one_way = one_way
        self.punch_requests = 0
        self.sock = socket.socket()
        self.sock.bind((address, 0))
        self.sock.listen(2)
        self.port = self.sock.getsockname()[1]
        self.sessions = {}
        self.requests = set()
        self.lock = threading.Lock()
        self.logged_in = threading.Condition(self.lock)
        threading.Thread(target=self.accept, daemon=True).start()

    @staticmethod
    def bind_udp(address, port):
        """A UDP socket at one of the server's fixed offsets from its TCP port."""
        sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind((address, port))
        except OSError as error:
            sock.close()
            if error.errno == errno.EADDRINUSE:
                raise PortCollision(f'server UDP port {port}') from error
            raise
        return sock

    def accept(self):
        try:
            while True:
                peer, _ = self.sock.accept()
                threading.Thread(target=self.serve, args=(peer,), daemon=True).start()
        except OSError:
            pass

    def serve(self, peer):
        session = None
        try:
            while True:
                _, length = struct.unpack('<BI', exact(peer, 5))
                body = exact(peer, length)
                opcode, body = body[0], body[1:]
                if opcode == OP_LOGINREQUEST:
                    tcp_port = struct.unpack_from('<H', body, 20)[0]
                    session = Session(peer, self.lowids[tcp_port], body)
                    ip = int.from_bytes(socket.inet_aton(self.reported_ip(session)), 'little')
                    # ID, flags, aux port, reported IP, obfuscation port, the port we see.
                    session.send(OP_IDCHANGE, struct.pack('<6I', session.lowid, self.ID_FLAGS, 0, ip, 0, tcp_port))
                    with self.lock:
                        self.sessions[session.lowid] = session
                        self.logged_in.notify_all()
                elif opcode == OP_GETSOURCES_OBFU:
                    # The crypt options, with 0x80 for the user hash after them.
                    other = self.other(session)
                    session.send(OP_FOUNDSOURCES_OBFU, body[:16] + b'\x01' + struct.pack(
                        '<IHB', other.lowid, other.tcp_port, other.crypt | 0x80) + other.hash)
                elif opcode == OP_GETSOURCES:
                    other = self.other(session)
                    session.send(OP_FOUNDSOURCES, body[:16] + b'\x01' + struct.pack('<IH', other.lowid, other.tcp_port))
                elif opcode == OP_LOWID_HOLEPUNCH_REQUEST:
                    self.punch(session, *struct.unpack_from('<IH', body))
        except (EOFError, OSError):
            pass

    def reported_ip(self, session):
        """The IP that OP_IDCHANGE gives the daemon."""
        return session.ip

    def other(self, session):
        with self.lock:
            return next(s for s in self.sessions.values() if s is not session)

    def punch(self, requester, target_id, udp_port):
        with self.lock:
            requester.udp_port = udp_port
            self.punch_requests += 1
            self.requests.add((requester.lowid, target_id))
            if self.one_way:
                target = self.sessions[target_id]
                requester.send(OP_LOWID_HOLEPUNCH_INFO, self.info(target, requester))
                target.send(OP_LOWID_HOLEPUNCH_INFO, self.info(requester, target))
                return
            if (target_id, requester.lowid) not in self.requests:
                return
            pair = sorted(self.sessions.values(), key=lambda s: s.hash)
        first, second = pair[::-1] if self.first == 'larger' else pair
        first.send(OP_LOWID_HOLEPUNCH_INFO, self.info(second, first))
        if self.second == 0:
            second.send(OP_LOWID_HOLEPUNCH_INFO, self.info(first, second))
        else:
            # Its 25 bytes stop before the peer ID, so the second daemon stays the target.
            second.send(OP_LOWID_HOLEPUNCH_INFO, self.info(first, second)[:25])
            threading.Thread(target=self.send_second, args=(first, second, time.monotonic()),
                             daemon=True).start()

    def send_second(self, first, second, named_at):
        if isinstance(self.second, threading.Event):
            self.second.wait()
        else:
            time.sleep(self.second)
        time.sleep(max(0.0, named_at + DUPLICATE_WINDOW_S - time.monotonic()))
        second.send(OP_LOWID_HOLEPUNCH_INFO, self.info(first, second))

    @staticmethod
    def info(peer, recipient):
        # Role 0, then the peer's server ID and crypt options, then the recipient's UDP endpoint.
        return (socket.inet_aton(peer.ip) + struct.pack('<HH', peer.tcp_port, peer.udp_port)
                + peer.hash + b'\0' + struct.pack('<I', peer.lowid) + bytes([peer.crypt])
                + socket.inet_aton(recipient.ip) + struct.pack('<H', recipient.udp_port))

    def wait_logins(self, timeout):
        with self.lock:
            return self.logged_in.wait_for(lambda: len(self.sessions) == len(LOWIDS), timeout)

    def close(self):
        self.sock.close()
        for session in list(self.sessions.values()):
            session.sock.close()


def merge_clients(ec, cache):
    """Each client in the daemon's list, ECID -> {EC tag: value}, merged into cache.

    An update lists every client but only the fields that changed since this connection's last.
    """
    opcode, tags = ec.call_list(C['EC_OP_GET_UPDATE'], [
        integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
    assert opcode == C['EC_OP_SHARED_FILES'], opcode
    listed = set()
    for name, _, children in tags:
        if name == C['EC_TAG_CLIENT']:
            for _, client_id, fields in children:
                listed.add(client_id)
                cache.setdefault(client_id, {}).update({key: value for key, value, _ in fields})
    for gone in cache.keys() - listed:
        del cache[gone]
    return cache


def number(fields, name):
    return int.from_bytes(fields.get(C[name], b''), 'big')


class Node:
    """One daemon: its directory, ports and the files it shares, (name, data)."""

    def __init__(self, root, address, size, transport, max_upload, sections=None):
        self.root = Path(root)
        for name in ('Incoming', 'Temp'):
            (self.root / name).mkdir(parents=True)
        self.ports = free_ports(3, udp_indices=(2,), peer_index=1)
        # The second is smaller than the first, and odd, so the two never share a hash.
        self.files = [(f'{self.root.name}{n}.bin', os.urandom(size // (n + 1) | 1)) for n in range(2)]
        for name, data in self.files:
            (self.root / 'Incoming' / name).write_bytes(data)
        # A vouched dial tries the preferred transport first.
        write_amule_conf(self.root, self.ports[0], Address=address, Port=self.ports[1],
                         UDPPort=self.ports[2], ConnectToED2K=1, FilterLanIPs=0,
                         NatTPreferredTransport=int(transport == 'utp'), MaxUpload=max_upload,
                         VerboseDebug=1, VerboseDebugLogfile=1,
                         sections={'Debug': {'Cat_ED2k Client': 1, 'Cat_Servers': 1,
                                             'Cat_ClientUDPSocket': 1,
                                             'Cat_Local Client Protocol': 1,
                                             'Cat_Remote Client Protocol': 1},
                                   **(sections or {})})
        self.proc = self.ec = self.hashes = self.user_hash = None
        self.cache = {}

    def log(self):
        path = self.root / 'logfile'
        return path.read_text(errors='replace') if path.exists() else ''

    def download(self, other, index=0):
        name, data = other.files[index]
        link = f'ed2k://|file|{name}|{len(data)}|{other.hashes[name].hex()}|/'
        assert self.ec.call(C['EC_OP_ADD_LINK'], [string(C['EC_TAG_STRING'], link)])[0] == C['EC_OP_NOOP']

    def received(self, other, index=0):
        name, data = other.files[index]
        path = self.root / 'Incoming' / name
        return path.exists() and path.read_bytes() == data

    def peer_clients(self, other):
        return [fields for fields in merge_clients(self.ec, self.cache).values()
                if fields.get(C['EC_TAG_CLIENT_HASH']) == other.user_hash]

    def sockets(self):
        opcode, tags = self.ec.call(C['EC_OP_STAT_REQ'])
        assert opcode == C['EC_OP_STATS'], opcode
        return tags[C['EC_TAG_STATS_ACTIVE_CONNECTIONS']][0]

    def settled(self, other, transport):
        """True once this daemon holds one connected, identified client for other over transport (any
        when None), on its only client socket."""
        found = self.peer_clients(other)
        if len(found) != 1:
            return False
        fields = found[0]
        return (number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1
                and number(fields, 'EC_TAG_CLIENT_IDENT_STATE') == IS_IDENTIFIED
                and (transport is None or self.transport_to(other) == transport)
                and self.sockets() == 1)

    def transport_to(self, other):
        """The transport of this daemon's connection to other, or None."""
        found = self.peer_clients(other)
        bits = (number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') >> 4) & 3 if len(found) == 1 else 0
        return next((name for name, value in TRANSPORTS.items() if value == bits), None)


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
                 lambda n=node, o=other: n.settled(o, transport), 20)
    kept = transport or a.transport_to(b)
    deadline = time.monotonic() + STABLE_S
    while time.monotonic() < deadline:
        for node, other in ((a, b), (b, a)):
            assert node.settled(other, kept), (f'{node.root.name} lost the {kept} stream both kept: '
                                         f'{node.peer_clients(other)}, {node.sockets()} sockets')
        time.sleep(0.2)
    return kept


def check_tie_break(case, setup, early, result):
    a, b = result['a'], result['b']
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


def log_in(binary, nodes, server, address, stack):
    """Starts the daemons, waits until they share their files, and logs both in to server."""
    for node in nodes:
        node.proc, node.ec = stack.enter_context(running_daemon(binary, node.root, node.ports))
    for node in nodes:
        node.hashes = wait_shared(node.proc, node.ec, [name for name, _ in node.files], 60)
        assert node.ec.call(C['EC_OP_SERVER_ADD'], [
            string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
        assert node.ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
    assert server.wait_logins(30), 'the daemons did not both log in'
    for node, lowid in zip(nodes, LOWIDS, strict=True):
        node.user_hash = server.sessions[lowid].hash


def print_failure(result, nodes):
    print(result, file=sys.stderr)
    for node in nodes:
        print(f'--- {node.root.name} log tail', file=sys.stderr)
        print(node.log()[-12000:], file=sys.stderr)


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

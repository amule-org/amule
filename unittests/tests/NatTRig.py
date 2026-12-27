# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A fake eD2k server that relays LowID hole punches, and the amuled nodes it logs in."""
import contextlib
import errno
import os
from pathlib import Path
import select
import socket
import struct
import sys
import threading
import time

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import PortCollision, free_ports, running_daemon
from ECClient import C, integer, string
from Ed2kObfuscation import decode, decode_from_client, encode, encode_to_client
from Ed2kServer import (OP_FOUNDSOURCES, OP_FOUNDSOURCES_OBFU, OP_GETSOURCES, OP_GETSOURCES_OBFU,
                        OP_IDCHANGE, OP_LOWID_HOLEPUNCH_INFO, OP_LOWID_HOLEPUNCH_REQUEST,
                        SRV_TCPFLG_LOWID_HOLEPUNCH, SRV_TCPFLG_NAT_CALLBACK,
                        SRV_TCPFLG_TCPOBFUSCATION, SRV_UDPFLG_UDPOBFUSCATION, FakeServer, Session)
from SharedFiles import wait_shared


OP_EDONKEYPROT = 0xE3
OP_NAT_CALLBACKREQUESTED = 0x37
OP_GLOBSERVSTATREQ = 0x96
OP_GLOBSERVSTATRES = 0x97
OP_NAT_CALLBACKREQUEST = 0xA6
OP_NAT_CALLBACKREQUESTED_UDP = 0xA7
SERVER_UDP_KEY = 0x5EEDC0DE

# A client sends a status request to the server's TCP port + 4, an obfuscated one to + 12.
STATUS_PORT_OFFSET = 4
OBFUSCATED_PORT_OFFSET = 12
LOWIDS = (0x1001, 0x1003)
IS_IDENTIFIED = 2

# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionTransport in bits 4-5.
TRANSPORTS = {'utp': 1, 'quic': 2}
ACCEPTED = {'utp': 'uTP', 'quic': 'QUIC'}

# The daemon takes a second 0x61 for the same peer within kDuplicateWindowMs as a duplicate.
DUPLICATE_WINDOW_S = 10.5

UTP, QUIC, CAPS, CAPS_ACK = 0x00, 0x01, 0x02, 0x03

# EAQC frame: "EAQC", version, then the options byte.
CAPS_MAGIC = b'EAQC'
CAP_UTP = 0x80
# The options byte of a CAPS_ACK, after 0xB2, the frame type, the magic and the version.
CAPS_OPTIONS = 2 + 5
NATT_FRAME = 0xB2
OBFUSCATION_OFF = {'Obfuscation': {'IsClientCryptLayerSupported': 0, 'IsCryptLayerRequested': 0,
                                   'IsClientCryptLayerRequired': 0}}


class PunchServer(FakeServer):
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
        self.requests = set()
        super().__init__(address, backlog=2)

    @staticmethod
    def bind_udp(address, port):
        """A UDP socket at one of the server's fixed offsets from its TCP port."""
        sock = socket.socket(socket.AF_INET6 if ':' in address else socket.AF_INET, socket.SOCK_DGRAM)
        try:
            sock.bind((address, port))
        except OSError as error:
            sock.close()
            if error.errno == errno.EADDRINUSE:
                raise PortCollision(f'server UDP port {port}') from error
            raise
        return sock

    def log_in(self, peer, body):
        tcp_port = struct.unpack_from('<H', body, 20)[0]
        session = Session(peer, self.lowids[tcp_port], body)
        ip = int.from_bytes(socket.inet_aton(self.reported_ip(session)), 'little')
        # ID, flags, aux port, reported IP, obfuscation port, the port we see.
        session.send(OP_IDCHANGE, struct.pack('<6I', session.lowid, self.ID_FLAGS, 0, ip, 0, tcp_port))
        self.add_session(session)
        return session

    def handle(self, session, opcode, body):
        if opcode == OP_GETSOURCES_OBFU:
            # The crypt options, with 0x80 for the user hash after them.
            other = self.other(session)
            session.send(OP_FOUNDSOURCES_OBFU, body[:16] + b'\x01' + struct.pack(
                '<IHB', other.lowid, other.tcp_port, other.crypt | 0x80) + other.hash)
        elif opcode == OP_GETSOURCES:
            other = self.other(session)
            session.send(OP_FOUNDSOURCES, body[:16] + b'\x01' + struct.pack('<IH', other.lowid, other.tcp_port))
        elif opcode == OP_LOWID_HOLEPUNCH_REQUEST:
            self.punch(session, *struct.unpack_from('<IH', body))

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
            return self.logged_in.wait_for(lambda: len(self.sessions) == len(self.lowids), timeout)


class NatCallbackServer(PunchServer):
    """Runs the NAT callback for its two daemons; forwards each 0xA6 by TCP or by UDP."""

    ID_FLAGS = SRV_TCPFLG_TCPOBFUSCATION | SRV_TCPFLG_NAT_CALLBACK
    UDP_FLAGS = SRV_UDPFLG_UDPOBFUSCATION

    def __init__(self, address, lowids, delivery):
        super().__init__(address, lowids, one_way=True)
        self.delivery = delivery
        self.forwards = []
        try:
            self.status = self.bind_udp(address, self.port + STATUS_PORT_OFFSET)
            self.obfuscated = self.bind_udp(address, self.port + OBFUSCATED_PORT_OFFSET)
        except PortCollision:
            super().close()
            raise
        for sock in (self.status, self.obfuscated):
            threading.Thread(target=self.serve_udp, args=(sock,), daemon=True).start()

    def status_answer(self, challenge, users=len(LOWIDS), port_offset=OBFUSCATED_PORT_OFFSET,
                      key=SERVER_UDP_KEY):
        # Users, files, max users, soft and hard file limits, UDP flags, LowID users, then the
        # obfuscation ports and the UDP key (src/ServerUDPSocket.cpp, OP_GLOBSERVSTATRES).
        return bytes([OP_EDONKEYPROT, OP_GLOBSERVSTATRES]) + struct.pack(
            '<8IHHI', challenge, users, 2, 100, 0, 0, self.UDP_FLAGS, len(LOWIDS),
            self.port + port_offset, 0, key)

    def serve_udp(self, sock):
        while True:
            try:
                datagram, sender = sock.recvfrom(65536)
            except OSError:
                return
            if sock is self.status:
                if datagram[:2] == bytes([OP_EDONKEYPROT, OP_GLOBSERVSTATREQ]) and len(datagram) >= 6:
                    self.answer_status(sock, self.status_answer(struct.unpack_from('<I', datagram, 2)[0]),
                                       sender)
                else:
                    self.received('plain', datagram, sender)
                continue
            payload = decode_from_client(datagram, SERVER_UDP_KEY)
            if payload is None:
                # An obfuscated status request: its challenge, then random padding. The answer is
                # keyed with that challenge.
                if len(datagram) >= 4:
                    challenge = struct.unpack_from('<I', datagram)[0]
                    self.answer_status(sock, encode_to_client(self.status_answer(challenge), challenge),
                                       sender)
            else:
                self.received('obfuscated', payload, sender)

    def answer_status(self, sock, answer, sender):
        sock.sendto(answer, sender)

    def received(self, form, payload, sender):
        if form == 'obfuscated' and payload[:2] == bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST]) \
                and len(payload) >= 10:
            self.forward(*struct.unpack_from('<II', payload, 2), sender)

    def forward(self, target_id, requester_id, sender):
        with self.lock:
            target = self.sessions.get(target_id)
            requester = self.sessions.get(requester_id)
            if target is None or requester is None:
                return
            self.forwards.append((requester_id, target_id))
        # The requester's endpoint as we saw it, its ID, crypt options and user hash: 27 bytes.
        body = (socket.inet_aton(sender[0]) + struct.pack('<HI', sender[1], requester_id) +
                bytes([requester.crypt]) + requester.hash)
        if self.delivery == 'tcp':
            target.send(OP_NAT_CALLBACKREQUESTED, body)
        else:
            datagram = bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUESTED_UDP]) + body
            self.obfuscated.sendto(encode_to_client(datagram, SERVER_UDP_KEY), (target.ip, target.udp_port))

    def close(self):
        super().close()
        for name in ('status', 'obfuscated'):
            with contextlib.suppress(AttributeError, OSError):
                getattr(self, name).close()


class Relay:
    """A UDP hop between two daemons. Each daemon talks to its own relay socket, which forwards to
    the other daemon from the other relay socket. NAT-T frames of a dropped type go nowhere.

    hashes, each daemon's user hash by name, lets it read obfuscated frames. The daemons and the
    relay share address, so the relay does not change the key's sender IP.
    """

    def __init__(self, address, drop, clear_utp):
        self.address = address
        self.drop = drop
        self.clear_utp = clear_utp
        self.hashes = {}
        self.sockets = {}
        self.real = {}
        for name in ('a', 'b'):
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            sock.bind((address, 0))
            self.sockets[name] = sock
        # (time, sender, frame type) of every NAT-T frame forwarded or dropped.
        self.frames = []
        self.lock = threading.Lock()
        self.running = True

    def port_for(self, name):
        """The port the daemon called name sends to, to reach the other."""
        return self.sockets[name].getsockname()[1]

    def start(self, real):
        self.real = real
        threading.Thread(target=self.forward, daemon=True).start()

    def forward(self):
        other = {'a': 'b', 'b': 'a'}
        by_socket = {sock: name for name, sock in self.sockets.items()}
        while self.running:
            ready, _, _ = select.select(list(self.sockets.values()), [], [], 0.2)
            for sock in ready:
                try:
                    data, _ = sock.recvfrom(65535)
                except OSError:
                    continue
                sender = by_socket[sock]
                data = self.filter(sender, data)
                if data is not None:
                    with contextlib.suppress(OSError):
                        self.sockets[other[sender]].sendto(data, self.real[other[sender]])

    def filter(self, sender, data):
        key = self.hashes.get('b' if sender == 'a' else 'a')
        if key is None or data[:1] == bytes([NATT_FRAME]):
            return self.filter_frame(sender, data)
        payload = decode(data, key, self.address)[1]
        if payload is None:
            return data
        kept = self.filter_frame(sender, payload)
        return data if kept is payload else kept and encode(kept, key, self.address)

    def filter_frame(self, sender, data):
        if len(data) < 2 or data[0] != NATT_FRAME:
            return data
        frame = data[1]
        with self.lock:
            self.frames.append((time.monotonic(), sender, frame))
        if frame in self.drop:
            return None
        if (self.clear_utp and frame == CAPS_ACK and sender == 'a' and len(data) > CAPS_OPTIONS
                and data[2:6] == CAPS_MAGIC):
            data = bytearray(data)
            data[CAPS_OPTIONS] &= ~CAP_UTP & 0xff
            return bytes(data)
        return data

    def sent(self, sender, frame):
        """When sender sent frames of this type."""
        with self.lock:
            return [at for at, who, kind in self.frames if who == sender and kind == frame]

    def close(self):
        self.running = False
        for sock in self.sockets.values():
            sock.close()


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
    """One daemon: its directory, ports and the files it shares, (name, data). emule adds keys to
    the eMule section."""

    def __init__(self, root, address, size, transport, max_upload, sections=None, **emule):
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
                         VerboseDebug=1, VerboseDebugLogfile=1, **emule,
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


def log_in(binary, nodes, server, address, stack, env=None, connect=True):
    """Starts the daemons, waits until they share their files, and logs both in to server. env adds
    variables to each daemon's environment. Without connect, each daemon connects on its own, to the
    server in its server.met."""
    for node in nodes:
        node.proc, node.ec = stack.enter_context(running_daemon(
            binary, node.root, node.ports, server_udp=True, env=daemon_env(node.root, **(env or {}))))
    for node in nodes:
        node.hashes = wait_shared(node.proc, node.ec, [name for name, _ in node.files], 60)
        if not connect:
            continue
        assert node.ec.call(C['EC_OP_SERVER_ADD'], [
            string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
        assert node.ec.call(C['EC_OP_SERVER_CONNECT'])[0] == C['EC_OP_NOOP']
    assert server.wait_logins(30), 'not every daemon logged in'
    for node in nodes:
        node.user_hash = server.sessions[server.lowids[node.ports[1]]].hash


def print_failure(result, nodes):
    print(result, file=sys.stderr)
    for node in nodes:
        print(f'--- {node.root.name} log tail', file=sys.stderr)
        print(node.log()[-12000:], file=sys.stderr)

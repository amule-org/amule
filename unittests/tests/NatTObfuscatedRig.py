# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""An obfuscated eD2k server login and punch server, and a scripted UDP peer."""
import contextlib
import os
import socket
import struct
import threading
import time

from DaemonConfig import daemon_env
from DaemonRunner import PortCollision, running_daemon
from Ed2kObfuscation import ServerStream, decode
from Ed2kServer import SRV_UDPFLG_UDPOBFUSCATION, ST_UDPFLAGS
from NatTRig import OP_EDONKEYPROT, STATUS_PORT_OFFSET, PunchServer


PUNCH = bytes([0xC5, 0xA1])
LOWID = 0x1001
PEER_LOWID = 0x1003
TAGTYPE_UINT32 = 0x03
ST_LASTPING = 0x90
ST_TCPPORTOBFUSCATION = 0x97
ST_UDPPORTOBFUSCATION = 0x98
SRV_UDPFLG_TCPOBFUSCATION = 0x400
OP_NATT_KEEPALIVE = 0x9F


class ObfuscatedLogin:
    """Takes the login over an obfuscated TCP stream, as "require obfuscation" sends it."""

    def serve(self, peer):
        try:
            stream = ServerStream.accept(peer)
        except (EOFError, OSError):
            return
        super().serve(stream)


class ObfuscatedPunchServer(ObfuscatedLogin, PunchServer):
    """Takes obfuscated logins, and records the plain OP_NATT_KEEPALIVEs at its TCP port + 4.

    reported, when given, is the IP that OP_IDCHANGE gives the daemon.
    """

    def __init__(self, address, lowids, reported=None):
        self.reported = reported
        super().__init__(address, lowids)
        try:
            self.status = self.bind_udp(address, self.port + STATUS_PORT_OFFSET)
        except PortCollision:
            super().close()
            raise
        self.plain_keepalives = []
        threading.Thread(target=self.serve_status, daemon=True).start()

    def reported_ip(self, session):
        return self.reported or session.ip

    def serve_status(self):
        while True:
            try:
                datagram, _ = self.status.recvfrom(65536)
            except OSError:
                return
            if datagram[:2] == bytes([OP_EDONKEYPROT, OP_NATT_KEEPALIVE]):
                self.plain_keepalives.append(datagram[2:])

    def close(self):
        super().close()
        with contextlib.suppress(OSError):
            self.status.close()


class Peer:
    """The scripted peer: what PunchServer.info() reads, and the datagrams that reach it.

    key_ip, when given, is the daemon's IP as the peer sees it, in place of each datagram's source.
    """

    def __init__(self, address, crypt, key_ip=None):
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.sock.bind((address, 0))
        self.ip = address
        self.udp_port = self.sock.getsockname()[1]
        self.tcp_port = 1
        self.hash = os.urandom(16)
        self.lowid = PEER_LOWID
        self.crypt = crypt
        self.key_ip = key_ip
        self.received = []  # (form, payload)
        threading.Thread(target=self.listen, daemon=True).start()

    def listen(self):
        try:
            while True:
                data, (ip, _port) = self.sock.recvfrom(65536)
                self.received.append(decode(data, self.hash, self.key_ip or ip))
        except OSError:
            pass

    def punches(self):
        return [form for form, payload in self.received if form == 'undecodable' or payload == PUNCH]

    def close(self):
        self.sock.close()


def write_server_met(root, address, port, udp_obfuscation_port=0, last_ping=0):
    """The server, listed as taking obfuscated TCP on its one port: "require" connects to no other.

    With udp_obfuscation_port, also obfuscated UDP there, so the daemon knows it before any status.
    last_ping is when the daemon last asked for the status: it asks again only hours later.
    """
    udp_flags = SRV_UDPFLG_TCPOBFUSCATION | (SRV_UDPFLG_UDPOBFUSCATION if udp_obfuscation_port else 0)
    tags = (struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_UDPFLAGS, udp_flags) +
            struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_TCPPORTOBFUSCATION, port))
    count = 2
    if udp_obfuscation_port:
        tags += struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_UDPPORTOBFUSCATION, udp_obfuscation_port)
        count += 1
    if last_ping:
        tags += struct.pack('<BHBI', TAGTYPE_UINT32, 1, ST_LASTPING, last_ping)
        count += 1
    (root / 'server.met').write_bytes(b'\xe0' + struct.pack('<I', 1) + socket.inet_aton(address) +
                                      struct.pack('<HI', port, count) + tags)


def log_in(binary, node, server, stack, env=None):
    # The daemon connects to the server.met's server on its own.
    node.proc, node.ec = stack.enter_context(running_daemon(
        binary, node.root, node.ports, env=daemon_env(node.root, **(env or {}))))
    with server.lock:
        assert server.logged_in.wait_for(lambda: LOWID in server.sessions, 30), 'no login'
        session = server.sessions[LOWID]
    # The recipient's own UDP endpoint in the 0x61.
    session.udp_port = session.udp_port or node.ports[2]
    return session


def wait_log(node, cue, seconds):
    deadline = time.monotonic() + seconds
    while cue not in node.log() and time.monotonic() < deadline:
        time.sleep(0.2)
    return cue in node.log()

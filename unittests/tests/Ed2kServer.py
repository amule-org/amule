# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A fake eD2k server: its opcodes and flags, its packets, and the daemons it logs in."""
import collections
import queue
import socket
import struct
import threading
import time

from ECClient import exact
from OfferFilesInteropPeer import login_tags


OP_LOGINREQUEST = 0x01
OP_SEARCHREQUEST = 0x16
OP_OFFERFILES = 0x15
OP_GETSOURCES = 0x19
OP_CALLBACKREQUEST = 0x1c
OP_QUERY_MORE_RESULT = 0x21
OP_GETSOURCES_OBFU = 0x23
OP_IPV6_CALLBACKREQUESTED = 0x26
OP_RECHECKFIREWALL = 0x27
OP_SERVERLIST = 0x32
OP_SEARCHRESULT = 0x33
OP_SERVERSTATUS = 0x34
OP_CALLBACKREQUESTED = 0x35
OP_CALLBACK_FAIL = 0x36
OP_SERVERMESSAGE = 0x38
OP_IDCHANGE = 0x40
OP_SERVERIDENT = 0x41
OP_FOUNDSOURCES = 0x42
OP_FOUNDSOURCES_OBFU = 0x44
OP_LOWID_HOLEPUNCH_REQUEST = 0x60
OP_LOWID_HOLEPUNCH_INFO = 0x61
OP_LOWID_HOLEPUNCH_FAIL = 0x62
OP_IPV6_UPDATE = 0x63
OP_IPV6_CALLBACK_REQUEST = 0x64
OP_IPV6_CALLBACK_OPTIN = 0x65
SRV_TCPFLG_TCPOBFUSCATION = 0x400
SRV_TCPFLG_IPV6 = 0x4000
SRV_TCPFLG_IPV6_UPDATE = 0x8000
SRV_TCPFLG_NAT_CALLBACK = 0x1000
SRV_TCPFLG_LOWID_HOLEPUNCH = 0x20000
SRV_TCPFLG_IPV6_PROBE = 0x00400000
SRV_TCPFLG_FIREWALL_RECHECK = 0x00800000
SRV_UDPFLG_UDPOBFUSCATION = 0x200
ST_SERVERNAME = 0x01
ST_UDPFLAGS = 0x92
ST_IPV6_CALLBACK = 0xaa
ST_IPV6_STATUS = 0xab
CT_SERVER_FLAGS = b'\x20'
CT_EMULE_UDPPORTS = b'\xf9'
HIGH_ID = 0x12345678
# ed2k-server's reason for a hole punch target with no UDP port.
FAIL_TARGET_NO_UDP = 4


def packet(opcode, body=b''):
    return struct.pack('<BIB', 0xe3, len(body) + 1, opcode) + body


def id_change(client_id, tcp_flags=0):
    """OP_IDCHANGE in its short form: the client ID and the server's TCP flags."""
    return packet(OP_IDCHANGE, struct.pack('<II', client_id, tcp_flags))


def uint32_tag(name, value):
    return b'\x03' + struct.pack('<H', 1) + bytes([name]) + struct.pack('<I', value)


def string_tag(name, value):
    return b'\x02' + struct.pack('<H', 1) + bytes([name]) + struct.pack('<H', len(value)) + value


class Session:
    """One daemon's login, as the server saw it."""

    def __init__(self, sock, lowid, body):
        self.sock = sock
        self.ip = sock.getpeername()[0]
        self.lowid = lowid
        self.hash = body[:16]
        self.tcp_port = struct.unpack_from('<H', body, 20)[0]
        self.tags = login_tags(body)
        self.udp_port = self.tags.get(CT_EMULE_UDPPORTS, 0) & 0xffff
        self.crypt = (self.tags[CT_SERVER_FLAGS] >> 9) & 7
        self.send_lock = threading.Lock()
        self.ended = False  # The daemon closed the connection.

    def send(self, opcode, body=b''):
        with self.send_lock:
            self.sock.sendall(packet(opcode, body))


class FakeServer:
    """A fake eD2k server on address that logs in each daemon that connects.

    A login gets OP_IDCHANGE with client_id and tcp_flags, then the packets in after_login;
    login_reply replaces all of them. sources maps a file hash to the client IDs that OP_GETSOURCES
    returns, each at port 4662. handlers maps an opcode to a function of (session, body) that answers
    it. Every other packet waits in wait_request().
    """

    def __init__(self, address='127.0.0.1', *, client_id=HIGH_ID, tcp_flags=0, after_login=b'',
                 login_reply=None, sources=None, handlers=None, backlog=1):
        self.client_id = client_id
        self.login_reply = (id_change(client_id, tcp_flags) + after_login if login_reply is None
                            else login_reply)
        self.sources = {} if sources is None else sources
        self.handlers = handlers or {}
        self.inbox = collections.defaultdict(queue.Queue)
        self.sessions = {}
        self.last = None
        self.logins = 0
        self.lock = threading.Lock()
        self.logged_in = threading.Condition(self.lock)
        self.sock = socket.socket()
        self.sock.bind((address, 0))
        self.sock.listen(backlog)
        self.port = self.sock.getsockname()[1]
        threading.Thread(target=self.accept, daemon=True).start()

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
                    session = self.log_in(peer, body)
                elif session is not None:
                    self.handle(session, opcode, body)
        except (EOFError, OSError):
            if session is not None:
                session.ended = True

    def log_in(self, peer, body):
        session = Session(peer, self.client_id, body)
        with session.send_lock:
            peer.sendall(self.login_reply)
        self.add_session(session)
        return session

    def add_session(self, session):
        with self.lock:
            self.sessions[session.lowid] = session
            self.last = session
            self.logins += 1
            self.logged_in.notify_all()

    def handle(self, session, opcode, body):
        if opcode in self.handlers:
            self.handlers[opcode](session, body)
        elif opcode in (OP_GETSOURCES, OP_GETSOURCES_OBFU):
            ids = self.sources.get(body[:16], ())
            records = b''.join(struct.pack('<IH', i, 4662) for i in ids)
            session.send(OP_FOUNDSOURCES, body[:16] + bytes([len(ids)]) + records)
        else:
            self.inbox[opcode].put((body, time.monotonic()))

    def wait_login(self, timeout, logins=1):
        """True once the server has had logins logins in all, False after timeout."""
        with self.lock:
            return self.logged_in.wait_for(lambda: self.logins >= logins, timeout)

    def wait_request(self, opcode, timeout):
        """The body and arrival time of the next opcode packet; queue.Empty if none came."""
        return self.inbox[opcode].get(timeout=timeout)

    def send(self, data):
        """Raw packets to the daemon that logged in last."""
        with self.last.send_lock:
            self.last.sock.sendall(data)

    def close(self):
        self.sock.close()
        for session in list(self.sessions.values()):
            session.sock.close()

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


class HolePunchServer(FakeServer):
    """Logs the daemon in as a LowID that may ask for hole punches and NAT callbacks."""

    def __init__(self, client_id=0x101, address='127.0.0.1'):
        flags = SRV_TCPFLG_LOWID_HOLEPUNCH | SRV_TCPFLG_NAT_CALLBACK
        tags = [string_tag(ST_SERVERNAME, b'Hole punch fixture'),
                uint32_tag(ST_UDPFLAGS, SRV_UDPFLG_UDPOBFUSCATION)]
        # ID, flags, aux port, reported IP, obfuscation port, the port we see.
        super().__init__(address, client_id=client_id, login_reply=(
            packet(OP_IDCHANGE, struct.pack('<6I', client_id, flags, 0, 0, 0, 4662))
            + packet(OP_SERVERIDENT, bytes(22) + struct.pack('<I', len(tags)) + b''.join(tags))))

    def next_punch(self, timeout):
        """The target and arrival time of the next OP_LOWID_HOLEPUNCH_REQUEST."""
        body, at = self.wait_request(OP_LOWID_HOLEPUNCH_REQUEST, timeout)
        return struct.unpack('<I', body[:4])[0], at

    def refuse(self, target, reason=FAIL_TARGET_NO_UDP):
        self.send(packet(OP_LOWID_HOLEPUNCH_FAIL, struct.pack('<IB', target, reason)))

    def wait_punches(self, ids, timeout=60):
        """The time each target's 0x60 arrived."""
        sent, deadline = {}, time.monotonic() + timeout
        while set(ids) - set(sent):
            target, at = self.next_punch(max(0.1, deadline - time.monotonic()))
            sent[target] = at
        return sent

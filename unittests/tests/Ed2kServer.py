# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A fake eD2k server: its opcodes and flags, its packets, and the daemons it logs in."""
import struct
import threading

from OfferFilesInteropPeer import login_tags


OP_LOGINREQUEST = 0x01
OP_GETSOURCES = 0x19
OP_CALLBACKREQUEST = 0x1c
OP_GETSOURCES_OBFU = 0x23
OP_IPV6_CALLBACKREQUESTED = 0x26
OP_CALLBACKREQUESTED = 0x35
OP_CALLBACK_FAIL = 0x36
OP_IDCHANGE = 0x40
OP_SERVERIDENT = 0x41
OP_FOUNDSOURCES = 0x42
OP_FOUNDSOURCES_OBFU = 0x44
OP_LOWID_HOLEPUNCH_REQUEST = 0x60
OP_LOWID_HOLEPUNCH_INFO = 0x61
OP_LOWID_HOLEPUNCH_FAIL = 0x62
OP_IPV6_CALLBACK_REQUEST = 0x64
SRV_TCPFLG_TCPOBFUSCATION = 0x400
SRV_TCPFLG_NAT_CALLBACK = 0x1000
SRV_TCPFLG_LOWID_HOLEPUNCH = 0x20000
SRV_TCPFLG_IPV6_PROBE = 0x00400000
SRV_UDPFLG_UDPOBFUSCATION = 0x200
ST_SERVERNAME = 0x01
ST_UDPFLAGS = 0x92
ST_IPV6_CALLBACK = 0xaa
ST_IPV6_STATUS = 0xab
CT_SERVER_FLAGS = b'\x20'
CT_EMULE_UDPPORTS = b'\xf9'


def packet(opcode, body=b''):
    return struct.pack('<BIB', 0xe3, len(body) + 1, opcode) + body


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
        fields = login_tags(body)
        self.udp_port = fields.get(CT_EMULE_UDPPORTS, 0) & 0xffff
        self.crypt = (fields[CT_SERVER_FLAGS] >> 9) & 7
        self.send_lock = threading.Lock()

    def send(self, opcode, body=b''):
        with self.send_lock:
            self.sock.sendall(packet(opcode, body))

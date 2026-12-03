# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""uTP packets as a NAT-T peer sends them: behind the 0xB2 (OP_UDPRESERVEDPROT2) frame byte."""
import os
import struct
import time

NATT_FRAME = 0xB2
FRAME_UTP, FRAME_QUIC = 0x00, 0x01
ST_DATA, ST_FIN, ST_STATE, ST_RESET, ST_SYN = 0, 1, 2, 3, 4
# <type << 4 | version 1><extension><connection id><timestamp><timestamp diff><window><seq><ack>
HEADER = struct.Struct('>BBHIIIHH')


def utp_packet(kind, connection_id, seq, ack, payload=b''):
    return HEADER.pack(kind << 4 | 1, 0, connection_id, int(time.monotonic() * 1e6) & 0xFFFFFFFF,
                       0, 1 << 20, seq, ack) + payload


def utp_syn(connection_id=None):
    if connection_id is None:
        connection_id = int.from_bytes(os.urandom(2), 'big')
    return utp_packet(ST_SYN, connection_id, 1, 0)


def framed(packet):
    return bytes([NATT_FRAME, FRAME_UTP]) + packet


def parse(datagram):
    """(type, connection id, seq, ack, payload) of a framed uTP packet, else None."""
    if len(datagram) < 2 + HEADER.size or datagram[0] != NATT_FRAME or datagram[1] != FRAME_UTP:
        return None
    type_version, extension, connection_id, _, _, _, seq, ack = HEADER.unpack_from(datagram, 2)
    offset = 2 + HEADER.size
    # Each extension: <next extension><length><data>.
    while extension and offset + 2 <= len(datagram):
        extension, length = datagram[offset], datagram[offset + 1]
        offset += 2 + length
    return type_version >> 4, connection_id, seq, ack, datagram[offset:]


def ack_of(seq):
    """What acknowledges a packet carrying seq. A STATE carries the seq its sender sends next, so
    the SYN-ACK is answered with its seq - 1: libutp drops a packet that acks what it never sent."""
    return (seq - 1) & 0xFFFF

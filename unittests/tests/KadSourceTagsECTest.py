#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Publish Kad sources with other clients' tags to an isolated daemon and read them back."""
from contextlib import contextmanager
import socket
import struct
import sys
import tempfile
import time
import zlib
from pathlib import Path
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import C

KADEMLIA2_SEARCH_SOURCE_REQ = 0x34
KADEMLIA2_SEARCH_NOTES_REQ = 0x35
KADEMLIA2_SEARCH_RES = 0x3B
KADEMLIA2_PUBLISH_SOURCE_REQ = 0x44
KADEMLIA2_PUBLISH_NOTES_REQ = 0x45
KADEMLIA2_PUBLISH_RES = 0x4B
TAG_SOURCETYPE, TAG_SOURCEIP, TAG_SOURCEPORT, TAG_FILESIZE = b'\xff', b'\xfe', b'\xfd', b'\x02'
TAG_SERVERIP, TAG_SERVERPORT, TAG_BUDDYHASH, TAG_ENCRYPTION = b'\xfb', b'\xfa', b'\xf8', b'\xf3'
TAG_FILENAME, TAG_DESCRIPTION = b'\x01', b'\x0b'
FILE_SIZE = 9728000
# A daemon takes two source publishes a minute from one IP, so each step sends from its own.
SPOOF_SENDER = '127.0.0.3'
SENDER_IP = 0x7f000003  # SPOOF_SENDER, as the storer keeps it
UNICODE_NAME = 'Клим café 東京 서울 中国.bin'.encode('utf-8')
UNICODE_COMMENT = '¡Maldita! Ñandú — アニメ'.encode('utf-8')


def tag(name, kind, value):
    head = bytes([kind]) + struct.pack('<H', len(name)) + name
    if kind == 0x02:
        return head + struct.pack('<H', len(value)) + value
    if kind == 0x0A:
        return head + bytes([len(value)]) + value
    return head + struct.pack({0x03: '<I', 0x08: '<H', 0x09: '<B'}[kind], value)


def parse_tags(data, offset, count):
    tags = []
    for _ in range(count):
        kind = data[offset]
        length = struct.unpack_from('<H', data, offset + 1)[0]
        name = data[offset + 3:offset + 3 + length]
        offset += 3 + length
        if kind == 0x02:
            size = struct.unpack_from('<H', data, offset)[0]
            tags.append((name, data[offset + 2:offset + 2 + size]))
            offset += 2 + size
        elif kind == 0x0A:
            tags.append((name, data[offset + 1:offset + 1 + data[offset]]))
            offset += 1 + data[offset]
        else:
            size = {0x03: 4, 0x08: 2, 0x09: 1, 0x0B: 8}[kind]
            tags.append((name, int.from_bytes(data[offset:offset + size], 'little')))
            offset += size
    return tags, offset


def core_tags(tcp_port):
    # A firewalled source behind a buddy with IPv6, as eMuleAI and emule-qt publish it.
    return [tag(TAG_SOURCETYPE, 0x09, 3), tag(TAG_SERVERIP, 0x03, 0x0100007f),
            tag(TAG_SERVERPORT, 0x08, 4672), tag(TAG_BUDDYHASH, 0x02, b'ab' * 16),
            tag(TAG_SOURCEPORT, 0x08, tcp_port), tag(TAG_FILESIZE, 0x03, FILE_SIZE),
            tag(TAG_ENCRYPTION, 0x09, 3), tag(b'ip6', 0x02, b'20010db8' * 4),
            tag(b'bi6', 0x02, b'20010db9' * 4)]


def http_cache_tags():
    # emule-qt's largest addition: three chunks of HTTP cache hints, about 1.15 KB.
    tags = []
    for i in range(3):
        n = str(i).encode()
        tags += [tag(b'hcp' + n, 0x03, i), tag(b'hcu' + n, 0x02, b'u' * 256),
                 tag(b'hck' + n, 0x0A, bytes(48)), tag(b'hcs' + n, 0x0A, bytes(32)),
                 tag(b'hce' + n, 0x03, 2000000000)]
    return tags


def publish(udp_port, file_id, source_id, tags, opcode=KADEMLIA2_PUBLISH_SOURCE_REQ,
            sender='127.0.0.1'):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind((sender, 0))
        peer.settimeout(10)
        peer.sendto(bytes([0xE4, opcode]) + file_id + source_id
                    + bytes([len(tags)]) + b''.join(tags), ('127.0.0.1', udp_port))
        response, _ = peer.recvfrom(65535)
        assert response[:2] == bytes([0xE4, KADEMLIA2_PUBLISH_RES]), ('publish', response)


def unpack_kad_packet(packet):
    if packet[0] == 0xE5:
        # OP_KADEMLIAPACKEDPROT: the payload after the opcode is zlib-compressed.
        return bytes([0xE4, packet[1]]) + zlib.decompress(packet[2:])
    return packet


def search(udp_port, file_id, notes=False, repeats=False):
    """Tags per source ID: a dict, or with repeats the (name, value) pairs as sent."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind(('127.0.0.1', 0))
        peer.settimeout(10)
        request = (bytes([0xE4, KADEMLIA2_SEARCH_NOTES_REQ]) + file_id + struct.pack('<Q', FILE_SIZE) if notes
                   else bytes([0xE4, KADEMLIA2_SEARCH_SOURCE_REQ]) + file_id
                   + struct.pack('<HQ', 0, FILE_SIZE))
        peer.sendto(request, ('127.0.0.1', udp_port))
        response, _ = peer.recvfrom(65535)
    response = unpack_kad_packet(response)
    assert response[:2] == bytes([0xE4, KADEMLIA2_SEARCH_RES]), ('search', response)
    count = struct.unpack_from('<H', response, 34)[0]
    offset, results = 36, {}
    for _ in range(count):
        answer = response[offset:offset + 16]
        tags, offset = parse_tags(response, offset + 17, response[offset + 16])
        results[answer] = tags if repeats else dict(tags)
    return results


def source_ips(tags):
    return [value for name, value in tags if name == TAG_SOURCEIP]


def wait_ready(ec, proc):
    deadline = time.monotonic() + 120
    while C['EC_TAG_STATS_KAD_INDEXED_SOURCES'] not in ec.call(C['EC_OP_STAT_REQ'])[1]:
        assert proc.poll() is None, 'amuled exited while loading'
        assert time.monotonic() < deadline, 'index never became ready'
        time.sleep(0.05)


def start_kad(ec, proc):
    assert ec.call(C['EC_OP_KAD_START'])[0] == C['EC_OP_NOOP']
    wait_ready(ec, proc)


def restart_kad(ec, proc):
    assert ec.call(C['EC_OP_KAD_STOP'])[0] == C['EC_OP_NOOP']
    start_kad(ec, proc)


def kad_id(ec):
    """The running daemon's Kad ID, in the byte order Kad packets carry it."""
    state = ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][1]
    key = state[C['EC_TAG_KAD_ID']][0]
    assert len(key) == 16, key
    # EC sends it big-endian; Kad sends four little-endian 32-bit words.
    return b''.join(key[i:i + 4][::-1] for i in range(0, 16, 4))


@contextmanager
def running_kad_daemon(binary, root, *, console='console.log', **conf):
    """amuled on root with Kad started; yields (proc, ec, udp_port, peer_port).

    conf goes to write_amule_conf. Files such as nodes.dat must be in root before the call.
    """
    ec_port, udp_port, peer_port = free_ports(3, udp_indices=(1,), peer_index=2)
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToKad=1,
                     Autoconnect=0, **conf)
    with running_daemon(binary, root, (ec_port, peer_port, udp_port),
                        console=console) as (proc, ec):
        start_kad(ec, proc)
        yield proc, ec, udp_port, peer_port


def run(binary):
    with tempfile.TemporaryDirectory(prefix='kad-source-tags-') as directory:
        root = Path(directory)
        with running_kad_daemon(binary, root, console='stdout.log') as (proc, ec, udp_port, _):
            # A publish aimed at our Kad ID is within tolerance.
            file_id = kad_id(ec)

            cache_source, big_source = b'\x11' * 16, b'\x22' * 16
            publish(udp_port, file_id, cache_source, core_tags(4001) + http_cache_tags()
                    + [tag(TAG_FILENAME, 0x02, UNICODE_NAME)])
            oversized = [tag(b'xa', 0x02, b'a' * 1500), tag(b'xb', 0x02, b'b' * 1500),
                         tag(b'xc', 0x09, 1), tag(TAG_ENCRYPTION, 0x09, 1)]
            # Same core tags, but an over-long buddy hash and the encryption tag last.
            big_core = [tag(TAG_BUDDYHASH, 0x02, b'c' * 100) if t.startswith(b'\x02\x01\x00\xf8')
                        else t for t in core_tags(4002) if not t.startswith(b'\x09\x01\x00\xf3')]
            publish(udp_port, file_id, big_source, big_core + oversized)

            results = search(udp_port, file_id)
            cached = results[cache_source]
            assert cached[TAG_FILENAME] == UNICODE_NAME, 'source filename changed on publication'
            for name in (b'ip6', b'bi6', TAG_BUDDYHASH, TAG_SERVERIP, TAG_ENCRYPTION):
                assert name in cached, ('known tag dropped', name)
            for i in range(3):
                for prefix in (b'hcp', b'hcu', b'hck', b'hcs', b'hce'):
                    assert prefix + str(i).encode() in cached, ('cache tag dropped', prefix, i)
            assert cached[b'hcu2'] == b'u' * 256

            big = results[big_source]
            assert big[TAG_SOURCEPORT] == 4002, big
            assert b'ip6' in big and b'bi6' in big, big
            assert TAG_BUDDYHASH not in big, 'over-long buddy hash kept'
            assert big[b'xa'] == b'a' * 1500, 'first extra tag within budget dropped'
            assert b'xb' not in big and b'xc' not in big, 'extra tags past the budget kept'
            assert TAG_ENCRYPTION in big, 'known tag after the budget dropped'

            # Known tags skip the extra-tag budget, so a repeat of one must not be stored.
            # Unusable ones first: they must not take the slot of the usable one after them.
            repeat_source = b'\x44' * 16
            unusable = [tag(TAG_SERVERIP, 0x02, b'x'), tag(b'ip6', 0x02, b'f' * 65)]
            repeats = [tag(TAG_SERVERIP, 0x03, 0x0200007f), tag(TAG_SERVERPORT, 0x08, 4673),
                       tag(TAG_ENCRYPTION, 0x09, 1), tag(TAG_BUDDYHASH, 0x02, b'cd' * 16),
                       tag(b'ip6', 0x02, b'20010dba' * 4), tag(b'bi6', 0x02, b'20010dbb' * 4)]
            publish(udp_port, file_id, repeat_source, unusable + core_tags(4003) + repeats * 20,
                    sender='127.0.0.2')
            stored = search(udp_port, file_id, repeats=True)[repeat_source]
            names = [name for name, _ in stored]
            for name in (TAG_SERVERIP, TAG_SERVERPORT, TAG_ENCRYPTION, TAG_BUDDYHASH, b'ip6', b'bi6'):
                assert names.count(name) == 1, ('repeated known tag kept', name, names.count(name))
            first = dict(stored)
            assert (first[TAG_SERVERIP], first[TAG_SERVERPORT], first[TAG_ENCRYPTION]) == \
                (0x0100007f, 4672, 3), first
            assert (first[TAG_BUDDYHASH], first[b'ip6'], first[b'bi6']) == \
                (b'ab' * 16, b'20010db8' * 4, b'20010db9' * 4), first

            # Notes use a separate publish handler; both the name and comment are UTF-8.
            note_source = b'\x33' * 16
            publish(udp_port, file_id, note_source,
                    [tag(TAG_FILENAME, 0x02, UNICODE_NAME), tag(TAG_FILESIZE, 0x03, FILE_SIZE),
                     tag(TAG_DESCRIPTION, 0x02, UNICODE_COMMENT)], opcode=KADEMLIA2_PUBLISH_NOTES_REQ)
            note = search(udp_port, file_id, notes=True)[note_source]
            assert note[TAG_FILENAME] == UNICODE_NAME, 'note filename changed on publication'
            assert note[TAG_DESCRIPTION] == UNICODE_COMMENT, 'note comment changed on publication'

            # Only the packet address may become TAG_SOURCEIP: searchers connect to the last one.
            # Names are sent up to a NUL, so one must not hide a TAG_SOURCEIP or TAG_SOURCEPORT.
            spoof_source = b'\x55' * 16
            spoofed = tag(TAG_SOURCEIP, 0x03, 0x04030201)
            hidden = [tag(TAG_SOURCEIP + b'\x00', 0x03, 0x05050505),
                      tag(TAG_SOURCEPORT + b'\x00x', 0x08, 9999)]
            publish(udp_port, file_id, spoof_source,
                    [spoofed] + core_tags(4005) + [spoofed] + hidden, sender=SPOOF_SENDER)
            stored = search(udp_port, file_id, repeats=True)[spoof_source]
            assert source_ips(stored) == [SENDER_IP], ('publisher TAG_SOURCEIP kept', stored)
            ports = [value for name, value in stored if name == TAG_SOURCEPORT]
            assert ports == [4005], ('second TAG_SOURCEPORT kept', stored)

            # Source tags must survive disk loading without adding an encoding layer.
            for _ in range(3):
                restart_kad(ec, proc)
                sources = search(udp_port, file_id, repeats=True)
                cached = dict(sources[cache_source])
                assert cached[TAG_FILENAME] == UNICODE_NAME, 'source filename changed on reload'
                assert source_ips(sources[spoof_source]) == [SENDER_IP], 'TAG_SOURCEIP on reload'
            print('PASS: emule-qt cache tags, eMuleAI buddy and IPv6 tags kept; '
                  'extra tags past the per-source budget dropped, the source kept; '
                  'one of each known tag kept, the first usable one; '
                  'UTF-8 source names and notes preserved, including three source index reloads; '
                  'a publisher-sent TAG_SOURCEIP dropped, also behind a NUL in its name')


if __name__ == '__main__':
    retry_port_collisions(run, str(Path(sys.argv[1]).resolve()))

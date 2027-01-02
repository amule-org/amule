#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Publish Kad sources with other clients' tags to an isolated daemon and read them back."""
import socket
import sys
import tempfile
from pathlib import Path
from DaemonRunner import retry_port_collisions
from ECClient import C
from KadBuddySource import core_tags
from KadDaemon import FILE_SIZE, kad_id, running_kad_daemon, search, start_kad
from KadWire import (KADEMLIA2_PUBLISH_NOTES_REQ, KADEMLIA2_PUBLISH_RES,
                     KADEMLIA2_PUBLISH_SOURCE_REQ, TAG_BUDDYHASH, TAG_DESCRIPTION, TAG_ENCRYPTION,
                     TAG_FILENAME, TAG_FILERATING, TAG_FILESIZE, TAG_SERVERIP, TAG_SERVERPORT, TAG_SOURCEIP,
                     TAG_SOURCEPORT, tag)

# A daemon takes two source publishes a minute from one IP, so each step sends from its own.
SPOOF_SENDER = '127.0.0.3'
SENDER_IP = 0x7f000003  # SPOOF_SENDER, as the storer keeps it
UNICODE_NAME = 'Клим café 東京 서울 中国.bin'.encode('utf-8')
UNICODE_COMMENT = '¡Maldita! Ñandú — アニメ'.encode('utf-8')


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
        assert response[:18] == bytes([0xE4, KADEMLIA2_PUBLISH_RES]) + file_id, ('publish', response)


def source_ips(tags):
    return [value for name, value in tags if name == TAG_SOURCEIP]


def restart_kad(ec, proc):
    assert ec.call(C['EC_OP_KAD_STOP'])[0] == C['EC_OP_NOOP']
    start_kad(ec, proc)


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
                     tag(TAG_DESCRIPTION, 0x02, UNICODE_COMMENT), tag(TAG_FILERATING, 0x09, 4)],
                    opcode=KADEMLIA2_PUBLISH_NOTES_REQ)
            # Two notes too large for one packet.
            large_notes = {b'\x66' * 16: '127.0.0.2', b'\x77' * 16: '127.0.0.4'}
            for large_note, sender in large_notes.items():
                publish(udp_port, file_id, large_note,
                        [tag(TAG_FILENAME, 0x02, '東'.encode() * 255), tag(TAG_FILESIZE, 0x03, FILE_SIZE),
                         tag(TAG_DESCRIPTION, 0x02, '東'.encode() * 128), tag(TAG_FILERATING, 0x09, 4)],
                        opcode=KADEMLIA2_PUBLISH_NOTES_REQ, sender=sender)
            notes = search(udp_port, file_id, notes=True)
            assert notes.keys() == {note_source, *large_notes}, ('stored notes', sorted(notes))
            note = notes[note_source]
            assert note[TAG_FILENAME] == UNICODE_NAME, 'note filename changed on publication'
            assert note[TAG_DESCRIPTION] == UNICODE_COMMENT, 'note comment changed on publication'
            assert note[TAG_FILERATING] == 4, 'note rating changed on publication'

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

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Kad requests log whether their receiver key proves the sender receives at its IP.

A plain and a keyed source publish each log their own result, and both are still indexed. Two is all
the per-IP limit lets through in a minute. The other requests share the logging, so one keyed packet
each is enough, and the callback limit allows only one.
"""
import contextlib
import os
import socket
import struct
import sys
import tempfile
from pathlib import Path

from DaemonRunner import retry_port_collisions, wait_for
from KadBuddySource import core_tags
from KadDaemon import FILE_SIZE, UDP_KEY_SECRET, kad_id, running_kad_daemon, search, verify_key
from KadWire import (KADEMLIA2_PUBLISH_KEY_REQ, KADEMLIA2_PUBLISH_NOTES_REQ,
                     KADEMLIA2_PUBLISH_SOURCE_REQ, KADEMLIA_CALLBACK_REQ, KADEMLIA_FINDBUDDY_REQ,
                     KADEMLIA_FIREWALLED2_REQ, KADEMLIA_FIREWALLED_REQ, TAG_ENCRYPTION,
                     TAG_FILESIZE, TAG_SOURCEPORT, TAG_SOURCETYPE, encrypted, tag)

# An unused TCP port, for the requests that queue a dial back to the sender.
DIAL_PORT = struct.pack('<H', 1)


@contextlib.contextmanager
def logging_daemon(binary, prefix):
    """A daemon whose Kad UDP log reaches the logfile, and whose UDP key secret we know."""
    with tempfile.TemporaryDirectory(prefix=prefix) as directory:
        root = Path(directory)
        with running_kad_daemon(binary, root, console='stdout.log', VerboseDebug=1, VerboseDebugLogfile=1,
                                sections={'Debug': {'Cat_Client Kademlia UDP': 1},
                                          'Obfuscation': {'CryptoKadUDPKey': UDP_KEY_SECRET}}) as (proc, ec, udp_port, _):
            yield root, proc, ec, udp_port


def send_expecting(root, proc, udp_port, packet, expected):
    """Send one packet from a fresh port and wait for its log line; {port} is that port."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer:
        peer.bind(('127.0.0.1', 0))
        peer.sendto(packet, ('127.0.0.1', udp_port))
        line = expected.format(port=peer.getsockname()[1]) + '\n'
        wait_for(proc, f'the log line {line!r}',
                 lambda: line in (root / 'logfile').read_text(errors='replace'), 10, interval=0.05)


def keyed_for(packet, file_id):
    """Obfuscated to the daemon's Kad ID and carrying the key it hands out to 127.0.0.1."""
    return encrypted(packet, file_id, verify_key('127.0.0.1'))


def source_publish(file_id, tags):
    """A publish at the daemon's own Kad ID, so it passes the store tolerance.

    Callers give each record a different TCP port: one with the same IP and port replaces the last.
    """
    return (KADEMLIA2_PUBLISH_SOURCE_REQ,
            file_id + os.urandom(16) + bytes([len(tags)]) + b''.join(tags))


def type7_tags(tcp_port, pointer_repeats=False):
    """A "routes in tags" record: one route, no buddy tags, size always present.

    With pointer_repeats, four "bpv" tags go out: a long string, the version byte, a second
    integer and another long string. Exactly one integer may be stored and a malformed tag must
    not take its place, so only the version byte comes back.
    """
    tags = [tag(TAG_SOURCETYPE, 0x09, 7), tag(TAG_SOURCEPORT, 0x08, tcp_port),
            tag(TAG_FILESIZE, 0x03, FILE_SIZE), tag(TAG_ENCRYPTION, 0x09, 3),
            tag(b'ip6', 0x02, b'20010db8' * 4)]
    if pointer_repeats:
        tags += [tag(b'bpv', 0x02, b'r' * 400), tag(b'bpv', 0x09, 1), tag(b'bpv', 0x09, 2),
                 tag(b'bpv', 0x02, b's' * 400)]
    return tags


def pointer_record(file_id, tcp_port):
    """A publish whose key is the bitwise NOT of its own source ID, which is what marks a pointer.

    The key stays the daemon's own Kad ID, so the publish still passes the store tolerance.
    """
    tags = [tag(TAG_SOURCETYPE, 0x09, 3), tag(TAG_SOURCEPORT, 0x08, tcp_port),
            tag(TAG_FILESIZE, 0x03, FILE_SIZE)]
    source_id = bytes(~b & 0xFF for b in file_id)
    return (KADEMLIA2_PUBLISH_SOURCE_REQ,
            file_id + source_id + bytes([len(tags)]) + b''.join(tags))


def pointer_tagged_record(file_id, tcp_port):
    """A classic type 3 record carrying the pointer marker, which storers keep only with a key."""
    tags = [tag(TAG_SOURCETYPE, 0x09, 3), tag(TAG_SOURCEPORT, 0x08, tcp_port),
            tag(TAG_FILESIZE, 0x03, FILE_SIZE), tag(b'bpv', 0x09, 1)]
    return source_publish(file_id, tags)


def drop_unkeyed_pointer_records(binary):
    """Neither the pointer marker nor a pointer key survives a publish that proves no sender.

    Its own daemon again: the publish bucket is 2 a minute per IP, and these are two more. The log
    line is the whole assertion: it is written where the handler returns, before anything is
    indexed and before a response goes back, and a search with nothing stored simply never answers.
    """
    with logging_daemon(binary, 'kad-pointer-drop-') as (root, proc, ec, udp_port):
        file_id = kad_id(ec)
        for (opcode, body), expected in (
                (pointer_tagged_record(file_id, 4201),
                 'Dropped Kad2 source publish of type 3 with a pointer tag from 127.0.0.1:{port}: '
                 'the receiver key did not prove the sender'),
                (pointer_record(file_id, 4202),
                 'Dropped Kad2 source publish of type 3 at a pointer key from 127.0.0.1:{port}: '
                 'the receiver key did not prove the sender')):
            send_expecting(root, proc, udp_port, bytes([0xE4, opcode]) + body, expected)


def drop_unkeyed_requests(binary):
    """What must prove its sender is dropped when the receiver key does not, and nothing else is.

    Its own daemon for two reasons: the per-IP tracker counts both firewall opcodes in one bucket
    of 2 a minute and run() spends both, and the publish bucket is 2 a minute as well.
    """
    with logging_daemon(binary, 'kad-unkeyed-drop-') as (root, proc, ec, udp_port):
        file_id = kad_id(ec)
        keyed = lambda p: keyed_for(p, file_id)

        # The keyed type 7 publish is the control: same record, and it is indexed.
        for wrap, (opcode, body), expected in (
                (keyed, source_publish(file_id, type7_tags(4101, pointer_repeats=True)),
                 'Kad2 source publish from 127.0.0.1:{port}: receiver key valid'),
                (lambda p: p, source_publish(file_id, type7_tags(4102)),
                 'Dropped Kad2 source publish of type 7 from 127.0.0.1:{port}: '
                 'the receiver key did not prove the sender'),
                (lambda p: p, (KADEMLIA_FIREWALLED2_REQ, DIAL_PORT + os.urandom(16) + bytes(1)),
                 'Dropped Kad firewall2 check from 127.0.0.1:{port}: '
                 'the receiver key did not prove the sender')):
            send_expecting(root, proc, udp_port, wrap(bytes([0xE4, opcode]) + body), expected)

        indexed = search(udp_port, file_id, repeats=True)
        assert len(indexed) == 1, f'{len(indexed)} of 1 type 7 publishes were indexed'
        (stored,) = indexed.values()
        # One tag, the version byte: not the second integer, and not either long string.
        kept = [value for name, value in stored if name == b'bpv']
        assert kept == [1], ('bpv repeats were stored', kept)


def run(binary):
    with logging_daemon(binary, 'kad-publish-key-') as (root, proc, ec, udp_port):
        file_id = kad_id(ec)
        keyed = lambda p: keyed_for(p, file_id)

        for name, wrap, expected, (opcode, body) in (
                ('Kad2 source publish', lambda p: p, 'not valid',
                 source_publish(file_id, core_tags(4001))),
                ('Kad2 source publish', keyed, 'valid',
                 source_publish(file_id, core_tags(4002))),
                ('Kad2 keyword publish', keyed, 'valid', (KADEMLIA2_PUBLISH_KEY_REQ, file_id + bytes(2))),
                ('Kad2 notes publish', keyed, 'valid',
                 (KADEMLIA2_PUBLISH_NOTES_REQ, file_id + os.urandom(16) + bytes(1))),
                ('Kad firewall check', keyed, 'valid', (KADEMLIA_FIREWALLED_REQ, DIAL_PORT)),
                ('Kad firewall2 check', keyed, 'valid',
                 (KADEMLIA_FIREWALLED2_REQ, DIAL_PORT + os.urandom(16) + bytes(1))),
                ('Kad find buddy request', keyed, 'valid',
                 (KADEMLIA_FINDBUDDY_REQ, os.urandom(32) + DIAL_PORT)),
                ('Kad callback request', keyed, 'valid', (KADEMLIA_CALLBACK_REQ, os.urandom(34)))):
            send_expecting(root, proc, udp_port, wrap(bytes([0xE4, opcode]) + body),
                           f'{name} from 127.0.0.1:{{port}}: receiver key {expected}')

        indexed = search(udp_port, file_id)
        assert len(indexed) == 2, f'{len(indexed)} of 2 publishes were indexed'
    drop_unkeyed_requests(binary)
    drop_unkeyed_pointer_records(binary)
    print('each request logged its result, the unkeyed firewall2 check and the type 7, pointer-tag '
          'and pointer-key publishes were dropped, and the keyed publishes were indexed')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

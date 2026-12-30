#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A Kad search lists the files a node knows for a keyword, and a file's comments when asked.

One fake node, of Kad version 10, is the daemon's only contact and holds the keyword and the comments.
- A keyword search asks it for the MD4 of the word. It answers in two packets. The files must be listed
  with their size, sources and media data, and the same file in both packets once. Records without a
  name or a size must be left out.
- A search with more words and a size limit sends these as the search expression, so that the node can
  apply it.
- In a search with AND, OR or NOT, it asks for a word that every match has: never for an operator, and
  not for an excluded word.
- A comment search on one of the files sends its size, and lists the ratings and comments.
"""
import os
from pathlib import Path
import struct
import sys
import tempfile

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C, integer, tag as ec_tag
from HostAddresses import private_address
from KadBuddySource import NODE_ID, SOURCE_PORT, FakeNode, swap_words
from KadDaemon import running_kad_daemon, write_contacts
from KadWire import (KADEMLIA2_SEARCH_KEY_REQ, KADEMLIA2_SEARCH_NOTES_REQ, KADEMLIA2_SEARCH_RES,
                     TAG_DESCRIPTION, TAG_FILEFORMAT, TAG_FILENAME, TAG_FILERATING, TAG_FILESIZE,
                     TAG_FILETYPE, TAG_MEDIA_ALBUM, TAG_MEDIA_ARTIST, TAG_MEDIA_BITRATE, TAG_MEDIA_CODEC,
                     TAG_MEDIA_LENGTH, TAG_MEDIA_TITLE, TAG_SOURCEIP, TAG_SOURCES, kad_ip, tag)
from SearchParamsRestoreIntegrationTest import start_search
from SharedFiles import md4

KAD_VERSION = 10
TAG_PUBLISHINFO, TAG_KADAICHHASHRESULT = b'\x33', b'\x37'
MEDIA = {'ARTIST': (TAG_MEDIA_ARTIST, b'An Artist'), 'ALBUM': (TAG_MEDIA_ALBUM, b'An Album'),
         'TITLE': (TAG_MEDIA_TITLE, b'A Title'), 'LENGTH': (TAG_MEDIA_LENGTH, 245),
         'BITRATE': (TAG_MEDIA_BITRATE, 320), 'CODEC': (TAG_MEDIA_CODEC, b'mp3')}
WORD = 'fixtureword'
# The flag in the start position of a request that carries a search expression.
HAS_EXPRESSION = 0x8000


def record(name=None, size=None, *more):
    tags = [] if name is None else [tag(TAG_FILENAME, 0x02, name.encode())]
    if size is not None:
        # A size over 32 bits comes as a blob of 8 bytes.
        tags.append(tag(TAG_FILESIZE, 0x03, size) if size < 1 << 32
                    else tag(TAG_FILESIZE, 0x0A, struct.pack('<Q', size)))
    return [*tags, *more]


class Holder(FakeNode):
    """Holds records for a keyword and notes for a file: {target: [(ID, tags)]}, one packet per list."""

    version = KAD_VERSION

    def __init__(self, address):
        super().__init__(address, with_buddy_hash=False)
        self.records, self.notes = {}, {}
        self.key_requests, self.note_requests = [], []

    def answer(self, peer, target, packets):
        for entries in packets:
            records = b''.join(swap_words(identity) + bytes([len(tags)]) + b''.join(tags)
                               for identity, tags in entries)
            self.send(peer, KADEMLIA2_SEARCH_RES, NODE_ID + target + struct.pack('<H', len(entries)) + records)

    def handle(self, opcode, body, peer):
        if opcode == KADEMLIA2_SEARCH_KEY_REQ:
            self.key_requests.append(body)
            self.answer(peer, body[:16], self.records.get(body[:16], ()))
        elif opcode == KADEMLIA2_SEARCH_NOTES_REQ:
            self.note_requests.append(body)
            self.answer(peer, body[:16], self.notes.get(body[:16], ()))
        else:
            super().handle(opcode, body, peer)


def text(fields, name):
    return fields[C[name]].rstrip(b'\0').decode()


def value(fields, name):
    return int.from_bytes(fields.get(C[name], b''), 'big')


def run(binary):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the fake Kad contact')
        sys.exit(77)
    node = Holder(address)
    song, film, nameless, sizeless = (os.urandom(16) for _ in range(4))
    media = [tag(name, 0x02 if isinstance(data, bytes) else 0x03, data) for name, data in MEDIA.values()]
    # Three publishers know the file by one name, and all of them this AICH hash.
    aich = [tag(TAG_PUBLISHINFO, 0x03, 1 << 24 | 3 << 16 | 300),
            tag(TAG_KADAICHHASHRESULT, 0x0A, bytes([1, 3]) + os.urandom(20))]
    node.records[swap_words(md4(WORD.encode()))] = [
        [(song, record(f'{WORD} song.mp3', 4_000_000, tag(TAG_SOURCES, 0x03, 7),
                       tag(TAG_FILETYPE, 0x02, b'Audio'), tag(TAG_FILEFORMAT, 0x02, b'mp3'), *media, *aich)),
         (nameless, record(None, 1000)), (sizeless, record(f'{WORD} no size'))],
        # No node counts more than 65500 sources, so the number is dropped.
        [(film, record(f'{WORD} film.avi', 5 << 30, tag(TAG_SOURCES, 0x03, 70_000))),
         (song, record(f'{WORD} song.mp3', 4_000_000, tag(TAG_SOURCES, 0x03, 9)))]]
    # Each from another address: two from one address count as one.
    comments = [(f'{WORD} song.mp3', 5, 'a fine song'), ('renamed.mp3', 1, '')]
    node.notes[swap_words(song)] = [
        [(os.urandom(16), record(name, None, tag(TAG_SOURCEIP, 0x03, kad_ip(f'198.51.100.{index}')),
                                 tag(TAG_FILERATING, 0x09, rating),
                                 tag(TAG_DESCRIPTION, 0x02, comment.encode())))]
        for index, (name, rating, comment) in enumerate(comments, 1)]
    node.start()
    try:
        with tempfile.TemporaryDirectory(prefix='amule-kad-search-') as directory:
            root = Path(directory)
            write_contacts(root, [(address, node.port, SOURCE_PORT, KAD_VERSION)])
            with running_kad_daemon(binary, root, FilterLanIPs=0) as (proc, ec, *_):
                def results(sid):
                    """Each result by its hash: its fields, and its comments as (file name, rating, text)."""
                    opcode, tags = ec.call_list(C['EC_OP_SEARCH_RESULTS'], [
                        integer(C['EC_TAG_SEARCH_ID'], sid)])
                    assert opcode == C['EC_OP_SEARCH_RESULTS'], opcode
                    found = {}
                    for name, _, children in tags:
                        if name == C['EC_TAG_SEARCHFILE']:
                            fields = {key: data for key, data, _ in children}
                            notes = [data.rstrip(b'\0') for key, _, notes in children
                                     if key == C['EC_TAG_PARTFILE_COMMENTS'] for _, data, _ in notes]
                            # The user name comes first; a note has none.
                            fields['comments'] = {
                                (file_name.decode(), int.from_bytes(rating, 'big'), comment.decode())
                                for _, file_name, rating, comment in zip(*[iter(notes)] * 4)}
                            file_hash = fields[C['EC_TAG_PARTFILE_HASH']]
                            assert file_hash not in found, f'{text(fields, "EC_TAG_PARTFILE_NAME")} is listed twice'
                            found[file_hash] = fields
                    return found

                sid = start_search(ec, WORD)
                # The song comes again in the second packet, with more sources.
                wait_for(proc, 'both files listed, the song from both packets', lambda: value(
                    results(sid).get(song, {}), 'EC_TAG_PARTFILE_SOURCE_COUNT') == 9 and film in results(sid), 30)
                listed = results(sid)
                assert listed.keys() == {song, film}, f'{len(listed)} results'
                for file_hash, name, size, count in ((song, f'{WORD} song.mp3', 4_000_000, 9),
                                                     (film, f'{WORD} film.avi', 5 << 30, 0)):
                    got = listed[file_hash]
                    assert (text(got, 'EC_TAG_PARTFILE_NAME'), value(got, 'EC_TAG_PARTFILE_SIZE_FULL'),
                            value(got, 'EC_TAG_PARTFILE_SOURCE_COUNT')) == (name, size, count), got
                for name, (_, data) in MEDIA.items():
                    tag_name = f'EC_TAG_KNOWNFILE_MEDIA_{name}'
                    got = value(listed[song], tag_name) if isinstance(data, int) else (
                        text(listed[song], tag_name).encode())
                    assert got == data, f'{name}: {got}'
                assert node.key_requests[0][16:] == bytes(2), node.key_requests[0].hex()

                # The daemon looks up the longest word, and one search at a time per word.
                start_search(ec, f'{WORD} longer{WORD}', min_size=1 << 20)
                wait_for(proc, 'the second search', lambda: len(node.key_requests) > 1, 30)
                # AND, the other word, and a size of at least 1 MiB.
                expression = (b'\0\0' + b'\x01' + struct.pack('<H', len(WORD)) + WORD.encode()
                              + b'\x03' + struct.pack('<IB', 1 << 20, 3) + b'\x01\0' + TAG_FILESIZE)
                assert node.key_requests[1][16:] == struct.pack('<H', HAS_EXPRESSION) + expression, (
                    node.key_requests[1].hex())

                operators = {'HD AND mp3': 'mp3', 'HD AND linux NOT windows': 'linux',
                             '(ubuntu OR fedora) AND debian': 'debian'}
                for query in operators:
                    start_search(ec, query)
                targets = {swap_words(md4(word.encode())) for word in operators.values()}
                wait_for(proc, 'a request for the right word of each search with operators',
                         lambda: targets <= {body[:16] for body in node.key_requests}, 30)

                request = ec_tag(C['EC_TAG_KNOWNFILE'], song, 9)
                assert ec.call(C['EC_OP_SHARED_FILE_SEARCH_KAD_NOTES'], [request])[0] == C['EC_OP_NOOP']
                assert value(results(sid)[song], 'EC_TAG_PARTFILE_KAD_COMMENT_SEARCHING') == 1
                wait_for(proc, lambda: f'the comments; got {results(sid)[song]["comments"]}',
                         lambda: results(sid)[song]['comments'] == set(comments), 30)
                assert node.note_requests[0][16:] == struct.pack('<Q', 4_000_000), node.note_requests[0].hex()
                assert not results(sid)[film]['comments'], 'comments on the wrong file'
                wait_for(proc, 'the comment search to end', lambda: value(
                    results(sid)[song], 'EC_TAG_PARTFILE_KAD_COMMENT_SEARCHING') == 0, 60)
    finally:
        node.stop()
    print('PASS: the search listed what the node knows, and the comments came')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1])

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Who gets the list of our shared files, and what is in it. The argument after the daemon picks the case:
- friends: only friends may see the shares. A user hash is public, so once the daemon knows the key of a
  friend, a client with the hash of the friend must sign first, and gets nothing until then. The friend
  itself asks before its signature is there, and is answered after it. The friend slot has the same rule,
  and the daemon still knows the key after a restart.
- folders: one shared folder is missing, and two have the same name. The daemon lists the others, each with
  its own name, and the files of each.
- long: the whole list does not fit in the largest packet that clients accept. The daemon sends the part
  that fits, with the right count.
"""
import hashlib
import os
from pathlib import Path
import secrets
import socket
import struct
import sys
import tempfile
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string, tag
from Ed2kPeer import Peer
from Ed2kWire import OP_ACCEPTUPLOADREQ, OP_HELLOANSWER, OP_SETREQFILEID, OP_STARTUPLOADREQ, hello, packet
from NatTRig import merge_clients, number
from SharedFiles import shared, wait_shared

ED2K, EMULE = 0xE3, 0xC5
OP_HELLO, OP_ASKSHAREDFILES, OP_ASKSHAREDFILESANSWER, OP_ASKSHAREDDIRS = 0x01, 0x4A, 0x4B, 0x5D
OP_ASKSHAREDFILESDIR, OP_ASKSHAREDDIRSANS, OP_ASKSHAREDFILESDIRANS, OP_ASKSHAREDDENIEDANS = 0x5E, 0x5F, 0x60, 0x61
OP_QUEUERANKING, OP_PUBLICKEY, OP_SIGNATURE, OP_SECIDENTSTATE = 0x60, 0x85, 0x86, 0x87
SIGNATURE_NEEDED, KEY_AND_SIGNATURE_NEEDED = 1, 2
EVERYBODY, FRIENDS = 0, 1
VERSION = 50 << 10
# CT_EMULE_MISCOPTIONS1: Unicode, secure identification 1.
OPTIONS = 1 << 28 | 1 << 16
INCOMPLETE = '!Incomplete Files'
MAX_PACKET_SIZE = 2000000
# Long enough for an answer that must not come, and for one that must.
SILENCE_S, ANSWER_S = 2, 10


class Key:
    """An RSA key of 384 bits, the size eMule uses. Python's cryptography package refuses one that small."""

    def __init__(self):
        exponent = 17
        while True:
            p, q = self.prime(), self.prime()
            if p != q and (p - 1) % exponent and (q - 1) % exponent:
                break
        self.modulus = p * q
        self.private = pow(exponent, -1, (p - 1) * (q - 1))
        numbers = self.der(0x30, self.der(0x02, b'\0' + self.modulus.to_bytes(48, 'big'))
                           + self.der(0x02, bytes([exponent])))
        # SubjectPublicKeyInfo: rsaEncryption, no parameters, the key in a bit string.
        self.public = self.der(0x30, self.der(0x30, bytes.fromhex('06092a864886f70d0101010500'))
                               + self.der(0x03, b'\0' + numbers))

    @staticmethod
    def der(kind, content):
        return bytes([kind, len(content)]) + content

    @staticmethod
    def prime():
        while True:
            number = secrets.randbits(192) | 3 << 190 | 1
            if all(pow(base, number - 1, number) == 1 for base in (2, 3, 5, 7)):
                return number

    def sign(self, message):
        """RSASSA-PKCS1-v1_5 with SHA-1."""
        digest = bytes.fromhex('3021300906052b0e03021a05000414') + hashlib.sha1(message).digest()
        padded = b'\0\1' + b'\xff' * (48 - 3 - len(digest)) + b'\0' + digest
        return pow(int.from_bytes(padded, 'big'), self.private, self.modulus).to_bytes(48, 'big')


class Client:
    """An eD2k client that has said hello. With identifies the daemon asks it to sign."""

    def __init__(self, address, port, user_hash=None, identifies=True):
        self.sock = socket.socket()
        self.sock.bind((address, 0))
        self.sock.connect(('127.0.0.1', port))
        self.name = f'client-{address}'.encode()
        self.send(ED2K, OP_HELLO, hello(self.name, address, self.sock.getsockname()[1],
                                        user_hash=user_hash or os.urandom(16), version=VERSION,
                                        options=OPTIONS if identifies else OPTIONS & ~(1 << 16)))
        assert self.wait((ED2K, OP_HELLOANSWER)) is not None, 'no hello answer'
        if identifies:
            state = self.wait((EMULE, OP_SECIDENTSTATE))
            assert state is not None, 'the daemon did not ask for a signature'
            self.asked_for, self.challenge = state[1][0], state[1][1:]

    def __enter__(self):
        return self

    def __exit__(self, *_):
        # Until the daemon has closed its end, it bans a second client with the hash of an identified one.
        self.sock.shutdown(socket.SHUT_WR)
        self.sock.settimeout(ANSWER_S)
        try:
            while self.sock.recv(65536):
                pass
        except OSError:
            pass
        self.sock.close()

    def send(self, protocol, opcode, body=b''):
        self.sock.sendall(struct.pack('<BIB', protocol, len(body) + 1, opcode) + body)

    def wait(self, *wanted, seconds=ANSWER_S):
        """The next packet of the wanted (protocol, opcode) types, as (opcode, body), or None."""
        self.sock.settimeout(seconds)
        while True:
            try:
                protocol, opcode, body = packet(self.sock)
            except TimeoutError:
                return None
            if (protocol, opcode) in wanted:
                return opcode, body

    def browse(self, opcode=OP_ASKSHAREDDIRS, body=b'', seconds=ANSWER_S):
        self.send(ED2K, opcode, body)
        return self.browse_answer(seconds)

    def browse_answer(self, seconds=ANSWER_S):
        return self.wait(*((ED2K, opcode) for opcode in (
            OP_ASKSHAREDFILESANSWER, OP_ASKSHAREDDIRSANS, OP_ASKSHAREDFILESDIRANS, OP_ASKSHAREDDENIEDANS)),
                         seconds=seconds)

    def daemon_key(self):
        self.send(EMULE, OP_SECIDENTSTATE, bytes([KEY_AND_SIGNATURE_NEEDED]) + os.urandom(4))
        return self.wait((EMULE, OP_PUBLICKEY))[1][1:]

    def send_key(self, key):
        self.send(EMULE, OP_PUBLICKEY, bytes([len(key.public)]) + key.public)

    def sign(self, key, daemon_key):
        signature = key.sign(daemon_key + self.challenge)
        self.send(EMULE, OP_SIGNATURE, bytes([len(signature)]) + signature)

    def ask_for_slot(self, file_hash):
        """Get into the upload queue."""
        self.send(ED2K, OP_SETREQFILEID, file_hash)
        self.send(ED2K, OP_STARTUPLOADREQ, file_hash)
        assert self.wait((EMULE, OP_QUEUERANKING)) is not None, 'not in the queue'


def text(value):
    value = value.encode()
    return struct.pack('<H', len(value)) + value


def write_credits(root, *clients):
    """clients.met with the clients the daemon knows, as after a restart: the hash, the public key and the bytes
    transferred each way of each."""
    (root / 'clients.met').write_bytes(b'\x12' + struct.pack('<I', len(clients)) + b''.join(
        user_hash + struct.pack('<IIIIIHB', transferred, transferred, int(time.time()), 0, 0, 0, len(public_key))
        + public_key.ljust(80, b'\0') for user_hash, public_key, transferred in clients))


def friends(proc, ec, port, friend_hash, key, new_hash, new_key):
    file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
    requests = ((OP_ASKSHAREDFILES, b''), (OP_ASKSHAREDDIRS, b''), (OP_ASKSHAREDFILESDIR, text('Incoming')))
    denied = OP_ASKSHAREDDENIEDANS, b''
    with Client('127.0.0.2', port) as stranger:
        for opcode, body in requests:
            assert stranger.browse(opcode, body) == denied, f'request {opcode:#x} of a stranger'

    for user_hash in (friend_hash, new_hash):
        assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_ADD'], children=[
            tag(C['EC_TAG_FRIEND_HASH'], user_hash, 9), integer(C['EC_TAG_FRIEND_IP'], 0),
            integer(C['EC_TAG_FRIEND_PORT'], 0), string(C['EC_TAG_FRIEND_NAME'], 'friend')])])[0] == C['EC_OP_NOOP']

    with Client('127.0.0.3', port, new_hash) as friend:
        assert friend.asked_for == KEY_AND_SIGNATURE_NEEDED, friend.asked_for
        # The daemon has no key of this friend yet, so the hash is all it can go by.
        assert friend.browse()[0] == OP_ASKSHAREDDIRSANS
        daemon_key = friend.daemon_key()
        # From here on it has the key. A client asks for all folders at once, maybe before it signs.
        friend.send_key(new_key)
        for opcode, body in requests:
            friend.send(ED2K, opcode, body)
        assert friend.browse_answer(SILENCE_S) is None, 'an answer before the first signature'
        friend.sign(new_key, daemon_key)
        for opcode, body in requests:
            answer = friend.browse_answer()
            assert answer is not None and answer[0] == opcode + (1 if opcode == OP_ASKSHAREDFILES else 2), (
                f'request {opcode:#x} of a friend: {answer}')
            assert opcode == OP_ASKSHAREDDIRS or file_hash in answer[1], answer

    with Client('127.0.0.4', port, friend_hash) as impostor:
        assert impostor.asked_for == SIGNATURE_NEEDED, impostor.asked_for
        for opcode, body in requests:
            assert impostor.browse(opcode, body, SILENCE_S) is None, f'request {opcode:#x} with no signature'
        impostor.sign(Key(), daemon_key)
        assert impostor.browse_answer() == denied, 'the wrong key'
        for opcode, body in requests:
            assert impostor.browse(opcode, body) == denied, f'request {opcode:#x} after the wrong key'
    with Client('127.0.0.5', port, friend_hash, identifies=False) as impostor:
        assert impostor.browse() == denied, 'a client that cannot sign'

    # Both slots taken and a stranger in the queue: only the friend slot brings a client before it.
    clients = {}
    _, tags = ec.call_list(C['EC_OP_GET_UPDATE'], [
        integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
    [friend_id] = [value for name, _, children in tags if name == C['EC_TAG_FRIEND'] for _, value, fields in children
                   if (C['EC_TAG_FRIEND_HASH'], friend_hash) in [(name, value) for name, value, _ in fields]]
    holders = [Peer(f'127.0.1.{index}', '127.0.0.1', port, f'holder-{index}', file_hash) for index in (1, 2)]
    for holder in holders:
        assert holder.wait_for(OP_ACCEPTUPLOADREQ, 10), 'a slot holder got no slot'
    with Client('127.0.0.6', port) as stranger:
        stranger.ask_for_slot(file_hash)
        # The same address for both: a wrong signature must not keep the friend from signing.
        for signer, place in ((Key(), 2), (key, 1)):
            with Client('127.0.0.7', port, friend_hash) as client:
                client.sign(signer, daemon_key)
                client.ask_for_slot(file_hash)
                # This also sorts the queue, which otherwise waits for its turn.
                assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_FRIENDSLOT'], b'\1', 2, children=[
                    integer(C['EC_TAG_FRIEND'], int.from_bytes(friend_id, 'big'))])])[0] == C['EC_OP_NOOP']
                [fields] = [fields for fields in merge_clients(ec, clients).values()
                            if fields.get(C['EC_TAG_CLIENT_NAME']) == client.name + b'\0']
                assert number(fields, 'EC_TAG_CLIENT_FRIEND_SLOT') == 1, fields
                assert number(fields, 'EC_TAG_CLIENT_WAITING_POSITION') == place, f'not {place}: {fields}'
    for holder in holders:
        holder.close()

    # The daemon identified the friend at another address, so it must sign again. It asks first.
    with Client('127.0.0.9', port, friend_hash) as friend:
        assert friend.browse(seconds=SILENCE_S) is None, 'an answer before the signature'
        friend.sign(key, daemon_key)
        assert friend.browse_answer()[0] == OP_ASKSHAREDDIRSANS, 'no answer after the signature'


def folders(proc, ec, port):
    wait_shared(proc, ec, ['shared.bin', 'one.bin', 'two.bin'], 30)
    with Client('127.0.0.2', port) as client:
        opcode, body = client.browse()
        assert opcode == OP_ASKSHAREDDIRSANS, opcode
        count, at, names = struct.unpack_from('<I', body)[0], 4, []
        while at < len(body):
            size = struct.unpack_from('<H', body, at)[0]
            names.append(body[at + 2:at + 2 + size].decode())
            at += 2 + size
        assert count == len(names) and sorted(names) == sorted(['Incoming', 'music', 'music_2', INCOMPLETE]), (
            count, names)
        listed = {name: client.browse(OP_ASKSHAREDFILESDIR, text(name))[1] for name in names}
        for name, files in (('Incoming', {b'shared.bin'}), (INCOMPLETE, set())):
            assert {file for file in (b'shared.bin', b'one.bin', b'two.bin') if file in listed[name]} == files, (
                name, listed[name])
        assert {b'one.bin' in listed[name] for name in ('music', 'music_2')} == {True, False}, listed
        assert {b'two.bin' in listed[name] for name in ('music', 'music_2')} == {True, False}, listed


LONG = 'long-list-{:05}-' + 'x' * 220
LONG_COUNT = 7500


def long(proc, ec, port):
    # All of them, and shared.bin.
    wait_for(proc, lambda: f'the files to be shared; {len(shared(ec))}', lambda: len(shared(ec)) > LONG_COUNT, 120)
    for opcode, body in ((OP_ASKSHAREDFILES, b''), (OP_ASKSHAREDFILESDIR, text('Incoming'))):
        with Client('127.0.0.2', port) as client:
            # The daemon knows the names of its folders only once it has listed them.
            assert client.browse()[0] == OP_ASKSHAREDDIRSANS
            _, answer = client.browse(opcode, body)
            count = struct.unpack_from('<I', answer, len(body))[0]
            assert len(answer) <= MAX_PACKET_SIZE, f'{len(answer)} bytes'
            assert len(answer) > MAX_PACKET_SIZE - 1000 and count < LONG_COUNT, f'{count} files, {len(answer)} bytes'
            files = answer.count(b'long-list-') + answer.count(b'shared.bin')
            assert count == files, f'count {count}, {files} files'


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix=f'amule-browse-{case}-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp', 'a/music', 'b/music'):
            (root / name).mkdir(parents=True)
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(200000))
        if case == 'folders':
            (root / 'a/music/one.bin').write_bytes(os.urandom(1000))
            (root / 'b/music/two.bin').write_bytes(os.urandom(1000))
            (root / 'shareddir.dat').write_text(''.join(
                f'{root / name}\n' for name in ('a/music', 'unplugged', 'b/music')))
        elif case == 'long':
            for index in range(LONG_COUNT):
                (root / 'Incoming' / LONG.format(index)).write_bytes(os.urandom(16))
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Below 10 kB/s the daemon has two upload slots.
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, FilterLanIPs=0,
                         MaxUpload=5 if case == 'friends' else 0,
                         SeeShare=FRIENDS if case == 'friends' else EVERYBODY)
        if case == 'friends':
            friend_hash, key, new_hash, new_key = os.urandom(16), Key(), os.urandom(16), Key()
            write_credits(root, (friend_hash, key.public, 1 << 20))
            with running_daemon(binary, root, ports) as (proc, ec):
                friends(proc, ec, peer_port, friend_hash, key, new_hash, new_key)
            # The new friend transferred nothing, but its key stays.
            with running_daemon(binary, root, ports), Client('127.0.0.3', peer_port, new_hash) as impostor:
                assert impostor.asked_for == SIGNATURE_NEEDED, 'the key of a friend is gone after a restart'
                assert impostor.browse(seconds=SILENCE_S) is None, 'no signature after a restart'
        else:
            with running_daemon(binary, root, ports) as (proc, ec):
                {'folders': folders, 'long': long}[case](proc, ec, peer_port)
    print(f'{case}: as expected')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

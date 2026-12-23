#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Which client is the friend, when several use the hash of the friend. The daemon knows the key of the
friend, and only friends may see the shares. The argument after the daemon picks the case:
- entry: the friend signed. A second client with its hash does not become the friend by its hello, and does
  not stop the friend from signing. One that signs with the key of the friend does become it.
- address: a client behind the same address as the friend has to sign too, after the friend is gone and
  when it takes the place of the friend in the upload queue. The friend keeps the friend slot there when
  the daemon cannot reach it.
- messages: a message from the friend waits for its signature. A client that cannot sign is a stranger for
  the friends-only filter and for the captcha.
"""
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from BrowseIntegrationTest import (ANSWER_S, ED2K, EMULE, FRIENDS, KEY_AND_SIGNATURE_NEEDED, OP_ASKSHAREDDENIEDANS,
                                   OP_ASKSHAREDDIRSANS, OP_SIGNATURE, SILENCE_S, SIGNATURE_NEEDED, Client, Key,
                                   write_credits)
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, integer, string, tag
from Ed2kPeer import Peer
from Ed2kWire import OP_ACCEPTUPLOADREQ
from NatTRig import merge_clients, number
from SharedFiles import wait_shared

OP_MESSAGE = 0x4E
FRIEND, OTHER, THIRD = '127.0.0.3', '127.0.0.4', '127.0.0.5'
STRANGER_HASH = os.urandom(16)


def add_friend(ec, user_hash):
    assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_ADD'], children=[
        tag(C['EC_TAG_FRIEND_HASH'], user_hash, 9), integer(C['EC_TAG_FRIEND_IP'], 0),
        integer(C['EC_TAG_FRIEND_PORT'], 0), string(C['EC_TAG_FRIEND_NAME'], 'friend')])])[0] == C['EC_OP_NOOP']


def may_browse(client):
    return client.browse()[0] == OP_ASKSHAREDDIRSANS


def sign_wrong(client, daemon_key):
    client.sign(Key(), daemon_key)
    # The answer shows that the daemon has read the signature.
    client.daemon_key()


def entry(proc, ec, port, friend_hash, key):
    clients = {}

    def is_friend(client):
        client_port = client.sock.getsockname()[1]
        [fields] = [fields for fields in merge_clients(ec, clients).values()
                    if number(fields, 'EC_TAG_CLIENT_USER_PORT') == client_port]
        return number(fields, 'EC_TAG_CLIENT_IS_FRIEND') == 1

    with Client(FRIEND, port, friend_hash) as friend:
        daemon_key = friend.daemon_key()
        # The daemon must check each signature against what it asked that client to sign.
        with Client(FRIEND, port, friend_hash) as other:
            friend.sign(key, daemon_key)
            assert may_browse(friend), 'a second client keeps the friend from signing'
            assert is_friend(friend) and not is_friend(other)
        for address in (OTHER, FRIEND):
            with Client(address, port, friend_hash) as other:
                assert may_browse(friend), f'a client at {address} took the place of the friend by its hello'
                sign_wrong(other, daemon_key)
                assert is_friend(friend) and not is_friend(other)
                assert may_browse(friend), f'a client at {address} took the place of the friend with a wrong key'
        with Client(FRIEND, port, friend_hash) as again:
            assert is_friend(friend) and not is_friend(again)
            assert again.browse(seconds=SILENCE_S) is None, 'an answer before the signature'
            again.sign(key, daemon_key)
            assert again.browse_answer()[0] == OP_ASKSHAREDDIRSANS, 'no answer after the signature'
            assert is_friend(again) and not is_friend(friend), 'the friend has a new connection'
            assert may_browse(friend), 'the first connection of the friend'


def address(proc, ec, port, friend_hash, key):
    file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
    with Client(FRIEND, port, friend_hash) as friend:
        daemon_key = friend.daemon_key()
        friend.sign(key, daemon_key)
        assert may_browse(friend)
    with Client(FRIEND, port, friend_hash) as other:
        assert other.browse(seconds=SILENCE_S) is None, 'the files for a client that did not sign'
        other.sign(Key(), daemon_key)
        assert other.browse_answer()[0] == OP_ASKSHAREDDENIEDANS, 'the wrong key'

    # With both slots taken the friend waits in the queue, where it keeps its place when it disconnects.
    holders = [Peer(f'127.0.1.{index}', '127.0.0.1', port, f'holder-{index}', file_hash) for index in (1, 2)]
    for holder in holders:
        assert holder.wait_for(OP_ACCEPTUPLOADREQ, 10), 'a slot holder got no slot'
    clients = {}
    _, tags = ec.call_list(C['EC_OP_GET_UPDATE'], [integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
    [friend_id] = [value for name, _, children in tags if name == C['EC_TAG_FRIEND'] for _, value, _ in children]

    def friend_place():
        """The place of the friend in the queue. Giving it the friend slot also sorts the queue."""
        assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_FRIENDSLOT'], b'\1', 2, children=[
            integer(C['EC_TAG_FRIEND'], int.from_bytes(friend_id, 'big'))])])[0] == C['EC_OP_NOOP']
        [fields] = [fields for fields in merge_clients(ec, clients).values()
                    if fields.get(C['EC_TAG_CLIENT_NAME']) == f'client-{THIRD}\0'.encode()]
        return number(fields, 'EC_TAG_CLIENT_WAITING_POSITION')

    with Client(OTHER, port, STRANGER_HASH) as stranger:
        stranger.ask_for_slot(file_hash)
        with Client(THIRD, port, friend_hash) as friend:
            friend.sign(key, daemon_key)
            friend.ask_for_slot(file_hash)
            endpoint = friend.sock.getsockname()
            # Lets the listener below have this port while the closed connection still holds it.
            friend.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        assert friend_place() == 1
        # The daemon calls the friend to deliver this, and gets no answer.
        with socket.create_server(endpoint) as listener:
            listener.settimeout(ANSWER_S)
            assert ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9),
                                                  string(C['EC_TAG_CHAT'], 'hello')])[0] == C['EC_OP_NOOP']
            listener.accept()[0].close()
        # Without the friend slot the friend comes after the stranger, once both have waited a few seconds.
        time.sleep(2)
        assert friend_place() == 1, 'a failed connection to the friend took its friend slot'
        with Client(THIRD, port, friend_hash) as other:
            assert friend_place() == 2, 'the friend slot for a client that did not sign'
            assert other.browse(seconds=SILENCE_S) is None, 'the files for a client in the place of the friend'
            other.sign(key, daemon_key)
            assert other.browse_answer()[0] == OP_ASKSHAREDDIRSANS, 'no answer after the signature'
    for holder in holders:
        holder.close()


def messages(proc, ec, port, friend_hash, key):
    def log():
        return ec.call(C['EC_OP_GET_LOG'])[1][C['EC_TAG_STRING']][0].decode()

    def say(client, words):
        words = words.encode()
        client.send(ED2K, OP_MESSAGE, struct.pack('<H', len(words)) + words)

    def received(user_hash):
        _, tags = ec.call_list(C['EC_OP_GET_CHAT_MESSAGES'], [tag(C['EC_TAG_CHAT_PEER_HASH'], user_hash, 9)])
        return [value.rstrip(b'\0').decode() for name, _, fields in tags if name == C['EC_TAG_CHAT_SESSION']
                for name, value, _ in fields if name == C['EC_TAG_CHAT_MESSAGE']]

    def arrive(user_hash, expected):
        wait_for(proc, lambda: f'{expected}; there are {received(user_hash)}',
                 lambda: received(user_hash) == expected, 10)

    new_hash = os.urandom(16)
    add_friend(ec, new_hash)
    with Client('127.0.0.10', port, new_hash) as friend:
        assert friend.asked_for == KEY_AND_SIGNATURE_NEEDED, friend.asked_for
        say(friend, 'no key yet')
        arrive(new_hash, ['no key yet'])

    expected = []
    # The friends-only filter bans the address of a stranger, so each client has its own.
    for index, (filtered, words) in enumerate(((1, 'friends only'), (0, 'captcha')), 1):
        assert ec.call(C['EC_OP_SET_PREFERENCES'], [tag(C['EC_TAG_PREFS_MESSAGEFILTER'], children=[
            integer(C['EC_TAG_MSGFILTER_ENABLED'], filtered), integer(C['EC_TAG_MSGFILTER_FRIENDS'], 1),
            integer(C['EC_TAG_MSGFILTER_ADVANCED'], 1 - filtered),
            integer(C['EC_TAG_MSGFILTER_CAPTCHA'], 1)])])[0] == C['EC_OP_NOOP']
        with Client(f'127.0.{index}.11', port, friend_hash) as friend:
            assert friend.asked_for == SIGNATURE_NEEDED, friend.asked_for
            daemon_key = friend.daemon_key()
            say(friend, f'{words} 1')
            # Too short for a signature, which is still due after it.
            friend.send(EMULE, OP_SIGNATURE, b'\x30')
            say(friend, f'{words} 2')
            assert friend.wait((ED2K, OP_MESSAGE), seconds=SILENCE_S) is None, 'the friend was refused'
            assert received(friend_hash) == expected, 'a message before the signature'
            friend.sign(key, daemon_key)
            expected += [f'{words} 1', f'{words} 2']
            arrive(friend_hash, expected)
        for place, signs in ((12, True), (13, False)):
            with Client(f'127.0.{index}.{place}', port, friend_hash, identifies=signs) as other:
                say(other, 'not the friend')
                if signs:
                    other.sign(Key(), daemon_key)
                if filtered:
                    line = f"Message filtered from '{other.name.decode()}'"
                    wait_for(proc, f'the log line {line}', lambda: line in log(), ANSWER_S)
                else:
                    notice = other.wait((ED2K, OP_MESSAGE))
                    assert notice is not None and b'captcha' in notice[1], notice
                assert received(friend_hash) == expected, 'a message from a client that did not prove its identity'


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix=f'amule-friend-{case}-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(200000))
        friend_hash, key = os.urandom(16), Key()
        # The stranger has the better score, so only the friend slot brings the friend before it.
        write_credits(root, (friend_hash, key.public, 1000), (STRANGER_HASH, b'', 100 << 20))
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Below 10 kB/s the daemon has two upload slots.
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, FilterLanIPs=0, MaxUpload=5,
                         SeeShare=FRIENDS)
        with running_daemon(binary, root, ports) as (proc, ec):
            add_friend(ec, friend_hash)
            {'entry': entry, 'address': address, 'messages': messages}[case](proc, ec, peer_port, friend_hash, key)
    print(f'{case}: as expected')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Which client is the friend, when several use the hash of the friend. The daemon knows the key of the
friend, and only friends may see the shares. The argument after the daemon picks the case:
- entry: the friend signed. A second client with its hash does not become the friend by its hello, and does
  not stop the friend from signing. One that signs with the key of the friend does become it. Only then
  does the entry of the friend take its name and address.
- address: a client behind the same address as the friend has to sign too, after the friend is gone and
  when it takes the place of the friend in the upload queue. The friend keeps the friend slot there when
  the daemon cannot reach it. A client at the old address of the friend does not get the friend banned.
- messages: a message from the friend waits for its signature. A client that cannot sign is a stranger for
  the friends-only filter and for the captcha.
- chat: the user has a chat with the friend. Another client with its hash cannot join it, and does not get
  what the user writes. A friend that cannot sign can answer once the user has written to it.
- queued: the user writes to the friend while it is offline. The text waits for the signature of the client
  that the daemon reaches, or that connects first.
- greets: the friend says hello on the connection of the daemon before it answers the daemon's hello, as
  eMuleAI does. The daemon asks it to sign once, so the signature counts.
- unlink: the friend leaves its place in the queue for a new connection, when the file it waited for is gone.
"""
import contextlib
import itertools
import os
from pathlib import Path
import socket
import struct
import sys
import tempfile
import time

from BrowseIntegrationTest import (ANSWER_S, ED2K, EMULE, FRIENDS, KEY_AND_SIGNATURE_NEEDED, OP_ASKSHAREDDENIEDANS,
                                   OP_ASKSHAREDDIRS, OP_ASKSHAREDDIRSANS, OP_HELLO, OP_PUBLICKEY, OP_SECIDENTSTATE,
                                   OP_SIGNATURE, OPTIONS, SILENCE_S, SIGNATURE_NEEDED, VERSION, Client, Key,
                                   write_credits)
from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon, wait_for
from ECClient import C, EC, integer, string, tag
from Ed2kPeer import SlotHolder, refused
from Ed2kWire import OP_HELLOANSWER, hello
from NatTRig import merge_clients, number
from SharedFiles import shared, wait_shared

OP_MESSAGE, OP_CHATCAPTCHAREQ = 0x4E, 0xA5
FRIEND, OTHER, THIRD, MOVED = '127.0.0.3', '127.0.0.4', '127.0.0.5', '127.0.0.6'
STRANGER_HASH = os.urandom(16)
# The daemon knows the keys of these two, and they never sign.
PICKED_HASH, ADDED_HASH = os.urandom(16), os.urandom(16)


class CalledClient(Client):
    """A client that the daemon connects to. before_answer gets it before it answers the hello."""

    def __init__(self, listener, user_hash, identifies=True, before_answer=None):
        listener.settimeout(ANSWER_S)
        self.sock = listener.accept()[0]
        assert self.wait((ED2K, OP_HELLO)) is not None, 'no hello'
        if before_answer:
            before_answer(self)
        address, port = listener.getsockname()
        # Unlike a hello, the answer to one has no size byte before the hash.
        self.send(ED2K, OP_HELLOANSWER, hello(b'called', address, port, user_hash=user_hash, version=VERSION,
                                              options=OPTIONS if identifies else OPTIONS & ~(1 << 16))[1:])
        if identifies:
            state = self.wait((EMULE, OP_SECIDENTSTATE), (ED2K, OP_MESSAGE))
            assert state is not None and state[0] == OP_SECIDENTSTATE, 'text for the friend before its signature'
            self.asked_for, self.challenge = state[1][0], state[1][1:]


@contextlib.contextmanager
def unreachable(endpoint):
    """An endpoint where a connection is neither accepted nor refused: the queue of its listener is full."""
    with socket.create_server(endpoint, backlog=0) as listener:
        waiting = []
        try:
            while True:
                waiting.append(socket.socket())
                waiting[-1].settimeout(0.5)
                waiting[-1].connect(listener.getsockname())
        except TimeoutError:
            yield
        finally:
            for sock in waiting:
                sock.close()


def add_friend(ec, user_hash):
    assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_ADD'], children=[
        tag(C['EC_TAG_FRIEND_HASH'], user_hash, 9), integer(C['EC_TAG_FRIEND_IP'], 0),
        integer(C['EC_TAG_FRIEND_PORT'], 0), string(C['EC_TAG_FRIEND_NAME'], 'friend')])])[0] == C['EC_OP_NOOP']


def find_entry(ec_port, user_hash):
    """The ID and the fields of a friend entry."""
    # A new connection gets every field, not only what changed.
    _, tags = EC(ec_port).call_list(C['EC_OP_GET_UPDATE'], [
        integer(C['EC_TAG_DETAIL_LEVEL'], C['EC_DETAIL_INC_UPDATE'])])
    entries = [(int.from_bytes(entry_id, 'big'), {key: value for key, value, _ in fields})
               for name, _, children in tags if name == C['EC_TAG_FRIEND'] for _, entry_id, fields in children]
    [found] = [found for found in entries if found[1][C['EC_TAG_FRIEND_HASH']] == user_hash]
    return found


def details(ec_port, user_hash):
    """The name, the IP and the port that the daemon keeps for a friend."""
    _, fields = find_entry(ec_port, user_hash)
    address = socket.inet_ntoa(struct.pack('<I', number(fields, 'EC_TAG_FRIEND_IP')))
    return fields[C['EC_TAG_FRIEND_NAME']].rstrip(b'\0').decode(), address, number(fields, 'EC_TAG_FRIEND_PORT')


def details_of(client):
    return (client.name.decode(), *client.sock.getsockname())


def may_browse(client):
    answer = client.browse()
    return answer is not None and answer[0] == OP_ASKSHAREDDIRSANS


def sign_wrong(client, daemon_key):
    client.sign(Key(), daemon_key)
    # The answer shows that the daemon has read the signature.
    client.daemon_key()


def entry(proc, ec, ec_port, port, friend_hash, key):
    clients = {}

    def listed(client):
        client_port = client.sock.getsockname()[1]
        [found] = [(client_id, fields) for client_id, fields in merge_clients(ec, clients).items()
                   if number(fields, 'EC_TAG_CLIENT_USER_PORT') == client_port]
        return found

    def is_friend(client):
        return number(listed(client)[1], 'EC_TAG_CLIENT_IS_FRIEND') == 1

    # While the friend is offline the entry goes to any client with its hash, but keeps its details.
    with Client(THIRD, port, friend_hash) as other:
        assert is_friend(other)
        assert details(ec_port, friend_hash) == ('friend', '0.0.0.0', 0)

    with Client(FRIEND, port, friend_hash) as friend:
        daemon_key = friend.daemon_key()
        # The daemon must check each signature against what it asked that client to sign.
        with Client(FRIEND, port, friend_hash) as other:
            friend.sign(key, daemon_key)
            assert may_browse(friend), 'a second client keeps the friend from signing'
            assert is_friend(friend) and not is_friend(other)
            assert details(ec_port, friend_hash) == details_of(friend)
        for address in (OTHER, FRIEND):
            with Client(address, port, friend_hash) as other:
                assert may_browse(friend), f'a client at {address} took the place of the friend by its hello'
                sign_wrong(other, daemon_key)
                assert is_friend(friend) and not is_friend(other)
                assert may_browse(friend), f'a client at {address} took the place of the friend with a wrong key'
                assert details(ec_port, friend_hash) == details_of(friend)
        with Client(FRIEND, port, friend_hash) as again:
            assert is_friend(friend) and not is_friend(again)
            assert again.browse(seconds=SILENCE_S) is None, 'an answer before the signature'
            again.sign(key, daemon_key)
            assert again.browse_answer()[0] == OP_ASKSHAREDDIRSANS, 'no answer after the signature'
            assert is_friend(again) and not is_friend(friend), 'the friend has a new connection'
            assert may_browse(friend), 'the first connection of the friend'
            assert details(ec_port, friend_hash) == details_of(again)

    # The user picks this client, so the entry takes its details without a signature.
    with Client('127.0.0.7', port, PICKED_HASH) as picked:
        assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_ADD'], children=[
            integer(C['EC_TAG_CLIENT'], int.from_bytes(listed(picked)[0], 'big'))])])[0] == C['EC_OP_NOOP']
        assert details(ec_port, PICKED_HASH) == details_of(picked)
    # The user adds a connected client by its hash, and browses it. Without a key the hash is the proof.
    for user_hash, proven in ((os.urandom(16), True), (ADDED_HASH, False)):
        with Client('127.0.0.8', port, user_hash) as added:
            add_friend(ec, user_hash)
            assert details(ec_port, user_hash) == ('friend', '0.0.0.0', 0)
            ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_SHARED'], children=[
                integer(C['EC_TAG_FRIEND'], find_entry(ec_port, user_hash)[0])])])
            assert added.wait((ED2K, OP_ASKSHAREDDIRS)) is not None, 'the daemon did not browse the friend'
            assert details(ec_port, user_hash) == (details_of(added) if proven else ('friend', '0.0.0.0', 0))


def address(proc, ec, ec_port, port, friend_hash, key):
    file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
    with Client(FRIEND, port, friend_hash) as friend:
        daemon_key = friend.daemon_key()
        friend.sign(key, daemon_key)
        assert may_browse(friend)
    with Client(FRIEND, port, friend_hash) as other:
        assert other.browse(seconds=SILENCE_S) is None, 'the files for a client that did not sign'
        other.sign(Key(), daemon_key)
        assert other.browse_answer()[0] == OP_ASKSHAREDDENIEDANS, 'the wrong key'
    with Client(FRIEND, port, friend_hash), Client(MOVED, port, friend_hash) as friend:
        friend.sign(key, daemon_key)
        assert may_browse(friend), 'the friend is banned for the hash that another client uses'

    # With both slots taken the friend waits in the queue, where it keeps its place when it disconnects.
    holders = [SlotHolder(f'127.0.1.{index}', '127.0.0.1', port, f'holder-{index}', file_hash) for index in (1, 2)]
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
            kept = details_of(friend)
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
            assert details(ec_port, friend_hash) == kept, 'the entry took the address of a client that did not sign'
            other.sign(key, daemon_key)
            assert other.browse_answer()[0] == OP_ASKSHAREDDIRSANS, 'no answer after the signature'
            assert details(ec_port, friend_hash) == details_of(other)
    for holder in holders:
        holder.close()


def say(client, words):
    words = words.encode()
    client.send(ED2K, OP_MESSAGE, struct.pack('<H', len(words)) + words)


def shown(ec, user_hash):
    """The messages of both sides in the chat with user_hash."""
    _, tags = ec.call_list(C['EC_OP_GET_CHAT_MESSAGES'], [tag(C['EC_TAG_CHAT_PEER_HASH'], user_hash, 9)])
    return [value.rstrip(b'\0').decode() for name, _, fields in tags if name == C['EC_TAG_CHAT_SESSION']
            for name, value, _ in fields if name == C['EC_TAG_CHAT_MESSAGE']]


def wait_shown(proc, ec, user_hash, expected):
    wait_for(proc, lambda: f'{expected}; there are {shown(ec, user_hash)}',
             lambda: shown(ec, user_hash) == expected, 10)


def wait_filtered(proc, ec, client):
    line = f"Message filtered from '{client.name.decode()}'"
    wait_for(proc, f'the log line {line}',
             lambda: line in ec.call(C['EC_OP_GET_LOG'])[1][C['EC_TAG_STRING']][0].decode(), ANSWER_S)


def set_filters(ec, enabled=0, friends_only=0, keyword='', advanced=0, captcha=0):
    assert ec.call(C['EC_OP_SET_PREFERENCES'], [tag(C['EC_TAG_PREFS_MESSAGEFILTER'], children=[
        integer(C['EC_TAG_MSGFILTER_ENABLED'], enabled), integer(C['EC_TAG_MSGFILTER_FRIENDS'], friends_only),
        integer(C['EC_TAG_MSGFILTER_BY_KEYWORD'], int(bool(keyword))), string(C['EC_TAG_MSGFILTER_KEYWORDS'], keyword),
        integer(C['EC_TAG_MSGFILTER_ADVANCED'], advanced),
        integer(C['EC_TAG_MSGFILTER_CAPTCHA'], captcha)])])[0] == C['EC_OP_NOOP']


def messages(proc, ec, ec_port, port, friend_hash, key):
    new_hash = os.urandom(16)
    add_friend(ec, new_hash)
    with Client('127.0.0.10', port, new_hash) as friend:
        assert friend.asked_for == KEY_AND_SIGNATURE_NEEDED, friend.asked_for
        say(friend, 'no key yet')
        wait_shown(proc, ec, new_hash, ['no key yet'])

    expected = []
    # The friends-only filter bans the address of a stranger, so each client has its own.
    for index, (filtered, words) in enumerate(((1, 'friends only'), (0, 'captcha')), 1):
        set_filters(ec, enabled=filtered, friends_only=1, advanced=1 - filtered, captcha=1)
        with Client(f'127.0.{index}.11', port, friend_hash) as friend:
            assert friend.asked_for == SIGNATURE_NEEDED, friend.asked_for
            daemon_key = friend.daemon_key()
            say(friend, f'{words} 1')
            # Too short for a signature, which is still due after it.
            friend.send(EMULE, OP_SIGNATURE, b'\x30')
            say(friend, f'{words} 2')
            assert friend.wait((ED2K, OP_MESSAGE), seconds=SILENCE_S) is None, 'the friend was refused'
            assert shown(ec, friend_hash) == expected, 'a message before the signature'
            friend.sign(key, daemon_key)
            expected += [f'{words} 1', f'{words} 2']
            wait_shown(proc, ec, friend_hash, expected)
        for place, signs in ((12, True), (13, False)):
            with Client(f'127.0.{index}.{place}', port, friend_hash, identifies=signs) as other:
                say(other, 'not the friend')
                if signs:
                    other.sign(Key(), daemon_key)
                if filtered:
                    wait_filtered(proc, ec, other)
                else:
                    notice = other.wait((ED2K, OP_MESSAGE))
                    assert notice is not None and b'captcha' in notice[1], notice
                assert shown(ec, friend_hash) == expected, 'a message from a client that did not prove its identity'


def chat(proc, ec, ec_port, port, friend_hash, key):
    addresses = (f'127.0.3.{number_}' for number_ in itertools.count(1))
    expected = []

    def write(client, words):
        """The user writes to the friend, and client gets it."""
        assert ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9),
                                              string(C['EC_TAG_CHAT'], words)])[0] == C['EC_OP_NOOP']
        message = client.wait((ED2K, OP_MESSAGE))
        assert message is not None and message[1][2:] == words.encode(), f'{words}: {message}'
        expected.append(words)

    def answer(client, words):
        say(client, words)
        expected.append(words)
        wait_shown(proc, ec, friend_hash, expected)

    def sign(client):
        client.sign(key, client.daemon_key())
        assert may_browse(client)

    def talk():
        with Client(next(addresses), port, friend_hash) as friend:
            sign(friend)
            write(friend, 'hello')
            answer(friend, 'www.example.org')

    def intrude(words, noticed):
        """Another client takes the place of the friend that has left."""
        address = next(addresses)
        with Client(address, port, friend_hash, identifies=False) as other:
            say(other, words)
            noticed(other)
        assert shown(ec, friend_hash) == expected, 'another client joined the chat with the friend'
        # The friend can be behind the same address.
        assert not refused(address, port, '127.0.0.1'), 'a ban for the address'

    def told_of_captcha(client):
        notice = client.wait((ED2K, OP_MESSAGE))
        assert notice is not None and b'captcha' in notice[1], notice

    def has_read(client):
        assert client.browse() is not None

    for filters, words, noticed in (
            (dict(enabled=1, friends_only=1), 'friends only', lambda client: wait_filtered(proc, ec, client)),
            (dict(enabled=1, keyword='secret'), 'a secret', lambda client: wait_filtered(proc, ec, client)),
            (dict(advanced=1, captcha=1), 'captcha', told_of_captcha),
            (dict(advanced=1), 'www.example.com', has_read)):
        set_filters(ec, **filters)
        talk()
        # Twice: what the first one did, such as use up the captcha notice, must not count for the next.
        intrude(words, noticed)
        intrude(words, noticed)
        # The friend takes its place again. In a chat no filter applies to it, also not before it signs.
        with Client(next(addresses), port, friend_hash) as friend:
            say(friend, words)
            assert friend.wait((ED2K, OP_MESSAGE), seconds=SILENCE_S) is None, 'the friend was refused'
            assert shown(ec, friend_hash) == expected, 'a message before the signature'
            sign(friend)
            expected.append(words)
            wait_shown(proc, ec, friend_hash, expected)

    # What the other clients wrote does not count against a friend that cannot sign.
    with Client(next(addresses), port, friend_hash, identifies=False) as friend:
        answer(friend, 'I cannot sign')
    set_filters(ec, enabled=1, friends_only=1, advanced=1, captcha=1)
    with Client(next(addresses), port, friend_hash, identifies=False) as friend:
        write(friend, 'can you sign?')
        answer(friend, 'no')
    address = next(addresses)
    with Client(address, port, friend_hash, identifies=False) as other, Client(address, port, friend_hash) as friend:
        sign(friend)
        write(friend, 'only for the friend')
        assert other.wait((ED2K, OP_MESSAGE), seconds=SILENCE_S) is None, 'a message for the friend'

    # The user closes a chat that two clients are in.
    with Client(next(addresses), port, friend_hash, identifies=False) as other:
        write(other, 'who are you?')
        with Client(next(addresses), port, friend_hash) as friend:
            sign(friend)
            write(friend, 'and you?')
            assert ec.call(C['EC_OP_CHAT_CLOSE_SESSION'], [
                tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9)])[0] == C['EC_OP_NOOP']
            say(other, 'still here')
            wait_filtered(proc, ec, other)


def queued(proc, ec, ec_port, port, friend_hash, key):
    def write(words):
        return ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9),
                                              string(C['EC_TAG_CHAT'], words)])[0] == C['EC_OP_NOOP']

    def gets(client, words):
        message = client.wait((ED2K, OP_MESSAGE))
        return message is not None and message[1][2:] == words.encode()

    def gets_nothing(client):
        return client.wait((ED2K, OP_MESSAGE), seconds=SILENCE_S) is None

    def signs_for_nothing(client, signing_key, reason):
        """Sign, and get no text for it before the answer to the next request."""
        client.sign(signing_key, client.daemon_key())
        client.send(EMULE, OP_SECIDENTSTATE, bytes([KEY_AND_SIGNATURE_NEEDED]) + bytes(4))
        answer = client.wait((ED2K, OP_MESSAGE), (EMULE, OP_PUBLICKEY))
        assert answer is not None and answer[0] == OP_PUBLICKEY, reason

    def fails_to_sign(client):
        signs_for_nothing(client, Key(), 'text for the friend after a wrong signature')

    def send_captcha(client):
        """The smallest picture that the daemon takes: 1 bit for each pixel, two colours."""
        width, height = 36, 12
        pixels = bytes((width + 31) // 32 * 4 * height)
        header = struct.pack('<IiiHHIIiiII', 40, width, height, 1, 1, 0, len(pixels), 0, 0, 2, 0)
        picture = struct.pack('<2sIII', b'BM', 62 + len(pixels), 0, 62) + header + bytes(4) + b'\xff' * 4 + pixels
        client.send(EMULE, OP_CHATCAPTCHAREQ, b'\0' + picture)

    def browse(kind, id_):
        ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_SHARED'], children=[integer(C[kind], id_)])])

    def browse_friend():
        browse('EC_TAG_FRIEND', find_entry(ec_port, friend_hash)[0])

    def write_early(words):
        """Write to a client that did not answer the hello yet."""
        def before_answer(client):
            assert write(words), 'the chat is unavailable while the daemon connects'
            assert gets_nothing(client), 'text for a client that did not say who it is'
        return before_answer

    def leave(client):
        """The endpoint of a client that is about to disconnect."""
        # Lets a listener have this port while the closed connection still holds it.
        client.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        return client.sock.getsockname()

    with Client(FRIEND, port, friend_hash) as friend:
        friend.sign(key, friend.daemon_key())
        assert may_browse(friend)
        # A chat partner stays in the list of clients, so the daemon can call it.
        assert write('hello') and gets(friend, 'hello')
        endpoint = leave(friend)
    with socket.create_server(endpoint) as listener:
        # Another client takes the only client entry of the friend. A call to it that fails changes nothing.
        with Client(OTHER, port, friend_hash) as other:
            fails_to_sign(other)
            other_port = other.sock.getsockname()[1]
        [other_id] = [client_id for client_id, fields in merge_clients(ec, {}).items()
                      if number(fields, 'EC_TAG_CLIENT_USER_PORT') == other_port]
        browse('EC_TAG_CLIENT', int.from_bytes(other_id, 'big'))
        browse_friend()
        with CalledClient(listener, friend_hash) as friend:
            assert friend.wait((ED2K, OP_ASKSHAREDDIRS)) is not None, 'the daemon browses another client'
        assert write('is it you?')
        with CalledClient(listener, friend_hash) as friend:
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'is it you?'), 'the daemon called another client'

        assert write('for the friend')
        with CalledClient(listener, friend_hash) as friend:
            assert gets_nothing(friend), 'text for the friend before its signature'
            assert write('and more')
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'for the friend\nand more')
            assert write('at once') and gets(friend, 'at once')

        assert write('for the friend only')
        with CalledClient(listener, friend_hash) as other:
            fails_to_sign(other)
            assert not write('again'), 'the user can write to a client with a wrong key'
            assert gets_nothing(other)

        # What the last connection proved, or failed to prove, says nothing about who answers now.
        assert write('are you')
        with CalledClient(listener, friend_hash, before_answer=write_early('back?')) as friend:
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'are you\nback?')
        browse_friend()
        with CalledClient(listener, friend_hash, before_answer=write_early('while it browses')) as friend:
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'while it browses')
            # With a wrong key a connected client comes after the friend that is offline.
            other = Client('127.0.0.9', port, friend_hash, identifies=True)
        with other:
            fails_to_sign(other)
            assert write('call me')
            with CalledClient(listener, friend_hash) as friend:
                friend.sign(key, friend.daemon_key())
                assert gets(friend, 'call me')
            assert gets_nothing(other), 'text for the friend that is offline'

        assert write('can you sign?')
        with CalledClient(listener, friend_hash, identifies=False) as friend:
            assert gets(friend, 'can you sign?'), 'no text for a friend that cannot sign'

    # The call gets no answer, and a client with the hash connects.
    with unreachable(endpoint):
        assert write('for the friend that calls')
        with Client(THIRD, port, friend_hash) as friend:
            assert gets_nothing(friend), 'text for the friend that called, before its signature'
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'for the friend that calls')
            endpoint = leave(friend)
            # A CAPTCHA answers a text, so one from this client counts.
            before = len(shown(ec, friend_hash))
            send_captcha(friend)
            wait_for(proc, 'the CAPTCHA of the friend', lambda: len(shown(ec, friend_hash)) == before + 1, ANSWER_S)
    with unreachable(endpoint):
        assert write('not for another client')
        before = shown(ec, friend_hash)
        with Client(OTHER, port, friend_hash) as other:
            send_captcha(other)
            fails_to_sign(other)
            send_captcha(other)
            other.daemon_key()
            assert shown(ec, friend_hash) == before, 'a CAPTCHA from another client, in the chat with the friend'
    # The daemon now knows the friend at the address of the other client, but its entry has the right one.
    with socket.create_server(endpoint) as listener:
        assert write('where are you?')
        with CalledClient(listener, friend_hash) as friend:
            friend.sign(key, friend.daemon_key())
            assert gets(friend, 'where are you?'), 'the daemon called another client'
        with Client(OTHER, port, friend_hash) as other:
            fails_to_sign(other)
            assert write('and now?')
            with CalledClient(listener, friend_hash) as friend:
                friend.sign(key, friend.daemon_key())
                assert gets(friend, 'and now?'), 'the daemon called another client'
            assert gets_nothing(other)

        # The friend moved. The daemon calls its old address, where somebody takes the call and says nothing.
        browse_friend()
        with listener.accept()[0], Client(MOVED, port, friend_hash) as friend:
            friend.sign(key, friend.daemon_key())
            assert may_browse(friend), 'the friend is banned for its own hash'
            assert write('there you are') and gets(friend, 'there you are'), 'text for the old address'

    with Client(FRIEND, port, friend_hash) as friend:
        assert write('before you sign')
        assert gets_nothing(friend), 'text for a client that is connected, before its signature'
        friend.sign(key, friend.daemon_key())
        assert gets(friend, 'before you sign')
    with Client(THIRD, port, friend_hash) as friend:
        assert write('never mind')
        assert ec.call(C['EC_OP_CHAT_CLOSE_SESSION'], [
            tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9)])[0] == C['EC_OP_NOOP']
        friend.sign(key, friend.daemon_key())
        assert write('a new chat') and gets(friend, 'a new chat')
        signs_for_nothing(friend, key, 'text from a chat that the user closed')
        endpoint = leave(friend)
    with socket.create_server(endpoint) as listener:
        browse_friend()
        try:
            CalledClient(listener, os.urandom(16), before_answer=write_early('for nobody else'))
        except (EOFError, ConnectionError):
            pass  # The daemon closes the connection.
        else:
            raise AssertionError('the daemon took a client with another hash for the friend')


def greets(proc, ec, ec_port, port, friend_hash, key):
    def write(words):
        assert ec.call(C['EC_OP_CHAT_SEND'], [tag(C['EC_TAG_CHAT_PEER_HASH'], friend_hash, 9),
                                              string(C['EC_TAG_CHAT'], words)])[0] == C['EC_OP_NOOP']

    def greet(client):
        client.send(ED2K, OP_HELLO, hello(b'called', *endpoint, user_hash=friend_hash, version=VERSION,
                                          options=OPTIONS))
        assert client.wait((ED2K, OP_HELLOANSWER)) is not None, 'no hello answer'

    with Client(FRIEND, port, friend_hash) as friend:
        friend.sign(key, friend.daemon_key())
        # A chat partner stays in the list of clients, so the daemon can call it.
        write('hello')
        assert friend.wait((ED2K, OP_MESSAGE)) is not None, 'no text for the friend'
        # Lets the listener have this port while the closed connection still holds it.
        friend.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        endpoint = friend.sock.getsockname()
    with socket.create_server(endpoint) as listener:
        write('call')
        with CalledClient(listener, friend_hash, before_answer=greet) as friend:
            assert friend.wait((EMULE, OP_SECIDENTSTATE), seconds=SILENCE_S) is None, 'asked to sign twice'
            friend.sign(key, friend.daemon_key())
            assert friend.wait((ED2K, OP_MESSAGE)) is not None, 'the signature did not count'


def unlink(proc, ec, ec_port, port, friend_hash, key, root):
    file_hash = wait_shared(proc, ec, ['shared.bin'], 30)['shared.bin']
    holders = [SlotHolder(f'127.0.1.{index}', '127.0.0.1', port, f'holder-{index}', file_hash) for index in (1, 2)]
    entry_id, _ = find_entry(ec_port, friend_hash)
    assert ec.call(C['EC_OP_FRIEND'], [tag(C['EC_TAG_FRIEND_FRIENDSLOT'], b'\1', 2, children=[
        integer(C['EC_TAG_FRIEND'], entry_id)])])[0] == C['EC_OP_NOOP']
    with Client(FRIEND, port, friend_hash) as waiting:
        daemon_key = waiting.daemon_key()
        waiting.sign(key, daemon_key)
        waiting.ask_for_slot(file_hash)
        friend = Client(FRIEND, port, friend_hash)
    # The first connection is gone but keeps its place, until the next sort finds that its file is gone.
    (root / 'Incoming' / 'shared.bin').unlink()
    assert ec.call(C['EC_OP_SHAREDFILES_RELOAD'])[0] == C['EC_OP_NOOP']
    wait_for(proc, 'the file is no longer shared', lambda: 'shared.bin' not in shared(ec), 30)
    with friend:
        friend.sign(key, daemon_key)
        assert may_browse(friend), 'no answer after the signature'
    for holder in holders:
        holder.close()


def run(binary, case):
    with tempfile.TemporaryDirectory(prefix=f'amule-friend-{case}-') as directory:
        root = Path(directory)
        for name in ('Incoming', 'Temp'):
            (root / name).mkdir()
        (root / 'Incoming' / 'shared.bin').write_bytes(os.urandom(200000))
        friend_hash, key = os.urandom(16), Key()
        # The stranger has the better score, so only the friend slot brings the friend before it.
        write_credits(root, (friend_hash, key.public, 1000), (STRANGER_HASH, b'', 100 << 20),
                      (PICKED_HASH, Key().public, 1000), (ADDED_HASH, Key().public, 1000))
        ports = ec_port, peer_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
        # Below 10 kB/s the daemon has two upload slots.
        write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, FilterLanIPs=0, MaxUpload=5,
                         SeeShare=FRIENDS)
        with running_daemon(binary, root, ports) as (proc, ec):
            add_friend(ec, friend_hash)
            {'entry': entry, 'address': address, 'messages': messages, 'chat': chat, 'queued': queued,
             'greets': greets, 'unlink': unlink}[case](proc, ec, ec_port, peer_port, friend_hash, key,
                                                       *([root] if case == 'unlink' else []))
    print(f'{case}: as expected')


if __name__ == '__main__':
    retry_port_collisions(run, sys.argv[1], sys.argv[2])

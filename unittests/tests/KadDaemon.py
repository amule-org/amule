# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""amuled with Kad on: start it, read its Kad state and ask it over Kad UDP."""
from contextlib import contextmanager
import hashlib
import itertools
from pathlib import Path
import socket
import struct
import time

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, running_daemon, wait_for, wait_keepalive
from ECClient import C, tag
from KadWire import (KADEMLIA2_PING, KADEMLIA2_PONG, KADEMLIA2_SEARCH_KEY_REQ, KADEMLIA2_SEARCH_NOTES_REQ,
                     KADEMLIA2_SEARCH_RES, KADEMLIA2_SEARCH_SOURCE_REQ, parse_tags, unpack_kad_packet)


FILE_SIZE = 9728000
UDP_KEY_SECRET = 0x5eed1234
MAX_ANSWER = 1420  # bytes of a search answer before compression, unless it holds one result
pingers = itertools.count(1)


def wait_ready(ec, proc):
    deadline = time.monotonic() + 120
    while C['EC_TAG_STATS_KAD_INDEXED_SOURCES'] not in ec.call(C['EC_OP_STAT_REQ'])[1]:
        assert proc.poll() is None, 'amuled exited while loading'
        assert time.monotonic() < deadline, 'index never became ready'
        time.sleep(0.05)


def start_kad(ec, proc):
    assert ec.call(C['EC_OP_KAD_START'])[0] == C['EC_OP_NOOP']
    wait_ready(ec, proc)


def kad_id(ec):
    """The running daemon's Kad ID, in the byte order Kad packets carry it."""
    state = ec.call(C['EC_OP_GET_CONNSTATE'])[1][C['EC_TAG_CONNSTATE']][1]
    key = state[C['EC_TAG_KAD_ID']][0]
    assert len(key) == 16, key
    # EC sends it big-endian; Kad sends four little-endian 32-bit words.
    return b''.join(key[i:i + 4][::-1] for i in range(0, 16, 4))


@contextmanager
def running_kad_daemon(binary, root, *, console='console.log', env=None, **conf):
    """amuled on root with Kad started; yields (proc, ec, udp_port, peer_port).

    conf goes to write_amule_conf, env, when given, is the daemon's environment. Files such as
    nodes.dat must be in root before the call.
    """
    ec_port, udp_port, peer_port = free_ports(3, udp_indices=(1,), peer_index=2)
    write_amule_conf(root, ec_port, Port=peer_port, UDPPort=udp_port, ConnectToKad=1,
                     Autoconnect=0, **conf)
    with running_daemon(binary, root, (ec_port, peer_port, udp_port),
                        console=console, env=env) as (proc, ec):
        start_kad(ec, proc)
        yield proc, ec, udp_port, peer_port


def search(udp_port, file_id, notes=False, repeats=False, keyword=False):
    """Tags per source ID, or per file for a keyword: a dict, or with repeats the (name, value) pairs as sent."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as peer, \
            socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as pinger:
        peer.bind(('127.0.0.1', 0))
        # A daemon takes two pings a minute from one IP.
        pinger.bind((f'127.1.0.{next(pingers)}', 0))
        pinger.settimeout(10)
        request = (bytes([0xE4, KADEMLIA2_SEARCH_KEY_REQ]) + file_id + struct.pack('<H', 0) if keyword
                   else bytes([0xE4, KADEMLIA2_SEARCH_NOTES_REQ]) + file_id + struct.pack('<Q', FILE_SIZE) if notes
                   else bytes([0xE4, KADEMLIA2_SEARCH_SOURCE_REQ]) + file_id
                   + struct.pack('<HQ', 0, FILE_SIZE))
        peer.sendto(request, ('127.0.0.1', udp_port))
        # The daemon sends in order: once the pong is here, so is the whole answer.
        pinger.sendto(bytes([0xE4, KADEMLIA2_PING]), ('127.0.0.1', udp_port))
        assert pinger.recvfrom(65535)[0][:2] == bytes([0xE4, KADEMLIA2_PONG])
        peer.setblocking(False)
        responses = []
        try:
            while True:
                responses.append(unpack_kad_packet(peer.recvfrom(65535)[0]))
        except BlockingIOError:
            pass
    assert responses, 'search not answered'
    results = {}
    for response in responses:
        assert response[:2] == bytes([0xE4, KADEMLIA2_SEARCH_RES]), ('search', response)
        count = struct.unpack_from('<H', response, 34)[0]
        assert count and (count == 1 or len(response) <= MAX_ANSWER), ('answer size', count, len(response))
        offset = 36
        for _ in range(count):
            answer = response[offset:offset + 16]
            assert answer not in results, ('result sent twice', answer)
            tags, offset = parse_tags(response, offset + 17, response[offset + 16])
            results[answer] = tags if repeats else dict(tags)
        assert offset == len(response), ('bytes after the last result', response[offset:])
    return results


def verify_key(ip):
    """CPrefs::GetUDPVerifyKey: the key the daemon hands out to this IP."""
    words = struct.unpack('<4I', hashlib.md5(socket.inet_aton(ip) + struct.pack('<I', UDP_KEY_SECRET)).digest())
    return (words[0] ^ words[1] ^ words[2] ^ words[3]) % 0xFFFFFFFE + 1


PRIVATE_CONTACT = int.from_bytes(socket.inet_aton('10.255.0.1'), 'big')

# IsRunningInLANMode() looks at the routing table every 10 seconds.
LAN_MODE_TIMEOUT = 15


def write_contacts(root, contacts):
    """Write nodes.dat with these (address, UDP port, TCP port, version) contacts, the first with the
    Kad ID that write_private_contacts gives its first. A fifth value is the contact's own Kad ID, in
    the byte order of kad_id()."""
    packed = b''.join(
        (own_id[0] if own_id else struct.pack('<4I', 0xA0000000 + index, 0, 0, 1))
        + struct.pack('<IHHB2IB', int.from_bytes(socket.inet_aton(address), 'big'), udp_port, tcp_port,
                      version, 0, 0, 1)
        for index, (address, udp_port, tcp_port, version, *own_id) in enumerate(contacts))
    (Path(root) / 'nodes.dat').write_bytes(struct.pack('<III', 0, 2, len(contacts)) + packed)


def write_private_contacts(root, count=1, *, address=None, udp_port=4672, tcp_port=4662, version=8):
    """Write private nodes.dat contacts; defaults are unreachable and age out normally."""
    first_ip = PRIVATE_CONTACT if address is None else int.from_bytes(socket.inet_aton(address), 'big')
    contacts = b''.join(
        struct.pack('<4IIHHB2IB', 0xA0000000 + index, 0, 0, 1, first_ip + index, udp_port, tcp_port, version, 0, 0, 1)
        for index in range(count))
    (Path(root) / 'nodes.dat').write_bytes(struct.pack('<III', 0, 2, count) + contacts)


def check_buddy_keepalive(proc, daemon_port, peer_port):
    """Kademlia::CBuddyLiveness::KeepaliveIdleSeconds is set on this buddy link. Only Linux can tell."""
    if Path('/proc/net/tcp').exists():
        wait_keepalive(proc, daemon_port, peer_port, 240)


def kad_stats(ec):
    return ec.call(C['EC_OP_STAT_REQ'])[1]


def stat(ec, name):
    return kad_stats(ec)[C[name]][0]


def wait_stat(proc, ec, name, expected, timeout):
    wait_for(proc, f'{name} to become {expected}', lambda: stat(ec, name) == expected, timeout)


def buddy_counters(ec):
    """The children of EC_TAG_KAD_BUDDY, by name without the tag prefix."""
    prefix = 'EC_TAG_KAD_BUDDY_'
    reply = ec.call(C['EC_OP_STAT_REQ'], [tag(C['EC_TAG_KAD_BUDDY'])])[1]
    names = {code: name[len(prefix):] for name, code in C.items() if name.startswith(prefix)}
    return {names[code]: value for code, (value, _) in reply[C['EC_TAG_KAD_BUDDY']][1].items()}

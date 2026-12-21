#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT-T punch goes obfuscated whenever the daemon can key it, and never plain under "require".

A fake ed2k-server, obfuscated as "require" needs, gives the daemon a LowID and the hole punch
(0x20000), reporting its own address as its IP, then sends it an OP_LOWID_HOLEPUNCH_INFO (0x61)
naming a scripted peer. The daemon punches the peer (OP_HOLEPUNCH, 0xA1). The peer decodes each
datagram with its own user hash and the daemon's address, the key IP a correct sender uses. Five
cases, by the crypt options the 0x61 gives the peer, by whether the daemon requires obfuscation,
and by the IP the server reports:

- peer supports, daemon supports: every punch is obfuscated.
- peer does not: the punches are plain.
- peer does not, daemon requires: no punch leaves, and the daemon logs why.
- peer supports, daemon requires: every punch is obfuscated.
- peer supports, and the server reports the daemon's IP as one ending in .0, as from behind a NAT:
  every punch is obfuscated, keyed with that IP. Its ed2k ID would be a LowID, but it is an address.

A peer that supports obfuscation then punches back, obfuscated and keyed with the daemon's hash.
The daemon must read it as a punch and dial back, obfuscated: that checks Ed2kObfuscation against
the daemon itself.

The server takes no wake keepalive, so the daemon can obfuscate no OP_NATT_KEEPALIVE (0x9F) to it:
the one it sends at login reaches the server's TCP port + 4 plain, or under "require" not at all.

With uTP built (a third argument, utp), a peer that does not obfuscate then opens a uTP stream to
the daemon in the clear and sends a plain OP_HELLO. The daemon answers it, but under "require"
refuses the stream at that hello, as it refuses a plain TCP connection.
"""
import contextlib
import os
from pathlib import Path
import struct
import sys
import tempfile
import time

from DaemonRunner import retry_port_collisions
from Ed2kObfuscation import encode
from Ed2kServer import OP_LOWID_HOLEPUNCH_INFO
from Ed2kWire import OP_HELLOANSWER, hello
from HostAddresses import private_address
from NatTObfuscatedRig import (LOWID, PUNCH, ObfuscatedPunchServer, Peer, log_in, wait_log,
                               write_server_met)
from NatTRig import OP_EDONKEYPROT, Node, PunchServer
from UtpWire import ST_DATA, ST_FIN, ST_RESET, ST_STATE, ack_of, framed, parse, utp_packet, utp_syn

CRYPT_SUPPORTED = 0x01
# Not this host's address, so the peer decodes as one behind the daemon's NAT does.
DOT_ZERO_IP = '10.255.138.0'
OP_HELLO = 0x01
# How long the daemon gets to answer each step of the plain uTP stream.
STREAM_WAIT_S = 3.0
# The punch schedule's first half second, every 100 ms, and some of its steps after.
COLLECT_S = 3.0
# kDialBackDelayMs, and some margin.
DIAL_BACK_S = 8.0
CASES = {
    'supported': {'peer_crypt': CRYPT_SUPPORTED, 'require': False, 'punches': 'obfuscated'},
    'unsupported': {'peer_crypt': 0, 'require': False, 'punches': 'plain'},
    'unsupported_required': {'peer_crypt': 0, 'require': True, 'punches': None},
    'supported_required': {'peer_crypt': CRYPT_SUPPORTED, 'require': True, 'punches': 'obfuscated'},
    'supported_dot_zero': {'peer_crypt': CRYPT_SUPPORTED, 'require': False, 'punches': 'obfuscated',
                           'reported_ip': DOT_ZERO_IP},
}


def wait_utp(peer, start, connection, seconds):
    """The daemon's uTP packets on this connection after received[start:], as soon as one comes."""
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        packets = [p for p in (parse(payload) for _form, payload in peer.received[start:] if payload)
                   if p and p[1] == connection]
        if packets:
            return packets
        time.sleep(0.1)
    return []


def plain_stream(peer, address, udp_port):
    """Opens a uTP stream to the daemon in the clear and sends a plain OP_HELLO: what came back."""
    connection = int.from_bytes(os.urandom(2), 'big') & 0x7FFF
    start = len(peer.received)
    peer.sock.sendto(framed(utp_syn(connection)), (address, udp_port))
    syn_ack = [p for p in wait_utp(peer, start, connection, STREAM_WAIT_S) if p[0] == ST_STATE]
    if not syn_ack:
        return 'no SYN-ACK'
    body = hello(b'peer', peer.ip, peer.tcp_port, user_hash=peer.hash)
    frame = struct.pack('<BIB', OP_EDONKEYPROT, len(body) + 1, OP_HELLO) + body
    start = len(peer.received)
    peer.sock.sendto(framed(utp_packet(ST_DATA, connection + 1, 2, ack_of(syn_ack[0][2]), frame)),
                     (address, udp_port))
    deadline = time.monotonic() + STREAM_WAIT_S
    while time.monotonic() < deadline:
        for kind, _connection, _seq, _ack, payload in wait_utp(peer, start, connection, 0.2):
            if kind in (ST_FIN, ST_RESET):
                return 'closed'
            if kind == ST_DATA and payload[:1] == bytes([OP_EDONKEYPROT]) \
                    and payload[5:6] == bytes([OP_HELLOANSWER]):
                return 'answered'
    return 'no answer'


def drive(binary, address, case, utp):
    setup = CASES[case]
    sections = {'Obfuscation': {'IsClientCryptLayerRequired': int(setup['require'])}}
    with tempfile.TemporaryDirectory(prefix='amule-natt-obfuscation-') as directory, \
            contextlib.ExitStack() as stack:
        node = Node(Path(directory) / 'a', address, 1001, 'utp', 0, sections)
        server = ObfuscatedPunchServer(address, {node.ports[1]: LOWID}, setup.get('reported_ip'))
        stack.callback(server.close)
        write_server_met(node.root, address, server.port)
        peer = Peer(address, setup['peer_crypt'], setup.get('reported_ip'))
        stack.callback(peer.close)
        session = log_in(binary, node, server, stack)
        time.sleep(1.0)
        session.send(OP_LOWID_HOLEPUNCH_INFO, PunchServer.info(peer, session))
        time.sleep(COLLECT_S)
        punches = peer.punches()
        result = {'case': case, 'punches': punches, 'forms': sorted(set(punches))}
        if setup['punches'] is None:
            # The 0x61 was read, and its schedule refused.
            result['refused'] = f'No punches to {address}:{peer.udp_port}' in node.log()
        result['plain_keepalives'] = len(server.plain_keepalives)
        if utp and not setup['peer_crypt']:
            result['stream'] = plain_stream(peer, address, node.ports[2])
        if setup['peer_crypt']:
            # Keyed with our address, which the daemon reads as the source.
            sent = len(peer.received)
            peer.sock.sendto(encode(PUNCH, session.hash, address), (address, node.ports[2]))
            # The daemon is the 0x61's target, so it dials back only if no stream follows.
            result['answered'] = wait_log(node, f'NAT-T dial to {address}:{peer.udp_port}', DIAL_BACK_S)
            time.sleep(1.0)
            result['dial'] = sorted({(form, payload[:2].hex() if payload else None)
                                     for form, payload in peer.received[sent:] if payload != PUNCH})
        if not check(setup, result):
            print(result, file=sys.stderr)
            print(node.log()[-6000:], file=sys.stderr)
            return False
        return True


def check(setup, result):
    # The login's 0x9F: plain, or under "require" none at all.
    if (result['plain_keepalives'] > 0) == setup['require']:
        return False
    if 'stream' in result and result['stream'] != ('closed' if setup['require'] else 'answered'):
        return False
    if setup['punches'] is None:
        return not result['punches'] and result['refused']
    if result['forms'] != [setup['punches']]:
        return False
    if 'answered' not in result:
        return True
    return result['answered'] and result['dial'] and all(form == 'obfuscated' for form, _ in result['dial'])


def run(binary, case, utp=False):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the daemon and its peer')
        sys.exit(77)
    ok = retry_port_collisions(lambda: drive(binary, address, case, utp))
    print(('PASS' if ok else 'FAIL') + f': {case}')
    return ok


if __name__ == '__main__':
    if len(sys.argv) not in (3, 4) or sys.argv[2] not in CASES or sys.argv[3:] not in ([], ['utp']):
        print(f'usage: {sys.argv[0]} <amuled> {{{"|".join(CASES)}}} [utp]', file=sys.stderr)
        sys.exit(2)
    sys.exit(0 if run(sys.argv[1], sys.argv[2], sys.argv[3:] == ['utp']) else 1)

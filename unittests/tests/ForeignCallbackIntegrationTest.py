#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A LowID downloads from a LowID source on another server, through that server's NAT callback.

Daemon a logs in to one fake server, daemon b to a second one, which a has in its list. The second
server announces the cross-server NAT callback (SRV_UDPFLG_FOREIGN_NAT_CALLBACK) and the wake
(SRV_TCPFLG_PUNCH_WAKE), and gives a its UDP key. a downloads b's file:

1. a's global source request gets b's LowID from b's server (OP_GLOBFOUNDSOURCES).
2. a asks that server for b with an OP_NAT_CALLBACKREQUEST whose requester ID is 0.
3. The server wakes b with an OP_NAT_CALLBACKREQUESTED that names a's endpoint, requester ID 0, and
   answers a with an OP_NAT_CALLBACKREQUESTED_UDP that names b's endpoint, crypt options and hash.
4. b punches a and waits. a punches b and dials it over the transport named after the daemon: utp or
   quic.

The file must arrive. a must report the foreign NAT callback and b the answered one, over that
transport.

With _moved_port after the transport, the server names a port of b where nothing answers, as when b's NAT
maps a port per destination. b's punches then come from another port, and a must dial that one.

With _ipv6 after the transport, both daemons take ::1 as their IPv6 (AMULE_TEST_LOOPBACK_IPV6), and the
IPv4 endpoints that the server names in step 3 are ones where nothing answers. The server describes its
IPv6 and the cross-server callback over it (ST_IPV6 and ST_NATT_IPV6 in OP_SERVER_DESC_RES), so a:

5. asks its IPv6 for the UDP key of a's /64, with an obfuscated status request,
6. sends the same OP_NAT_CALLBACKREQUEST there once the IPv4 dial brought no stream.

The server wakes b with a 54-byte OP_LOWID_HOLEPUNCH_INFO that names a's IPv6 endpoint alone, and
answers a with b's. The routes are then the same ones, over IPv6.

With _ipv6_known, a starts with that server in its server.met, pinged just now, as after a restart. It
has the UDP key for IPv4, but no status round, and so no description, comes for hours: a must ask for
the description itself.
"""
import contextlib
from pathlib import Path
import socket
import struct
import sys
import tempfile
import threading
import time

from DaemonConfig import daemon_env
from DaemonRunner import PortCollision, retry_port_collisions, running_daemon, wait_for
from ECClient import C, string, tag
from Ed2kObfuscation import decode_from_client, encode_to_client
from Ed2kServer import (OP_GETSOURCES, OP_GETSOURCES_OBFU, OP_LOWID_HOLEPUNCH_INFO,
                        SRV_TCPFLG_LOWID_HOLEPUNCH, SRV_UDPFLG_UDPOBFUSCATION, ST_UDPFLAGS)
from HostAddresses import DEAD_PORT, private_address
from NatTRig import (LOWIDS, OBFUSCATED_PORT_OFFSET, OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST,
                     OP_NAT_CALLBACKREQUESTED, OP_NAT_CALLBACKREQUESTED_UDP, SERVER_UDP_KEY,
                     TRANSPORTS, NatCallbackServer, Node, PunchServer, log_in, number, print_failure)
from SharedFiles import wait_shared

OP_GLOBGETSOURCES2, OP_GLOBGETSOURCES, OP_GLOBFOUNDSOURCES = 0x94, 0x9A, 0x9B
SRV_TCPFLG_PUNCH_WAKE = 0x100000
SRV_UDPFLG_FOREIGN_NAT_CALLBACK = 0x100000
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
FOREIGN_NAT_CALLBACK, ANSWERED_NAT_CALLBACK = 6, 12
IPV6_ROUTE = 0x40
EC_TAGTYPE_IPV4 = 8
OP_SERVER_DESC_REQ, OP_SERVER_DESC_RES = 0xA2, 0xA3
TAGTYPE_HASH16, TAGTYPE_UINT32, TAGTYPE_UINT8 = 0x01, 0x03, 0x09
ST_LASTPING, ST_UDPKEY, ST_UDPKEYIP, ST_UDPPORTOBFUSCATION = 0x90, 0x95, 0x96, 0x98
ST_NATT_IPV6, ST_IPV6 = 0xA7, 0xAE
# ST_NATT_IPV6: the proof 0x9F, the obfuscated listeners and the cross-server callback over IPv6.
NATT_IPV6 = 0x01 | 0x02 | 0x04
# Only the IPv6 status answer carries these.
IPV6_PORT_OFFSET, IPV6_KEY = 14, 0x64C0FFEE
LOOPBACK6 = socket.inet_pton(socket.AF_INET6, '::1')
# The peer ID of a wake for a requester on another server.
FOREIGN_WAKE = 0xFFFFFFFF
CASES = [transport + suffix for transport in TRANSPORTS
         for suffix in ('', '_moved_port', '_ipv6', '_ipv6_known')]


class HomeServer(PunchServer):
    """a's server: knows no source."""

    ID_FLAGS = 0

    def handle(self, session, opcode, body):
        if opcode not in (OP_GETSOURCES, OP_GETSOURCES_OBFU):
            super().handle(session, opcode, body)


class ForeignServer(NatCallbackServer):
    """b's server: lists b for every file, and runs the cross-server NAT callback for it."""

    ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_PUNCH_WAKE
    UDP_FLAGS = SRV_UDPFLG_UDPOBFUSCATION | SRV_UDPFLG_FOREIGN_NAT_CALLBACK

    def __init__(self, address, lowids):
        self.asked = []
        super().__init__(address, lowids, 'tcp')

    def received(self, form, payload, sender):
        opcode, body = payload[1], payload[2:]
        if payload[0] != OP_EDONKEYPROT:
            return
        if opcode in (OP_GLOBGETSOURCES, OP_GLOBGETSOURCES2) and len(body) >= 16:
            with self.lock:
                source = next(iter(self.sessions.values()))
            answer = (bytes([OP_EDONKEYPROT, OP_GLOBFOUNDSOURCES]) + body[:16] + b'\x01'
                      + struct.pack('<IH', source.lowid, source.tcp_port))
            if form == 'obfuscated':
                self.obfuscated.sendto(encode_to_client(answer, SERVER_UDP_KEY), sender)
            else:
                self.status.sendto(answer, sender)
        elif opcode == OP_NAT_CALLBACKREQUEST and form == 'obfuscated' and len(body) >= 9:
            self.wake(*struct.unpack_from('<IIB', body), body[9:25], sender)

    def wake(self, target_id, requester_id, crypt, requester_hash, sender, requester_port=None,
             target_port=None):
        self.asked.append((target_id, requester_id))
        target = self.sessions.get(target_id)
        if requester_id != 0 or target is None:
            return
        target.send(OP_NAT_CALLBACKREQUESTED, socket.inet_aton(sender[0]) + struct.pack(
            '<HIB', requester_port or sender[1], 0, crypt) + requester_hash)
        answer = (bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUESTED_UDP])
                  + socket.inet_aton(target.ip)
                  + struct.pack('<HIB', target_port or target.udp_port, target_id, target.crypt)
                  + target.hash)
        self.obfuscated.sendto(encode_to_client(answer, SERVER_UDP_KEY), sender)


class MovedPortServer(ForeignServer):
    """Names a dead UDP port of b to a."""

    def wake(self, target_id, requester_id, crypt, requester_hash, sender):
        super().wake(target_id, requester_id, crypt, requester_hash, sender, target_port=DEAD_PORT)


class ForeignIPv6Server(ForeignServer):
    """Names dead IPv4 endpoints, and runs the callback over its IPv6, ::1."""

    ID_FLAGS = ForeignServer.ID_FLAGS | SRV_TCPFLG_LOWID_HOLEPUNCH

    def __init__(self, address, lowids):
        self.asked6 = []
        self.key_requests = 0
        self.status_senders = []
        super().__init__(address, lowids)
        self.sockets6 = {}
        try:
            for offset in (OBFUSCATED_PORT_OFFSET, IPV6_PORT_OFFSET):
                self.sockets6[offset] = self.bind_udp('::1', self.port + offset)
        except PortCollision:
            self.close()
            raise
        for offset, sock in self.sockets6.items():
            threading.Thread(target=self.serve_ipv6, args=(offset, sock), daemon=True).start()

    def answer_status(self, sock, answer, sender):
        self.status_senders.append(sender[1])
        super().answer_status(sock, answer, sender)

    def received(self, form, payload, sender):
        if payload[:2] == bytes([OP_EDONKEYPROT, OP_SERVER_DESC_REQ]):
            answer = (bytes([OP_EDONKEYPROT, OP_SERVER_DESC_RES]) + payload[2:6] + struct.pack('<I', 2)
                      + struct.pack('<BHB', TAGTYPE_HASH16, 1, ST_IPV6) + LOOPBACK6
                      + struct.pack('<BHBB', TAGTYPE_UINT8, 1, ST_NATT_IPV6, NATT_IPV6))
            self.obfuscated.sendto(encode_to_client(answer, SERVER_UDP_KEY), sender)
        else:
            super().received(form, payload, sender)

    def wake(self, target_id, requester_id, crypt, requester_hash, sender):
        # Neither side's punches reach the other, so the IPv4 dial brings no stream.
        super().wake(target_id, requester_id, crypt, requester_hash, sender, DEAD_PORT, DEAD_PORT)

    def serve_ipv6(self, offset, sock):
        while True:
            try:
                datagram, sender = sock.recvfrom(65536)
            except OSError:
                return
            if offset == OBFUSCATED_PORT_OFFSET:
                self.key_requests += 1
                challenge = struct.unpack_from('<I', datagram)[0]
                answer = self.status_answer(challenge, port_offset=IPV6_PORT_OFFSET, key=IPV6_KEY)
                sock.sendto(encode_to_client(answer, challenge), sender)
                continue
            payload = decode_from_client(datagram, IPV6_KEY)
            if payload is not None and payload[:2] == bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUEST]):
                self.wake6(sock, payload[2:], sender)

    def wake6(self, sock, body, sender):
        target_id, requester_id, crypt = struct.unpack_from('<IIB', body)
        self.asked6.append((target_id, requester_id, len(body)))
        target = self.sessions[target_id]
        # No IPv4 endpoint; role 1; no endpoint of the target's own; the requester's IPv6 one.
        target.send(OP_LOWID_HOLEPUNCH_INFO, bytes(8) + body[9:25] + b'\x01'
                    + struct.pack('<IB', FOREIGN_WAKE, crypt) + bytes(6)
                    + LOOPBACK6 + struct.pack('<H', sender[1]))
        answer = (bytes([OP_EDONKEYPROT, OP_NAT_CALLBACKREQUESTED_UDP]) + bytes(6)
                  + struct.pack('<IB', target_id, target.crypt) + target.hash
                  + LOOPBACK6 + struct.pack('<H', target.udp_port))
        sock.sendto(encode_to_client(answer, IPV6_KEY), sender)

    def close(self):
        super().close()
        for sock in self.sockets6.values():
            sock.close()


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = [fields for fields in node.peer_clients(other)
             if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def write_known_server(root, address, server):
    """The server in root's server.met, as a daemon at that address saves it after a status answer."""
    ip = socket.inet_aton(address)
    values = {ST_UDPFLAGS: server.UDP_FLAGS, ST_UDPKEY: SERVER_UDP_KEY,
              ST_UDPKEYIP: int.from_bytes(ip, 'little'), ST_LASTPING: int(time.time()),
              ST_UDPPORTOBFUSCATION: server.port + OBFUSCATED_PORT_OFFSET}
    tags = b''.join(struct.pack('<BHBI', TAGTYPE_UINT32, 1, name, value) for name, value in values.items())
    (root / 'server.met').write_bytes(
        b'\xe0' + struct.pack('<I', 1) + ip + struct.pack('<HI', server.port, len(values)) + tags)


def log_in_to(binary, node, server, address, stack, env):
    """log_in() for a daemon that lists another server too, which it must not connect to."""
    node.proc, node.ec = stack.enter_context(running_daemon(
        binary, node.root, node.ports, env=daemon_env(node.root, **(env or {}))))
    node.hashes = wait_shared(node.proc, node.ec, [name for name, _ in node.files], 60)
    assert node.ec.call(C['EC_OP_SERVER_ADD'], [
        string(C['EC_TAG_SERVER_ADDRESS'], f'{address}:{server.port}')])[0] == C['EC_OP_NOOP']
    this = tag(C['EC_TAG_SERVER'], socket.inet_aton(address) + struct.pack('!H', server.port), EC_TAGTYPE_IPV4)
    assert node.ec.call(C['EC_OP_SERVER_CONNECT'], [this])[0] == C['EC_OP_NOOP']
    assert server.wait_logins(30), 'the daemon did not log in'
    node.user_hash = server.sessions[server.lowids[node.ports[1]]].hash


def run(binary, case, timeout=150):
    transport, _, variant = case.partition('_')
    over_ipv6, known = variant.startswith('ipv6'), variant == 'ipv6_known'
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {}
    with tempfile.TemporaryDirectory(prefix='amule-foreign-callback-') as directory, \
            contextlib.ExitStack() as stack:
        # Without an address the daemons bind to both families.
        a, b = nodes = [Node(Path(directory) / name, '' if over_ipv6 else address, 300_007, transport, 0,
                             **({'AdvertiseIPv6Mode': 2, 'Autoconnect': 0} if over_ipv6 else {}))
                        for name in ('a', 'b')]
        env = {'AMULE_TEST_LOOPBACK_IPV6': '1'} if over_ipv6 else None
        home = HomeServer(address, {a.ports[1]: LOWIDS[0]})
        stack.callback(home.close)
        kind = {'': ForeignServer, 'moved_port': MovedPortServer}.get(variant, ForeignIPv6Server)
        foreign = kind(address, {b.ports[1]: LOWIDS[1]})
        stack.callback(foreign.close)
        try:
            log_in(binary, [b], foreign, address, stack, env)
            if known:
                write_known_server(a.root, address, foreign)
                log_in_to(binary, a, home, address, stack, env)
            else:
                log_in(binary, [a], home, address, stack, env)
            # The hole punch request that would name b's UDP port never comes.
            foreign.sessions[LOWIDS[1]].udp_port = b.ports[2]
            if not known:
                assert a.ec.call(C['EC_OP_SERVER_ADD'], [string(
                    C['EC_TAG_SERVER_ADDRESS'], f'{address}:{foreign.port}')])[0] == C['EC_OP_NOOP']
            a.download(b)
            wait_for(a.proc, "a to receive b's file", lambda: a.received(b), timeout)
            result['asked'] = foreign.asked
            assert (LOWIDS[1], 0) in foreign.asked, result
            if over_ipv6:
                result['asked6'], result['key_requests'] = foreign.asked6, foreign.key_requests
                # One request with a's hash, and one for the key.
                assert foreign.asked6 == [(LOWIDS[1], 0, 25)], result
                assert foreign.key_requests == 1, result
                # A daemon's server UDP port is its TCP port + 3; b asks its own server too.
                asked_status = a.ports[1] + 3 in foreign.status_senders
                assert asked_status != known, (asked_status, result)
            for node, other, route in ((a, b, FOREIGN_NAT_CALLBACK), (b, a, ANSWERED_NAT_CALLBACK)):
                expected = route | TRANSPORTS[transport] << 4 | (IPV6_ROUTE if over_ipv6 else 0)
                wait_for(node.proc, lambda n=node, o=other, e=expected: (
                    f'{n.root.name} to report route {e:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other, e=expected: route_of(n, o) == e, 20)
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


if __name__ == '__main__':
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print('PASS: the other server woke the source, the downloader dialled it, and the file arrived')

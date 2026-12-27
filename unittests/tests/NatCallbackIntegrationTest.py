#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""A NAT callback our server forwards makes its target dial the requester (DialNatCallbackPeer()).

Two LowID daemons log in to a fake ed2k-server that runs the NAT callback (TCP flag 0x1000 in a
24-byte OP_IDCHANGE) but not the hole punch, and lists each as the other's source. It answers the
status request, plain or obfuscated, with a UDP key and an obfuscation UDP port. Daemon a downloads
b's file, so it sends the server an obfuscated OP_NAT_CALLBACKREQUEST (0xA6) for b. The server
forwards it to b with a's endpoint as it saw it, and the requester's crypt options and user hash:

- tcp: as OP_NAT_CALLBACKREQUESTED (0x37) on b's server connection.
- udp: as OP_NAT_CALLBACKREQUESTED_UDP (0xA7), obfuscated with the server's UDP key.

b dials a over its preferred transport, QUIC, and sends its own 0xA6 back, which the server forwards
to a: the reverse callback. a takes b's dial, as one its own request invited, and the file arrives.
More cases, forwarded as in tcp:

- after_punch: the server also runs the hole punch, and refuses a's OP_LOWID_HOLEPUNCH_REQUEST. a
  goes on to the NAT callback.
- quic_to_utp: a UDP relay between the daemons drops QUIC, so b's dial goes on over uTP.
- utp_to_quic: b prefers uTP, and the relay drops uTP. b's dial goes on over QUIC once libutp gives
  up on its SYN, after about 21 s: a answers no CAPS from b, whose reverse callback it never got.

- require_quic, require_utp: both daemons require obfuscation, and dial over that transport.
- late_status: the server answers none of a's obfuscated status requests, only the plain one 20 s
  later. That first answer brings its flags and its UDP key, long after a found b. a must still ask.
- late_target_key: b gets the server's UDP key only after the forward, as just after a login. Its
  reverse callback must wait for the key.
- lost_target_key: b's server.met lists the server as asked for its status just now, without a UDP
  key, as after a lost answer. b must ask for the status again, since its reverse callback needs the
  key.
- unanswered_target_ping: b's first obfuscated status request gets no answer, and the plain one 20 s
  later no key, as a Lugdunum server answers it. b must send another obfuscated one while the
  rendezvous of the forward still runs, 60 s, not 20 minutes later.
- new_target_ip: b has the key, then reconnects with a new public IP, for which the key is void. With
  the forward it must ask for the status again soon, not 20 minutes after its last request.
- new_target_ip_twice: as new_target_ip, but that request gets no answer, and b reconnects with
  another IP while it waits for one. b must still send the plain request that follows after 20 s.

In the last five, the server forwards only a's first request, since another one would remind b. A
relay drops every NAT-T frame, so b's dial does not end the wait.

With the relay the server does not forward the reverse callback, so only b dials.

In the other cases a must report the NAT callback and b the answered one, over the transport that
brought the stream. a's download starts once each daemon whose key is not late has the server's UDP
key. With a late key b's reverse callback comes late too, and until then a does not expect b and
answers no CAPS.
"""
import contextlib
from pathlib import Path
import struct
import sys
import tempfile
import threading
import time

from DaemonRunner import retry_port_collisions, wait_for
from ECClient import C
from Ed2kServer import (OP_LOWID_HOLEPUNCH_FAIL, OP_LOWID_HOLEPUNCH_REQUEST,
                        SRV_TCPFLG_LOWID_HOLEPUNCH)
from HostAddresses import private_address
from NatTObfuscatedRig import ObfuscatedLogin, write_server_met
from NatTRig import (CAPS, LOWIDS, OBFUSCATED_PORT_OFFSET, QUIC, TRANSPORTS, UTP, NatCallbackServer,
                     Node, Relay, log_in, number, print_failure)

# The delivery of the forward, b's transports in the order it dials them, the NAT-T frames the relay
# drops, None without a relay, and whether the server refuses a hole punch first.
CASES = {
    'tcp': ('tcp', ['quic'], None, False),
    'udp': ('udp', ['quic'], None, False),
    'after_punch': ('tcp', ['quic'], None, True),
    'quic_to_utp': ('tcp', ['quic', 'utp'], {QUIC}, False),
    'utp_to_quic': ('tcp', ['utp', 'quic'], {UTP}, False),
    'require_quic': ('tcp', ['quic'], None, False),
    'require_utp': ('tcp', ['utp'], None, False),
    'late_status': ('tcp', ['quic'], None, False),
    'late_target_key': ('tcp', ['quic'], {UTP, QUIC, CAPS}, False),
    'lost_target_key': ('tcp', ['quic'], {UTP, QUIC, CAPS}, False),
    'unanswered_target_ping': ('tcp', ['quic'], {UTP, QUIC, CAPS}, False),
    'new_target_ip': ('tcp', ['quic'], {UTP, QUIC, CAPS}, False),
    'new_target_ip_twice': ('tcp', ['quic'], {UTP, QUIC, CAPS}, False),
}
TARGET_KEY_CASES = ('late_target_key', 'lost_target_key', 'unanswered_target_ping', 'new_target_ip',
                    'new_target_ip_twice')
# In TEST-NET-3.
NEW_IPS = ('203.0.113.21', '203.0.113.22')
# aMule asks a server for its status from its TCP port + 3.
SERVER_UDP_OFFSET = 3
# From the forward to b's key in late_target_key, so b's first try finds none.
KEY_DELAY_S = 1
REQUIRE = {'Obfuscation': {'IsClientCryptLayerRequired': 1}}
# EC_TAG_CLIENT_CONNECTION_ROUTE: EConnectionRoute in the low nibble, the transport in bits 4-5.
NAT_CALLBACK, ANSWERED_NAT_CALLBACK = 8, 12
REFUSED = 1  # A reason of OP_LOWID_HOLEPUNCH_FAIL; aMule goes on after any.


class CallbackServer(NatCallbackServer):
    """With relay, forwards only a's requests and names the relay in them. With punch, offers the
    hole punch and refuses it. The daemon that asks for the status from late_port gets no answer to an
    obfuscated request, or with after_forward each answer KEY_DELAY_S after the first forward. The one
    on keyless_port gets none until its plain request, whose answer has no key. With once, forwards
    only the first request."""

    def __init__(self, address, lowids, delivery, relay, punch):
        self.relay = relay
        self.late_port = self.keyless_port = None
        self.keyless_answer = threading.Event()
        self.unanswered = threading.Event()
        # The public IP that OP_IDCHANGE reports, by LowID, when it is not the session's.
        self.public_ips = {}
        self.after_forward = False
        self.once = False
        self.forwarded = threading.Event()
        # The ports that sent OP_SERVER_DESC_REQ (0xA2) with the server's UDP key, which a daemon does
        # as soon as it stores the key, or that got the key on keyless_port, and those that had by the
        # first forward.
        self.keyed = set()
        self.keyed_before = None
        # Every callback request, (requester, target).
        self.asked = []
        self.refused = []
        if punch:
            self.ID_FLAGS = NatCallbackServer.ID_FLAGS | SRV_TCPFLG_LOWID_HOLEPUNCH
        super().__init__(address, lowids, delivery)

    def handle(self, session, opcode, body):
        if opcode == OP_LOWID_HOLEPUNCH_REQUEST:
            target = struct.unpack('<I', body[:4])[0]
            self.refused.append((session.lowid, target))
            session.send(OP_LOWID_HOLEPUNCH_FAIL, struct.pack('<IB', target, REFUSED))
        else:
            super().handle(session, opcode, body)

    def answer_status(self, sock, answer, sender):
        if sender[1] == self.keyless_port:
            if sock is self.status:
                answer = self.status_answer(struct.unpack_from('<I', answer, 2)[0], key=0)
                self.keyless_answer.set()
            elif self.keyless_answer.is_set():
                self.keyed.add(sender[1])
            else:
                self.unanswered.set()
                return
        if sender[1] == self.late_port and (self.after_forward or sock is not self.status):
            if self.after_forward:
                threading.Thread(target=self.answer_late, args=(sock, answer, sender), daemon=True).start()
            return
        super().answer_status(sock, answer, sender)

    def reported_ip(self, session):
        return self.public_ips.get(session.lowid) or super().reported_ip(session)

    def received(self, form, payload, sender):
        if form == 'obfuscated':
            self.keyed.add(sender[1])
        super().received(form, payload, sender)

    def answer_late(self, sock, answer, sender):
        self.forwarded.wait()
        time.sleep(KEY_DELAY_S)
        with contextlib.suppress(OSError):
            super().answer_status(sock, answer, sender)

    def forward(self, target_id, requester_id, sender):
        self.asked.append((requester_id, target_id))
        if self.keyed_before is None:
            self.keyed_before = set(self.keyed)
        elif self.once:
            return
        self.forwarded.set()
        if self.relay is not None:
            if requester_id != LOWIDS[0]:
                return
            sender = (sender[0], self.relay.port_for('b'))
        super().forward(target_id, requester_id, sender)


class ObfuscatedCallbackServer(ObfuscatedLogin, CallbackServer):
    """Takes the obfuscated logins that "require obfuscation" sends."""


def route_of(node, other):
    """node's route to other, if it lists one connected client for it."""
    found = [fields for fields in node.peer_clients(other)
             if number(fields, 'EC_TAG_CLIENT_CONNECTED') == 1]
    return number(found[0], 'EC_TAG_CLIENT_CONNECTION_ROUTE') if len(found) == 1 else None


def reconnect(server, node, lowid, ip):
    """Makes node log in again, and the server report ip as its public one."""
    server.public_ips[lowid] = ip
    logins = server.logins
    for opcode in ('EC_OP_SERVER_DISCONNECT', 'EC_OP_SERVER_CONNECT'):
        assert node.ec.call(C[opcode])[0] == C['EC_OP_NOOP'], opcode
    assert server.wait_login(30, logins + 1), 'no second login'


def lines_with(node, text):
    return [line for line in node.log().splitlines() if text in line]


def run(binary, case, timeout=120):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    delivery, transports, drop, punch = CASES[case]
    require = case.startswith('require')
    target_key = case in TARGET_KEY_CASES
    # The daemons that log in obfuscated find the server in their server.met.
    server_met = require or case == 'lost_target_key'
    result = {'case': case}
    with tempfile.TemporaryDirectory(prefix='amule-nat-callback-') as directory, \
            contextlib.ExitStack() as stack:
        a, b = nodes = [Node(Path(directory) / name, address, 300_007, transports[0], 0,
                             REQUIRE if require else None) for name in ('a', 'b')]
        relay = None
        if drop:
            relay = Relay(address, drop, clear_utp=False)
            stack.callback(relay.close)
            relay.start({'a': (address, a.ports[2]), 'b': (address, b.ports[2])})
        lowids = dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True))
        server = (ObfuscatedCallbackServer if server_met else CallbackServer)(
            address, lowids, delivery, relay, punch)
        late = {'late_status': a, 'late_target_key': b, 'lost_target_key': b,
                'unanswered_target_ping': b}.get(case)
        if case.startswith('late'):
            server.late_port = late.ports[1] + SERVER_UDP_OFFSET
            server.after_forward = case == 'late_target_key'
        elif case == 'unanswered_target_ping':
            server.keyless_port = late.ports[1] + SERVER_UDP_OFFSET
        server.once = target_key
        stack.callback(server.close)
        a_id, b_id = LOWIDS
        try:
            if server_met:
                for node in nodes:
                    write_server_met(node.root, address, server.port,
                                     server.port + OBFUSCATED_PORT_OFFSET,
                                     int(time.time()) if case == 'lost_target_key' and node is b else 0)
            log_in(binary, nodes, server, address, stack, connect=not server_met)
            if relay is not None:
                relay.hashes = {'a': a.user_hash, 'b': b.user_hash}
            for node in nodes:
                if node is not late:
                    wait_for(node.proc, f'{node.root.name} to get the server\'s UDP key', lambda n=node: (
                        n.ports[1] + SERVER_UDP_OFFSET in server.keyed), 60)
            if case == 'unanswered_target_ping':
                wait_for(b.proc, 'b to ask for the status without obfuscation',
                         server.keyless_answer.is_set, 60)
            if case.startswith('new_target_ip'):
                reconnect(server, b, b_id, NEW_IPS[0])
                # From now on, answers only a plain request, or with new_target_ip each one.
                b_port = b.ports[1] + SERVER_UDP_OFFSET
                server.keyed.discard(b_port)
                if case == 'new_target_ip':
                    server.keyless_answer.set()
                server.keyless_port = b_port
            a.download(b)
            if case == 'new_target_ip_twice':
                wait_for(b.proc, 'b to ask for the status', server.unanswered.is_set, 40)
                reconnect(server, b, b_id, NEW_IPS[1])
                wait_for(b.proc, 'b to ask for the status without obfuscation',
                         server.keyless_answer.is_set, 40)
                return result
            if target_key:
                wait_for(b.proc, 'b to ask for the reverse callback',
                         lambda: (b_id, a_id) in server.asked, 60 if server.keyless_port else 30)
                result.update(forwards=list(server.forwards), asked=list(server.asked))
                assert result['forwards'] == [(a_id, b_id)], result
                assert b.ports[1] + SERVER_UDP_OFFSET not in server.keyed_before, result
                return result
            wait_for(a.proc, 'a to receive b\'s file', lambda: a.received(b), timeout)
            opcode = 'OP_NAT_CALLBACKREQUESTED' + ('_UDP' if delivery == 'udp' else '')
            result.update(
                forwards=list(server.forwards),
                requested=lines_with(a, f'OP_NAT_CALLBACKREQUEST for source {b_id} '),
                forwarded=[line for line in lines_with(b, f'{opcode}: ')
                           if f'requester ID {a_id}' in line],
                dialled=lines_with(
                    b, f'NAT-T dial to {address}:{relay.port_for("b") if relay else a.ports[2]} '),
                refused=server.refused,
            )
            assert (a_id, b_id) in result['forwards'], result
            assert result['requested'] and result['forwarded'], result
            dials = [line.rsplit(' ', 1)[-1].lower() for line in result['dialled']]
            assert dials == transports, result
            assert ((a_id, b_id) in server.refused) == punch, result
            for node, other, route in ((a, b, NAT_CALLBACK), (b, a, ANSWERED_NAT_CALLBACK)):
                expected = route | TRANSPORTS[transports[-1]] << 4
                wait_for(node.proc, lambda n=node, o=other, e=expected: (
                    f'{n.root.name} to report route {e:#x}, not {route_of(n, o)}'),
                    lambda n=node, o=other, e=expected: route_of(n, o) == e, 20)
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    if sys.argv[2] == 'new_target_ip_twice':
        print('PASS: the target sent the plain status request that was due')
    elif sys.argv[2] in TARGET_KEY_CASES:
        print('PASS: the target asked for the reverse callback once it had the server\'s UDP key')
    else:
        print(f'PASS: {sys.argv[2]}: the target of the NAT callback dialled, and the file arrived')


if __name__ == '__main__':
    main()

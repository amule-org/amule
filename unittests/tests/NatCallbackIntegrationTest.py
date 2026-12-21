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
"""
import contextlib
from pathlib import Path
import sys
import tempfile

from DaemonRunner import retry_port_collisions, wait_for
from HostAddresses import private_address
from NatTRig import LOWIDS, NatCallbackServer, Node, log_in, print_failure

CASES = ('tcp', 'udp')


def lines_with(node, text):
    return [line for line in node.log().splitlines() if text in line]


def run(binary, delivery, timeout=120):
    address = private_address()
    if address is None:
        print('SKIP: no private non-loopback IPv4 for the two daemons')
        sys.exit(77)
    result = {'delivery': delivery}
    with tempfile.TemporaryDirectory(prefix='amule-nat-callback-') as directory, contextlib.ExitStack() as stack:
        a = Node(Path(directory) / 'a', address, 300_007, 'quic', 0)
        b = Node(Path(directory) / 'b', address, 300_007, 'quic', 0)
        nodes = [a, b]
        lowids = dict(zip((a.ports[1], b.ports[1]), LOWIDS, strict=True))
        server = NatCallbackServer(address, lowids, delivery)
        stack.callback(server.close)
        a_id, b_id = LOWIDS
        try:
            log_in(binary, nodes, server, address, stack)
            a.download(b)
            wait_for(a.proc, 'a to receive b\'s file', lambda: a.received(b), timeout)
            opcode = 'OP_NAT_CALLBACKREQUESTED' + ('_UDP' if delivery == 'udp' else '')
            result.update(
                forwards=list(server.forwards),
                requested=lines_with(a, f'OP_NAT_CALLBACKREQUEST for source {b_id} '),
                forwarded=[line for line in lines_with(b, f'{opcode}: ') if f'requester ID {a_id}' in line],
                dialled=lines_with(b, f'NAT-T dial to {address}:{a.ports[2]} '),
            )
            assert (a_id, b_id) in result['forwards'], result
            assert result['requested'] and result['forwarded'] and result['dialled'], result
        except BaseException:
            print_failure(result, nodes)
            raise
    return result


def main():
    if len(sys.argv) != 3 or sys.argv[2] not in CASES:
        sys.exit(f'usage: {sys.argv[0]} AMULED {"|".join(CASES)}')
    print(retry_port_collisions(run, sys.argv[1], sys.argv[2]))
    print(f'PASS: the {sys.argv[2]} NAT callback made its target dial the requester, and the file arrived')


if __name__ == '__main__':
    main()

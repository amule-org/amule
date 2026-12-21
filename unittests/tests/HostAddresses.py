# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""This host's own addresses, for fixtures that must not use loopback, and a UDP port where nothing
answers."""
import fcntl
import ipaddress
import socket
import struct

# The discard port: nothing answers, and a punch's port sweep starts at 1024.
DEAD_PORT = 9


def private_address():
    """A private, non-loopback IPv4 of this host. Kad never accepts a loopback contact."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.connect(('10.255.255.255', 1))  # no packet leaves the host
            address = probe.getsockname()[0]
        except OSError:
            return None
    octets = address.split('.')
    if octets[0] == '10' or (octets[0] == '192' and octets[1] == '168') or (
            octets[0] == '172' and 16 <= int(octets[1]) <= 31):
        return address
    return None


def local_peer():
    # Bind to an address owned by this machine; never send to external fixture IPs.
    try:
        addresses = socket.getaddrinfo(socket.gethostname(), None, socket.AF_INET, socket.SOCK_DGRAM)
    except OSError:
        return None
    for address in addresses:
        ip = address[4][0]
        octets = tuple(map(int, ip.split('.')))
        if octets[0] in (10, 127) or octets[:2] == (192, 168) or (octets[0] == 172 and 16 <= octets[1] <= 31):
            continue
        peer = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            peer.bind((ip, 0))
            return peer
        except OSError:
            peer.close()
    return None


def local_ipv4(*, private_only=False):
    # Discovered download sources reject 127/8 even with FilterLanIPs=0, so the fixture
    # binds to an address on this host instead; no external peer is used.
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        for _, interface in socket.if_nameindex():
            try:
                address = socket.inet_ntoa(fcntl.ioctl(
                    probe, 0x8915, struct.pack('256s', interface.encode()))[20:24])
            except OSError:
                continue
            if (not address.startswith('127.')
                    and (not private_only or ipaddress.ip_address(address).is_private)):
                return address
    if private_only:
        return None
    raise AssertionError('the download fixture requires a local non-loopback IPv4 address')

#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Port mapping results, late services and the autoconnect hold, checked against a fake gateway."""
import ipaddress
import os
import re
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from contextlib import suppress
from http.client import HTTPConnection
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlsplit

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, spawn_daemon, stop_daemon

SKIP = 77
OPT_IN = 'AMULE_TEST_UPNP_NO_REAL_GATEWAY'
ON_CI = 'GITHUB_ACTIONS' in os.environ
DISCOVERY_TIMEOUT = 15
# libupnp ignores answers once its search timer fires, 2 to 3 s after the search.
AFTER_SEARCH_TIMER = 3.5
# The control point stops holding callers back this long after the search.
AFTER_DISCOVERY_DEADLINE = 4.5
PENDING_POLLS = 20
ADD, DELETE = 'AddPortMapping', 'DeletePortMapping'
ADD_PINHOLE, UPDATE_PINHOLE, DELETE_PINHOLE = 'AddPinhole', 'UpdatePinhole', 'DeletePinhole'
PINHOLE_ACTIONS = [
    (ADD_PINHOLE, {'RemoteHost': 'RemoteHost', 'RemotePort': 'RemotePort',
                   'InternalClient': 'InternalClient', 'InternalPort': 'InternalPort',
                   'Protocol': 'Protocol', 'LeaseTime': 'LeaseTime'}),
    (UPDATE_PINHOLE, {'UniqueID': 'UniqueID', 'NewLeaseTime': 'LeaseTime'}),
    (DELETE_PINHOLE, {'UniqueID': 'UniqueID'}),
]
SSDP_GROUP = '239.255.255.250'
SSDP_GROUP6 = 'ff02::c'
SSDP_PORT = 1900
IGD = 'urn:schemas-upnp-org:device:InternetGatewayDevice:1'
SERVICE_TYPES = {
    'ip': 'urn:schemas-upnp-org:service:WANIPConnection:1',
    'ppp': 'urn:schemas-upnp-org:service:WANPPPConnection:1',
    'ipv6fw': 'urn:schemas-upnp-org:service:WANIPv6FirewallControl:1',
}
TCP_PORT, UDP_PORT = 59662, 59672
TCP, UDP = (str(TCP_PORT), 'TCP'), (str(UDP_PORT), 'UDP')
ADD_ARGS = {
    'NewRemoteHost': 'RemoteHost',
    'NewExternalPort': 'ExternalPort',
    'NewProtocol': 'PortMappingProtocol',
    'NewInternalPort': 'InternalPort',
    'NewInternalClient': 'InternalClient',
    'NewEnabled': 'PortMappingEnabled',
    'NewPortMappingDescription': 'PortMappingDescription',
    'NewLeaseDuration': 'PortMappingLeaseDuration',
}
DELETE_ARGS = {name: ADD_ARGS[name] for name in list(ADD_ARGS)[:3]}
ENVELOPE = ('<?xml version="1.0"?><s:Envelope xmlns:s="http://schemas.xmlsoap.org/soap/envelope/" '
            's:encodingStyle="http://schemas.xmlsoap.org/soap/encoding/"><s:Body>%s</s:Body>'
            '</s:Envelope>')
FAULT = ('<s:Fault><faultcode>s:Client</faultcode><faultstring>UPnPError</faultstring><detail>'
         '<UPnPError xmlns="urn:schemas-upnp-org:control-1-0"><errorCode>%d</errorCode>'
         '<errorDescription>rejected</errorDescription></UPnPError></detail></s:Fault>')
CONFLICT_IN_MAPPING_ENTRY, NO_SUCH_ENTRY, INVALID_ACTION = 718, 714, 401
ACTION_NOT_AUTHORIZED = 606
# How long the IPv4 announcement follows the IPv6 one.
ANNOUNCE_GAP = 1


class Skipped(Exception):
    """This machine or LAN cannot run the test."""


class NoIPv6(Exception):
    """This machine cannot run the IPv6 scenarios."""


class ScenarioFailed(Exception):
    pass


def skip_or_fail(reason):
    """A local LAN may not suit this test, but a skip on CI would hide a broken test."""
    if ON_CI:
        sys.exit(f'FAIL: {reason}')
    print(f'SKIP: {reason}')
    sys.exit(SKIP)


def membership(index):
    # The zero address is the required ip_mreq interface wildcard, not a listener bind.
    return struct.pack('4s4si', socket.inet_aton(SSDP_GROUP),
                       socket.inet_aton('0.0.0.0'), index)  # noqa: S104


def multicast(sock, data):
    for index, _ in socket.if_nameindex():
        with suppress(OSError):
            sock.setsockopt(socket.IPPROTO_IP, socket.IP_MULTICAST_IF, membership(index))
            sock.sendto(data, (SSDP_GROUP, SSDP_PORT))


def membership6(index):
    return struct.pack('16sI', socket.inet_pton(socket.AF_INET6, SSDP_GROUP6), index)


def multicast6(sock, data):
    for index, _ in socket.if_nameindex():
        try:
            sock.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_MULTICAST_IF, index)
            sock.sendto(data, (SSDP_GROUP6, SSDP_PORT, 0, index))
        except OSError:
            pass


class ThreadingHTTPServer6(ThreadingHTTPServer):
    address_family = socket.AF_INET6


class FakeGateway:
    """Answers SSDP, description, SCPD, eventing and SOAP. Reject sets hold (service, mapping).

    A silent gateway ignores searches and appears through announce(). A held service stalls its
    SCPD until release is set, which keeps it from registering. An IPv6 gateway also answers and
    announces over IPv6, first and with an IPv6 location. It refuses each action sent there with
    606, as miniupnpd in secure mode does. A url_base gateway sends a URLBase with no path and URLs
    with no leading '/', so each URL resolves only with a '/' added between them.

    A held service answers its event subscription event_delay seconds late, after it took the mappings.
    subscription is the length in seconds that it grants; libupnp renews 10 seconds before the end. A
    gateway with restarted set knows no subscription, and refuses each renewal.
    """

    def __init__(self, services=('ip',), mappings=(), reject=(), reject_pinhole_actions=(),
                 firewall_ipv4_actions=False, answer_delay: float = 0.0, silent=False, held=None,
                 ipv6=False, pinhole_mode=None, url_base=False, event_delay: float = 0.0,
                 subscription=1800):
        self.services = services
        self.event_delay = event_delay
        self.subscription = subscription
        self.restarted = threading.Event()
        self.url_base = url_base
        self.reject = set(reject)
        self.reject_pinhole_actions = set(reject_pinhole_actions)
        self.firewall_ipv4_actions = firewall_ipv4_actions
        self.answer_delay = answer_delay
        self.silent = silent
        self.held = held
        self.ipv6 = ipv6
        self.pinhole_mode = pinhole_mode
        self.release = threading.Event()
        self.first_registered = threading.Event()
        self.tables = {name: set(mappings) for name in services}
        # Inbound IPv6 pinholes are a different table from the IPv4 mappings: a gateway keeps them
        # apart, and so must the test, or one could be mistaken for the other.
        self.pinholes = {}
        self.pinhole_actions = []
        self.pinhole_transports = []
        self.pinhole_ids = {}
        self.next_pinhole_id = 1
        self.last_pinhole_id = ''
        self.last_pinhole_client = ''
        self.requests = []
        self.subscribed = set()
        self.callbacks = {}
        self.events = 0
        self.registered = threading.Event()
        self.http = ThreadingHTTPServer(('127.0.0.1', 0), self.handler())
        self.ssdp = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.ssdp.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        try:
            # Multicast replies may arrive on any interface selected by libupnp.
            self.ssdp.bind(('', SSDP_PORT))  # noqa: S104
        except OSError as error:
            raise Skipped(f'cannot bind SSDP port {SSDP_PORT}: {error}') from error
        # libupnp picks its own interface, so listen on all of them.
        for index, _ in socket.if_nameindex():
            with suppress(OSError):
                self.ssdp.setsockopt(socket.IPPROTO_IP, socket.IP_ADD_MEMBERSHIP, membership(index))
        self.ipv6_searched = False
        self.http6 = self.ssdp6 = None
        if ipv6:
            try:
                self.http6 = ThreadingHTTPServer6(('::1', 0), self.handler())
                self.ssdp6 = socket.socket(socket.AF_INET6, socket.SOCK_DGRAM)
                self.ssdp6.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                self.ssdp6.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                self.ssdp6.bind(('::', SSDP_PORT))
            except OSError as error:
                self.close()
                raise NoIPv6(f'cannot listen over IPv6: {error}') from error
            for index, _ in socket.if_nameindex():
                with suppress(OSError):
                    self.ssdp6.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_JOIN_GROUP, membership6(index))

    def __enter__(self):
        threading.Thread(target=self.http.serve_forever, daemon=True).start()
        threading.Thread(target=self.answer_searches, args=(self.ssdp, self.location(), self.answer_delay),
                         daemon=True).start()
        if self.ssdp6 is not None and self.http6 is not None:
            threading.Thread(target=self.http6.serve_forever, daemon=True).start()
            # At once, so the IPv6 answer comes first.
            threading.Thread(target=self.answer_searches, args=(self.ssdp6, self.location6(), 0),
                             daemon=True).start()
        return self

    def __exit__(self, *_):
        self.release.set()
        for server in filter(None, (self.http, self.http6)):
            server.shutdown()
        self.close()

    def close(self):
        for server in filter(None, (self.http, self.http6)):
            server.server_close()
        for sock in filter(None, (self.ssdp, self.ssdp6)):
            sock.close()

    def location(self):
        return f'http://127.0.0.1:{self.http.server_address[1]}/desc.xml'

    def location6(self):
        if self.http6 is None:
            raise RuntimeError('IPv6 HTTP server is not configured')
        return f'http://[::1]:{self.http6.server_address[1]}/desc.xml'

    def announce(self):
        def notify(group, location):
            return (f'NOTIFY * HTTP/1.1\r\nHOST: {group}:{SSDP_PORT}\r\nCACHE-CONTROL: max-age=1800\r\n'
                    f'LOCATION: {location}\r\nNT: {IGD}\r\nNTS: ssdp:alive\r\n'
                    f'SERVER: fake/1 UPnP/1.0 fake/1\r\nUSN: uuid:fake-igd::{IGD}\r\n\r\n').encode()
        if self.ssdp6:
            multicast6(self.ssdp6, notify(f'[{SSDP_GROUP6}]', self.location6()))
            time.sleep(ANNOUNCE_GAP)
        multicast(self.ssdp, notify(SSDP_GROUP, self.location()))

    def answer_searches(self, sock, location, delay):
        def reply(answer_location):
            return (f'HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=1800\r\nEXT:\r\n'
                    f'LOCATION: {answer_location}\r\nSERVER: fake/1 UPnP/1.0 fake/1\r\nST: {IGD}\r\n'
                    f'USN: uuid:fake-igd::{IGD}\r\n\r\n').encode()

        while True:
            try:
                data, peer = sock.recvfrom(4096)
                if data.startswith(b'M-SEARCH'):
                    if sock is self.ssdp6:
                        self.ipv6_searched = True
                    if not self.silent:
                        time.sleep(delay)
                        locations = [location]
                        if sock is self.ssdp and self.http6 is not None:
                            locations.insert(0, self.location6())
                        for answer_location in locations:
                            sock.sendto(reply(answer_location), peer)
            except OSError:
                return

    def on_subscribe(self, service, ipv6):
        # The control point lists and maps a service before it subscribes, so this means it can use
        # them all and has sent the mappings it knows.
        self.subscribed.add((service, ipv6))
        self.first_registered.set()
        expected = {(name, False) for name in self.services}
        if self.ipv6 and 'ipv6fw' in self.services:
            expected.add(('ipv6fw', True))
        if expected.issubset(self.subscribed):
            self.registered.set()

    def event(self, service, variable, value):
        """Tells the control point that a state variable of the service changed."""
        url = urlsplit(self.callbacks[service])
        body = ('<?xml version="1.0"?><e:propertyset xmlns:e="urn:schemas-upnp-org:event-1-0"><e:property>'
                f'<{variable}>{value}</{variable}></e:property></e:propertyset>')
        connection = HTTPConnection(url.hostname, url.port, timeout=10)
        connection.request('NOTIFY', url.path or '/', body, {
            'Content-Type': 'text/xml; charset="utf-8"', 'NT': 'upnp:event', 'NTS': 'upnp:propchange',
            'SID': f'uuid:fake-{service}', 'SEQ': str(self.events)})
        self.events += 1
        status = connection.getresponse().status
        connection.close()
        assert status == 200, f'the control point answered an event with {status}'

    def description(self):
        prefix, url_base = '/', ''
        if self.url_base:
            prefix, url_base = '', f'<URLBase>http://127.0.0.1:{self.http.server_address[1]}</URLBase>'
        services = ''.join(
            f'<service><serviceType>{SERVICE_TYPES[name]}</serviceType>'
            f'<serviceId>urn:upnp-org:serviceId:{name}</serviceId><SCPDURL>{prefix}scpd/{name}</SCPDURL>'
            f'<controlURL>{prefix}control/{name}</controlURL>'
            f'<eventSubURL>{prefix}event/{name}</eventSubURL></service>'
            for name in self.services)
        return ('<?xml version="1.0"?><root xmlns="urn:schemas-upnp-org:device-1-0"><specVersion>'
                f'<major>1</major><minor>0</minor></specVersion>{url_base}'
                f'<device><deviceType>{IGD}</deviceType>'
                '<friendlyName>fake</friendlyName><UDN>uuid:fake-igd</UDN><deviceList><device>'
                '<deviceType>urn:schemas-upnp-org:device:WANDevice:1</deviceType>'
                '<friendlyName>wan</friendlyName><UDN>uuid:fake-wan</UDN><deviceList><device>'
                '<deviceType>urn:schemas-upnp-org:device:WANConnectionDevice:1</deviceType>'
                '<friendlyName>conn</friendlyName><UDN>uuid:fake-conn</UDN>'
                f'<serviceList>{services}</serviceList></device></deviceList></device></deviceList>'
                '</device></root>')

    def scpd(self, service='ip'):
        # Each service declares its own actions: the control point refuses to send one the SCPD does
        # not list, so a gateway advertising a firewall service must describe it.
        def action(name, arguments):
            xml = ''.join(f'<argument><name>{arg}</name><direction>in</direction>'
                          f'<relatedStateVariable>{var}</relatedStateVariable></argument>'
                          for arg, var in arguments.items())
            return f'<action><name>{name}</name><argumentList>{xml}</argumentList></action>'
        if service == 'ipv6fw':
            pinhole_actions = ''.join(action(name, arguments) for name, arguments in PINHOLE_ACTIONS)
            pinhole_variables = ''.join(f'<stateVariable sendEvents="no"><name>{var}</name>'
                                        '<dataType>string</dataType></stateVariable>'
                                        for arguments in (a for _, a in PINHOLE_ACTIONS)
                                        for var in arguments.values())
            if self.firewall_ipv4_actions:
                mapping_actions = f'{action(ADD, ADD_ARGS)}{action(DELETE, DELETE_ARGS)}'
                mapping_variables = ''.join(f'<stateVariable sendEvents="no"><name>{var}</name>'
                                             '<dataType>string</dataType></stateVariable>'
                                             for var in ADD_ARGS.values())
                actions = pinhole_actions + mapping_actions
                variables = pinhole_variables + mapping_variables
            else:
                actions = pinhole_actions
                variables = pinhole_variables
        else:
            actions = f'{action(ADD, ADD_ARGS)}{action(DELETE, DELETE_ARGS)}'
            variables = ''.join(f'<stateVariable sendEvents="no"><name>{var}</name>'
                                '<dataType>string</dataType></stateVariable>'
                                for var in ADD_ARGS.values())
        return ('<?xml version="1.0"?><scpd xmlns="urn:schemas-upnp-org:service-1-0"><specVersion>'
                '<major>1</major><minor>0</minor></specVersion><actionList>'
                f'{actions}</actionList><serviceStateTable>{variables}'
                '</serviceStateTable></scpd>')

    def pinhole_refusal(self, action, ipv6, peer_address, internal_client):
        if action in self.reject_pinhole_actions:
            return ACTION_NOT_AUTHORIZED
        if self.pinhole_mode == 'miniupnpd':
            if not ipv6:
                return ACTION_NOT_AUTHORIZED
            # Every pinhole action, as PinholeVerification() does: the sender must be the client.
            try:
                peer = ipaddress.ip_address(peer_address.split('%', 1)[0])
                client = ipaddress.ip_address(internal_client.split('%', 1)[0])
            except ValueError:
                return ACTION_NOT_AUTHORIZED
            if peer != client:
                return ACTION_NOT_AUTHORIZED
        elif self.pinhole_mode == 'fritzbox':
            if action == UPDATE_PINHOLE:
                return ACTION_NOT_AUTHORIZED if ipv6 else 501
            if action == DELETE_PINHOLE and ipv6:
                return ACTION_NOT_AUTHORIZED
        return None

    def control(self, service, action, body, ipv6, peer_address):
        """Returns the UPnP error code, or None when the action succeeds."""
        def argument(name):
            found = re.search(f'<{name}[^>]*>([^<]*)<', body)
            return found[1] if found else ''

        family = 'ipv6' if ipv6 else 'ipv4'
        if action == ADD_PINHOLE:
            internal_client = argument('InternalClient')
            error = self.pinhole_refusal(action, ipv6, peer_address, internal_client)
            if error is not None:
                self.pinhole_actions.append((action, 'rejected'))
                self.pinhole_transports.append(
                    (action, family, peer_address, internal_client, error))
                return error
            key = (argument('InternalPort'), argument('Protocol'))
            if self.pinhole_mode == 'fritzbox' and key in self.pinhole_ids:
                unique_id = self.pinhole_ids[key]
            else:
                unique_id = str(self.next_pinhole_id)
                self.next_pinhole_id += 1
                if self.pinhole_mode == 'fritzbox':
                    self.pinhole_ids[key] = unique_id
            self.pinholes[unique_id] = (internal_client, key[0], key[1])
            self.last_pinhole_client = internal_client
            self.pinhole_actions.append((ADD_PINHOLE, unique_id))
            self.pinhole_transports.append(
                (action, family, peer_address, internal_client, None))
            self.last_pinhole_id = unique_id
            return None
        if action == UPDATE_PINHOLE:
            unique_id = argument('UniqueID')
            stored = self.pinholes.get(unique_id)
            internal_client = stored[0] if stored else self.last_pinhole_client
            error = self.pinhole_refusal(action, ipv6, peer_address, internal_client)
            if error is None and unique_id not in self.pinholes:
                error = NO_SUCH_ENTRY
            if error is not None:
                self.pinhole_actions.append((action, 'rejected'))
                self.pinhole_transports.append(
                    (action, family, peer_address, internal_client, error))
                return error
            self.pinhole_actions.append((action, unique_id))
            self.pinhole_transports.append(
                (action, family, peer_address, internal_client, None))
            return None
        if action == DELETE_PINHOLE:
            unique_id = argument('UniqueID')
            stored = self.pinholes.get(unique_id)
            internal_client = stored[0] if stored else self.last_pinhole_client
            error = self.pinhole_refusal(action, ipv6, peer_address, internal_client)
            if error is not None:
                self.pinhole_actions.append((action, 'rejected'))
                self.pinhole_transports.append(
                    (action, family, peer_address, internal_client, error))
                return error
            self.pinhole_actions.append((action, unique_id))
            self.pinhole_transports.append(
                (action, family, peer_address, internal_client, None))
            self.pinholes.pop(unique_id, None)
            return None
        mapping = (argument('NewExternalPort'), argument('NewProtocol'))
        if ipv6:
            self.requests.append((f'{service} over IPv6', action, mapping))
            return ACTION_NOT_AUTHORIZED
        self.requests.append((service, action, mapping))
        if action == ADD:
            if (service, mapping) in self.reject:
                return CONFLICT_IN_MAPPING_ENTRY
            self.tables[service].add(mapping)
            return None
        if action == DELETE:
            if mapping not in self.tables[service]:
                return NO_SUCH_ENTRY
            self.tables[service].discard(mapping)
            return None
        return INVALID_ACTION

    def handler(gateway):
        class Handler(BaseHTTPRequestHandler):
            protocol_version = 'HTTP/1.1'

            def log_message(self, format, *args):
                pass

            def reply(self, status, body=''):
                data = body.encode()
                self.send_response(status)
                self.send_header('Content-Type', 'text/xml; charset="utf-8"')
                self.send_header('Content-Length', str(len(data)))
                self.send_header('EXT', '')
                self.end_headers()
                self.wfile.write(data)

            def do_GET(self):
                if self.path == f'/scpd/{gateway.held}':
                    gateway.release.wait()
                self.reply(200, gateway.description() if self.path == '/desc.xml'
                           else gateway.scpd(self.path.rsplit('/', 1)[-1]))

            def do_SUBSCRIBE(self):
                service = self.path.rsplit('/', 1)[-1]
                if 'SID' in self.headers and gateway.restarted.is_set():
                    self.reply(412)
                    return
                if service == gateway.held:
                    time.sleep(gateway.event_delay)
                gateway.callbacks[service] = self.headers.get('CALLBACK', '').strip('<>')
                gateway.on_subscribe(service, isinstance(self.server, ThreadingHTTPServer6))
                self.send_response(200)
                self.send_header('SID', f'uuid:fake-{service}')
                self.send_header('TIMEOUT', f'Second-{gateway.subscription}')
                self.send_header('Content-Length', '0')
                self.end_headers()

            def do_UNSUBSCRIBE(self):
                self.reply(200)

            def do_POST(self):
                service = self.path.rsplit('/', 1)[-1]
                body = self.rfile.read(int(self.headers.get('Content-Length', 0))).decode()
                action = self.headers.get('SOAPACTION', '').strip('"').rsplit('#', 1)[-1]
                error = gateway.control(service, action, body,
                                        isinstance(self.server, ThreadingHTTPServer6),
                                        self.client_address[0])
                if error is not None:
                    self.reply(500, ENVELOPE % (FAULT % error))
                else:
                    if action == ADD_PINHOLE:
                        self.reply(200, ENVELOPE % (
                            f'<u:{action}Response xmlns:u="{SERVICE_TYPES[service]}">'
                            f'<UniqueID>{gateway.last_pinhole_id}</UniqueID></u:{action}Response>'))
                    else:
                        self.reply(200, ENVELOPE %
                                   f'<u:{action}Response xmlns:u="{SERVICE_TYPES[service]}"/>')
        return Handler


def real_gateway_answers():
    """The control point maps on every gateway it finds, so never run next to a real one."""
    search = (f'M-SEARCH * HTTP/1.1\r\nHOST: {SSDP_GROUP}:{SSDP_PORT}\r\nMAN: "ssdp:discover"\r\n'
              f'MX: 1\r\nST: {IGD}\r\n\r\n').encode()
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        probe.settimeout(0.2)
        multicast(probe, search)
        deadline = time.monotonic() + 2
        while time.monotonic() < deadline:
            try:
                _, peer = probe.recvfrom(4096)
            except TimeoutError:
                continue
            return peer[0]
    return None


class Driver:
    """Runs the driver one operation at a time. Entering returns when the constructor has."""

    def __init__(self, driver, operations, pinhole_client=None):
        self.command = [driver, str(TCP_PORT), str(UDP_PORT), *operations]
        self.environment = os.environ.copy()
        self.environment.pop('AMULE_TEST_UPNP_PINHOLE_CLIENT', None)
        if pinhole_client is not None:
            self.environment['AMULE_TEST_UPNP_PINHOLE_CLIENT'] = pinhole_client

    def __enter__(self):
        self.process = subprocess.Popen(self.command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                        stderr=subprocess.PIPE, text=True, env=self.environment)
        self.watchdog = threading.Timer(60, self.process.kill)
        self.watchdog.start()
        assert self.process.stdout is not None
        first = self.process.stdout.readline().strip()
        if first != 'constructed':
            details = self.stop()
            if self.process.returncode == SKIP:
                raise Skipped(first)
            raise ScenarioFailed(f'driver failed ({details})')
        return self

    def __exit__(self, failure, *_):
        details = self.stop()
        if failure:
            print(f'driver: {details}', file=sys.stderr)
        elif self.process.returncode != 0:
            raise ScenarioFailed(f'driver failed ({details})')

    def stop(self):
        # Closing stdin makes the driver exit.
        errors = self.process.communicate()[1]
        self.watchdog.cancel()
        return f'exit code {self.process.returncode}, stderr: {errors.strip()}'

    def run(self, count):
        """Returns the results of the next operations."""
        assert self.process.stdin is not None
        assert self.process.stdout is not None
        try:
            self.process.stdin.write('\n' * count)
            self.process.stdin.flush()
        except BrokenPipeError as error:
            raise ScenarioFailed('driver stopped') from error
        lines = [self.process.stdout.readline().strip() for _ in range(count)]
        if not all('=' in line for line in lines):
            raise ScenarioFailed(f'driver stopped after {lines}')
        return dict(line.split('=') for line in lines)


def wait_registered(gateway):
    if not gateway.registered.wait(DISCOVERY_TIMEOUT):
        raise ScenarioFailed(f'only {gateway.subscribed} registered')


def run_driver(driver, gateway, operations, pinhole_client=None):
    with Driver(driver, operations, pinhole_client=pinhole_client) as running:
        wait_registered(gateway)
        return running.run(len(operations))


def run_late(driver, gateway, before, after):
    """Runs operations before and after the gateway, or its second service, registers."""
    with Driver(driver, before + after) as running:
        if gateway.held and not gateway.first_registered.wait(DISCOVERY_TIMEOUT):
            raise ScenarioFailed('the first service did not register')
        got = running.run(len(before))
        gateway.release.set()
        if gateway.silent:
            time.sleep(AFTER_SEARCH_TIMER)
            gateway.announce()
        wait_registered(gateway)
        got.update(running.run(len(after)))
    return got


def requests(action, *services):
    return [(service, action, mapping) for mapping in (TCP, UDP) for service in services]


# name, gateway arguments, operations, expected results, expected requests.
BOTH = ('ip', 'ppp')
SCENARIOS = [
    ('new mappings', {}, ['add'], {'add': 'true'}, requests(ADD, 'ip')),
    # The router-wide entry count does not change, and the request still succeeded.
    ('mappings already exist', {'mappings': (TCP, UDP)}, ['add'], {'add': 'true'}, requests(ADD, 'ip')),
    ('all rejected', {'reject': (('ip', TCP), ('ip', UDP))}, ['add'], {'add': 'false'},
     requests(ADD, 'ip')),
    ('first rejected, second still sent', {'reject': (('ip', TCP),)}, ['add'], {'add': 'false'},
     requests(ADD, 'ip')),
    ('one service rejects', {'services': BOTH, 'reject': (('ppp', TCP), ('ppp', UDP))}, ['add'],
     {'add': 'true'}, requests(ADD, *BOTH)),
    ('every service rejects one mapping', {'services': BOTH, 'reject': (('ip', UDP), ('ppp', UDP))},
     ['add'], {'add': 'false'}, requests(ADD, *BOTH)),
    ('delete existing', {'mappings': (TCP, UDP)}, ['delete'], {'delete': 'true'},
     requests(DELETE, 'ip')),
    ('delete missing', {}, ['delete'], {'delete': 'false'}, requests(DELETE, 'ip')),
    ('one delete fails, other still sent', {'mappings': (UDP,)}, ['delete'], {'delete': 'false'},
     requests(DELETE, 'ip')),
    ('one service never held the mapping', {'services': BOTH, 'reject': (('ppp', TCP), ('ppp', UDP))},
     ['add', 'delete'], {'add': 'true', 'delete': 'true'},
     requests(ADD, *BOTH) + requests(DELETE, *BOTH)),
    # libupnp searches over IPv6 first.
    ('IPv6 answer first', {'ipv6': True, 'answer_delay': 1}, ['add', 'delete'],
     {'add': 'true', 'delete': 'true'}, requests(ADD, 'ip') + requests(DELETE, 'ip')),
    # libupnp 22.4.0's UpnpResolveURL() refuses this layout.
    ('URLBase with no path', {'url_base': True}, ['add', 'delete'], {'add': 'true', 'delete': 'true'},
     requests(ADD, 'ip') + requests(DELETE, 'ip')),
]

# name, gateway arguments, operations before and after, results, requests, final table.
LATE_SCENARIOS = [
    # A gateway may wait before it answers.
    ('gateway answers after the mappings', {'services': BOTH, 'answer_delay': 1.5}, ['add'], [],
     {'add': 'false'}, requests(ADD, *BOTH), {TCP, UDP}),
    ('gateway announces after the search', {'services': BOTH, 'silent': True}, ['add'], [],
     {'add': 'false'}, requests(ADD, *BOTH), {TCP, UDP}),
    ('mappings deleted before the gateway appears', {'services': BOTH, 'silent': True},
     ['add', 'delete'], [], {'add': 'false', 'delete': 'false'}, [], set()),
    ('delete after the gateway appears', {'silent': True}, ['add'], ['delete'],
     {'add': 'false', 'delete': 'true'}, requests(ADD, 'ip') + requests(DELETE, 'ip'), set()),
    ('second service registers after the mappings', {'services': BOTH, 'held': 'ppp'}, ['add'], [],
     {'add': 'true'}, requests(ADD, *BOTH), {TCP, UDP}),
    ('IPv6 announcement first', {'silent': True, 'ipv6': True}, ['add'], [], {'add': 'false'},
     requests(ADD, 'ip'), {TCP, UDP}),
]


PINHOLE_IP = '::1'
PINHOLE_CLIENT_UNASSIGNED = '2001:db8::1'


def run_pinhole_scenarios(driver, failures):
    """The IGD2 pinhole path, against the fake's own table."""
    def run(operations):
        with FakeGateway(services=('ip', 'ipv6fw')) as gateway:
            got = run_driver(driver, gateway, operations)
        return got, gateway

    try:
        got, gateway = run(['addpinhole'])
        if got != {'addpinhole': 'true'}:
            record_failure(failures, f'pinhole add: returned {got}')
        if list(gateway.pinholes.values()) != [(PINHOLE_IP, str(TCP_PORT), '6')]:
            record_failure(failures, f'pinhole add: gateway holds {gateway.pinholes}')
        if gateway.tables['ip']:
            record_failure(failures, f'pinhole add: IPv4 table touched, {gateway.tables["ip"]}')

        with FakeGateway(services=('ip', 'ipv6fw'), ipv6=True,
                         pinhole_mode='miniupnpd') as gateway:
            got = run_driver(driver, gateway, ['addpinhole'], pinhole_client='2001:db8::1')
        expected_transport = [(ADD_PINHOLE, 'ipv4', '127.0.0.1', '2001:db8::1',
                               ACTION_NOT_AUTHORIZED)]
        if got != {'addpinhole': 'true'}:
            record_failure(failures, f'pinhole client override: returned {got}')
        if gateway.pinhole_actions != [(ADD_PINHOLE, 'rejected')]:
            record_failure(failures, f'pinhole client override: actions were {gateway.pinhole_actions}')
        if gateway.pinhole_transports != expected_transport:
            record_failure(failures, f'pinhole client override: transports were '
                           f'{gateway.pinhole_transports}, expected {expected_transport}')
        if gateway.pinholes:
            record_failure(failures, f'pinhole client override: unexpected pinholes '
                           f'{gateway.pinholes}')

        got, gateway = run(['addpinholeshort', 'renewexpiring'])
        if gateway.pinhole_actions != [(ADD_PINHOLE, '1'), (UPDATE_PINHOLE, '1')]:
            record_failure(failures, f'pinhole renew: gateway saw {gateway.pinhole_actions}')
        if len(gateway.pinholes) != 1:
            record_failure(failures,
                           f'pinhole renew: renewal created an entry, {gateway.pinholes}')

        with FakeGateway(services=('ip', 'ipv6fw'), reject_pinhole_actions=(ADD_PINHOLE,)) as gateway:
            run_driver(driver, gateway,
                       ['addpinholeodd', 'renewexpiring-now', 'renewexpiring-retry'])
        if gateway.pinhole_actions != [(ADD_PINHOLE, 'rejected'), (ADD_PINHOLE, 'rejected')]:
            record_failure(failures, f'pinhole refusal: unbacked renewal/retry cadence was '
                                     f'{gateway.pinhole_actions}')

        # The pinhole owner decision reads this: only a granted entry counts.
        got, _ = run(['target', 'holds'])
        if got.get('holds') != 'true':
            record_failure(failures, f'pinhole held: an open pinhole reported {got}')
        got, _ = run(['target', 'target-none', 'holds'])
        if got.get('holds') != 'false':
            record_failure(failures, f'pinhole held: a closed pinhole reported {got}')
        with FakeGateway(services=('ip', 'ipv6fw'), reject_pinhole_actions=(ADD_PINHOLE,)) as gateway:
            got = run_driver(driver, gateway, ['target', 'holds'])
        if got.get('holds') != 'false':
            record_failure(failures, f'pinhole held: a refused pinhole reported {got}')

        got, gateway = run(['addpinhole', 'deletepinholes'])
        if gateway.pinhole_actions != [(ADD_PINHOLE, '1'), (DELETE_PINHOLE, '1')]:
            record_failure(failures, f'pinhole delete: gateway saw {gateway.pinhole_actions}')
        if gateway.pinholes:
            record_failure(failures, f'pinhole delete: {gateway.pinholes} left behind')
    except ScenarioFailed as error:
        record_failure(failures, f'pinhole: {error}')


def run_pinhole_transport_scenarios(driver, failures):
    """Exercise the two observed IPv6 firewall behaviors and the TCP source binding."""
    def run(profile, operations):
        with FakeGateway(services=('ip', 'ipv6fw'), ipv6=True, answer_delay=1,
                         pinhole_mode=profile) as gateway, Driver(driver, operations) as running:
            if not gateway.registered.wait(8):
                raise ScenarioFailed(f'{profile}: registered endpoints were {gateway.subscribed}')
            return running.run(len(operations)), gateway

    try:
        got, gateway = run('miniupnpd', ['add', 'addpinhole', 'deletepinholes'])
        if got != {'add': 'true', 'addpinhole': 'true', 'deletepinholes': 'true'}:
            record_failure(failures, f'miniupnpd pinholes: returned {got}')
        if any('over IPv6' in service for service, _, _ in gateway.requests):
            record_failure(failures, f'miniupnpd WAN mapping used IPv6: {gateway.requests}')
        expected = [
            (ADD_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, None),
            (DELETE_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, None),
        ]
        if gateway.pinhole_transports != expected:
            record_failure(failures, f'miniupnpd pinhole transport was {gateway.pinhole_transports}, expected {expected}')
        if gateway.pinholes:
            record_failure(failures, f'miniupnpd pinhole table not empty after delete: {gateway.pinholes}')

        # The pass opens the target once, moves it with the port, and drops it with the address.
        got, gateway = run('miniupnpd', ['target', 'target', 'target-moved', 'target-none'])
        if set(got.values()) != {'true'}:
            record_failure(failures, f'pinhole target: returned {got}')
        expected = [(ADD_PINHOLE, '1'), (DELETE_PINHOLE, '1'), (ADD_PINHOLE, '2'), (DELETE_PINHOLE, '2')]
        if gateway.pinhole_actions != expected:
            record_failure(failures, f'pinhole target: gateway saw {gateway.pinhole_actions}, expected {expected}')
        if gateway.pinholes:
            record_failure(failures, f'pinhole target: {gateway.pinholes} left behind')

        # The client UDP port gets a pinhole of its own: the gateway keeps an entry per protocol.
        # Only the TCP one counts as an opening, since a server's dial-back probes TCP.
        got, gateway = run('miniupnpd', ['target', 'target-udp', 'holds', 'holds-udp', 'openings'])
        expected = {'target': 'true', 'target-udp': 'true', 'holds': 'true', 'holds-udp': 'true',
                    'openings': '1'}
        if got != expected:
            record_failure(failures, f'udp pinhole: returned {got}, expected {expected}')
        expected = {(PINHOLE_IP, str(TCP_PORT), '6'), (PINHOLE_IP, str(UDP_PORT), '17')}
        if set(gateway.pinholes.values()) != expected:
            record_failure(failures, f'udp pinhole: gateway holds {gateway.pinholes}, expected {expected}')

        # A handover of one protocol to PCP sends no DeletePinhole and leaves the other open.
        got, gateway = run('miniupnpd', ['target', 'target-udp', 'release-tcp', 'holds', 'holds-udp'])
        if got.get('holds') != 'false' or got.get('holds-udp') != 'true':
            record_failure(failures, f'udp pinhole handover: returned {got}')
        expected = [(ADD_PINHOLE, '1'), (ADD_PINHOLE, '2')]
        if gateway.pinhole_actions != expected:
            record_failure(failures, f'udp pinhole handover: gateway saw {gateway.pinhole_actions}, '
                           f'expected {expected}')

        # Closing one protocol leaves the other; each closes on its own target.
        got, gateway = run('miniupnpd',
                           ['target', 'target-udp', 'target-none', 'holds-udp', 'target-udp-none'])
        if got.get('holds-udp') != 'true':
            record_failure(failures, f'udp pinhole close: returned {got}')
        expected = [(ADD_PINHOLE, '1'), (ADD_PINHOLE, '2'), (DELETE_PINHOLE, '1'),
                    (DELETE_PINHOLE, '2')]
        if gateway.pinhole_actions != expected:
            record_failure(failures, f'udp pinhole close: gateway saw {gateway.pinhole_actions}, '
                           f'expected {expected}')
        if gateway.pinholes:
            record_failure(failures, f'udp pinhole close: {gateway.pinholes} left behind')

        # Shutdown deletes both.
        _, gateway = run('miniupnpd', ['target', 'target-udp', 'deletepinholes'])
        deleted = sorted(entry for action, entry in gateway.pinhole_actions if action == DELETE_PINHOLE)
        if deleted != ['1', '2'] or gateway.pinholes:
            record_failure(failures, f'udp pinhole shutdown: gateway saw {gateway.pinhole_actions}, '
                           f'holds {gateway.pinholes}')

        _, gateway = run('miniupnpd', ['addpinhole-unassigned'])
        expected = [(ADD_PINHOLE, 'ipv4', '127.0.0.1', PINHOLE_CLIENT_UNASSIGNED,
                     ACTION_NOT_AUTHORIZED)]
        if gateway.pinhole_transports != expected:
            record_failure(failures, f'unassigned pinhole client reached the wrong transport: '
                           f'{gateway.pinhole_transports}, expected {expected}')

        _, gateway = run('fritzbox',
                         ['addpinholeshort', 'renewexpiring', 'deletepinholes'])
        expected = [
            (ADD_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, None),
            (UPDATE_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, ACTION_NOT_AUTHORIZED),
            (UPDATE_PINHOLE, 'ipv4', '127.0.0.1', PINHOLE_IP, 501),
            (ADD_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, None),
            (DELETE_PINHOLE, 'ipv6', PINHOLE_IP, PINHOLE_IP, ACTION_NOT_AUTHORIZED),
            (DELETE_PINHOLE, 'ipv4', '127.0.0.1', PINHOLE_IP, None),
        ]
        if gateway.pinhole_transports != expected:
            record_failure(failures, f'FRITZ!Box pinhole transport was {gateway.pinhole_transports}, expected {expected}')
        add_ids = [value for action, value in gateway.pinhole_actions if action == ADD_PINHOLE]
        if add_ids != ['1', '1']:
            record_failure(failures, f'FRITZ!Box repeated AddPinhole IDs were {add_ids}')
        if gateway.pinholes:
            record_failure(failures, f'FRITZ!Box pinhole table not empty after fallback delete: {gateway.pinholes}')
    except (NoIPv6, ScenarioFailed) as error:
        record_failure(failures, f'pinhole transport: {error}')


def record_failure(failures, message):
    # Print now: CTest's time limit can stop the run before main() reports.
    print(message)
    failures.append(message)


def open_gateway(name, arguments):
    """Returns None when the scenario needs IPv6 and this machine cannot listen over it."""
    try:
        return FakeGateway(**arguments)
    except NoIPv6 as error:
        print(f'SKIP: {name}: {error}')
        return None


def note_ipv6(name, arguments, gateway):
    if arguments.get('ipv6') and not gateway.ipv6_searched:
        print(f'NOTE: {name}: libupnp did not search over IPv6, so this tested only IPv4')


def run_scenarios(driver, failures):
    for name, arguments, operations, results, expected in SCENARIOS:
        gateway = open_gateway(name, arguments)
        if gateway is None:
            continue
        with gateway:
            try:
                got = run_driver(driver, gateway, operations)
            except ScenarioFailed as error:
                record_failure(failures, f'{name}: {error}')
                continue
        note_ipv6(name, arguments, gateway)
        if got != results:
            record_failure(failures, f'{name}: returned {got}, expected {results}')
        # Exact list: also rules out state queries, GetStatusInfo and the disabled mapping.
        if sorted(gateway.requests) != sorted(expected):
            record_failure(failures, f'{name}: gateway saw {gateway.requests}, expected {expected}')


def run_ipv4_firewall_filter_scenarios(driver, failures):
    """An IPv6 firewall is never a WAN mapping service, even if it advertises those actions."""
    try:
        with FakeGateway(services=('ip', 'ipv6fw'), firewall_ipv4_actions=True) as gateway:
            got = run_driver(driver, gateway, ['add', 'delete', 'wanservice'])
        if got != {'add': 'true', 'delete': 'true', 'wanservice': 'true'}:
            record_failure(failures, f'firewall filter with WAN service: returned {got}')
        if any(service != 'ip' for service, _, _ in gateway.requests):
            record_failure(failures, f'IPv4 mapping action reached IPv6 firewall: {gateway.requests}')

        with FakeGateway(services=('ipv6fw',), firewall_ipv4_actions=True) as gateway:
            got = run_driver(driver, gateway, ['add', 'delete', 'wanservice'])
        if got != {'add': 'false', 'delete': 'false', 'wanservice': 'false'}:
            record_failure(failures, f'firewall counted as WAN mapping service: returned {got}')
        if gateway.requests:
            record_failure(failures, f'IPv4 action sent without a WAN service: {gateway.requests}')
    except ScenarioFailed as error:
        record_failure(failures, f'IPv6 firewall filtering: {error}')


def run_pinhole_late_scenarios(driver, failures):
    """The point-1 scenario: a request recorded before the firewall service registers.

    The harness's late mechanism holds the SCPD, so the service has not registered when the
    request is made - exactly the ordering production hits at startup, and exactly what the first
    driver revision hid by requesting only after registration.
    """
    try:
        with FakeGateway(services=('ip', 'ipv6fw'), held='ipv6fw') as gateway:
            run_late(driver, gateway, ['addpinhole'], ['pending'])
            if gateway.pinhole_actions[:1] != [(ADD_PINHOLE, '1')]:
                record_failure(failures, 'pinhole late: the recorded request was not replayed '
                                         f'when the service registered, {gateway.pinhole_actions}')
            if list(gateway.pinholes.values()) != [(PINHOLE_IP, str(TCP_PORT), '6')]:
                record_failure(failures, f'pinhole late: gateway holds {gateway.pinholes}')
    except ScenarioFailed as error:
        record_failure(failures, f'pinhole late: {error}')


def run_late_scenarios(driver, failures):
    for name, arguments, before, after, results, expected, table in LATE_SCENARIOS:
        gateway = open_gateway(name, arguments)
        if gateway is None:
            continue
        with gateway:
            try:
                got = run_late(driver, gateway, before, after)
            except ScenarioFailed as error:
                record_failure(failures, f'{name}: {error}')
                continue
        note_ipv6(name, arguments, gateway)
        if got != results:
            record_failure(failures, f'{name}: returned {got}, expected {results}')
        if sorted(gateway.requests) != sorted(expected):
            record_failure(failures, f'{name}: gateway saw {gateway.requests}, expected {expected}')
        for service, mappings in gateway.tables.items():
            if mappings != table:
                record_failure(failures, f'{name}: {service} holds {mappings}, expected {table}')


def wait_not_pending(running):
    # Under 2 s, so a pass at "gateway registered" can't come from the 4 s deadline.
    for _ in range(PENDING_POLLS):
        if running.run(1) == {'pending': 'false'}:
            return
        time.sleep(0.1)
    raise ScenarioFailed('still pending after the gateway registered')


def check_discovery_pending(driver, failures):
    def check(name, got, expected):
        if got != {'pending': expected}:
            record_failure(failures, f'discovery pending: {name}: {got}')
    try:
        # True right after the constructor also proves it did not wait out the search.
        with FakeGateway(silent=True), Driver(driver, ['pending'] * 2) as running:
            check('no gateway yet', running.run(1), 'true')
            time.sleep(AFTER_DISCOVERY_DEADLINE)
            check('search over', running.run(1), 'false')
        # The gateway sees the subscription just before the control point finishes with it.
        with FakeGateway() as gateway, Driver(driver, ['pending'] * PENDING_POLLS) as running:
            wait_registered(gateway)
            wait_not_pending(running)
        # A registration that outlasts the search keeps the hold.
        with FakeGateway(held='ip') as gateway, Driver(driver, ['pending'] * (1 + PENDING_POLLS)) as running:
            time.sleep(AFTER_DISCOVERY_DEADLINE)
            check('still registering', running.run(1), 'true')
            gateway.release.set()
            wait_registered(gateway)
            wait_not_pending(running)
        # A Netgear GS308EP answers as a gateway and lists no services.
        with FakeGateway(services=()), Driver(driver, ['pending']) as running:
            time.sleep(1)
            check('gateway without services', running.run(1), 'true')
    except ScenarioFailed as error:
        record_failure(failures, f'discovery pending: {error}')


def local_address():
    """amuled refuses a server on loopback. Connecting a UDP socket sends nothing."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as probe:
        try:
            probe.connect((SSDP_GROUP, SSDP_PORT))
            address = probe.getsockname()[0]
        except OSError:
            # Also the case on a network with no default route.
            address = socket.gethostbyname(socket.gethostname())
    if address.startswith('127.'):
        raise Skipped('no local address for the fake server')
    return address


def wait_login(listener):
    """Returns once the server's login packet arrives. Nothing here reads the rest."""
    with listener.accept()[0] as peer:
        peer.settimeout(30)
        peer.recv(4096)


def tcp_mapped_at_login(amuled, gateway):
    """Starts amuled with autoconnect on, and returns whether the port is mapped at its login."""
    address = local_address()
    ec_port, tcp_port, udp_port = free_ports(3, udp_indices=(2,), peer_index=1)
    with tempfile.TemporaryDirectory() as root, socket.socket() as listener:
        listener.bind((address, 0))
        listener.listen(1)
        listener.settimeout(30)
        server_port = listener.getsockname()[1]
        write_amule_conf(root, ec_port, Address=None, Port=tcp_port, UDPPort=udp_port, FilterLanIPs=0,
                         ConnectToED2K=1, Autoconnect=1, UPnPEnabled=1, UPnPTCPPort=0)
        (Path(root) / 'server.met').write_bytes(
            b'\xe0' + struct.pack('<I', 1) + socket.inet_aton(address)
            + struct.pack('<HI', server_port, 0))
        console_path = Path(root) / 'console.log'
        # Not running_daemon(): its wait for EC would read the table after the login.
        with spawn_daemon(amuled, root) as process:
            try:
                wait_login(listener)
                mapped = any((str(tcp_port), 'TCP') in table for table in gateway.tables.values())
                stop_daemon(process, timeout=20)
                return mapped
            except (OSError, AssertionError) as error:
                stop_daemon(process, timeout=20, check=False)
                print(console_path.read_text(errors='replace'))
                raise ScenarioFailed(f'amuled failed: {error}') from error


def check_amuled_autoconnect(amuled, failures):
    try:
        with FakeGateway(services=BOTH, answer_delay=1.5) as gateway:
            if not tcp_mapped_at_login(amuled, gateway):
                record_failure(failures, 'amuled logged in before a slow gateway was mapped')
        with FakeGateway(services=BOTH, held='ip') as gateway:
            # Past the end of the search, and past the login that would follow it without a hold.
            threading.Timer(7, gateway.release.set).start()
            if not tcp_mapped_at_login(amuled, gateway):
                record_failure(failures, 'amuled logged in before a registering gateway was mapped')
        # Holding back must end: with no gateway, amuled still logs in.
        with FakeGateway(silent=True) as gateway:
            tcp_mapped_at_login(amuled, gateway)
    except ScenarioFailed as error:
        record_failure(failures, f'amuled autoconnect: {error}')


def main():
    # Mappings use lease 0 and the add scenarios never delete them. A lost probe or a NOTIFY during
    # the run can bring in a real gateway, so outside CI nobody runs this by accident.
    if not ON_CI and os.environ.get(OPT_IN) != '1':
        print(f'SKIP: set {OPT_IN}=1 on a network with no real gateway to run this test')
        sys.exit(SKIP)
    gateway_address = real_gateway_answers()
    if gateway_address:
        skip_or_fail(f'a gateway answers at {gateway_address}; this test would change its mappings')
    failures = []
    skipped = None
    try:
        run_scenarios(sys.argv[1], failures)
        run_late_scenarios(sys.argv[1], failures)
        run_pinhole_scenarios(sys.argv[1], failures)
        run_pinhole_transport_scenarios(sys.argv[1], failures)
        run_pinhole_late_scenarios(sys.argv[1], failures)
        run_ipv4_firewall_filter_scenarios(sys.argv[1], failures)
        check_discovery_pending(sys.argv[1], failures)
        if len(sys.argv) > 2:
            check_amuled_autoconnect(sys.argv[2], failures)
    except Skipped as error:
        skipped = str(error)
    if failures:
        sys.exit('FAIL: see the failures above')
    if skipped:
        skip_or_fail(skipped)


if __name__ == '__main__':
    main()

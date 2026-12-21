#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise real daemon uploads to isolated loopback peers and report whole-process cost.

No public servers, Kad peers, or user configuration. Requests keep a 24-block window;
received bytes are checked against the shared file. Linux /proc supplies CPU and context
switches for the daemon only. Example: python3 UploadRefillIntegrationTest.py build/src/amuled
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import socket
import struct
import tempfile
import threading
import time
import zlib

from DaemonConfig import write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, running_daemon
from ECClient import exact
from ShareWatcherMoveIntegrationTest import shared

BLOCK = 184320


def send(sock, opcode, data=b''):
    sock.sendall(struct.pack('<BIB', 0xe3, len(data) + 1, opcode) + data)


def packet(sock):
    proto, size = struct.unpack('<BI', exact(sock, 5))
    data = exact(sock, size)
    return proto, data[0], data[1:]


def wait_packet(sock, opcode, seconds):
    """The payload of the first packet with opcode, or None if none arrives in time."""
    deadline = time.monotonic() + seconds
    while (remaining := deadline - time.monotonic()) > 0:
        sock.settimeout(remaining)
        try:
            _, received, payload = packet(sock)
        except TimeoutError:
            return None
        if received == opcode:
            return payload
    return None


def usage(pid):
    fields = Path(f'/proc/{pid}/stat').read_text().split(') ', 1)[1].split()
    cpu = (int(fields[11]) + int(fields[12])) / os.sysconf('SC_CLK_TCK')
    switches = 0
    for task in Path(f'/proc/{pid}/task').iterdir():
        try:
            for line in (task / 'status').read_text().splitlines():
                if line.startswith(('voluntary_ctxt_switches:', 'nonvoluntary_ctxt_switches:')):
                    switches += int(line.split()[1])
        except FileNotFoundError:
            pass
    return cpu, switches


def run(binary, seconds, slots, rate, compress=False, pause_ms=0, check_display_rates=False, fileio=None):
    with tempfile.TemporaryDirectory(prefix='amule-upload-refill-') as directory:
        root = Path(directory)
        incoming = root / 'Incoming'
        incoming.mkdir()
        (root / 'Temp').mkdir()
        content = (os.urandom(4096) * (64 * 1024 * 1024 // 4096) if compress
                   else os.urandom(64 * 1024 * 1024))
        filename = 'upload.txt' if compress else 'upload.bin'
        (incoming / filename).write_bytes(content)
        if check_display_rates:
            (incoming / 'switch.bin').write_bytes(os.urandom(65536))
        ec_port, peer_port = free_ports(2, peer_index=1)
        # Existing callers retain their original logging defaults. Explicit on/off
        # benchmark modes keep global logging identical and change one category.
        logging_options = {} if fileio is None else {
            'VerboseDebug': 1, 'sections': {'Debug': {'Cat_FileIO': int(fileio)}}}
        write_amule_conf(root, ec_port, Port=peer_port, UDPEnable=0, FilterLanIPs=0,
                         MaxUpload=rate, SlotAllocation=10, MaxConnections=200,
                         IncomingDir=incoming, **logging_options)
        stop = threading.Event()
        draining = threading.Event()
        ready = [threading.Event() for _ in range(slots)]
        drained = [threading.Event() for _ in range(slots)]
        switched = [threading.Event() for _ in range(slots)]
        received = [0] * slots
        compressed_packets = [0] * slots
        errors = []
        sockets = []
        threads = []
        with running_daemon(binary, root, (ec_port, peer_port)) as (proc, ec):
            observer = None
            try:
                deadline = time.monotonic() + 30
                files = {}
                while filename not in files or (check_display_rates and 'switch.bin' not in files):
                    assert time.monotonic() < deadline, 'shared file was not hashed'
                    files = shared(ec)
                    time.sleep(0.1)
                file_hash = files[filename]

                def peer(index):
                    sock = socket.socket()
                    sockets.append(sock)
                    try:
                        address = f'127.0.0.{index + 2}'
                        sock.bind((address, 0))
                        sock.settimeout(40)
                        sock.connect(('127.0.0.1', peer_port))
                        name = f'refill-{index}'.encode()
                        tags = b'\x02\x01\x00\x01' + struct.pack('<H', len(name)) + name
                        if compress:
                            tags += (b'\x03\x01\x00\xfa' + struct.pack('<I', 1 << 20)
                                     + b'\x03\x01\x00\xfb' + struct.pack('<I', 50 << 10))
                        hello = (b'\x10' + hashlib.md5(name).digest() + socket.inet_aton(address)
                                 + struct.pack('<HI', sock.getsockname()[1], 3 if compress else 1) + tags + bytes(6))
                        send(sock, 0x01, hello)
                        while packet(sock)[1] != 0x4c:
                            pass
                        send(sock, 0x4f, file_hash)
                        send(sock, 0x54, file_hash)
                        while packet(sock)[1] != 0x55:
                            pass
                        pending = {}
                        packed = {}
                        next_offset = 0

                        def request():
                            nonlocal next_offset
                            while len(pending) < 24:
                                starts, ends = [], []
                                for _ in range(min(3, 24 - len(pending))):
                                    if next_offset >= len(content):
                                        next_offset = 0
                                    start = next_offset
                                    end = min(start + BLOCK, len(content))
                                    starts.append(start)
                                    ends.append(end)
                                    pending[start] = [end, start]
                                    next_offset = end
                                starts += [0] * (3 - len(starts))
                                ends += [0] * (3 - len(ends))
                                send(sock, 0x47, file_hash + struct.pack('<6I', *starts, *ends))

                        request()
                        ready[index].set()
                        while not stop.is_set():
                            proto, opcode, data = packet(sock)
                            if check_display_rates and (proto, opcode) == (0xe3, 0x50) and data[:16] == files['switch.bin']:
                                switched[index].set()
                            if (proto, opcode) not in ((0xe3, 0x46), (0xc5, 0x40)):
                                continue
                            assert data[:16] == file_hash
                            start, end = struct.unpack_from('<II', data, 16)
                            payload = data[24:]
                            if opcode == 0x40:
                                buffer = packed.setdefault(start, bytearray())
                                buffer.extend(payload)
                                if len(buffer) < end:
                                    continue
                                assert len(buffer) == end, 'compressed length differs'
                                payload = zlib.decompress(buffer)
                                compressed_packets[index] += 1
                                del packed[start]
                                end = start + len(payload)
                            assert payload == content[start:end], 'upload payload differs'
                            if pause_ms and index == 0:
                                time.sleep(pause_ms / 1000)
                            received[index] += end - start
                            owner = next(key for key, value in pending.items() if key <= start < value[0])
                            assert pending[owner][1] == start, 'packet gap or duplicate'
                            pending[owner][1] = end
                            if end == pending[owner][0]:
                                del pending[owner]
                            if draining.is_set() and not pending:
                                drained[index].set()
                            if len(pending) <= 12 and not draining.is_set():
                                request()
                    except BaseException as error:
                        if not stop.is_set():
                            errors.append(repr(error))
                    finally:
                        sock.close()

                for index in range(slots):
                    thread = threading.Thread(target=peer, args=(index,), daemon=True)
                    thread.start()
                    threads.append(thread)
                deadline = time.monotonic() + slots + 40
                while not all(event.is_set() for event in ready):
                    assert not errors, errors
                    assert time.monotonic() < deadline, 'upload slots did not start'
                    time.sleep(0.1)
                time.sleep(2)
                if check_display_rates:
                    from DisplayRatesIntegrationTest import DisplayRatesObserver
                    observer = DisplayRatesObserver(ec)
                    observer.check_active(rate * 1024, slots)
                    observer.check_accuracy()
                before = received.copy()
                cpu, switches = usage(proc.pid)
                start = time.monotonic()
                time.sleep(seconds)
                elapsed = time.monotonic() - start
                cpu_after, switches_after = usage(proc.pid)
                delivered = [after - old for after, old in zip(received, before)]
                assert not errors, errors
                assert all(count > 0 for count in delivered), 'starved upload slot'
                if compress:
                    assert sum(compressed_packets) > 0, 'compression was not exercised'
                if check_display_rates:
                    # Finish outstanding requests, then keep the sockets and upload slots
                    # open. A stopped sender must expire speeds without a disconnect.
                    draining.set()
                    deadline = time.monotonic() + 20
                    while not all(event.is_set() for event in drained):
                        assert not errors and time.monotonic() < deadline, ('requests did not drain', errors)
                        time.sleep(0.01)
                    # The last payload is still inside its one-second window. Switching
                    # shares must not assign that file's recent bytes to the new share.
                    # Switch immediately: bytes received by the peer may still await
                    # the daemon's next 300 ms accounting tick.
                    observer.check_file_switch(sockets, files['switch.bin'], switched, received)
                    observer.check_idle(received)
                mib = sum(delivered) / 1024**2
                diagnostic_log = (root / 'logfile').read_text(errors='replace')
                summaries = diagnostic_log.count('Upload slots:')
                assert fileio or summaries == 0, 'FileIO output while disabled'
                if fileio and seconds >= 65:
                    assert summaries > 0, 'FileIO interval summary missing'
                    for line in ('Upload slot: id=', 'Main thread: core_ticks=', 'Upload throttler: allowed_bytes='):
                        assert line in diagnostic_log, f'{line} missing'
                return dict(seconds=elapsed, slots=slots, rate_kib=rate, compress=compress, pause_ms=pause_ms,
                            fileio=fileio, diagnostic_summaries=summaries,
                            compressed_packets=compressed_packets,
                            mib_per_second=mib / elapsed, cpu_ms_per_mib=1000 * (cpu_after - cpu) / mib,
                            context_switches_per_second=(switches_after - switches) / elapsed,
                            slot_kib_per_second=[count / 1024 / elapsed for count in delivered])
            finally:
                stop.set()
                for sock in sockets:
                    try:
                        sock.shutdown(socket.SHUT_RDWR)
                    except OSError:
                        pass
                for thread in threads:
                    thread.join(timeout=2)
                if observer:
                    observer.close()


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('binary')
    parser.add_argument('--seconds', type=float, default=5)
    parser.add_argument('--slots', type=int, default=3)
    parser.add_argument('--rate', type=int, default=2560, help='upload cap in KiB/s')
    parser.add_argument('--compress', action='store_true')
    logging = parser.add_mutually_exclusive_group()
    logging.add_argument('--fileio', dest='fileio', action='store_const', const=True, default=None,
                         help='enable FileIO diagnostics for overhead comparisons')
    logging.add_argument('--no-fileio', dest='fileio', action='store_const', const=False,
                         help='disable FileIO while retaining the same global logger setting')
    parser.add_argument('--pause-ms', type=float, default=0, help='delay each packet on first peer')
    parser.add_argument('--storage-delay-fixture', help='also run controlled read-delay cases (Linux)')
    args = parser.parse_args()
    print(json.dumps(retry_port_collisions(lambda: run(
        str(Path(args.binary).resolve()), args.seconds, args.slots, args.rate,
        args.compress, args.pause_ms, fileio=args.fileio))))
    if args.storage_delay_fixture:
        from UploadStorageDelayIntegrationTest import run as run_storage_delay
        for case in ('small', 'full', 'large', 'mixed'):
            retry_port_collisions(run_storage_delay, str(Path(args.binary).resolve()),
                                  str(Path(args.storage_delay_fixture).resolve()), case)
        from UploadStoragePoolIntegrationTest import run as run_storage_pool
        for stage in ('read', 'open', 'session', 'packet-session', 'heap-buffer', 'mapped-copy', 'mapped-fault', 'shutdown', 'fairness', 'discovery', 'open-failure', 'part-file'):
            retry_port_collisions(run_storage_pool, str(Path(args.binary).resolve()),
                                  str(Path(args.storage_delay_fixture).resolve()), stage)

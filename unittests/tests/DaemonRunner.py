# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Start, connect to and stop the amuled an integration test runs, on free fixture ports."""
from contextlib import ExitStack, contextmanager
import errno
import os
from pathlib import Path
import socket
import subprocess
import sys
import time

from DaemonConfig import daemon_env
from ECClient import EC


class PortCollision(RuntimeError):
    """A fixture endpoint was taken between port selection and startup."""


def retry_port_collisions(run, *args):
    for attempt in range(3):
        try:
            return run(*args)
        except PortCollision:
            if attempt == 2:
                raise
            print(f'Fixture port collision; retrying with new ports ({attempt + 1}/2)',
                  file=sys.stderr)


def log_snapshot(path):
    try:
        stat = Path(path).stat()
    except FileNotFoundError:
        return None
    with Path(path).open('rb') as log:
        log.seek(max(0, stat.st_size - 128))
        tail = log.read()
    return stat.st_dev, stat.st_ino, stat.st_size, tail


def new_log_text(path, snapshot):
    path = Path(path)
    try:
        current = path.stat()
    except FileNotFoundError:
        return ''
    with path.open('rb') as log:
        offset = 0
        same_file = snapshot and (current.st_dev, current.st_ino) == snapshot[:2]
        if same_file and current.st_size >= snapshot[2]:
            log.seek(snapshot[2] - len(snapshot[3]))
            if log.read(len(snapshot[3])) == snapshot[3]:
                offset = snapshot[2]
        log.seek(offset)
        return log.read().decode(errors='replace')


def check_daemon_ports(root, ec_port, peer_port, udp_port=None, server_udp=False,
                       log_text=None):
    log = (log_text if log_text is not None else
           (Path(root) / 'logfile').read_text(errors='replace'))
    required = [f'ECServer) listening on 127.0.0.1:{ec_port}', 'ListenSocket: Ok.']
    if udp_port is not None:
        required.append(f'Created Client UDP-Socket at port {udp_port}')
    if server_udp:
        required.append(f'Created Server UDP-Socket at port {peer_port + 3}')
    missing = [line for line in required if line not in log]
    if missing:
        raise PortCollision(f'Daemon did not bind fixture ports: {missing}\n{log[-4000:]}')


# amuled aborts on a failed assertion instead of logging it and running on, so the test
# fails. Windows has no such option.
DAEMON_ARGS = () if os.name == 'nt' else ('--disable-fatal',)


def wait_daemon_started(proc, port, root, peer_port=None, udp_port=None,
                        server_udp=False, snapshot=None):
    """Wait until amuled on root has started and bound the fixture ports, without EC."""
    # The caller/ctest may impose its own deadline. Slow architectures can spend
    # minutes hashing passwords before opening EC; wait while the daemon lives.
    while True:
        if proc.poll() is not None:
            raise RuntimeError('daemon exited')
        startup = new_log_text(Path(root) / 'logfile', snapshot)
        if 'Could not listen for external connections at ' in startup:
            raise PortCollision(f'Daemon could not bind EC port {port}')
        if 'amuled: OnInit - starting timer' in startup:
            check_daemon_ports(root, port, peer_port, udp_port, server_udp,
                               log_text=startup)
            return
        time.sleep(0.1)


def connect_daemon(proc, port, root=None, peer_port=None, udp_port=None,
                   server_udp=False, snapshot=None, ec_class=None, **ec_kwargs):
    if root is not None:
        wait_daemon_started(proc, port, root, peer_port, udp_port, server_udp, snapshot)
    while True:
        if proc.poll() is not None:
            raise RuntimeError('daemon exited')
        try:
            ec = (ec_class or EC)(port, **ec_kwargs)
        except ConnectionRefusedError:
            time.sleep(0.1)
        else:
            return ec


def spawn_daemon(binary, root, *, args=DAEMON_ARGS, env=None, console='console.log'):
    """Start amuled on root and return its process at once.

    The console log is appended to, so a restart keeps the earlier run's output. env
    defaults to daemon_env(root).
    """
    root = Path(root)
    with (root / console).open('a') as log:
        return subprocess.Popen([binary, '-c', str(root), *args],
                                env=env if env is not None else daemon_env(root),
                                stdout=log, stderr=subprocess.STDOUT)


def start_daemon(binary, root, ports, *, args=DAEMON_ARGS, env=None,
                 console='console.log', server_udp=False, **connect_kwargs):
    """spawn_daemon, then return (proc, ec) once it serves EC on the fixture ports.

    ports is (ec, peer) or (ec, peer, udp).
    """
    root = Path(root)
    snapshot = log_snapshot(root / 'logfile')
    proc = spawn_daemon(binary, root, args=args, env=env, console=console)
    ec_port, peer_port, udp_port = (*ports, None)[:3]
    try:
        return proc, connect_daemon(proc, ec_port, root, peer_port, udp_port, server_udp,
                                    snapshot, **connect_kwargs)
    except BaseException:
        stop_daemon(proc, check=False)
        raise


@contextmanager
def running_daemon(binary, root, ports, *, stop_timeout=10, **start_kwargs):
    """start_daemon as a context that yields (proc, ec) and stops amuled on exit.

    On failure it prints the console and the new log text, and the stop skips its
    exit-code check so the original error is the one reported.
    """
    root = Path(root)
    snapshot = log_snapshot(root / 'logfile')
    proc = ec = None
    failed = True
    try:
        proc, ec = start_daemon(binary, root, ports, **start_kwargs)
        yield proc, ec
        failed = False
    except BaseException:
        console = root / start_kwargs.get('console', 'console.log')
        if console.exists():
            print(console.read_text(errors='replace'), file=sys.stderr)
        print(new_log_text(root / 'logfile', snapshot), file=sys.stderr)
        raise
    finally:
        if ec is not None:
            ec.sock.close()
        if proc is not None:
            stop_daemon(proc, timeout=stop_timeout, check=not failed,
                        console=root / start_kwargs.get('console', 'console.log'))


def wait_for(proc, what, check, timeout=120, interval=0.2):
    """Poll check until it returns a true value, and return that value.

    Fails at once if proc exits, so a crash is not reported as a timeout. what may be a
    callable, for a description that shows the state at the failure.
    """
    deadline = time.monotonic() + timeout
    while not (result := check()):
        if proc.poll() is not None:
            raise AssertionError(f'daemon exited while waiting for {what() if callable(what) else what}')
        if time.monotonic() > deadline:
            raise AssertionError(f'timed out waiting for {what() if callable(what) else what}')
        time.sleep(interval)
    return result


def socket_timer(local_port, remote_port):
    """The kind of the socket's pending timer and the seconds left on it, from Linux's /proc."""
    for name in ('tcp', 'tcp6'):
        for line in Path('/proc/net', name).read_text().splitlines()[1:]:
            fields = line.split()
            if [int(address.rsplit(':', 1)[1], 16) for address in fields[1:3]] == [local_port, remote_port]:
                kind, ticks = (int(value, 16) for value in fields[5].split(':'))
                return kind, ticks / os.sysconf('SC_CLK_TCK')
    raise AssertionError(f'no socket from port {local_port} to {remote_port}')


def wait_keepalive(proc, local_port, remote_port, idle):
    """Check that TCP keepalive sends the first probe after idle seconds, and return the seconds left."""
    def timer():
        return socket_timer(local_port, remote_port)

    # Data just sent can still have its retransmission timer pending.
    wait_for(proc, lambda: f'the keepalive timer; timer: {timer()}', lambda: timer()[0] == 2, 10)
    left = timer()[1]
    assert idle - 60 < left <= idle, f'the first probe is due in {left} s'
    return left


def amulecmd(binary, port, *args, env, password='regression', script='', timeout=20,
             check=False):
    """Run amulecmd against 127.0.0.1:port and return the CompletedProcess.

    The password goes on stdin; script follows it there, for interactive commands.
    """
    return subprocess.run([binary, '-h', '127.0.0.1', '-p', str(port), '--password-stdin', *args],
                          env=env, input=f'{password}\n{script}', capture_output=True, text=True,
                          timeout=timeout, check=check)


def stop_daemon(proc, timeout=10, check=True, codes=(0,), console=None):
    """Stop proc and reap it. check asserts an exit in codes; pass False on failure paths.

    A failed check prints console, the daemon's output file. An assert or abort at shutdown
    writes its reason there, and the test deletes its temp directory next.
    """
    if proc.poll() is None:
        if os.name == 'nt':
            # TerminateProcess does not reap spawned helpers; their log handles
            # otherwise prevent TemporaryDirectory cleanup on Windows.
            subprocess.run(['taskkill', '/PID', str(proc.pid), '/T', '/F'],
                           capture_output=True, timeout=10, check=False)
        else:
            proc.terminate()
    try:
        code = proc.wait(timeout=timeout)
    except subprocess.TimeoutExpired:
        proc.kill()
        proc.wait()
        if check:
            print_console(console)
        assert not check, f'daemon did not exit within {timeout} s'
        return
    if check and os.name != 'nt' and code not in codes:
        print_console(console)
        raise AssertionError(f'daemon shutdown failed: {code}')


def print_console(console):
    if console is not None and Path(console).exists():
        print(Path(console).read_text(errors='replace')[-20000:], file=sys.stderr)


def free_ports(n, udp_indices=(), peer_index=None):
    # Reserve TCP ports together, then check any UDP ports the daemon will use.
    # The daemon also binds a server UDP socket at its peer TCP port plus 3.
    # Probe all addresses: a port free on loopback can be taken on the one the daemon binds. That
    # can be [::] too.
    for _ in range(32):
        with ExitStack() as stack:
            sockets = [stack.enter_context(socket.socket()) for _ in range(n)]
            for sock in sockets:
                sock.bind(('0.0.0.0', 0))
            ports = tuple(sock.getsockname()[1] for sock in sockets)
            server_udp_port = ports[peer_index] + 3 if peer_index is not None else None
            if server_udp_port is not None and server_udp_port > 65535:
                continue
            udp_ports = [ports[index] for index in udp_indices]
            if server_udp_port is not None:
                udp_ports.append(server_udp_port)
            if len(set(udp_ports)) != len(udp_ports):
                continue
            probes = [(socket.AF_INET6, socket.SOCK_STREAM, port) for port in ports]
            probes += [(family, socket.SOCK_DGRAM, port) for port in udp_ports
                       for family in (socket.AF_INET, socket.AF_INET6)]
            for family, kind, port in probes:
                try:
                    sock = stack.enter_context(socket.socket(family, kind))
                    if family == socket.AF_INET6:
                        # Else it would clash with the socket that holds the port on IPv4.
                        sock.setsockopt(socket.IPPROTO_IPV6, socket.IPV6_V6ONLY, 1)
                    sock.bind(('::' if family == socket.AF_INET6 else '0.0.0.0', port))
                except OSError as error:
                    if error.errno == errno.EADDRINUSE:
                        break
                    # A host without IPv6 has nothing to probe there.
                    if family != socket.AF_INET6 or error.errno not in (errno.EAFNOSUPPORT, errno.EADDRNOTAVAIL):
                        raise
            else:
                return ports
    raise PortCollision('Could not select available fixture ports after 32 attempts')

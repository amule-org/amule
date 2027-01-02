#!/usr/bin/env python3
# Copyright (c) 2026 aMule Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Start minimized with the tray icon must never show the main window, until it is asked for.

The window used to be shown and then minimized. Without a window manager, as here, or on a Wayland
compositor that ignores the minimize request, it stayed on the screen.
"""
import ctypes
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

from DaemonConfig import daemon_env, write_amule_conf
from DaemonRunner import free_ports, retry_port_collisions, start_daemon, stop_daemon

# name: settings of the eMule section, of the GUI section, and the environment
CASES = {
    'X11, Minimize to Tray': ({'MinToTray': 1}, {'HideOnClose': 0}, {'GDK_BACKEND': 'x11'}),
    # aMule takes this for a Wayland session. GTK finds no Wayland display and falls back to X11.
    'Wayland, hide on close': ({'MinToTray': 0}, {'HideOnClose': 1},
                               {'GDK_BACKEND': 'wayland,x11', 'WAYLAND_DISPLAY': 'none'}),
}
ERROR_HANDLER = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p)


class WindowAttributes(ctypes.Structure):
    _fields_ = [(name, ctypes.c_int) for name in ('x', 'y', 'width', 'height', 'border', 'depth')] + [
        ('visual', ctypes.c_void_p), ('root', ctypes.c_ulong)] + [
        (name, ctypes.c_int) for name in ('class_', 'bit_gravity', 'win_gravity', 'backing_store')] + [
        ('backing_planes', ctypes.c_ulong), ('backing_pixel', ctypes.c_ulong), ('save_under', ctypes.c_int),
        ('colormap', ctypes.c_ulong), ('map_installed', ctypes.c_int), ('map_state', ctypes.c_int),
        ('rest', ctypes.c_long * 8)]


class Screen:
    """The windows on the X display. No window manager runs, so each one is a child of the root."""

    def __init__(self):
        self.x = ctypes.CDLL('libX11.so.6')
        self.x.XOpenDisplay.restype = ctypes.c_void_p
        self.x.XDefaultRootWindow.restype = ctypes.c_ulong
        # A window can close between two calls, and the default handler ends the process.
        self.ignore = ERROR_HANDLER(lambda _display, _error: 0)
        self.x.XSetErrorHandler(self.ignore)
        self.display = ctypes.c_void_p(self.x.XOpenDisplay(None))
        assert self.display, 'no X display'
        self.root = ctypes.c_ulong(self.x.XDefaultRootWindow(self.display))

    def shows_main_window(self):
        root, parent, count = ctypes.c_ulong(), ctypes.c_ulong(), ctypes.c_uint()
        children = ctypes.POINTER(ctypes.c_ulong)()
        self.x.XQueryTree(self.display, self.root, ctypes.byref(root), ctypes.byref(parent),
                          ctypes.byref(children), ctypes.byref(count))
        found = False
        for window in (ctypes.c_ulong(children[i]) for i in range(count.value)):
            title, attributes = ctypes.c_char_p(), WindowAttributes()
            self.x.XFetchName(self.display, window, ctypes.byref(title))
            # The main window's title has the version after the name. The splash has no title.
            if (title.value or b'').startswith(b'aMule '):
                self.x.XGetWindowAttributes(self.display, window, ctypes.byref(attributes))
                found = found or attributes.map_state == 2  # IsViewable
        if children:
            self.x.XFree(children)
        return found


def start_hidden(gui, root, env, screen):
    """Start the GUI and check that its window stays hidden. Returns the process."""
    console_file = root / 'gui-console.log'
    with console_file.open('w') as console:
        proc = subprocess.Popen([gui, '-c', str(root), '--disable-fatal', '-o'],
                                env=env, stdout=console, stderr=subprocess.STDOUT)
    try:
        deadline, ready_at = time.monotonic() + 25, None
        while ready_at is None or time.monotonic() - ready_at < 2:
            text = console_file.read_text(errors='replace')
            assert proc.poll() is None, text
            assert not screen.shows_main_window(), 'Start minimized showed the main window\n' + text
            if ready_at is None and 'Startup phases' in text:
                ready_at = time.monotonic()
            assert time.monotonic() < deadline, text
            time.sleep(0.02)
    except BaseException:
        stop_daemon(proc, check=False)
        raise
    return proc


def run(gui, daemon, root, case):
    emule, gui_section, backend = CASES[case]
    (root / 'Incoming').mkdir()
    (root / 'Temp').mkdir()
    ports = free_ports(2, peer_index=1)
    write_amule_conf(root, ports[0], Port=ports[1], UDPEnable=0, ConfirmExit=0,
                     StartupMinimized=1, EnableTrayIcon=1, **emule,
                     sections={'GUI': gui_section, 'Razor_Preferences': {
                         'MAIN_X_POS': 20, 'MAIN_Y_POS': 20, 'MAIN_X_SIZE': 620,
                         'MAIN_Y_SIZE': 440, 'Maximized': 1}})
    env = daemon_env(root, LANG='C.UTF-8', **backend)
    # Seed version notices and the user hash, so no first-run dialog opens.
    seed, ec = start_daemon(daemon, root, ports, env=env, console='seed-console.log')
    ec.sock.close()
    stop_daemon(seed)

    screen = Screen()
    stop_daemon(start_hidden(gui, root, env, screen))
    conf = (root / 'amule.conf').read_text(errors='replace')
    assert re.search(r'^Maximized=1$', conf, re.M), 'a window that never showed lost its saved state\n' + conf

    proc = start_hidden(gui, root, env, screen)
    try:
        # What a second launch writes to bring the running one to the front.
        (root / 'ED2KLinks').write_text('RAISE_DIALOG\n')
        deadline = time.monotonic() + 10
        while not screen.shows_main_window():
            assert time.monotonic() < deadline, 'the hidden window did not come back'
            time.sleep(0.05)
    finally:
        stop_daemon(proc, check=sys.exc_info()[0] is None)


def main():
    gui, daemon = (str(Path(arg).resolve()) for arg in sys.argv[1:3])

    def attempt(case):
        with tempfile.TemporaryDirectory(prefix='amule-start-in-tray-') as temporary:
            run(gui, daemon, Path(temporary), case)

    for case in CASES:
        retry_port_collisions(attempt, case)
        print(f'PASS: {case}: the window stays hidden, keeps its saved state and comes back when asked for',
              flush=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())

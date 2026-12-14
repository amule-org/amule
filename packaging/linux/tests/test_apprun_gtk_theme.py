"""The AppImage drops the GTK hook's Adwaita pin unless the user asked for a theme."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[3]

# What linuxdeploy-plugin-gtk's hook does, minus the light/dark probe.
HOOK = 'APPIMAGE_GTK_THEME="${APPIMAGE_GTK_THEME:-Adwaita:light}"\nexport GTK_THEME="$APPIMAGE_GTK_THEME"\n'

# The AppRun that linuxdeploy generates: it runs the hook, then our script as AppRun.wrapped.
WRAPPER = '#!/usr/bin/env bash\nset -e\nthis_dir="$(readlink -f "$(dirname "$0")")"\n' \
          'source "$this_dir"/apprun-hooks/"linuxdeploy-plugin-gtk.sh"\nexec "$this_dir"/AppRun.wrapped "$@"\n'


class AppRunGtkThemeTests(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory(prefix='amule gtk theme ')
        self.addCleanup(scratch.cleanup)
        self.appdir = Path(scratch.name) / 'AppDir'
        (self.appdir / 'apprun-hooks').mkdir(parents=True)
        (self.appdir / 'apprun-hooks/linuxdeploy-plugin-gtk.sh').write_text(HOOK)
        shutil.copy2(SOURCE / 'packaging/linux/appimage/AppRun', self.appdir / 'AppRun.wrapped')
        (self.appdir / 'AppRun').write_text(WRAPPER)
        (self.appdir / 'usr/bin').mkdir(parents=True)
        amule = self.appdir / 'usr/bin/amule'
        amule.write_text('#!/bin/sh\nprintf "%s\\n" "${GTK_THEME-unset}"\n')
        for path in (self.appdir / 'AppRun', self.appdir / 'AppRun.wrapped', amule):
            path.chmod(0o755)

    def theme(self, apprun='AppRun', **extra):
        env = {k: v for k, v in os.environ.items() if k not in ('APPIMAGE_GTK_THEME', 'GTK_THEME', 'LD_PRELOAD')}
        env.update(ARGV0='/somewhere/aMule-3.3.0-Linux-x64.AppImage', **extra)
        reply = subprocess.run([str(self.appdir / apprun)], env=env, text=True, capture_output=True, check=True)
        return reply.stdout.strip()

    def test_hook_theme_is_dropped(self):
        self.assertEqual(self.theme(), 'unset')
        self.assertEqual(self.theme('AppRun.wrapped'), 'unset')

    def test_user_theme_is_kept(self):
        self.assertEqual(self.theme(APPIMAGE_GTK_THEME='Custom:dark'), 'Custom:dark')
        self.assertEqual(self.theme('AppRun.wrapped', APPIMAGE_GTK_THEME='Custom:dark'), 'Custom:dark')


if __name__ == '__main__':
    unittest.main()

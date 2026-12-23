"""Collect the license texts of a static build from its linker maps, with a fake apk."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'static' / 'collect-licenses.sh'
# As ld writes it: the archives that are in the binary, then all it was given.
MAP = '''Archive member included to satisfy reference by file (symbol)

{root}/usr/lib/libssl.a(ssl_lib.o)
                              main.o (SSL_new)
{root}/usr/lib/libz.a(inflate.o)
                              {root}/usr/lib/libssl.a(ssl_lib.o) (inflate)

LOAD {root}/usr/lib/libunused.a
'''
APK = '''#!/bin/sh
case "$*" in
    "info -q -W "*libssl.a) echo openssl-libs-static ;;
    "info -q -W "*libz.a) echo zlib-static ;;
    "info -e -v "*) echo "$4-1.0-r0" ;;
    "info --license "*) printf '%s license:\\nMIT\\n' "$3" ;;
    "info --webpage "*) printf '%s webpage:\\nhttps://example.org/\\n' "$3" ;;
    *) echo "unexpected: apk $*" >&2; exit 1 ;;
esac
'''
INSTALLED = 'P:zlib-static\no:zlib\n\nP:openssl-libs-static\nV:1.0-r0\no:openssl\n\nP:openssl\no:other\n'


class StaticLicensesTests(unittest.TestCase):
    def collect(self, *texts):
        with tempfile.TemporaryDirectory(prefix='amule-static-licenses-') as scratch:
            root = Path(scratch).resolve()
            for name in ('usr/lib', 'maps', 'texts', 'bin'):
                (root / name).mkdir(parents=True)
            for name in ('libssl.a', 'libz.a', 'libunused.a'):
                (root / 'usr/lib' / name).touch()
            (root / 'maps' / 'amuled.map').write_text(MAP.format(root=root))
            for name in texts:
                (root / 'texts' / name).mkdir()
                (root / 'texts' / name / 'LICENSE').write_text(name)
            (root / 'installed').write_text(INSTALLED)
            (root / 'bin' / 'apk').write_text(APK)
            (root / 'bin' / 'apk').chmod(0o755)
            env = dict(os.environ, PATH=f'{root}/bin{os.pathsep}{os.environ["PATH"]}', APK_DB=str(root / 'installed'))
            result = subprocess.run(['sh', str(SCRIPT), str(root / 'maps'), str(root / 'texts'), str(root / 'out')],
                                    env=env, capture_output=True, text=True)
            copied = {path.relative_to(root / 'out').as_posix(): path.read_text()
                      for path in (root / 'out').rglob('*') if path.is_file()}
            return result, copied

    def test_linked_packages_get_their_texts(self):
        # A text nobody needs stays out, and zlib asks for none.
        result, copied = self.collect('openssl', 'curl')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(copied, {
            'openssl/LICENSE': 'openssl',
            'alpine-packages.tsv': 'openssl-libs-static-1.0-r0\tMIT\thttps://example.org/\n'
                                   'zlib-static-1.0-r0\tMIT\thttps://example.org/\n'})

    def test_a_missing_text_fails_the_build(self):
        result, _ = self.collect('curl')
        self.assertEqual(result.returncode, 1)
        self.assertIn('no license text in packaging/licenses for: openssl', result.stderr)


if __name__ == '__main__':
    unittest.main()

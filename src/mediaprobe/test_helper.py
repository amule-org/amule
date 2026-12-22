#!/usr/bin/env python3
"""Helper output for generated fixtures. Cases that need ffmpeg to make the fixture are skipped without it."""
import json
import shutil
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import wave

from corpus import save
from fixtures import chunk, wav

HELPER = str(Path(sys.argv.pop(1)).resolve())


def iso_box(kind, *parts):
    payload = b''.join(parts)
    return struct.pack('>I', len(payload) + 8) + kind + payload


def mp4_metadata_fixture(meta):
    """Minimal supported video headers followed by global metadata, no media payload."""
    timing = b'\0' * 12 + struct.pack('>II', 1000, 2000) + b'\0' * 4
    sample = iso_box(b'stsd', struct.pack('>II', 0, 1), iso_box(b'avc1'))
    track = iso_box(b'trak', iso_box(b'mdia',
        iso_box(b'hdlr', b'\0' * 8, b'vide'), iso_box(b'mdhd', timing),
        iso_box(b'minf', iso_box(b'stbl', sample))))
    return iso_box(b'ftyp', b'isom\0\0\0\0') + iso_box(
        b'moov', iso_box(b'mvhd', timing), track, iso_box(b'udta', meta))


def meta_data_item(kind, value, encoding=1):
    return iso_box(kind, iso_box(b'data', struct.pack('>II', encoding, 0), value))

class HelperTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.path = Path(self.tmp.name) / '媒体 with spaces.wav'
        with wave.open(str(self.path), 'wb') as f:
            f.setparams((1, 2, 48000, 0, 'NONE', 'not compressed'))
            f.writeframes(bytes(48000 * 2 * 3))

    def tearDown(self):
        self.tmp.cleanup()

    def run_probe(self, json_output=True):
        save(self.path.read_bytes())
        with self.path.open('rb') as f:
            return subprocess.run([HELPER] + (['--json'] if json_output else []),
                                  stdin=f, capture_output=True, timeout=10)

    def append_title(self, payload, unicode=False):
        if unicode:
            # RIFF INFO text has ambiguous legacy encoding. ID3v2.4 explicitly
            # marks UTF-8, so this fixture tests Unicode without that ambiguity.
            def synchsafe(n):
                return bytes((n >> 21 & 127, n >> 14 & 127, n >> 7 & 127, n & 127))
            payload = b'\x03' + payload
            frame = b'TIT2' + synchsafe(len(payload)) + b'\0\0' + payload
            tag = b'ID3\x04\0\0' + synchsafe(len(frame)) + frame
            extra = chunk(b'id3 ', tag)
        else:
            extra = chunk(b'LIST', b'INFO' + chunk(b'INAM', payload + b'\0'))
        data = bytearray(self.path.read_bytes() + extra)
        struct.pack_into('<I', data, 4, len(data) - 8)
        self.path.write_bytes(data)

    def test_invalid_tag_encoding_does_not_discard_metadata(self):
        self.append_title(b'bad\xff\xfe')
        p = self.run_probe()
        self.assertEqual(p.returncode, 0)
        result = json.loads(p.stdout)
        self.assertEqual(result['length_seconds'], 3)
        self.assertTrue(result['title'].startswith('bad'))
        self.run_probe(False).stdout.decode('utf-8', 'strict')

    def test_unicode_tag_round_trips(self):
        title = '艺术家 🎵 "quoted" \\ path'
        self.append_title(title.encode('utf-8'), unicode=True)
        p = self.run_probe()
        self.assertEqual(p.returncode, 0)
        self.assertEqual(json.loads(p.stdout)['title'], title)

    def test_large_multibyte_tag_has_bounded_valid_output(self):
        self.append_title(('🎵' * 20000).encode('utf-8'), unicode=True)
        p = self.run_probe()
        self.assertEqual(p.returncode, 0)
        data = json.loads(p.stdout)
        self.assertEqual(data['codec'], 'pcm_s16le')
        self.assertLess(len(p.stdout), 64 * 1024)
        self.assertLessEqual(len(data['title'].encode('utf-8')), 4096)

    def test_indexed_mp4_metadata(self):
        handler = iso_box(b'hdlr', b'\0' * 8, b'mdta')
        keys = iso_box(b'keys', struct.pack('>II', 0, 5),
            iso_box(b'test', b'title'), iso_box(b'mdta', b'artist'),
            iso_box(b'mdta', b'com.apple.quicktime.album'),
            iso_box(b'mdta', b'com.apple.quicktime.location.ISO6709'),
            iso_box(b'mdta', b'com.apple.quicktime.title'))
        entries = (
            (1, b'Unrecognized namespace', 1),
            (2, b'Fixture Artist', 1),
            (3, 'Album d’été'.encode('utf-16be'), 2),
            (4, b'Ignored location', 1),
            (5, 'Titre d’essai'.encode('utf-8'), 1),
            (6, b'Unknown key index', 1),
        )
        items = iso_box(b'ilst', *(meta_data_item(struct.pack('>I', index), value, encoding)
                                 for index, value, encoding in entries))
        for full_box, children in ((b'\0' * 4, (keys, items)), (b'', (items, keys))):
            with self.subTest(full_box=bool(full_box)):
                self.path.write_bytes(mp4_metadata_fixture(iso_box(b'meta', full_box, handler, *children)))
                p = self.run_probe()
                self.assertEqual(p.returncode, 0, p.stderr)
                data = json.loads(p.stdout)
                self.assertEqual((data['artist'], data['album'], data['title']),
                                 ('Fixture Artist', 'Album d’été', 'Titre d’essai'))
                self.assertEqual((data['codec'], data['length_seconds']), ('h264', 2))
                self.assertNotIn(b'Ignored location', p.stdout)
                flat = self.run_probe(False).stdout.decode().splitlines()
                self.assertEqual(len(flat), 9)
                self.assertIn('format.tags.title="Titre d’essai"', flat)

    def test_indexed_mp4_metadata_requires_bounded_keys(self):
        handler = iso_box(b'hdlr', b'\0' * 8, b'mdta')
        items = iso_box(b'ilst', meta_data_item(struct.pack('>I', 1), b'Must stay empty'))
        for keys in (b'', iso_box(b'keys', struct.pack('>II', 0, 257)),
                     iso_box(b'keys', struct.pack('>II', 0, 2), iso_box(b'mdta', b'title'))):
            with self.subTest(keys=keys):
                self.path.write_bytes(mp4_metadata_fixture(iso_box(b'meta', b'\0' * 4, handler, keys, items)))
                p = self.run_probe()
                self.assertEqual(p.returncode, 0, p.stderr)
                data = json.loads(p.stdout)
                self.assertEqual((data['codec'], data['length_seconds'], data['title']), ('h264', 2, ''))

    def test_itunes_mp4_metadata_keeps_fourcc_fields(self):
        handler = iso_box(b'hdlr', b'\0' * 8, b'mdir')
        items = iso_box(b'ilst', meta_data_item(b'\xa9nam', b'Fixture Title'),
            meta_data_item(b'\xa9ART', b'Fixture Artist'), meta_data_item(b'\xa9alb', b'Fixture Album'))
        self.path.write_bytes(mp4_metadata_fixture(iso_box(b'meta', b'\0' * 4, handler, items)))
        p = self.run_probe()
        self.assertEqual(p.returncode, 0, p.stderr)
        data = json.loads(p.stdout)
        self.assertEqual((data['artist'], data['album'], data['title']),
                         ('Fixture Artist', 'Fixture Album', 'Fixture Title'))

    def test_extracts_wav(self):
        p = self.run_probe()
        self.assertEqual(p.returncode, 0, p.stderr)
        data = json.loads(p.stdout)
        self.assertEqual(data['length_seconds'], 3)
        self.assertEqual(data['bitrate_kbps'], 768)
        self.assertEqual(data['codec'], 'pcm_s16le')

    def test_flat_protocol_has_exact_framing(self):
        lines = self.run_probe(False).stdout.decode().splitlines()
        self.assertEqual(len(lines), 9)
        self.assertEqual((lines[0], lines[-1]), ('AMMP 1', 'END'))

    def test_unknown_option_is_a_configuration_error(self):
        with self.path.open('rb') as source:
            result = subprocess.run([HELPER, '--bogus'], stdin=source, capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 12)

    def test_unreadable_input_is_not_success(self):
        for data in (b'', b'not a media file'):
            self.path.write_bytes(data)
            self.assertIn(self.run_probe().returncode, (10, 11))

    def test_duration_rounding_uses_actual_sample_count(self):
        for frames, seconds in ((119520, 2), (120000, 3), (124800, 3)):
            with wave.open(str(self.path), 'wb') as f:
                f.setparams((1, 2, 48000, 0, 'NONE', 'not compressed'))
                f.writeframes(bytes(frames * 2))
            with self.subTest(frames=frames):
                p = self.run_probe()
                self.assertEqual(p.returncode, 0)
                self.assertEqual(json.loads(p.stdout)['length_seconds'], seconds)

    def test_codec_only_result_is_usable_for_short_audio(self):
        with wave.open(str(self.path), 'wb') as f:
            f.setparams((1, 1, 8000, 0, 'NONE', 'not compressed'))
            f.writeframes(bytes([128]) * 800)
        p = self.run_probe()
        self.assertEqual(p.returncode, 0)
        result = json.loads(p.stdout)
        self.assertEqual(result['length_seconds'], 0)
        self.assertEqual(result['codec'], 'pcm_u8')

    def test_short_audio_without_a_codec_is_no_metadata(self):
        # 0.3 s of 12-bit PCM: no codec name and a length that rounds to 0.
        self.path.write_bytes(wav(bytes(2400 * 2), 8000, 12))
        p = self.run_probe()
        self.assertEqual(p.returncode, 10, p.stdout)

    def test_raw_h264_never_publishes_partial_duration(self):
        ffmpeg = shutil.which('ffmpeg')
        if not ffmpeg:
            self.skipTest('fixture requires ffmpeg')
        encoders = subprocess.check_output([ffmpeg, '-hide_banner', '-encoders'], stderr=subprocess.DEVNULL)
        if b'libx264' not in encoders:
            self.skipTest('fixture requires libx264')
        for parameters in ('force-cfr=1', 'force-cfr=0'):
            subprocess.run([ffmpeg, '-v', 'error', '-nostdin', '-y', '-f', 'lavfi', '-i',
                'testsrc2=size=64x64:rate=25', '-frames:v', '65', '-c:v', 'libx264',
                '-threads', '1', '-x264-params', parameters, '-f', 'h264', str(self.path)],
                check=True, capture_output=True, timeout=15)
            with self.subTest(parameters=parameters):
                p = self.run_probe()
                self.assertEqual(p.returncode, 0)
                result = json.loads(p.stdout)
                self.assertEqual(result['codec'], 'h264')
                self.assertEqual(result['length_seconds'], 0)
                self.assertEqual(result['bitrate_kbps'], 0)

    def test_float_wav_codec_includes_sample_width(self):
        for bits in (32, 64):
            with self.subTest(bits=bits):
                self.path.write_bytes(wav(bytes(48000 * bits // 8 * 3), 48000, bits, format_tag=3))
                result = self.run_probe()
                self.assertEqual(result.returncode, 0, result.stderr)
                data = json.loads(result.stdout)
                self.assertEqual(data['codec'], 'pcm_f' + str(bits) + 'le')
                self.assertEqual(data['length_seconds'], 3)
                self.assertEqual(data['bitrate_kbps'], 48000 * bits // 1000)

    def test_ffmpeg_fixtures(self):
        ffmpeg = shutil.which('ffmpeg')
        if not ffmpeg:
            self.skipTest('fixtures require ffmpeg')
        encoders = subprocess.check_output([ffmpeg, '-hide_banner', '-encoders'],
                                          stderr=subprocess.DEVNULL).decode()
        available = {line.split()[1] for line in encoders.splitlines() if len(line.split()) > 1}
        # (encoder, container, codec, video, extra encoder arguments).
        cases = (
            ('libxvid', 'avi', 'mpeg4', True, []),
            ('libx264', 'flv', 'h264', True, []),
            ('prores_ks', 'mov', 'prores', True, []),
            ('h263', '3gp', 'h263', True, ['-s', '176x144']),
            ('msmpeg4v2', 'avi', 'msmpeg4v2', True, []),
            ('msmpeg4', 'avi', 'msmpeg4v3', True, []),
            ('huffyuv', 'avi', 'huffyuv', True, []),
            ('ffvhuff', 'avi', 'ffvhuff', True, []),
            ('cfhd', 'mov', 'cfhd', True, []),
            ('jpeg2000', 'mov', 'jpeg2000', True, []),
            ('dnxhd', 'mov', 'dnxhd', True, ['-profile:v', 'dnxhr_lb', '-pix_fmt', 'yuv422p']),
            ('rawvideo', 'avi', 'rawvideo', True, ['-pix_fmt', 'yuv420p']),
            ('flv', 'flv', 'flv1', True, []),
            ('wmav1', 'wma', 'wmav1', False, []),
            ('wmav2', 'wma', 'wmav2', False, []),
            ('pcm_f32be', 'aiff', 'pcm_f32be', False, []),
            ('pcm_f64be', 'aiff', 'pcm_f64be', False, []),
            ('wavpack', 'wv', 'wavpack', False, []),
            ('tta', 'tta', 'tta', False, []),
            ('libopencore_amrnb', 'amr', 'amr_nb', False, ['-ar', '8000']),
            ('libvo_amrwbenc', 'amr', 'amr_wb', False, ['-ar', '16000']),
            ('libgsm_ms', 'wav', 'gsm_ms', False, ['-ar', '8000']),
            ('pcm_alaw', 'wav', 'pcm_alaw', False, []),
            ('pcm_mulaw', 'wav', 'pcm_mulaw', False, []),
            ('adpcm_ima_wav', 'wav', 'adpcm_ima_wav', False, []),
            ('adpcm_ms', 'wav', 'adpcm_ms', False, []),
            ('adpcm_ima_qt', 'mov', 'adpcm_ima_qt', False, []),
            ('adpcm_yamaha', 'wav', 'adpcm_yamaha', False, []),
            ('truehd', 'mka', 'truehd', False, ['-strict', '-2']),
            ('mlp', 'mka', 'mlp', False, ['-strict', '-2']),
            ('pcm_bluray', 'm2ts', 'pcm_bluray', False, []),
            ('eac3', 'm2ts', 'eac3', False, []),
            ('pcm_dvd', 'vob', 'pcm_dvd', False, []),
        )
        tested = 0
        for encoder, extension, codec, video, options in cases:
            if encoder not in available:
                continue
            self.path = Path(self.tmp.name) / (encoder + '.' + extension)
            source = ('testsrc2=size=320x240:rate=25:duration=2' if video else
                      'sine=sample_rate=48000:duration=2')
            command = [ffmpeg, '-v', 'error', '-nostdin', '-y', '-f', 'lavfi', '-i', source,
                       '-c:v' if video else '-c:a', encoder, '-threads', '1', *options,
                       '-metadata', 'artist=Fixture Artist', '-metadata', 'album=Fixture Album',
                       '-metadata', 'title=Fixture Title', str(self.path)]
            with self.subTest(codec=codec, container=extension):
                subprocess.run(command, check=True, capture_output=True, timeout=30)
                result = self.run_probe()
                self.assertEqual(result.returncode, 0, result.stderr)
                data = json.loads(result.stdout)
                self.assertEqual(data['codec'], codec)
                if extension in ('avi', 'flv', 'tta'):
                    self.assertEqual((data['artist'], data['album'], data['title']),
                                     ('Fixture Artist', 'Fixture Album', 'Fixture Title'))
            tested += 1
        if not tested:
            self.skipTest('no fixture encoders available')

    def test_control_characters_cannot_inject_records(self):
        self.append_title(b'Name\nformat.duration=99999\r\nEND')
        p = self.run_probe(False)
        self.assertEqual(p.returncode, 0)
        self.assertEqual(len(p.stdout.splitlines()), 9)
        self.assertIn(b'format.duration=3\n', p.stdout)

if __name__ == '__main__':
    unittest.main()

"""Synthetic release checks. No camera or ROM needed."""
from pathlib import Path
import subprocess
import tempfile
import unittest
from zipfile import ZipFile
from release import audit, research_module


class Release(unittest.TestCase):
    def test_research_modules(self):
        for name in ('sensor_probe', 'rawprobe', 'encprobe', 'usbhclk'):
            self.assertTrue(research_module(Path('modules') / name / 'Makefile'))
        for path in ('modules/rawusb/rawprobe.h', 'modules/jp_recorder/engine.h',
                     'modules/usbplus/class.h', 'modules/filmlook/filmlook.c'):
            self.assertFalse(research_module(Path(path)))

    def test_rom(self):
        with tempfile.TemporaryDirectory() as tmp:
            rom = bytes(range(256)) * 3
            path = Path(tmp) / 'card.zip'
            for member in ('autoexec.bin', 'ML/modules/filmlook.mo', 'ML/data/FILM.LUT'):
                with ZipFile(path, 'w') as z:
                    z.writestr(member, b'prefix' + rom[3:83])
                with self.assertRaisesRegex(ValueError, 'Unexpected ROM'):
                    audit(path, rom)
            with ZipFile(path, 'w') as z:
                z.writestr('ML/README', b'Independent files' * 20)
            audit(path, rom)
            source = Path(tmp) / 'source.zip'
            with ZipFile(source, 'w') as z:
                z.writestr('src/example.h', b'prefix' + rom[3:83])
            with self.assertRaisesRegex(ValueError, 'src/example.h'):
                audit(path, rom, source)

    def test_encoded_source(self):
        rom = bytes((i*43+19) % 256 for i in range(128))
        fragment = rom[7:23]
        with tempfile.TemporaryDirectory() as tmp:
            source = Path(tmp) / 'source.zip'
            card = Path(tmp) / 'card.zip'
            with ZipFile(card, 'w') as z:
                z.writestr('ML/README', b'test')
            for encoded in [f"signature = '{fragment.hex()}'"] + [
                    'const unsigned a[] = {' + ', '.join(
                        hex(int.from_bytes(fragment[i:i+w], 'little'))
                        for i in range(0, 16, w)) + '};' for w in (1,2,4)]:
                with self.subTest(encoded=encoded), ZipFile(source, 'w') as z:
                    z.writestr('src/check.h', encoded)
                with self.assertRaisesRegex(ValueError, 'Encoded ROM match in src/check.h'):
                    audit(card, rom, source)
            with ZipFile(source, 'w') as z:
                z.writestr('src/check.h', '#define ENTRY 0xfe000007u')
            audit(card, rom, source)

    def test_relocation(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'test'
            subprocess.run(['cc', '-Wall', '-Wextra', '-Werror', '-O2',
                            Path(__file__).with_name('test_h264_reloc.c'), '-o', exe], check=True)
            subprocess.run([exe], check=True)


if __name__ == '__main__':
    unittest.main()

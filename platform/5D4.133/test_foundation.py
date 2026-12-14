"""Negative controls for check_foundation.py. Original files are read only."""
import struct
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch
import check_foundation as audit


class FoundationTests(unittest.TestCase):
    def test_wrong_capture(self):
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory)/'ROM1.BIN'
            path.write_bytes(bytes(32))
            with self.assertRaisesRegex(SystemExit, 'unrecognized capture'):
                audit.read_dump(path,audit.ROM_HASH)

    def test_stale_stub(self):
        entries = audit.stubs()
        # A different, valid Thumb entry must not pass just because it exists.
        entries['msleep'] = entries['task_create']
        with self.assertRaisesRegex(SystemExit, 'stub inventory changed'):
            audit.check_build(entries)

    def test_lost_thumb_bit(self):
        real = audit.symbols(audit.BUILD/'stubs.o')
        real['msleep'] &= ~1
        with patch.object(audit, 'symbols', return_value=real):
            with self.assertRaisesRegex(SystemExit, 'stubs.o differs'):
                audit.check_build(audit.stubs())

    def test_wrong_field_width(self):
        original = audit.run
        def narrow(*args):
            return original(*args).replace('LVAE_MOV_M_CTRL (*(volatile uint32_t',
                                           'LVAE_MOV_M_CTRL (*(volatile uint8_t')
        with patch.object(audit, 'run', side_effect=narrow):
            with self.assertRaisesRegex(SystemExit, 'LVAE_MOV_M_CTRL differs'):
                audit.check_headers()


if __name__ == '__main__':
    unittest.main()

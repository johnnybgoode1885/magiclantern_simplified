import importlib.util
import pathlib
import tempfile
import unittest


MODULE_PATH = pathlib.Path(__file__).with_name("dpraw_hdr.py")
SPEC = importlib.util.spec_from_file_location("dpraw_hdr", MODULE_PATH)
MODULE = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MODULE)


class BlendTest(unittest.TestCase):
    def test_preserves_midtones_and_recovers_clipped_highlights(self):
        self.assertEqual(MODULE.blend_pixel(5000, 2500, 0, 12000, 2, 1000), 5000)
        self.assertEqual(MODULE.blend_pixel(12000, 8000, 0, 12000, 2, 1000), 16000)

    def test_black_level_and_bounds(self):
        self.assertEqual(MODULE.blend_pixel(100, 100, 100, 10000, 2, 500), 100)
        self.assertEqual(MODULE.blend_pixel(10000, 50000, 0, 10000, 2, 500), 65535)

    def test_pgm_round_trip(self):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "sample.pgm"
            path.write_bytes(b"P5\n2 1\n65535\n\x12\x34\xab\xcd")
            width, height, pixels = MODULE.read_pgm(path)
            self.assertEqual((width, height, list(pixels)), (2, 1, [0x1234, 0xABCD]))


if __name__ == "__main__":
    unittest.main()

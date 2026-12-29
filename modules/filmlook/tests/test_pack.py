"""Test both table layouts against the pre-split 5D4 rendering."""
import hashlib
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))
from pack import card_data, catalog, GRID
from recipes import recipes

# Synthetic 900 x 506 preview, all 165 looks at full strength on 37dfe83d5.
PIXELS = '47913ec2646fe05142c405c36c0597c16656a8ceea94d5a58a67a78835278868'


class Catalog(unittest.TestCase):
    def test_pixels(self):
        data = card_data()
        self.assertEqual(len(data), 70 * GRID)
        self.assertEqual(len(list(catalog())), 79)
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / 'render'
            for flags in ([], ['-DMODULE']):
                with self.subTest(flags=flags):
                    subprocess.run(['cc', '-O2', '-I', HERE, *flags,
                                    HERE / 'tests/pixels.c', '-o', exe], check=True)
                    with subprocess.Popen([exe], stdin=subprocess.PIPE, stdout=subprocess.PIPE) as p:
                        if flags:
                            p.stdin.write(data)
                        p.stdin.close()
                        digest = hashlib.sha256()
                        count = 0
                        for block in iter(lambda: p.stdout.read(262144), b''):
                            count += len(block)
                            digest.update(block)
                        self.assertEqual(p.wait(), 0)
                        self.assertEqual(count, 165 * 900 * 506 * 4)
                        self.assertEqual(digest.hexdigest(), PIXELS)

    @unittest.skipUnless(os.getenv('ML_RECIPE_JAVA'), 'optional pinned MIT Java source')
    def test_mit_rows(self):
        rows = recipes(os.environ['ML_RECIPE_JAVA'])
        self.assertTrue((HERE / 'recipes.h').read_text().endswith(rows + '\n};\n'))

    def test_wrong_revision(self):
        with self.assertRaises(ValueError):
            recipes(__file__)


if __name__ == '__main__':
    unittest.main()

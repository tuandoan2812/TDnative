"""KPKA block tables with and without a preceding hash table."""

import struct
import tempfile
import unittest
from pathlib import Path

from dm.tools.tests.test_split_gzip import ss
import romfs_image


class Kpka(unittest.TestCase):
    def test_hash_table_before_blocks_in_directory_and_romfs(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp) / 'RomFS'
            root.mkdir()
            for flags in (0x20, 0x40, 0x60):
                header = struct.pack('<4sBBHII', b'KPKA', 4, 2, flags, 1, 0)
                hashes = struct.pack('<IIQQ', 1, 0, 0x77, 0x88) if flags & 0x40 else b''
                entry = struct.pack('<6Q', 0x77, 0, 4, 4, ss.KPKA_IN_BLOCKS if flags & 0x20 else 0, 0)
                offset = len(header) + len(entry) + len(hashes) + 16
                blocks = struct.pack('<IIQ', 4, 1, (4 << 42) | offset) if flags & 0x20 else b''
                (root / f'{flags:x}.pak').write_bytes(header + entry + hashes + blocks + b'test')
            image = root.with_suffix('.img')
            romfs_image.pack(root, image)
            for source in (root, image):
                for flags in (0x20, 0x40, 0x60):
                    with self.subTest(source=source, flags=flags):
                        path = str(source / f'{flags:x}.pak')
                        entries = ss.kpka_entries(path)
                        self.assertEqual(entries[0][0], 0x77)
                        blocks = ss.kpka_blocks(path)
                        if flags & 0x20:
                            with ss.open(path, 'rb') as pak:
                                pak.seek(blocks[1][0][0])
                                self.assertEqual(pak.read(blocks[1][0][1]), b'test')
                        else:
                            self.assertIsNone(blocks)

    def test_rejects_hash_count_past_end(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / 'broken.pak'
            path.write_bytes(struct.pack('<4sBBHIIII', b'KPKA', 4, 2, 0x60, 0, 0, 0xffffffff, 0))
            with self.assertRaisesRegex(SystemExit, 'truncated KPKA block table header'):
                ss.kpka_blocks(str(path))

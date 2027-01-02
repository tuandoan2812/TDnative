"""The loader rejects a back offset without a nonempty back area."""
# Adapted from seedds/nxnative. Copyright (c) 2026 nxnative contributors (MIT, see LICENSE).
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mod_layout  # noqa: E402


class BackPatchArea(unittest.TestCase):
    def test_used_area_is_packed_and_written(self):
        front, back = bytearray(b'F' * 0x123), bytearray(b'B' * 0x4001)
        packed, size, fields = mod_layout.pack_patch_areas(front, back, 0x147e4000, 0x147f0000)
        self.assertEqual(packed, front.ljust(0x4000, b'\0') + back.ljust(0x8000, b'\0'))
        self.assertEqual(size, 0x147f8000)
        self.assertEqual(fields, '# BACK_OFF\t0x147f0000\n# BACK_LEN\t0x8000\n')

    def test_empty_area_keeps_front_only_layout_and_header(self):
        front = bytearray(b'F' * 0x123)
        for offset in (0, 0x147f0000):
            self.assertEqual(mod_layout.pack_patch_areas(front, bytearray(), 0x147e4000, offset),
                             (front, 0x147e4000, ''))


if __name__ == '__main__':
    unittest.main()

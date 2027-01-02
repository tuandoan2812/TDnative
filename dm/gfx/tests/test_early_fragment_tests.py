"""Early fragment tests come from control +0x718 of a pixel shader (+0x5b of an NVN2 one), unless its SPH writes depth (dmsh_build.py early_fragment_tests)."""
import ast
from pathlib import Path
import struct
import sys
from typing import Any
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
import dmsh_ampere

path = Path(__file__).resolve().parents[1] / 'tools/dmsh_build.py'
node = next(n for n in ast.parse(path.read_text()).body if isinstance(n, ast.FunctionDef) and n.name == 'early_fragment_tests')
scope: dict[str, Any] = {'struct': struct, 'dmsh_ampere': dmsh_ampere}
exec(compile(ast.Module(body=[node], type_ignores=[]), str(path), 'exec'), scope)
early = scope['early_fragment_tests']


def control(flag, size=0x880):
    c = bytearray(size); c[:4] = bytes.fromhex('34127698')
    if size > 0x718: c[0x718] = flag
    return bytes(c)


def nvn2_control(flag, size=0xd0):
    c = bytearray(size); struct.pack_into('<II', c, 0, dmsh_ampere.CTL_MAGIC, dmsh_ampere.CTL_VERSION)
    if size > 0x5b: c[0x5b] = flag
    return c


def sph(word19=0):
    return struct.pack('<20I', *([0] * 19 + [word19])) + bytes(0x40)   # the SPH, then instructions


class EarlyFragmentTests(unittest.TestCase):
    def test_flag_set(self):
        self.assertTrue(early(control(1), sph()))

    def test_flag_clear(self):
        self.assertFalse(early(control(0), sph()))

    def test_short_control_section(self):   # 0x850 (SDK 10's 3D World) still holds +0x718
        self.assertTrue(early(control(1, 0x850), sph()))
        self.assertFalse(early(control(1, 0x700), sph()))

    def test_depth_writer_left_late(self):   # SPH word 19 bit 1: OmapDepth
        self.assertFalse(early(control(1), sph(2)))
        self.assertTrue(early(control(1), sph(1)))   # bit 0, the sample mask output, does not matter

    def test_no_sph(self):
        self.assertFalse(early(control(1), bytes(0x20)))

    def test_nvn2(self):
        self.assertTrue(early(bytes(nvn2_control(1)), sph()))
        self.assertFalse(early(bytes(nvn2_control(0)), sph()))
        self.assertFalse(early(bytes(nvn2_control(1)), sph(2)))
        self.assertFalse(early(bytes(nvn2_control(1, 0x48)), sph()))

    def test_nvn2_has_no_flag_at_nvn_offset(self):   # +0x718 of a long NVN2 section is not the flag
        c = nvn2_control(0, 0x880); c[0x718] = 1
        self.assertFalse(early(bytes(c), sph()))


if __name__ == '__main__':
    unittest.main()

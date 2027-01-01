# KIDS read-ahead adapted from seedds and Rob Young, nxnative 678b7ebe1.
# Copyright (c) 2026 nxnative contributors (MIT, see LICENSE).
from pathlib import Path
import struct
import sys
from types import SimpleNamespace
import unittest

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT / 'dm/tools'))
import engine_patches  # noqa: E402
import nso_match  # noqa: E402

CODE, PATCH = 0x100000, 0x110000
GET_MAX, GET_TOTAL, ALLOC = 0x130000, 0x130100, 0x130200
HEAP, VTABLE, PARAM, STACK, BLOCK = 0x2000, 0x3000, 0x5000, 0x9000, 0x40000
MB = 1 << 20
MASK64 = (1 << 64) - 1


def signed(v, bits):
    return v - (1 << bits) if v >> (bits - 1) & 1 else v


def emit_stub(stub, found, sites, others=None):
    words, puts = [], {}

    def site(at, original):
        if sites.get(at) != original:
            raise AssertionError(f'mismatch at {at:#x}: got {sites.get(at)!r}, expected {original!r}')

    ctx = SimpleNamespace(
        base=CODE,
        found=found,
        others=others or {},
        here=lambda: PATCH + 4 * len(words),
        emit=words.append,
        site=site,
        put=lambda at, code, reason: puts.update({at: code}),
    )
    stub(ctx)
    code = {PATCH + 4 * i: w for i, w in enumerate(words)}
    for at, new in puts.items():
        code.update({at + 4 * i: w for i, w in enumerate(new)})
    return words, code, list(puts)


class Cpu:
    """Minimal AArch64 interpreter covering the KTGL read-ahead stub."""

    def __init__(self, code, total, max_free):
        self.code = code
        self.total = total
        self.max_free = max_free
        self.x = [0] * 32
        self.x[31] = STACK
        self.mem = {HEAP: VTABLE, VTABLE + 0x10: GET_MAX, VTABLE + 0x28: GET_TOTAL, VTABLE + 0x30: ALLOC}
        self.alloc_calls = []
        self.queries = []
        self.flags = {'Z': False, 'C': False}

    def host(self, pc):
        x = self.x
        if pc == GET_TOTAL:
            assert x[0] == HEAP
            self.queries.append('total')
            x[0] = self.total
        elif pc == GET_MAX:
            assert x[0] == HEAP
            self.queries.append('max_free')
            x[0] = self.max_free
        elif pc == ALLOC:
            self.alloc_calls.append((x[0], x[1], x[2]))
            size = x[1]
            if size <= self.max_free:
                self.max_free -= size
                x[0] = BLOCK + len(self.alloc_calls) * 0x100
            else:
                x[0] = 0
        for r in range(1, 18):
            x[r] = 0xdead0000 + r
        return x[30]

    def run(self, pc, stop):
        for _ in range(100_000):
            if pc in (GET_TOTAL, GET_MAX, ALLOC):
                pc = self.host(pc)
                continue
            if pc == stop:
                return pc
            pc = self.step(pc, self.code[pc])
        raise AssertionError('stub did not terminate')

    def step(self, pc, w):
        x, mem = self.x, self.mem
        d, n, m = w & 31, (w >> 5) & 31, (w >> 16) & 31
        t2 = (w >> 10) & 31
        get = lambda r: 0 if r == 31 else x[r]
        if (w & 0x7c000000) == 0x14000000:  # b / bl
            if w >> 31:
                x[30] = pc + 4
            return pc + 4 * signed(w & 0x3ffffff, 26)
        if (w & 0xfffffc1f) == 0xd63f0000:  # blr
            x[30] = pc + 4
            return x[n]
        if w == 0xd65f03c0:  # ret
            return x[30]
        if (w & 0xfe000000) == 0xb4000000:  # cbz / cbnz x
            nz = bool(w >> 24 & 1)
            take = (get(d) != 0) if nz else (get(d) == 0)
            return pc + (4 * signed((w >> 5) & 0x7ffff, 19) if take else 4)
        if (w & 0xff000010) == 0x54000000:  # b.cond
            cond = w & 0xf
            take = {
                1: not self.flags['Z'],       # ne
                2: self.flags['C'],           # cs / hs
                3: not self.flags['C'],       # lo / cc
            }[cond]
            return pc + (4 * signed((w >> 5) & 0x7ffff, 19) if take else 4)
        if (w & 0xfe000000) == 0xa8000000:  # stp / ldp x
            off = 8 * signed((w >> 15) & 0x7f, 7)
            mode, load = (w >> 23) & 3, (w >> 22) & 1
            at = x[n] + (0 if mode == 1 else off)
            for r, a in ((d, at), (t2, at + 8)):
                if load:
                    x[r] = mem[a]
                else:
                    mem[a] = get(r)
            if mode != 2:
                x[n] += off
        elif (w & 0xffc00000) == 0xf9400000:  # ldr x
            x[d] = mem[x[n] + 8 * ((w >> 10) & 0xfff)]
        elif (w & 0xffc00000) == 0xf9000000:  # str x
            mem[x[n] + 8 * ((w >> 10) & 0xfff)] = get(d)
        elif (w & 0xffc00000) == 0xb9400000:  # ldr w
            x[d] = mem[x[n] + 4 * ((w >> 10) & 0xfff)] & 0xffffffff
        elif (w & 0xffc00000) == 0xb9000000:  # str w
            mem[x[n] + 4 * ((w >> 10) & 0xfff)] = get(d) & 0xffffffff
        elif (w & 0xff800000) == 0x91000000:  # add x, x, #imm
            x[d] = (x[n] + (((w >> 10) & 0xfff) << (12 if (w >> 22) & 1 else 0))) & MASK64
        elif (w & 0xffe0fc00) == 0xab000000:  # adds x, x, x
            a, b = get(n) & MASK64, get(m) & MASK64
            s = a + b
            if d != 31:
                x[d] = s & MASK64
            self.flags = {'Z': (s & MASK64) == 0, 'C': s > MASK64}
        elif (w & 0xffe0fc00) == 0xeb000000:  # subs x / cmp x
            a, b = get(n) & MASK64, get(m) & MASK64
            res = (a - b) & MASK64
            if d != 31:
                x[d] = res
            self.flags = {'Z': res == 0, 'C': a >= b}
        elif (w & 0xffc00000) == 0x71000000:  # subs w, w, #imm
            a = get(n) & 0xffffffff
            imm = (w >> 10) & 0xfff
            res = (a - imm) & 0xffffffff
            if d != 31:
                x[d] = res
            self.flags = {'Z': res == 0, 'C': a >= imm}
        elif (w & 0xffe0fc00) == 0x9ac00800:  # udiv x
            den = get(m) & MASK64
            x[d] = (get(n) & MASK64) // den if den else 0
        elif (w & 0xffe00c00) == 0x9a800000:  # csel x
            cond = (w >> 12) & 0xf
            take = {8: self.flags['C'] and not self.flags['Z']}[cond]  # hi
            x[d] = get(n) if take else get(m)
        elif (w & 0xffe0ffe0) == 0xaa0003e0:  # mov x
            x[d] = get(m)
        elif (w & 0x7f800000) == 0x52800000:  # movz w/x
            hw = (w >> 21) & 3
            x[d] = ((w >> 5) & 0xffff) << (16 * hw)
        elif (w & 0xffe00000) == 0x72a00000:  # movk w, #imm, lsl #16
            x[d] = (x[d] & 0xffff) | (((w >> 5) & 0xffff) << 16)
        else:
            raise AssertionError(f'unhandled instruction {w:#010x} at {pc:#x}')
        return pc + 4


class TestReadAheadReserve(unittest.TestCase):
    CALL = CODE + 0x26c

    def run_stub(self, total, max_free, size=2 * MB, alloc_reg=8):
        orig = struct.pack('<I', 0xd63f0000 | (alloc_reg << 5)).hex()
        words, code, puts = emit_stub(
            engine_patches.ktgl_kids_read_ahead_reserve,
            {'call_off': 0x26c, 'alloc_reg': alloc_reg},
            {self.CALL: orig},
        )
        self.assertEqual(puts, [self.CALL])
        # Verify every emitted word decodes cleanly with Capstone.
        from capstone import Cs, CS_ARCH_ARM64, CS_MODE_ARM
        md = Cs(CS_ARCH_ARM64, CS_MODE_ARM)
        dec = list(md.disasm(struct.pack(f'<{len(words)}I', *words), PATCH))
        self.assertEqual(len(dec), len(words))

        c = Cpu(code, total, max_free)
        c.x[0], c.x[1], c.x[2], c.x[alloc_reg], c.x[29] = HEAP, size, PARAM, ALLOC, 0x7777
        for r in range(19, 29):
            c.x[r] = 0x5500 + r
        c.run(self.CALL, self.CALL + 4)
        self.assertEqual((c.x[31], c.x[29]), (STACK, 0x7777))
        for r in range(19, 29):
            self.assertEqual(c.x[r], 0x5500 + r)
        return c

    def test_48mb_heap_with_16mb_room(self):
        c = self.run_stub(48 * MB, 2 * MB + 16 * MB)
        self.assertEqual(c.queries, ['total', 'max_free'])
        self.assertEqual(c.alloc_calls, [(HEAP, 2 * MB, PARAM)])
        self.assertEqual(c.x[0], BLOCK + 0x100)

    def test_48mb_heap_below_16mb_reserve_returns_null_without_alloc(self):
        c = self.run_stub(48 * MB, 2 * MB + 16 * MB - 1)
        self.assertEqual(c.queries, ['total', 'max_free'])
        self.assertEqual(c.alloc_calls, [])
        self.assertEqual(c.x[0], 0)
        self.assertEqual(c.max_free, 2 * MB + 16 * MB - 1)

    def test_smaller_heap_scales_reserve_to_one_third(self):
        # 24 MB heap -> reserve = 8 MB (not 16 MB).
        ok = self.run_stub(24 * MB, 2 * MB + 8 * MB)
        self.assertEqual(ok.alloc_calls, [(HEAP, 2 * MB, PARAM)])
        self.assertNotEqual(ok.x[0], 0)
        low = self.run_stub(24 * MB, 2 * MB + 8 * MB - 1)
        self.assertEqual(low.alloc_calls, [])
        self.assertEqual(low.x[0], 0)

    def test_unbounded_allocator_zero_total_skips_reserve(self):
        c = self.run_stub(0, 2 * MB)
        self.assertEqual(c.queries, ['total'])
        self.assertEqual(c.alloc_calls, [(HEAP, 2 * MB, PARAM)])
        self.assertNotEqual(c.x[0], 0)

    def test_non_x8_alloc_reg_and_size_overflow(self):
        c = self.run_stub(48 * MB, 20 * MB, size=2 * MB, alloc_reg=9)
        self.assertEqual(c.alloc_calls, [(HEAP, 2 * MB, PARAM)])
        ovf = self.run_stub(48 * MB, 48 * MB, size=MASK64 - 4)
        self.assertEqual(ovf.alloc_calls, [])
        self.assertEqual(ovf.x[0], 0)

class TestLocatorsAndRegistration(unittest.TestCase):
    NOP = 0xd503201f

    def _module(self, *functions):
        words, spans = [], {}
        for f in functions:
            spans[4 * len(words)] = 4 * (len(words) + len(f))
            words.extend(f)
        img = struct.pack(f'<{len(words)}I', *words)
        text_end = len(img)
        return SimpleNamespace(
            image=img,
            text=memoryview(img).cast('I'),
            text_end=text_end,
            functions=spans,
        )

    def test_locate_read_ahead_llsc_and_lse(self):
        # Switch 1 LL/SC shape (like Age of Calamity / Atelier Yumia).
        llsc = (
            0x531a7d08,  # lsr w8, w8, #0x1a
            0x35000248,  # cbnz w8, +72
            0x9102f2d9,  # add x25, x22, #0xbc
            0x885fff28,  # ldaxr w8, [x25]
            0x11000508,  # add w8, w8, #1
            0x8809ff28,  # stlxr w9, w8, [x25]
            0x35ffffa9,  # cbnz w9, -12
            0x910302ca,  # add x10, x22, #0xc0
            0x885ffd49,  # ldaxr w9, [x10]
            0x6b09011f,  # cmp w8, w9
            0x540000cc,  # b.gt +24
            0xf9400a60,  # ldr x0, [x19, #0x10]
            0xf9400008,  # ldr x8, [x0]
            0xf9401908,  # ldr x8, [x8, #0x30]
            0xd63f0100,  # blr x8   (+0x38)
            0xb4000040,  # cbz x0, +8 -> idx 17
            self.NOP,
            0x885fff28,  # idx 17: ldaxr w8, [x25]
            0x51000508,  # sub w8, w8, #1
            0x8809ff28,  # stlxr w9, w8, [x25]
        )
        self.assertEqual(
            engine_patches._locate_ktgl_kids_read_ahead(self._module(llsc)),
            (0, {'call_off': 0x38, 'alloc_reg': 8}),
        )

        # Switch 2 LSE shape (like DYNASTY WARRIORS: ORIGINS / Wo Long).
        lse = (
            0x7206151f,  # tst w8, #0xfc000000
            0x37000248,  # tbnz w8, #0, +72
            0x91031315,  # add x21, x24, #0xc4
            0x52800029,  # mov w9, #1
            0x9103230a,  # add x10, x24, #0xc8
            0xb8e902a9,  # ldaddal w9, w9, [x21]
            0x88e8fd5f,  # casal w8, wzr, [x10]
            0x6b08013f,  # cmp w9, w8
            0x540000cc,  # b.gt +24
            0xf9404ec0,  # ldr x0, [x22, #0x98]
            0xf9400009,  # ldr x9, [x0]
            0xf9401929,  # ldr x9, [x9, #0x30]
            0xd63f0120,  # blr x9   (+0x30)
            0xb4000040,  # cbz x0, +8 -> idx 15
            self.NOP,
            0xb8e902a9,  # idx 15: ldaddal w9, w9, [x21]
            self.NOP,
            self.NOP,
            self.NOP,
        )
        self.assertEqual(
            engine_patches._locate_ktgl_kids_read_ahead(self._module(lse)),
            (0, {'call_off': 0x30, 'alloc_reg': 9}),
        )

        # Duplicate or non-matching fails closed.
        with self.assertRaises(nso_match.MatchError):
            engine_patches._locate_ktgl_kids_read_ahead(self._module(llsc, lse))
        with self.assertRaises(nso_match.MatchError):
            engine_patches._locate_ktgl_kids_read_ahead(self._module((self.NOP,) * 24))

# The rewriter's engine-wide function patches: fixes of middleware code (Unity, Unreal, ...) that hold for every game shipping that engine code, matched by function
# (dm/tools/nso_match.py) in every game's module of the named kind, whatever the profile and with no build ID. dm/tools/patch_nso.py applies them as it does
# sdk_patches.py's MATCH_CUTS: to a module whose build has no CUTS, with a plain line (no red) where nothing matches, as most games ship other engines. A game's own
# patches.py holds what only that game needs; sdk_patches.py holds Nintendo's SDK. Each rule names the engine versions it was checked on.

# KIDS read-ahead adapted from seedds and Rob Young, nxnative 678b7ebe1.
# Copyright (c) 2026 nxnative contributors (MIT, see LICENSE).
_ktgl_read_ahead_reserve = 0x1000000  # up to 16 MiB (capped at heap total / 3) left free for texture upload buffers

def _locate_ktgl_kids_read_ahead(module):
    """Locate KIDS resource scheduler's async read-ahead buffer allocation structurally."""
    from nso_match import MatchError, _signed, locator_searches
    ws = module.text
    fn_of, _ = locator_searches(module)
    hits = []
    seen_fns = set()

    for idx_abs, w in enumerate(ws):
        # Bit-26+ flag test guarding async read-ahead: `lsr wD, wN, #0x1a` or `tst wN, #0xfc000000`.
        if (w & 0xfffffc00) != 0x531a7c00 and (w & 0xfffffc1f) != 0x7206141f:
            continue
        bounds = fn_of(idx_abs * 4)
        if bounds is None:
            continue
        fn_s, fn_e = bounds
        if fn_s in seen_fns:
            continue
        fws = ws[fn_s // 4:fn_e // 4]
        i0 = idx_abs - fn_s // 4
        if i0 + 18 >= len(fws):
            continue

        # Must branch out on flag != 0 within 4 instructions (`cbnz wD` or `tbnz wD, #0`).
        branch_k = None
        for k in range(i0 + 1, min(len(fws), i0 + 5)):
            uk = fws[k]
            if (uk & 0xff000000) == 0x35000000 or (uk & 0xfff80000) == 0x37000000:
                branch_k = k
                break
        if branch_k is None:
            continue

        # Adjacent 4-byte atomic fields on the scheduler object: in-flight count (+off) and limit (+off+4).
        adds = []
        for k in range(branch_k + 1, min(len(fws), branch_k + 15)):
            uk = fws[k]
            if (uk & 0xffc00000) == 0x91000000:
                rd, rn, imm = uk & 31, (uk >> 5) & 31, (uk >> 10) & 0xfff
                if rd != 31 and rn != 31 and imm >= 0x40:
                    adds.append((k, rd, rn, imm))
        pair = None
        for a_i, (ka, ra, base_a, off_a) in enumerate(adds):
            for kb, rb, base_b, off_b in adds[a_i + 1:]:
                if base_a == base_b and off_b == off_a + 4 and ra != rb:
                    pair = (ka, ra, kb, rb)
                    break
            if pair:
                break
        if pair is None:
            continue
        ka, r_cnt, kb, r_lim = pair

        # Atomic increment of [r_cnt] and atomic load of [r_lim] (LL/SC on Switch 1, LSE on Switch 2).
        seg_atom = fws[ka + 1:min(len(fws), kb + 14)]
        has_inc_llsc = (
            any((u & 0xffffffe0) == (0x885ffc00 | (r_cnt << 5)) for u in seg_atom)
            and any((u & 0xffe0ffe0) == (0x8800fc00 | (r_cnt << 5)) for u in seg_atom)
        )
        has_inc_lse = any((u & 0xffe0ffe0) == (0xb8e00000 | (r_cnt << 5)) for u in seg_atom)
        has_lim_llsc = any((u & 0xffffffe0) == (0x885ffc00 | (r_lim << 5)) for u in seg_atom)
        has_lim_lse = any((u & 0xffe0ffe0) == (0x88e0fc00 | (r_lim << 5)) for u in seg_atom)
        if not ((has_inc_llsc or has_inc_lse) and (has_lim_llsc or has_lim_lse)):
            continue

        # Limit comparison `cmp w*, w*` + `b.gt` / `b.le`.
        cmp_k = None
        for k in range(kb + 1, min(len(fws) - 1, kb + 16)):
            u = fws[k]
            if (u & 0xffe0fc1f) == 0x6b00001f and (fws[k + 1] & 0xff00001f) in (0x5400000c, 0x5400000d):
                cmp_k = k
                break
        if cmp_k is None:
            continue

        # Read-ahead buffer allocation: `ldr xV, [x0]` ... `ldr xF, [xV, #0x30]` ... `blr xF; cbz x0, dec_tgt`.
        alloc_k = alloc_reg = dec_idx = None
        for k in range(cmp_k + 2, min(len(fws) - 2, cmp_k + 32)):
            uk = fws[k]
            if (uk & 0xfffffc00) != 0xf9401800:
                continue
            r_fn, r_vt = uk & 31, (uk >> 5) & 31
            if r_fn in (0, 1, 2, 31):
                continue
            if not any(fws[j] == (0xf9400000 | r_vt) for j in range(max(cmp_k + 2, k - 8), k)):
                continue
            for b_k in range(k + 1, min(len(fws) - 1, k + 3)):
                if fws[b_k] == (0xd63f0000 | (r_fn << 5)):
                    w_cbz = fws[b_k + 1]
                    if (w_cbz & 0xff00001f) == 0xb4000000:
                        tgt = b_k + 1 + _signed((w_cbz >> 5) & 0x7ffff, 19)
                        if 0 <= tgt < len(fws):
                            alloc_k, alloc_reg, dec_idx = b_k, r_fn, tgt
                    break
            if alloc_k is not None:
                break
        if alloc_k is None or alloc_reg is None or dec_idx is None:
            continue

        # Failure path at dec_idx atomically decrements [r_cnt] before taking the direct-read fallback.
        dec_seg = fws[dec_idx:min(len(fws), dec_idx + 8)]
        has_dec_llsc = (
            any((u & 0xffffffe0) == (0x885ffc00 | (r_cnt << 5)) for u in dec_seg)
            and any((u & 0xfffffc00) == 0x51000400 for u in dec_seg)
        )
        has_dec_lse = any((u & 0xffe0ffe0) == (0xb8e00000 | (r_cnt << 5)) for u in dec_seg)
        if not (has_dec_llsc or has_dec_lse):
            continue

        seen_fns.add(fn_s)
        hits.append((fn_s, {'call_off': alloc_k * 4, 'alloc_reg': alloc_reg}))

    if len(hits) != 1:
        raise MatchError(f'expected 1 KIDS read-ahead buffer allocation, found {len(hits)}')
    return hits[0]


# Koei Tecmo's KIDS resource scheduler reads compressed files ahead into a KTGL heap
# with no file-count cap in titles like Age of Calamity (limit = 2^31 - 1). On fast
# host storage, read-ahead fills a shared graphics heap faster than KIDSTaskScheduler
# workers unpack textures, leaving no room for KTGL's temporary upload buffers; texture
# creation then fails without re-queuing and BackReadThread waits forever (#4663).
# Query the KTGL allocator's read-only GetTotalSize (+0x28) and GetMaxAllocatableSize
# (+0x10) before allocating and return NULL (taking KIDS's built-in direct-read path)
# when less than min(16 MiB, total / 3) contiguous room would remain.
def ktgl_kids_read_ahead_reserve(ctx):
    import struct
    import nso_asm
    f = ctx.found
    alloc_reg = f['alloc_reg']
    call = ctx.base + f['call_off']
    orig_blr = 0xd63f0000 | (alloc_reg << 5)
    ctx.site(call, struct.pack('<I', orig_blr).hex())

    here, emit = ctx.here, ctx.emit
    start = here()
    for w in (
        0xa9bc7bfd,                           # stp x29, x30, [sp, #-0x40]!
        0x910003fd,                           # mov x29, sp
        0xa90107e0,                           # stp x0, x1, [sp, #0x10]      heap, size
        0xa90203e2 | (alloc_reg << 10),       # stp x2, xAlloc, [sp, #0x20]  &param, Allocate
        0xf9400008,                           # ldr x8, [x0]                 vtable
        0xf9401508,                           # ldr x8, [x8, #0x28]          heap->GetTotalSize
        0xd63f0100,                           # blr x8
        0xb4000000 | (17 << 5),               # cbz x0, do_alloc (+17)       unbounded/0 total: skip check
        0x52800069,                           # mov w9, #3
        0x9ac90809,                           # udiv x9, x0, x9              total / 3
        0xd2a0000a | ((_ktgl_read_ahead_reserve >> 16) << 5),  # movz x10, #0x100, lsl #16 (16 MiB)
        0xeb0a013f,                           # cmp x9, x10
        0x9a898149,                           # csel x9, x10, x9, hi         reserve = min(total / 3, 16 MiB)
        0xf9400fea,                           # ldr x10, [sp, #0x18]         size
        0xab09014a,                           # adds x10, x10, x9            need = size + reserve
        0x54000002 | (14 << 5),               # b.cs ret_null (+14)          overflow -> no room
        0xf9001bea,                           # str x10, [sp, #0x30]         save need
        0xf9400be0,                           # ldr x0, [sp, #0x10]          heap
        0xf9400008,                           # ldr x8, [x0]                 vtable
        0xf9400908,                           # ldr x8, [x8, #0x10]          heap->GetMaxAllocatableSize
        0xd63f0100,                           # blr x8
        0xf9401be9,                           # ldr x9, [sp, #0x30]          need
        0xeb09001f,                           # cmp x0, x9
        0x54000003 | (6 << 5),                # b.lo ret_null (+6)           max_free < size + reserve
        # do_alloc:
        0xa94107e0,                           # ldp x0, x1, [sp, #0x10]      heap, size
        0xa94223e2,                           # ldp x2, x8, [sp, #0x20]      &param, Allocate
        0xd63f0100,                           # blr x8
        0xa8c47bfd,                           # ldp x29, x30, [sp], #0x40
        0xd65f03c0,                           # ret
        # ret_null:
        0xaa1f03e0,                           # mov x0, xzr
        0xa8c47bfd,                           # ldp x29, x30, [sp], #0x40
        0xd65f03c0,                           # ret
    ):
        emit(w)
    ctx.put(call, [nso_asm.BL(call, start)],
            f'KIDS read-ahead: leave up to {_ktgl_read_ahead_reserve >> 20} MiB (total / 3) contiguous room in heap')


MATCH_CUTS = {'main': [
    # Unity 2018's ThreadedStreamBuffer, the ring buffer every Unity worker thread is fed through (UnityGfxDeviceWorker, BatchDeleteObjects, ...), wakes a sleeping side with a Dekker
    # handshake on two words. The reader that finds nothing to read sets its "reader sleeping" flag (+0x118) with a store-release and loads the write position (+0x80) again before
    # sleeping on its semaphore; a writer stores the write position with a store-release and then checks that flag. The mirror pair: a writer short of space sets "writer sleeping"
    # (+0xd8) and loads the read position (+0x40) again, and the reader stores the read position and checks that flag. The second access of each side is a plain ldr, and AArch64
    # lets a plain load complete before an earlier store-release is visible (store → load order needs a load-acquire or a barrier), so both sides can read the old value and neither
    # wakes the other. The Switch's Cortex-A57 did not show it; on Apple cores it happened within seconds in 3 of 5 Mac runs of FINAL FANTASY CRYSTAL CHRONICLES Remastered Edition:
    # the main thread posts a command to UnityGfxDeviceWorker and waits on that command's semaphore while the worker sleeps on its own with the command in the buffer, every other
    # thread then waits on the main thread and the game never presents a frame. Each of those plain loads becomes a load-acquire (ldar), which a store-release before it orders after
    # the store: 14 of 14 runs booted and kept presenting (the game's note). The cause is in the engine's code, which the rewriter changes deliberately.
    # Checked 2026-11-09: FINAL FANTASY CRYSTAL CHRONICLES Remastered Edition 1.0.3 (Unity 2018.4.2f1, the registered cuts until then; rewritten byte-identical) and 1.0.0 (the
    # same eight sites 0x25380 earlier, which no cut covered), and Raging Loop 1.0.0 (Unity 2018.3.10f1): the same four functions, instruction for instruction; the fourth calls a log
    # helper of another body in the other two builds, hence its three fingerprints.
    # Checked 2026-11-20: Untitled Goose Game 1.1.2 (Unity 2018.4.1f1): the first three functions match at main+0x182ed20, +0x182f310 and +0x182f650. The fourth
    # (main+0x182fa50) calls a different log helper and keeps the stlr w25 to +0xd8 and the ldr of +0x40 at +0x168. Unity 2017.4 (Cuphead, AI: THE SOMNIUM FILES) has other code there, not reviewed.
    {'name': 'Unity 2018 ThreadedStreamBuffer: load-acquires after its store-releases', 'functions': [
        # the reader going to sleep (FINAL FANTASY CRYSTAL CHRONICLES 1.0.3 main+0x1e67930)
        {'size': 528, 'fingerprints': ['6b48e9a19281a61d041d534127efd9514bcfd37c971463d342ed1ffe3bde0630'], 'cuts': [
            (0x120, '080140b9', '08fddf88', 'stream reader going to sleep: ldr w8,[x8] → ldar (write position after the store-release of "reader sleeping")')]},
        # the reader (main+0x1e67f20)
        {'size': 824, 'fingerprints': ['ee4b0475ad2c62eb78283eaac6b27c094b08fe8542f906fe02ad25c68944204b'], 'cuts': [
            (0x13c, '080140b9', '08fddf88', 'stream reader: ldr w8,[x8] → ldar ("writer sleeping" after the store-release of the read position)'),
            (0x234, '080140b9', '08fddf88', 'stream reader: ldr w8,[x8] → ldar ("writer sleeping" after the store-release of the read position)'),
            (0x2b8, '080140b9', '08fddf88', 'stream reader: ldr w8,[x8] → ldar ("writer sleeping" after the store-release of the read position)')]},
        # the writer (main+0x1e68260)
        {'size': 828, 'fingerprints': ['e2c1c6cb95191a9a2a7694e03f0f6304a9b54058d92795c5a25b3e56d7da0a2e'], 'cuts': [
            (0x148, '080140b9', '08fddf88', 'stream writer: ldr w8,[x8] → ldar ("reader sleeping" after the store-release of the write position)'),
            (0x238, '080140b9', '08fddf88', 'stream writer: ldr w8,[x8] → ldar ("reader sleeping" after the store-release of the write position)'),
            (0x2bc, '080140b9', '08fddf88', 'stream writer: ldr w8,[x8] → ldar ("reader sleeping" after the store-release of the write position)')]},
        # the writer going to sleep (main+0x1e68660; Raging Loop's and FINAL FANTASY CRYSTAL CHRONICLES 1.0.0's call a log helper of another body)
        {'size': 576, 'fingerprints': ['aa8a3dc16b30ea6c510161b632162019a41a95b81a71ccf909d439a08691b1b6', '57a283d159be07dc3178d4158ddecd7c4ebb34e6631a7965111c38c02724b2f2',
                                     'eb41f41ceeffc7e1428740e81625bc7b8aa12aa6823cf1fd4152e50e752e2d4f',
                                     '1ef244e58a3747e8662a00de83267f6eb3add6bdc8bb0f93639f08eada3e74bb'], 'cuts': [
            (0x168, '290140b9', '29fddf88', 'stream writer going to sleep: ldr w9,[x9] → ldar (read position after the store-release of "writer sleeping")')]},
    ]},
]}

# Adapted from seedds/nxnative, Copyright (c) 2026 nxnative contributors (MIT, see LICENSE).
# Path lifetime rule and supporting instruction decoders, seedds and Hanzhong Qi (c4a7586f2).
import struct
import nso_asm
from nso_match import Function, MatchError, _relative, _signed, locator_searches
from loader_census import adrp, got_values, ldr64


def _swsh_branch_target(words, off):
    w = words[off // 4]
    if (w & 0x7c000000) == 0x14000000:
        return off + _signed(w & 0x3ffffff, 26) * 4
    return None


def _swsh_path_counter(module, pointers, primary, secondary, subobject, retain_slot, release_slot):
    """Follow both virtual calls on the constructed path, including Release's final dispatch."""
    def body(address, size):
        if not address or module.functions.get(address) != address + size:
            raise MatchError('unexpected path reference method')
        return list(module.text[address // 4:(address + size) // 4])

    retain = pointers.get(secondary + retain_slot)
    release = pointers.get(secondary + release_slot)
    inc, dec = body(retain, 24), body(release, 48)
    counter = _dec_add_x_imm(inc[0])
    if not counter or counter[1] != 0:
        raise MatchError('path retain does not address a field of this')
    bias = counter[2]
    saved = dec[0] & 31
    if (bias < 8 or bias % 4 or subobject + bias >= 4096 or saved in (0, 31)
            or dec[:3] != [nso_asm.MOVX(saved, 0), nso_asm.SUBI(0, 0, subobject), nso_asm.ADDI(saved, saved, bias)]):
        raise MatchError('path retain and release disagree on the object or count')
    for address, loop, operation in ((counter[0], inc[1:5], 0x11000400), (saved, dec[3:7], 0x71000400)):
        value, status = loop[0] & 31, (loop[2] >> 16) & 31
        registers = {address, value, status}
        if (len(registers) != 3 or min(registers) == 0 or max(registers) >= 18
                or loop != [0x885ffc00 | address << 5 | value, operation | value << 5 | value,
                            0x8800fc00 | status << 16 | address << 5 | value, nso_asm.CBNZW(status, 12, 0)]):
            raise MatchError('expected an exclusive path reference increment or decrement')
    table, target = dec[8] & 31, ldr64(dec[9])
    if (inc[-1] != 0xd65f03c0 or dec[-1] != 0xd65f03c0 or dec[7] != 0x54000081  # b.ne ret
            or table in (0, 31) or dec[8] != nso_asm.LDRX(table, 0) or not target or target[1] != table
            or target[0] in (0, 31) or dec[10] != nso_asm.BR(target[0])):
        raise MatchError('missing path final release dispatch')
    return subobject + bias, pointers.get(primary + target[2])


def _swsh_path_tables(module, pointers, ctor, subobject):
    """Pair the two vptrs written from one relocated table with the zeroed count."""
    words, writes = _fn_written_regs(module, ctor, module.functions[ctor])

    def definition(register, before):
        return next((pos for pos in range(before - 1, -1, -1) if register in writes[pos]), None)

    def vptr(register, before):
        pos = definition(register, before)
        add = _dec_add_x_imm(words[pos]) if pos is not None else None
        if add:
            source = definition(add[1], pos)
            if source:
                page, load = adrp(words[source - 1], ctor + 4 * (source - 1)), ldr64(words[source])
                if page and load and load[:2] == (add[1], page[0]):
                    return pointers.get(page[1] + load[2]), add[2]
        return None, None

    tables = []
    for index, store in enumerate(words):
        owner = (store >> 5) & 31
        if store != nso_asm.STRX(store & 31, owner, subobject // 8):
            continue
        saved = definition(owner, index)
        if saved is None or words[saved] != nso_asm.MOVX(owner, 0):
            continue
        base, secondary = vptr(store & 31, index)
        if not base:
            continue
        for pos in range(saved + 1, index):
            zero, pair = words[pos], words[pos + 1]
            if (zero & 0xffc003ff != 0xb900001f | owner << 5
                    or pair != nso_asm.STP(pair & 31, (pair >> 10) & 31, owner, 0)):
                continue
            other, primary = vptr(pair & 31, pos + 1)
            if base == other and primary is not None:
                tables.append((base + primary, base + secondary, ((zero >> 10) & 0xfff) * 4))
    if len(tables) != 1:
        raise MatchError('expected a unique path constructor with two related vtables')
    primary, secondary, count = tables[0]
    if not (module.text_end <= primary < secondary - 16 < len(module.image) - 8) or struct.unpack_from('<q', module.image, secondary - 16)[0] != -subobject:
        raise MatchError('path secondary vtable has a different offset to top')
    return primary, secondary, count


def _swsh_path_lock(function, before, unlock):
    """Require the same manager lock around table lookup and erasure."""
    words, writes = _fn_written_regs(function.module, function.start, function.end)
    end = (unlock - function.start) // 4
    if not 0 < end <= len(words) - 3:
        raise MatchError('path unlock outside function')
    load, store, retry = words[end:end + 3]
    lock, status = (load >> 5) & 31, (store >> 16) & 31
    if (not 19 <= lock <= 28 or load != 0xc85f7c1f | lock << 5 or store != 0xc800fc1f | status << 16 | lock << 5
            or retry != nso_asm.CBNZW(status, 8, 0)):
        raise MatchError('missing path unlock loop')
    owners = _entry_x0_regs(words, writes)
    for index in range(before - 4):
        add = _dec_add_x_imm(words[index])
        if not add or add[0] != lock or add[1] not in owners[index]:
            continue
        test, busy, take, retry = words[index + 1:index + 5]
        if (test & ~31 == 0xc85ffc00 | lock << 5 and busy & 0xff00001f == 0xb5000000 | (test & 31)
                and take & 0xffe0ffe0 == 0xc8007c00 | lock << 5 and retry == nso_asm.CBNZW((take >> 16) & 31, 12, 0)
                and not any(lock in changed for changed in writes[index + 1:end])):
            return add[2], add[1], writes
    raise MatchError('missing path table lock')


def _swsh_path_lookup_flow(lookup, hit, miss, tail, output):
    """The miss must replace the same table entry and preserve the caller's result pointer."""
    words = lookup.words
    lock, manager, writes = _swsh_path_lock(lookup, hit - 4, lookup.start + tail * 4)

    def definition(register, before):
        for pos in range(before - 1, -1, -1):
            if register in writes[pos]:
                return pos
        raise MatchError('missing path argument')

    # Both find-or-insert calls pass the same manager member and stack key in x0/x1.
    first, second = hit - 4, tail - 2
    table = _dec_mov_x(words[definition(0, first)])
    key = _dec_add_x_imm(words[definition(1, first)])
    if (not table or not key or key[:2] != (1, 31) or not 19 <= table[1] <= 28
            or _dec_mov_x(words[definition(0, second)]) != table or _dec_add_x_imm(words[definition(1, second)]) != key):
        raise MatchError('path lookup and insertion do not use the same table and key')
    source = definition(table[1], first)
    member = _dec_add_x_imm(words[source])
    if not member or member[1] != manager or source != definition(table[1], second):
        raise MatchError('path table address changed before insertion')
    saved = definition(output, tail - 3)
    if words[saved] != nso_asm.MOVX(output, 8) or any(8 in changed for changed in writes[:saved]):
        raise MatchError('path lookup lost the indirect result pointer')

    # The expired path rejoins a null miss with a stale x0 and the stub's x8-x10.
    # Require fresh arguments before the first call, which kills the scratch registers.
    live = {0, 8, 9, 10}
    for pos, ins in enumerate(lookup._decoded()[miss:tail], miss):
        if words[pos] & 0xfc000000 == 0x94000000 and not live.intersection((0, 8)):
            return lock
        if _is_branch_or_ret(words[pos]):
            break
        reads, _ = ins.regs_access()
        if any(_reg_num(ins.reg_name(reg)) in live for reg in reads):
            break
        live -= writes[pos]
        if not live:
            return lock
    raise MatchError('path miss may consume registers changed by the hit stub')


def _swsh_path_erase(module, destroy, lock, find):
    if destroy not in module.functions:
        raise MatchError('missing path destructor')
    destructor, written = _fn_written_regs(module, destroy, module.functions[destroy])
    calls = [(pos, _bl_target(word, destroy + 4 * pos)) for pos, word in enumerate(destructor) if word & 0xfc000000 == 0x94000000]
    if len(calls) != 1 or calls[0][0] < 2 or calls[0][1] not in module.functions:
        raise MatchError('expected a single call to remove the path')
    call, erase = calls[0]
    if 1 not in _entry_x0_regs(destructor, written)[call]:
        raise MatchError('path destructor does not pass this to removal')

    # The two copies of the identity test must rejoin at the same unlink
    # and unlock blocks. Only the second copy has a branch back to the first.
    removal = Function(module, erase, [])
    words = removal.words
    checks = []
    for pos in range(1, len(words) - 3):
        load = ldr64(words[pos])
        if not load or words[pos - 1] != nso_asm.MOVX(load[1], 31):
            continue
        owner = (words[pos + 1] >> 16) & 31
        branch = _relative(words[pos + 2])
        if (words[pos + 1] == nso_asm.CMPR(load[0], owner) and nso_asm.MOVX(owner, 1) in words[:pos]
                and branch and words[pos + 2] & 0xff00001f == 0x54000001):
            checks.append((4 * pos, 4 * (pos + 2) + branch[1], load, owner))
    if len(checks) != 2 or checks[0][1:] != checks[1][1:]:
        raise MatchError('expected matching path identity tests')
    compare, unlock, load, owner = checks[0]
    second = checks[1][0]
    # The identity check must read the exact value field returned by the table's find-or-insert.
    result = [add for word in Function(module, find, []).words if (add := _dec_add_x_imm(word)) and add[0] == 0]
    if (len(result) != 1 or result[0][2] != load[2] or load[1] in (owner, 31)
            or words[second // 4 + 3] != nso_asm.B(second + 12, compare + 12)
            or _swsh_path_lock(removal, compare // 4, erase + unlock)[0] != lock
            or removal.branch_targets() & {erase + compare + 4, erase + compare + 8}
            or not compare + 16 < second
            or not second + 12 < unlock < compare + (1 << 20)):
        raise MatchError('inconsistent path removal control flow')
    return erase, (compare, second - 4, unlock, load[1], words[compare // 4], words[compare // 4 + 1])


def _locate_sword_shield_path_lifetime(module):
    """Recognize the intern table by its callers and the path type constructed on a miss."""
    text, pointers = module.text, got_values(module.image)
    fn_of, scan = locator_searches(module)
    matches = []
    for address in scan([nso_asm.LDRX(0, 0)]):
        index = address // 4
        # Return the slot value through the saved indirect-result register.
        if index + 7 >= len(text) or text[index + 1] & 0xfffffc1f != nso_asm.STRX(0, 0):
            continue
        output = (text[index + 1] >> 5) & 31
        bounds = fn_of(address)
        branch = _relative(text[index + 2])
        if not bounds or not 19 <= output <= 28 or not branch or text[index + 2] & 0xff00001f != 0xb4000000:  # cbz x0, miss
            continue
        start, end = bounds
        if address < start + 4 or address + 32 >= end:
            continue
        lookup = Function(module, start, [])
        words = lookup.words
        hit = (address - start) // 4 + 3
        find = _bl_target(words[hit - 4], address - 4)
        if (find not in module.functions or nso_asm.MOVX(output, 8) not in words[:hit - 4]
                or words[hit + 3] & 0xfc000000 != 0x14000000):
            continue
        # The path hash starts at 0xcbf29ce484222645, loaded into one register.
        if not any(words[pos:pos + 4] == [part | (word & 31) for part in (0xd284c8a0, 0xf2b08440, 0xf2d39c80, 0xf2f97e40)]
                   for pos, word in enumerate(words[:hit - 4]) if word & ~31 == 0xd284c8a0):
            continue
        miss = hit - 1 + branch[1] // 4
        unlock = _swsh_branch_target(text, address + 24)
        if unlock is None or not address + 28 <= start + miss * 4 < unlock < end:
            continue
        tail = (unlock - start) // 4
        path = words[tail - 1] & 31
        if (not 19 <= path <= 28 or path == output or words[tail - 1] != nso_asm.STRX(path, 0)
                or words[tail - 3] != nso_asm.STRX(path, output)
                or _bl_target(words[tail - 2], unlock - 8) != find):
            continue
        lock = _swsh_path_lookup_flow(lookup, hit, miss, tail, output)
        # The live hit and the newly constructed object use the same retain slot.
        # The original miss path releases the old result through that same vptr.
        calls = []
        for pos in range(hit, tail - 2):
            base = _dec_ldr_x_pre(words[pos])
            slot = ldr64(words[pos + 1])
            if (base and base[1] == 0 and slot and slot[1] == base[0] and words[pos + 2] == nso_asm.BLR(slot[0])):
                calls.append((pos, base[2], slot[2]))
        if len(calls) != 3:
            raise MatchError('incomplete path reference calls')
        (_, subobject, retain), (create, new_base, new_slot), (drop, old_base, release) = calls
        if (calls[0][0] != hit or not 0 < subobject < 256 or subobject % 8 or create <= miss
                or (new_base, new_slot) != (subobject, retain) or old_base != subobject or retain == release
                or words[create - 1] != nso_asm.MOVX(0, path) or words[drop - 2] != nso_asm.LDRX(0, output)
                or words[drop - 1] != 0xb40000a0  # cbz x0, skip the release and result clear
                or words[drop + 3] != nso_asm.STRX(31, output)
                or lookup.branch_targets() & {start + hit * 4 + 4, start + hit * 4 + 8}):
            raise MatchError('inconsistent path retain and release calls')
        ctors = [_bl_target(words[pos], start + pos * 4) for pos in range(miss + 2, create)
                 if words[pos - 2] == nso_asm.MOVX(0, path) and words[pos] & 0xfc000000 == 0x94000000]
        if len(ctors) != 1 or ctors[0] not in module.functions:
            raise MatchError('missing or ambiguous path constructor')
        primary, secondary, initialized = _swsh_path_tables(module, pointers, ctors[0], subobject)
        count, destroy = _swsh_path_counter(module, pointers, primary, secondary, subobject, retain, release)
        if count != initialized:
            raise MatchError('path reference count differs from its initializer')
        erase, removal = _swsh_path_erase(module, destroy, lock, find)
        found = {'hit': hit * 4, 'miss': miss * 4, 'load': words[hit], 'output': output, 'count': count, 'removal': removal}
        matches.append((start, found, {'erase': erase}))
    if len(matches) != 1:
        raise MatchError(f'expected one Sword/Shield intern table, got {len(matches)}')
    return matches[0]


def _sword_shield_path_lifetime_stub(ctx):
    # The last owner drops the count before taking the intern table lock.
    # A hit under that lock still points to allocated memory, but zero means
    # the destructor has committed to freeing it. Only retain a live entry.
    found = ctx.found
    hit = ctx.base + found['hit']
    compare, absent, unlock, node, load, check = found['removal']
    erase = ctx.others['erase']
    compare, absent, unlock = erase + compare, erase + absent, erase + unlock
    ctx.site(hit, struct.pack('<I', found['load']).hex())
    ctx.site(compare, struct.pack('<II', load, check).hex())
    ctx.site(absent, struct.pack('<I', nso_asm.MOVX(node, 31)).hex())

    entry = ctx.here()
    ctx.emit(nso_asm.ADDI(8, 0, found['count']))           # path reference count
    ctx.emit(0x885ffd09)                                    # ldaxr w9, [x8]
    ctx.emit(0x340000a9)                                    # cbz w9, expired
    ctx.emit(0x11000529)                                    # add w9, w9, #1
    ctx.emit(0x880afd09)                                    # stlxr w10, w9, [x8]
    ctx.emit(nso_asm.CBNZW(10, ctx.here(), entry + 4))
    ctx.emit(nso_asm.B(ctx.here(), hit + 12))              # original unlock branch
    ctx.emit(0xd5033f5f)                                    # expired: clrex
    ctx.emit(nso_asm.STRX(31, found['output']))            # clear the borrowed result before the miss path
    ctx.emit(nso_asm.B(ctx.here(), ctx.base + found['miss']))
    ctx.put(hit, [nso_asm.B(hit, entry)], 'retain an interned path only while its count is positive')

    # The old destructor checks pointer identity before erasing a replacement.
    # The replacement may itself have gone away. Both not-found paths must
    # unlock without dereferencing an end iterator. Reuse the second compare.
    ctx.put(compare, [0xb4000000 | node | ((unlock - compare) << 3), nso_asm.B(compare + 4, absent + 4)],
            'skip path removal for an empty chain and keep the identity check')
    ctx.put(absent, [nso_asm.B(absent, unlock)], 'unlock if the replacement path was already removed')


def _reg_num(name):
    if name in ('fp', 'x29', 'w29'): return 29
    if name in ('lr', 'x30', 'w30'): return 30
    if len(name) >= 2 and name[0] in ('x', 'w') and name[1:].isdigit():
        n = int(name[1:])
        if 0 <= n <= 30: return n
    return None


def _fn_written_regs(module, start, end):
    """Return (words, written_sets) for [start:end], treating bl/blr as clobbering x0..x18 and x30."""
    code = bytes(module.image[start:end])
    words = list(struct.unpack('<' + 'I' * (len(code) // 4), code))
    insns = list(module.md.disasm(code, start))
    if len(insns) * 4 != len(code):
        raise MatchError(f'undecodable instruction in function at {start:#x}')
    written = []
    for ins in insns:
        out = set()
        if ins.mnemonic in ('bl', 'blr'):
            out.update(range(19))
            out.add(30)
        _, ws = ins.regs_access()
        for r in ws:
            n = _reg_num(ins.reg_name(r))
            if n is not None: out.add(n)
        written.append(out)
    return words, written


def _dec_ldr_x_pre(w):
    if w & 0xffe00c00 == 0xf8400c00: return w & 31, (w >> 5) & 31, _signed((w >> 12) & 0x1ff, 9)
    return None


def _dec_add_x_imm(w):
    if w & 0xff800000 == 0x91000000:
        imm = (w >> 10) & 0xfff
        if w & (1 << 22): imm <<= 12
        return w & 31, (w >> 5) & 31, imm
    return None


def _dec_mov_x(w):
    if w & 0xffe0ffe0 == 0xaa0003e0 and (w & 31) != 31: return w & 31, (w >> 16) & 31
    return None


def _entry_x0_regs(words, written):
    """Return per-instruction sets of GP registers guaranteed to hold entry x0 before each instruction executes."""
    n = len(words)
    if n == 0: return []
    in_sets: list[frozenset[int] | None] = [None] * n
    in_sets[0] = frozenset((0,))
    work = [0]
    has_ind_br = False

    def run():
        nonlocal has_ind_br
        while work:
            k = work.pop()
            cur = in_sets[k]
            assert cur is not None
            w = words[k]
            mv = _dec_mov_x(w)
            if mv is not None and mv[0] != 31 and mv[1] in cur:
                out = cur | {mv[0]}
            else:
                out = cur - written[k]
            if w & 0xfc000000 == 0x14000000:                         # b target
                tgt = k + _signed(w & 0x3ffffff, 26)
                succs = (tgt,) if 0 <= tgt < n else ()
            elif w & 0xfffffc1f == 0xd61f0000:                       # br xN (jump table or tail call)
                has_ind_br = True
                succs = ()
            elif w & 0xfffffc1f == 0xd65f0000 or w & 0xffe0001f == 0xd4200000:   # ret / brk
                succs = ()
            elif w & 0xff000010 == 0x54000000 or w & 0x7e000000 == 0x34000000:   # b.cond / cbz / cbnz
                tgt = k + _signed((w >> 5) & 0x7ffff, 19)
                succs = tuple(s for s in (k + 1, tgt) if 0 <= s < n)
            elif w & 0x7e000000 == 0x36000000:                       # tbz / tbnz
                tgt = k + _signed((w >> 5) & 0x3fff, 14)
                succs = tuple(s for s in (k + 1, tgt) if 0 <= s < n)
            else:
                succs = (k + 1,) if k + 1 < n else ()
            for s in succs:
                prev = in_sets[s]
                nxt = out if prev is None else (prev & out)
                if nxt != prev:
                    in_sets[s] = nxt
                    work.append(s)

    run()
    if has_ind_br:
        # Any otherwise-unreachable block could be a jump-table target; propagate empty entry state from it.
        for k in range(n):
            if in_sets[k] is None:
                in_sets[k] = frozenset()
                work.append(k)
        run()
    return [s if s is not None else frozenset() for s in in_sets]


def _bl_target(w, pc):
    if (w & 0xfc000000) != 0x94000000:
        return None
    imm = w & 0x3ffffff
    if imm & (1 << 25):
        imm -= 1 << 26
    return pc + imm * 4


def _is_branch_or_ret(w):
    if (w & 0x7c000000) == 0x14000000:  # b / bl
        return True
    if (w & 0xff000010) == 0x54000000:  # b.cond
        return True
    if (w & 0x7e000000) in (0x34000000, 0x36000000):  # cbz/cbnz/tbz/tbnz
        return True
    if w in (0xd65f03c0, 0xd65f0bff, 0xd65f0fff):  # ret / retaa / retab
        return True
    return (w & 0xfffffc1f) in (0xd61f0000, 0xd63f0000)  # br / blr

sword_shield_path_lifetime = {
    'name': 'Pokémon Sword and Shield interned path lifetime',
    'anchor': 'path constructor, virtual retain/release and table removal under the lookup lock',
    'locate': _locate_sword_shield_path_lifetime,
    'others': ('erase',),
    'stub': _sword_shield_path_lifetime_stub,
    'reviewed': [{'hit': 0xc8, 'miss': 0xd8, 'load': 0xf8448c08, 'output': 20, 'count': 0x50,
                  'removal': (0x120, 0x160, 0x26c, 1, 0xf9400c29, 0xeb14013f)}],
}

sword_shield_path_binding = {
    'what': sword_shield_path_lifetime['name'], 'now': 'game', 'goal': 'engine', 'purpose': 'race',
    'blocked': 'only Sword 1.3.2 verified so far; Shield, Sword 1.0.0 and other Game Freak titles remain unchecked',
    'checked': 'Sword 1.3.2 on Mac, including the path vtables, shared reference count, final release and both removal paths',
    'why': 'The file loader can acquire a path whose last owner has already started destruction. Treat an expired entry as a miss and preserve any replacement.',
}

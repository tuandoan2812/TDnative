// Expose adjacent word indices to the shader compiler without changing
// load widths, memory operands or control flow. Operate on a private module.
#pragma once
#include <stdint.h>
#include <stdlib.h>

static inline unsigned vka_word_indices(uint32_t *w, size_t n) {
    enum { UInt = 21, Constant = 43, Add = 128, Shr = 194, And = 199, Label = 248 };
    if (n < 5 || w[0] != 0x07230203 || !w[3] || w[3] > 1000000) return 0;
    uint32_t bound = w[3];
    // Check instruction boundaries before making any change. A relaxed
    // intermediate may not carry all the bits of the original offset.
    for (size_t i = 5; i < n; ) {
        unsigned len = w[i] >> 16, op = w[i] & 65535;
        if (!len || len > n - i || (op == 71 && len >= 3 && !w[i + 2]) || op == 73) return 0;
        i += len;
    }
    const uint32_t **def = calloc(bound, sizeof *def);
    if (!def) return 0;
    unsigned changes = 0;
    uint32_t type = 0, small[4] = {0};
    const uint32_t *block = NULL;
    for (size_t i = 5; i < n; i += w[i] >> 16) {
        uint32_t *p = w + i;
        unsigned len = p[0] >> 16, op = p[0] & 65535;
        if (op == Label) block = p;
        if (op == UInt && len == 4 && p[2] == 32 && !p[3]) type = p[1];
        if (!type || len < 3 || p[1] != type || p[2] >= bound) continue;
        if (op == Constant && len == 4) {
            def[p[2]] = p;
            if (p[3] < 4) small[p[3]] = p[2];
        }
        if (!block || len != 5 || p[3] >= bound || p[4] >= bound) continue;
        if (op == And || op == Add) def[p[2]] = p;
        if (op != Shr || p[4] != small[2]) continue;
        const uint32_t *sum = def[p[3]];
        if (!sum || sum < block || (sum[0] & 65535) != Add) continue;
        const uint32_t *base = def[sum[3]], *delta = def[sum[4]];
        if (!base || base < block || p - base > 256 || (base[0] & 65535) != And ||
            !delta || (delta[0] & 65535) != Constant) continue;
        const uint32_t *mask = def[base[4]];
        unsigned bytes = delta[3];
        if (!mask || (mask[0] & 65535) != Constant || !bytes || bytes > 12 ||
            bytes % 4 || !small[bytes / 4] || mask[3] > UINT32_MAX - bytes) continue;
        // The AND bounds x, so x + bytes cannot wrap. For a multiple
        // of four the low bits do not affect the word increment.
        for (const uint32_t *q = base + 5; q < p; q += q[0] >> 16) {
            if (q[0] != (5u << 16 | Shr) || q[1] != type || q[3] != sum[3] || q[4] != small[2]) continue;
            p[0] = 5u << 16 | Add;
            p[3] = q[2];
            p[4] = small[bytes / 4];
            ++changes;
            break;
        }
    }
    free(def);
    return changes;
}

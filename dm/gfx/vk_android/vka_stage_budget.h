// The scratch blocks' retention budget (vka_dev.c "Scratch memory"): how many bytes of idle standard 16 MiB blocks a trim keeps. When DM_VK_SCRATCH_KEEP_MS > 0
// (live, default 2000), the target total working set (live plus idle standard blocks) is 64 MiB raised to the recent peak of standard blocks in use (open or not yet
// reached), capped at 128 MiB (8 blocks). Each step above 64 MiB (80, 96, 112, 128 MiB) stays active for its trailing keep_ms window, then drops cleanly to the highest
// step still within keep_ms and back to 64 MiB once quiet. The idle limit is max(64 MiB, target - live), so recently used blocks stay ready without double-counting
// active and idle blocks, and heavy in-flight bursts above 128 MiB never drop below the 64 MiB baseline floor. 0 (or less) keeps the fixed 64 MiB idle budget. Blocks
// larger than 16 MiB (one request's own) are never reused, never kept when idle, and never count as demand.
// Free of Vulkan so the unit test (dm/host/tests/t_android_stage_budget.c) can check it
#ifndef VKA_STAGE_BUDGET_H
#define VKA_STAGE_BUDGET_H
#include <stdint.h>

#define VKSB_STD (16ull << 20)
#define VKSB_FLOOR (4 * VKSB_STD)
#define VKSB_CAP (8 * VKSB_STD)
#define VKSB_STEPS 4

typedef struct { uint64_t seen[VKSB_STEPS]; uint8_t active; } vksb;   // last time (ns) each step (80, 96, 112, 128 MiB) was reached; active bitmask

// A block's bytes as standard demand: its size when it is a standard block, 0 when it is larger
static inline uint64_t vksb_std(uint64_t size) { return size <= VKSB_STD ? size : 0; }
// Live standard bytes after moving a retiring batch of `retired` standard bytes to the busy list: if its timeline value is already reached, those blocks are now idle
static inline uint64_t vksb_retire_live(uint64_t live, uint64_t retired, int done) {
    return done ? (live > retired ? live - retired : 0) : live;
}
// Whether an idle block may be reused for a request of `need` bytes: standard blocks only (oversized blocks are always freed when idle)
static inline int vksb_reuse(uint64_t size, uint64_t need) { return size <= VKSB_STD && size >= need; }
// Idle standard bytes allowed alongside `live` active standard bytes: max(64 MiB, budget - live)
static inline uint64_t vksb_idle_limit(uint64_t live, uint64_t budget) {
    uint64_t rem = budget > live ? budget - live : 0;
    return rem > VKSB_FLOOR ? rem : VKSB_FLOOR;
}
// Whether an idle block stays: a standard block that fits in the idle limit beside idle bytes kept before it
static inline int vksb_keep(uint64_t size, uint64_t live, uint64_t idle, uint64_t budget) {
    uint64_t lim = vksb_idle_limit(live, budget);
    return size <= VKSB_STD && idle <= lim && size <= lim - idle;
}
// One look at the standard blocks in use (live bytes) at now_ns; returns the target working-set budget in [64 MiB, 128 MiB]
static inline uint64_t vksb_observe(vksb *s, uint64_t now_ns, int keep_ms, uint64_t live) {
    if (keep_ms <= 0) { *s = (vksb){0}; return VKSB_FLOOR; }
    uint64_t w = (uint64_t)keep_ms * 1000000ull;
    uint64_t budget = VKSB_FLOOR;
    for (int i = 0; i < VKSB_STEPS; i++) {
        uint64_t lo = (uint64_t)(4 + i) * VKSB_STD;
        uint64_t step = lo + VKSB_STD;
        uint8_t bit = (uint8_t)(1u << i);
        if (live > lo) {
            s->seen[i] = now_ns;
            s->active |= bit;
            budget = step;
        } else if (s->active & bit) {
            if (now_ns < s->seen[i]) s->seen[i] = now_ns;
            if (now_ns - s->seen[i] < w) budget = step;
            else s->active &= (uint8_t)~bit;
        }
    }
    return budget;
}
#endif

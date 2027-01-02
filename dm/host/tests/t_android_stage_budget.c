// The scratch blocks' retention budget (dm/gfx/vk_android/vka_stage_budget.h): 64 MiB, raised to the recent peak of standard blocks in use (at most 128 MiB total,
// live + idle) for DM_VK_SCRATCH_KEEP_MS, and never reusing or keeping a block larger than 16 MiB
#include <stdio.h>
#include "../../gfx/vk_android/vka_stage_budget.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)
#define MB (1ull << 20)
#define MS 1000000ull

// What sblk_trim keeps of idle blocks of these sizes (in list order) under a total budget with `live` standard bytes active
static uint64_t kept(const uint64_t *sz, int n, uint64_t live, uint64_t budget, int *nkept) {
    uint64_t idle = 0; *nkept = 0;
    for (int i = 0; i < n; i++) if (vksb_keep(sz[i], live, idle, budget)) { idle += sz[i]; ++*nkept; }
    return idle;
}

int main(void) {
    const int K = 2000; const uint64_t W = K * MS, T0 = 10000 * MS;
    vksb s = {0}; uint64_t b;

    // off: 0 or a negative keep is the fixed 64 MiB whatever the demand, and clears the state
    CHECK(vksb_observe(&s, T0, 0, 128 * MB) == 64 * MB && !s.active, "keep 0");
    CHECK(vksb_observe(&s, T0, -5, 300 * MB) == 64 * MB && !s.active, "negative keep");

    // below the floor, at it, between, at the cap and above it
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 32 * MB) == 64 * MB, "below 64 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 64 * MB) == 64 * MB, "exactly 64 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 64 * MB + 1) == 80 * MB, "just above 64 MiB rounds to 80 MiB step");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 80 * MB) == 80 * MB, "exactly 80 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 96 * MB) == 96 * MB, "exactly 96 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 112 * MB) == 112 * MB, "exactly 112 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 128 * MB) == 128 * MB, "exactly 128 MiB");
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 300 * MB) == 128 * MB, "capped at 128 MiB");

    // exact trailing window: a peak of 80 MiB holds through keep_ms - 1 ns and drops at keep_ms
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, 80 * MB) == 80 * MB, "raised to the peak");
    CHECK(vksb_observe(&s, T0 + (K - 1) * MS, K, 0) == 80 * MB, "held at keep_ms - 1 ms");
    CHECK(vksb_observe(&s, T0 + W - 1, K, 0) == 80 * MB, "held 1 ns before keep_ms");
    CHECK(vksb_observe(&s, T0 + W, K, 0) == 64 * MB && !s.active, "dropped at exact keep_ms");
    // exact step-down: 128 MiB at 0 ms, 80 MiB at 1500 ms -> 80 MiB at 2001 ms, 64 MiB at 3501 ms
    s = (vksb){0};
    CHECK(vksb_observe(&s, 0, K, 128 * MB) == 128 * MB, "128 MiB at 0 ms");
    CHECK(vksb_observe(&s, 1500 * MS, K, 80 * MB) == 128 * MB, "128 MiB still active at 1500 ms");
    CHECK(vksb_observe(&s, 1999 * MS, K, 0) == 128 * MB, "128 MiB still active at 1999 ms");
    CHECK(vksb_observe(&s, 2001 * MS, K, 0) == 80 * MB, "steps down to 80 MiB at 2001 ms");
    CHECK(vksb_observe(&s, 3499 * MS, K, 0) == 80 * MB, "80 MiB still active at 3499 ms");
    CHECK(vksb_observe(&s, 3501 * MS, K, 0) == 64 * MB, "drops to 64 MiB at 3501 ms");
    // steady demand keeps the budget across arbitrary intervals < keep_ms
    s = (vksb){0};
    for (uint64_t t = 0; t < 10 * W; t += 700 * MS) b = vksb_observe(&s, T0 + t, K, 96 * MB);
    CHECK(b == 96 * MB, "steady demand holds: %llu", (unsigned long long)(b / MB));

    // non-monotonic clock read: no underflow, step stays active and expires keep_ms after the clamped time
    s = (vksb){0}; vksb_observe(&s, T0 + W / 2, K, 80 * MB);
    CHECK(vksb_observe(&s, T0, K, 0) == 80 * MB && s.seen[0] == T0, "earlier time clamps without underflow");
    CHECK(vksb_observe(&s, T0 + W - 1, K, 0) == 80 * MB, "held through keep_ms - 1 from clamped time");
    CHECK(vksb_observe(&s, T0 + W, K, 0) == 64 * MB, "expires keep_ms after clamped time");
    s = (vksb){0}; vksb_observe(&s, T0, K, 80 * MB);
    CHECK(vksb_observe(&s, 0, K, 0) == 80 * MB && s.seen[0] == 0, "time 0 after a later one");

    // turned off and on again live: off clears, on starts from 64 MiB
    s = (vksb){0}; vksb_observe(&s, T0, K, 128 * MB); vksb_observe(&s, T0 + MS, 0, 128 * MB);
    CHECK(vksb_observe(&s, T0 + 2 * MS, K, 0) == 64 * MB, "re-enabled starts at the floor");

    // demand counts standard blocks only: a 144 MiB or 32 MiB block adds nothing
    uint64_t live = vksb_std(16 * MB) + vksb_std(144 * MB) + vksb_std(32 * MB) + vksb_std(16 * MB) + vksb_std(4 * MB);
    CHECK(live == 36 * MB, "standard demand %llu MiB", (unsigned long long)(live / MB));
    s = (vksb){0}; CHECK(vksb_observe(&s, T0, K, live) == 64 * MB, "oversized blocks do not raise the budget");
    // oversized idle blocks are never reused (even for small or large requests) and never kept
    CHECK(!vksb_reuse(144 * MB, 1024) && !vksb_reuse(144 * MB, 32 * MB), "oversized 144 MiB block never reused");
    CHECK(vksb_reuse(16 * MB, 1024) && vksb_reuse(16 * MB, 16 * MB) && !vksb_reuse(16 * MB, 16 * MB + 1), "standard block reuse bounds");
    CHECK(!vksb_keep(16 * MB + 1, 0, 0, 128 * MB) && !vksb_keep(144 * MB, 0, 0, UINT64_MAX), "oversized not kept");
    // idle limit = max(64 MiB, budget - live): avoids double-counting active + idle AND never drops below the 64 MiB baseline floor under heavy >128 MiB in-flight bursts
    CHECK(vksb_idle_limit(0, 128 * MB) == 128 * MB && vksb_idle_limit(16 * MB, 128 * MB) == 112 * MB, "idle limit below floor");
    CHECK(vksb_idle_limit(64 * MB, 128 * MB) == 64 * MB && vksb_idle_limit(160 * MB, 128 * MB) == 64 * MB, "heavy live keeps 64 MiB baseline floor");
    CHECK(vksb_keep(16 * MB, 64 * MB, 48 * MB, 128 * MB) && !vksb_keep(16 * MB, 64 * MB, 64 * MB, 128 * MB), "live 64 + idle 64 reaches 128 MiB cap");
    CHECK(vksb_keep(16 * MB, 160 * MB, 48 * MB, 128 * MB) && !vksb_keep(16 * MB, 160 * MB, 64 * MB, 128 * MB), "live 160 still keeps 64 MiB idle floor without thrash");
    const uint64_t idle[] = {16 * MB, 144 * MB, 16 * MB, 16 * MB, 32 * MB, 16 * MB, 16 * MB, 16 * MB, 16 * MB, 16 * MB};
    int nk; uint64_t k = kept(idle, 10, 0, 128 * MB, &nk);
    CHECK(k == 128 * MB && nk == 8, "128 MiB with 0 live keeps 8 standard blocks: %llu MiB in %d", (unsigned long long)(k / MB), nk);
    k = kept(idle, 10, 16 * MB, 128 * MB, &nk);
    CHECK(k == 112 * MB && nk == 7, "128 MiB with 16 live keeps 7 idle blocks (128 total): %llu MiB in %d", (unsigned long long)(k / MB), nk);
    k = kept(idle, 10, 160 * MB, 128 * MB, &nk);
    CHECK(k == 64 * MB && nk == 4, "128 MiB with 160 live keeps 4 idle blocks (baseline floor): %llu MiB in %d", (unsigned long long)(k / MB), nk);
    k = kept(idle, 10, 0, 64 * MB, &nk);
    CHECK(k == 64 * MB && nk == 4, "64 MiB with 0 live keeps 4 standard blocks: %llu MiB in %d", (unsigned long long)(k / MB), nk);

    // retiring an already-completed upload batch: peak is observed while open, then completed retiring blocks are excluded from trim's live bytes
    s = (vksb){0};
    b = vksb_observe(&s, T0, K, 128 * MB);
    uint64_t trim_live = vksb_retire_live(128 * MB, 128 * MB, 1);
    k = kept(idle, 10, trim_live, b, &nk);
    CHECK(b == 128 * MB && trim_live == 0 && k == 128 * MB && nk == 8, "completed 8-block upload batch retains all 8 blocks: %llu MiB in %d", (unsigned long long)(k / MB), nk);
    // partial: 2 live submission blocks + 6 completed upload blocks -> trim_live = 32 MiB, keeps 96 MiB (6 blocks)
    trim_live = vksb_retire_live(128 * MB, 96 * MB, 1);
    k = kept(idle, 10, trim_live, b, &nk);
    CHECK(trim_live == 32 * MB && k == 96 * MB && nk == 6, "mixed live + completed upload batch keeps 6 idle blocks: %llu MiB in %d", (unsigned long long)(k / MB), nk);
    // not yet completed (udone < value) keeps full live count, and disabled observe (live == 0) clamps without underflow
    CHECK(vksb_retire_live(128 * MB, 96 * MB, 0) == 128 * MB && vksb_retire_live(0, 64 * MB, 1) == 0, "in-flight and disabled retire live bounds");

    if (fails) { printf("t_android_stage_budget: %d failed\n", fails); return 1; }
    printf("t_android_stage_budget: ok\n");
    return 0;
}

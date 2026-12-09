// GPU breadcrumbs, the pure half (vka_exec.c "GPU breadcrumbs", DM_VK_CRUMBS; checked by dm/host/tests/t_android_crumbs.c): what each number the GPU writes stands for,
// the text of a crumb in the hang report, the fence a crumb belongs to, the report's copy of a lane, and its summary of the present's crumbs. No Vulkan, so it runs on the Mac
#ifndef VKA_CRUMBS_H
#define VKA_CRUMBS_H
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum { CR_PART_BEGIN = 1, CR_PART_END, CR_DISPATCH, CR_PASS_END, CR_GATE, CR_PRESENT };   // (CR_GATE: past a gate's wait, level 1; CR_PRESENT: the present's own lane)
enum { CRP_START, CRP_STAGE, CRP_END, CRP_GEN_END };   // where in the present's command buffer: its top, between two stages, its bottom; CRP_GEN_END: the bottom of frame generation's own command buffer (the present's copy comes after it)

typedef struct {
    uint64_t fence, q, key, frame;   // fence: the submission it belongs to (0: not known yet); key: a dispatch's shader, a pass's size, a gate, a present's ticket
    uint32_t kind, part, pos;        // pos: CRP_* for a present
    const char *stage;               // a present's stage (a string literal)
} crumb_t;

// The fence a crumb recorded now belongs to: the replay's reserved one (cur), else the commit's own while it records its end crumb (open), else not known yet (0).
// A part that starts before its submission's fence is taken (reserved at commit) used to read the one committed before it
static inline uint64_t crumb_fence_for(uint64_t cur, uint64_t committing, int open) { return cur ? cur : open ? committing : 0; }

static inline void crumb_rec(crumb_t *ring, uint32_t n, uint32_t id, uint64_t fence, uint64_t q, uint64_t frame, int kind, uint32_t part, uint64_t key) {
    ring[id % n] = (crumb_t){.fence = fence, .q = q, .key = key, .frame = frame, .kind = (uint32_t)kind, .part = part};
}
// The present's crumb: key is its ticket (the number of "present N" in the trace), fence its picture's submission (the present waits for it only while present_order() holds)
static inline void crumb_present_rec(crumb_t *ring, uint32_t n, uint32_t id, uint64_t ticket, uint64_t frame, int pos, const char *stage, uint64_t fence) {
    ring[id % n] = (crumb_t){.fence = fence, .key = ticket, .frame = frame, .kind = CR_PRESENT, .pos = (uint32_t)pos, .stage = stage};
}
// The commit took its fence: the crumbs recorded since the last commit (ids from..to) that had none carry it. Only the ids the ring still holds are scanned (older ones are
// overwritten); returns how many slots it looked at
static inline uint32_t crumb_assign(crumb_t *ring, uint32_t n, uint32_t from, uint32_t to, uint64_t fence) {
    if (to < from) return 0;
    if (to - from >= n) from = to - n + 1;
    uint32_t seen = 0;
    for (uint32_t i = from; i <= to && i >= from; i++, seen++) if (!ring[i % n].fence && ring[i % n].kind != CR_PRESENT) ring[i % n].fence = fence;
    return seen;
}

static inline void crumb_text(char *out, size_t n, uint32_t id, const char *what, const crumb_t *c) {
    static const char *const kn[] = {"?", "part start", "part end", "before a dispatch of", "after a render pass of", "past the GPU wait for the CPU of gate"};
    if (c->kind == CR_PRESENT) {
        char st[64] = ""; if (c->pos == CRP_STAGE || (c->pos != CRP_GEN_END && c->stage && strcmp(c->stage, "start") && strcmp(c->stage, "end"))) snprintf(st, sizeof st, " stage %s", c->stage ? c->stage : "?");
        snprintf(out, n, "breadcrumb %u (%s): present%s%s, present %llu, frame %llu (its picture's submission: %llu)", id, what, c->pos == CRP_START ? " start" : c->pos == CRP_END ? " end" : c->pos == CRP_GEN_END ? " frame generation end" : "", st,
                 (unsigned long long)c->key, (unsigned long long)c->frame, (unsigned long long)c->fence);
        return;
    }
    char k[48] = "", sub[48];
    if (c->kind == CR_DISPATCH) snprintf(k, sizeof k, " %016llx", (unsigned long long)c->key);
    else if (c->kind == CR_PASS_END) snprintf(k, sizeof k, " %ux%u", (unsigned)(c->key >> 32), (unsigned)c->key);
    else if (c->kind == CR_GATE) snprintf(k, sizeof k, " %llu", (unsigned long long)c->key);
    if (c->fence) snprintf(sub, sizeof sub, "%llu", (unsigned long long)c->fence); else snprintf(sub, sizeof sub, "not yet known");
    snprintf(out, n, "breadcrumb %u (%s): %s%s, submission %s (queue serial %llu, frame %llu), part %u", id, what, c->kind < 6 ? kn[c->kind] : "?", k, sub,
             (unsigned long long)c->q, (unsigned long long)c->frame, c->part);
}

// One lane as the hang report reads it: the crumbs' meaning and the words the GPU wrote, copied together. The caller holds the lock the writers take for each new number and
// its entry (vka_exec.c g_crumb_mu). A number reaches the GPU only after its entry is in place, so no word in the copy is newer than hi, and each number lo..hi has its own
// entry in ring. Formatted from the live ring, a number could be printed with the entry of the one that took its slot meanwhile
typedef struct { uint32_t lo, hi, last; } crumb_snap_t;   // the numbers the ring still holds, and the newest of them found in the words (0: none)
static inline crumb_snap_t crumb_snap(crumb_t *ring, uint32_t *words, const crumb_t *live, const volatile uint32_t *mem, uint32_t n, uint32_t hi) {
    crumb_snap_t s = {hi > n ? hi - n + 1 : 1, hi, 0};
    memcpy(ring, live, n * sizeof *ring);
    for (uint32_t i = 0; i < n; i++) { uint32_t v = words[i] = mem[i]; if (v >= s.lo && v <= hi && v > s.last) s.last = v; }
    return s;
}

// The report's last line on the present lane: the last crumb observed in host memory and the next one recorded (last: NULL when none was observed; next: NULL when there is
// none). It names no place where the GPU stopped, because the crumbs cannot show one: work recorded after a crumb can run before the crumb is visible, and Vulkan leaves
// mapped memory undefined after a device loss (docs/reference/rendering.md "Present crumbs")
static inline void crumb_present_at(char *out, size_t n, const crumb_t *c) {
    char at[64];
    if (c->pos == CRP_START) snprintf(at, sizeof at, "start%s", c->stage && !strcmp(c->stage, "frame generation") ? " of frame generation" : "");
    else if (c->pos == CRP_END) snprintf(at, sizeof at, "end");
    else if (c->pos == CRP_GEN_END) snprintf(at, sizeof at, "end of frame generation");
    else snprintf(at, sizeof at, "stage %s", c->stage ? c->stage : "?");
    snprintf(out, n, "present %llu (frame %llu), %s", (unsigned long long)c->key, (unsigned long long)c->frame, at);
}
static inline void crumb_present_summary(char *out, size_t n, const crumb_t *last, const crumb_t *next) {
    char a[128] = "none", b[128] = "none";
    if (last) crumb_present_at(a, sizeof a, last);
    if (next) crumb_present_at(b, sizeof b, next);
    snprintf(out, n, "last observed: %s; next recorded: %s. This does not show where the GPU stopped: later work can run before a crumb is visible, and a lost device can leave this memory undefined", a, b);
}
#endif

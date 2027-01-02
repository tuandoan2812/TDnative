// The shader scan's bookkeeping (vka_scan.c, DM_VK_FS_SCAN): which shaders of a frame are tried, in which order, and what leaving one out changed in the picture.
// Free of Vulkan, so the unit test builds it on any host (dm/host/tests/t_android_scan.c)
#pragma once
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

enum { VKSC_MAX = 512, VKSC_TW = 320, VKSC_TH = 180, VKSC_COLS = 10, VKSC_ROWS = 10, VKSC_STEP = 12 };   // VKSC_STEP: a channel sum (of 765) further apart than this times 3 is a change

typedef struct { uint64_t key; int is_vs; uint32_t draws, zwrites, w, h; } vksc_ent;   // is_vs: a draw with no pixel shader, named by its vertex shader
typedef struct { vksc_ent e[VKSC_MAX]; int n, full; } vksc_list;

static inline vksc_ent *vksc_find(vksc_list *l, uint64_t key, int is_vs) {
    for (int i = 0; i < l->n; i++) if (l->e[i].key == key && l->e[i].is_vs == is_vs) return &l->e[i];
    return NULL;
}
// Which draws belong to the logged frame, by the frame of the submission being recorded (vka_exec_frame): the replay runs behind the game's thread, so the game's next frame
// beginning does not mean that the logged one is recorded. < 0: before it, 0: in it, > 0: the replay is past it, so the list is whole
static inline int vksc_when(uint64_t target, uint64_t recorded) { return recorded < target ? -1 : recorded > target; }
static inline int vksc_note(vksc_list *l, uint64_t key, int is_vs, int zwrite, uint32_t w, uint32_t h) {
    vksc_ent *e = vksc_find(l, key, is_vs); int first = 0;   // 1 = the shader is new to the list
    if (!e) { if (l->n == VKSC_MAX) { l->full = 1; return 0; } first = 1; e = &l->e[l->n++]; *e = (vksc_ent){key, is_vs, 0, 0, w, h}; }
    e->draws++; e->zwrites += zwrite != 0; return first;
}
// Lighting, mask and full-screen draws first (no depth written), then the materials; each group by fewest draws, then by key, so that a run's order can be repeated
static inline int vksc_cmp(const void *a_, const void *b_) {
    const vksc_ent *a = a_, *b = b_; int za = a->zwrites != 0, zb = b->zwrites != 0;
    if (za != zb) return za - zb;
    if (a->draws != b->draws) return a->draws < b->draws ? -1 : 1;
    if (a->key != b->key) return a->key < b->key ? -1 : 1;
    return a->is_vs - b->is_vs;
}
static inline void vksc_sort(vksc_list *l) { qsort(l->e, (size_t)l->n, sizeof l->e[0], vksc_cmp); }

// An RGB8 picture averaged down to a VKSC_TW x VKSC_TH tile
static inline void vksc_tile(const uint8_t *rgb, int w, int h, uint8_t *out) {
    for (int y = 0; y < VKSC_TH; y++) for (int x = 0; x < VKSC_TW; x++) {
        int x0 = x * w / VKSC_TW, x1 = (x + 1) * w / VKSC_TW, y0 = y * h / VKSC_TH, y1 = (y + 1) * h / VKSC_TH; uint32_t s[3] = {0}, n = 0;
        if (x1 <= x0) x1 = x0 + 1; if (y1 <= y0) y1 = y0 + 1;
        for (int j = y0; j < y1; j++) for (int i = x0; i < x1; i++, n++) { const uint8_t *p = rgb + ((size_t)j * w + i) * 3; s[0] += p[0]; s[1] += p[1]; s[2] += p[2]; }
        for (int c = 0; c < 3; c++) out[(y * VKSC_TW + x) * 3 + c] = (uint8_t)(s[c] / n);
    }
}
typedef struct { int brighter, darker, x0, y0, x1, y1; } vksc_diff;   // pixels of the tile; the box holds the brighter ones (x1, y1 exclusive), in tile pixels
static inline vksc_diff vksc_compare(const uint8_t *base, const uint8_t *t) {
    vksc_diff d = {0, 0, VKSC_TW, VKSC_TH, 0, 0};
    for (int y = 0; y < VKSC_TH; y++) for (int x = 0; x < VKSC_TW; x++) {
        const uint8_t *a = base + (y * VKSC_TW + x) * 3, *b = t + (y * VKSC_TW + x) * 3; int v = (b[0] + b[1] + b[2]) - (a[0] + a[1] + a[2]);
        if (v > VKSC_STEP * 3) { d.brighter++; if (x < d.x0) d.x0 = x; if (y < d.y0) d.y0 = y; if (x + 1 > d.x1) d.x1 = x + 1; if (y + 1 > d.y1) d.y1 = y + 1; }
        else if (v < -VKSC_STEP * 3) d.darker++;
    }
    if (!d.brighter) d.x0 = d.y0 = 0;
    return d;
}

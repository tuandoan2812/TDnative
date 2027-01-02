// The shader scan's bookkeeping (dm/gfx/vk_android/vka_scan.h): the list of a frame's shaders, the order they are tried in, the tiles and what is told apart in them
#include "../../gfx/vk_android/vka_scan.h"
#include <stdio.h>

static int checks, fails;
#define CHECK(c) do { checks++; if (!(c)) { fails++; fprintf(stderr, "FAIL %d: %s\n", __LINE__, #c); } } while (0)

static void t_list(void) {
    static vksc_list l;
    for (int i = 0; i < 5; i++) vksc_note(&l, 0x10, 0, 1, 848, 480);   // a material
    vksc_note(&l, 0x20, 0, 0, 848, 480); vksc_note(&l, 0x20, 0, 0, 848, 480);   // a light
    vksc_note(&l, 0x30, 0, 0, 424, 240);   // a full-screen pass
    vksc_note(&l, 0x20, 1, 0, 848, 480);   // a vertex-only draw whose key is a pixel shader's too
    CHECK(l.n == 4); CHECK(vksc_find(&l, 0x10, 0)->draws == 5 && vksc_find(&l, 0x10, 0)->zwrites == 5); CHECK(!vksc_find(&l, 0x10, 1));
    vksc_sort(&l);
    CHECK(l.e[0].key == 0x20 && l.e[0].is_vs); CHECK(l.e[1].key == 0x30 && l.e[1].w == 424); CHECK(l.e[2].key == 0x20 && l.e[2].draws == 2); CHECK(l.e[3].key == 0x10);
    l.n = 0; for (uint64_t k = 1; k <= VKSC_MAX + 3; k++) vksc_note(&l, k, 0, 0, 1, 1);
    CHECK(l.n == VKSC_MAX && l.full);
    l.n = 0; CHECK(vksc_note(&l, 1, 0, 0, 1, 1) == 1 && !vksc_note(&l, 1, 0, 0, 1, 1) && vksc_note(&l, 1, 1, 0, 1, 1) == 1);   // new to the list, or not
}
// The replay runs behind the game: draws of the frame before the logged one are not in it, and the list is whole only at a draw of a later frame
static void t_when(void) {
    static vksc_list l; uint64_t rec[] = {99, 99, 100, 100, 100, 101}; int past = 0;
    for (int i = 0; i < 6; i++) { int w = vksc_when(100, rec[i]); if (w > 0) past++; if (!w) { CHECK(!past); vksc_note(&l, (uint64_t)i, 0, 0, 1, 1); } }
    CHECK(l.n == 3 && past == 1); CHECK(!vksc_find(&l, 0, 0) && vksc_find(&l, 4, 0) && !vksc_find(&l, 5, 0));
}
static void t_tile(void) {
    int w = 1920, h = 1080; uint8_t *a = malloc((size_t)w * h * 3), *b = malloc((size_t)w * h * 3);
    static uint8_t ta[VKSC_TW * VKSC_TH * 3], tb[VKSC_TW * VKSC_TH * 3];
    memset(a, 60, (size_t)w * h * 3); memcpy(b, a, (size_t)w * h * 3);
    for (int y = 240; y < 480; y++) memset(a + ((size_t)y * w + 900) * 3, 20, 240 * 3);   // a dark patch only the first picture has
    vksc_tile(a, w, h, ta); vksc_tile(b, w, h, tb);
    CHECK(tb[0] == 60 && ta[(60 * VKSC_TW + 170) * 3] == 20);
    vksc_diff d = vksc_compare(ta, tb);
    CHECK(d.brighter == 40 * 40 && !d.darker); CHECK(d.x0 == 150 && d.x1 == 190 && d.y0 == 40 && d.y1 == 80);
    d = vksc_compare(tb, ta); CHECK(!d.brighter && d.darker == 40 * 40 && !d.x0 && !d.x1);
    d = vksc_compare(ta, ta); CHECK(!d.brighter && !d.darker);
    vksc_tile(b, 100, 50, tb); CHECK(tb[0] == 60 && tb[sizeof tb - 1] == 60);   // a picture smaller than the tile
    free(a); free(b);
}
int main(void) { t_list(); t_when(); t_tile(); printf("t_android_scan: %d checks, %d failed\n", checks, fails); return fails != 0; }

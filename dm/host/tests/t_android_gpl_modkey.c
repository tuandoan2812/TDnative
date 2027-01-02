// The graphics pipeline library keys' stage identity (dm/gfx/vk_android/vka_gpl_modkey.h with vka_mod_lease.h; vka_pso.c gpl_link_parts): the same key after a module
// is released and made again, different keys when the driver hands a released handle to another shader, the early and late depth twins of one pixel module apart,
// and keys compared byte for byte as the library map does (zeroed first: no padding left to differ)
#include <stdio.h>
#include <string.h>
#include "../../gfx/vk_android/vka_mod_lease.h"
#include "../../gfx/vk_android/vka_gpl_modkey.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

typedef struct { uint64_t mod; uint32_t pin, afunc; uint64_t layout; uint8_t samples, a2c; } fskey;   // as vka_pso.c's, padding after a2c
static uint64_t g_id;
static uint64_t hold(vka_mod_lease *l, uint64_t made) { uint64_t h = 0, d; if (vka_ml_get(l, &h) == 0) h = vka_ml_put(l, made, 0, &g_id, &d); return h; }
static void fill(fskey *k, const vka_mod_lease *l, int late, unsigned char junk) {
    memset(k, junk, sizeof *k);   // what a stack slot held before
    memset(k, 0, sizeof *k);
    k->mod = vka_gpl_modkey(l->id, late); k->pin = 64; k->layout = 0xabc; k->samples = 1;
}

int main(void) {
    vka_mod_lease a = {0}, b = {0}; fskey k1, k2;
    hold(&a, 0x1234); fill(&k1, &a, 0, 0x11);
    vka_ml_drop(&a, 1);
    hold(&a, 0x5678); fill(&k2, &a, 0, 0x22);
    CHECK(!memcmp(&k1, &k2, sizeof k1), "released and made again (another handle): the same key");
    vka_ml_drop(&a, 1);
    // The driver gives shader A's released handle to shader B
    hold(&b, 0x1234); fill(&k2, &b, 0, 0x33);
    CHECK(memcmp(&k1, &k2, sizeof k1), "a handle used again by another shader: another key");
    CHECK(vka_gpl_modkey(a.id, 0) != vka_gpl_modkey(b.id, 0) && vka_gpl_modkey(a.id, 0) != vka_gpl_modkey(b.id, 1) && vka_gpl_modkey(a.id, 1) != vka_gpl_modkey(b.id, 0), "ids of two leases never meet");
    // One pixel module, its twin without early depth tests
    fill(&k1, &b, 0, 0x44); fill(&k2, &b, 1, 0x44);
    CHECK(memcmp(&k1, &k2, sizeof k1), "early and late twins: other keys");
    CHECK(vka_gpl_modkey(b.id, 0) && vka_gpl_modkey(b.id, 1), "a known id never gives the unknown key");
    CHECK(vka_gpl_modkey(0, 0) == 0 && vka_gpl_modkey(0, 1) == 0, "no id: 0 (made whole)");
    // Byte comparison: the same fields after different stack contents
    fill(&k1, &b, 1, 0x55); fill(&k2, &b, 1, 0xaa);
    CHECK(!memcmp(&k1, &k2, sizeof k1), "zeroed keys: padding equal");
    if (fails) { printf("t_android_gpl_modkey: %d failures\n", fails); return 1; }
    printf("t_android_gpl_modkey: ok\n");
    return 0;
}

// A shader module's holds (dm/gfx/vk_android/vka_mod_lease.h; vka_shader.c slot_get / vka_mods_release): counted holds, the release only at the last one, the id kept
// across a release and a new making, DM_VK_MOD_RELEASE off and on again, pinned modules, failed makings, and builder threads racing on one lease
#include <pthread.h>
#include <stdio.h>
#include "../../gfx/vk_android/vka_mod_lease.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint64_t g_id;
// One builder's hold, as slot_get does it: a module made when none is (handle `make`, 0 = the making fails)
static uint64_t take(vka_mod_lease *l, uint64_t make, uint64_t *dropped) {
    uint64_t h = 0, d = 0; *dropped = 0;
    int st = vka_ml_get(l, &h);
    if (st > 0) return h;
    if (st < 0) return 0;
    h = vka_ml_put(l, make, 7, &g_id, &d);
    *dropped = d;
    return h;
}

static void counts(void) {
    vka_mod_lease l = {0}; uint64_t d;
    CHECK(take(&l, 0x100, &d) == 0x100 && l.refs == 1 && l.id && l.state == VKA_ML_OK, "first hold makes it");
    uint64_t id = l.id;
    CHECK(take(&l, 0x999, &d) == 0x100 && l.refs == 2 && !d, "second hold takes the made one");
    CHECK(vka_ml_drop(&l, 1) == 0 && l.refs == 1 && l.h == 0x100, "2 -> 1: stays");
    CHECK(vka_ml_drop(&l, 1) == 0x100 && l.refs == 0 && !l.h, "1 -> 0: released");
    CHECK(take(&l, 0x200, &d) == 0x200 && l.id == id && l.refs == 1, "made again: a new handle, the same id");
    CHECK(vka_ml_drop(&l, 1) == 0x200, "released again");
    // What else decides the content changed (the pool reads' flags): a new id
    uint64_t h = 0; CHECK(vka_ml_get(&l, &h) == 0, "none made");
    CHECK(vka_ml_put(&l, 0x300, 8, &g_id, &d) == 0x300 && l.id != id, "another tag: another id");
    vka_ml_drop(&l, 1);
}

static void release_switch(void) {
    vka_mod_lease l = {0}; uint64_t d;
    take(&l, 0x10, &d);
    CHECK(vka_ml_drop(&l, 0) == 0 && l.h == 0x10 && !l.refs, "DM_VK_MOD_RELEASE=0: kept with no hold");
    CHECK(take(&l, 0x99, &d) == 0x10 && l.refs == 1, "the kept one is held again");
    CHECK(vka_ml_drop(&l, 1) == 0x10 && !l.h, "turned on: the next last hold releases it");
    // A hold never given back (a caller outside any vka_mods): kept for good
    take(&l, 0x20, &d); take(&l, 0x99, &d);
    CHECK(vka_ml_drop(&l, 1) == 0 && l.h == 0x20, "one hold left: stays");
}

static void pinned(void) {
    vka_mod_lease l = {0}; uint64_t d;
    vka_ml_pin(&l, 0x40, &g_id);
    CHECK(l.id && l.state == VKA_ML_OK, "pinned: an id");
    CHECK(take(&l, 0x99, &d) == 0x40 && !d, "pinned: held");
    CHECK(vka_ml_drop(&l, 1) == 0 && l.h == 0x40, "pinned: never released");
}

static void failures(void) {
    vka_mod_lease l = {0}; uint64_t d, h = 0;
    CHECK(take(&l, 0, &d) == 0 && l.state == VKA_ML_FAILED && !l.refs, "first making fails: no hold");
    CHECK(vka_ml_get(&l, &h) == -1 && !l.refs, "never tried again");
    // A module made before: a later failure fails that build only, the recipe is kept
    vka_mod_lease m = {0};
    take(&m, 0x50, &d); uint64_t id = m.id; vka_ml_drop(&m, 1);
    CHECK(take(&m, 0, &d) == 0 && m.state == VKA_ML_OK && !m.refs && m.id == id, "a failure after a success: still OK, no hold");
    CHECK(take(&m, 0x51, &d) == 0x51 && m.id == id, "made at the next try, the same id");
    // Two threads making at once: the second's module is destroyed, the first one's held (and a failure then takes the made one, never overwrites it)
    vka_mod_lease r = {0}; uint64_t a = 0, b = 0;
    CHECK(vka_ml_get(&r, &a) == 0 && vka_ml_get(&r, &b) == 0, "both miss");
    CHECK(vka_ml_put(&r, 0x60, 7, &g_id, &d) == 0x60 && !d, "first in");
    CHECK(vka_ml_put(&r, 0x61, 7, &g_id, &d) == 0x60 && d == 0x61 && r.refs == 2, "second: dropped, holds the first");
    vka_mod_lease q = {0};
    vka_ml_get(&q, &a); vka_ml_get(&q, &b);
    vka_ml_put(&q, 0x70, 7, &g_id, &d);
    CHECK(vka_ml_put(&q, 0, 7, &g_id, &d) == 0x70 && !d && q.h == 0x70 && q.refs == 2 && q.state == VKA_ML_OK, "a failed making takes the made one, overwrites nothing");
}

// Builders on threads, each taking and giving back the lease under one lock: the module is never released while held, every release is of the handle made
static vka_mod_lease g_l; static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER; static uint64_t g_next = 0x1000, g_made, g_raced, g_freed; static int g_bad;
static void *builder(void *arg) {
    (void)arg;
    for (int i = 0; i < 20000; i++) {
        uint64_t h = 0, d = 0;
        pthread_mutex_lock(&g_mu); int st = vka_ml_get(&g_l, &h); pthread_mutex_unlock(&g_mu);
        if (!st) {
            pthread_mutex_lock(&g_mu); uint64_t m = ++g_next; pthread_mutex_unlock(&g_mu);   // (made outside the lock)
            pthread_mutex_lock(&g_mu); h = vka_ml_put(&g_l, m, 7, &g_id, &d); if (!d) g_made++; else g_raced++; pthread_mutex_unlock(&g_mu);
        }
        pthread_mutex_lock(&g_mu);
        if (g_l.h != h || !g_l.refs) g_bad++;   // held: still the one taken
        uint64_t gone = vka_ml_drop(&g_l, i % 7 != 0);
        if (gone) { if (gone != h) g_bad++; g_freed++; }
        pthread_mutex_unlock(&g_mu);
    }
    return NULL;
}
static void threads(void) {
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, builder, NULL);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    uint64_t left = g_l.h ? 1 : 0;
    CHECK(!g_bad, "%d holds saw their module released or replaced", g_bad);
    CHECK(!g_l.refs, "no hold left: %u", g_l.refs);
    CHECK(g_made >= 1 && g_freed + left == g_made, "every module put in is released or kept (%llu made, %llu released, %llu kept, %llu raced)", (unsigned long long)g_made,
          (unsigned long long)g_freed, (unsigned long long)left, (unsigned long long)g_raced);
}

int main(void) {
    counts(); release_switch(); pinned(); failures(); threads();
    if (fails) { printf("t_android_mod_lease: %d failures\n", fails); return 1; }
    printf("t_android_mod_lease: ok\n");
    return 0;
}

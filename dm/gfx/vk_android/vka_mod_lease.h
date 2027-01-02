// A shader module's lifetime by holds (vka_shader.c "Module holds"): Vulkan-free, so the host test t_android_mod_lease.c runs it. A lease is one module recipe of a
// shader (its base module, a variant, a retype, a fold, a link): its handle while one is made (h, 0 = none), the builders holding it (refs), what making it gave
// (state), and a stable identity (id) that the graphics pipeline library keys take instead of the handle, which the driver may hand out again for another module once
// this one is destroyed. Every function here runs under the owner's lock (vka_shader.c g_mu); the caller makes and destroys the Vulkan module outside it.
// The contract: a held module stays made; the last hold given back destroys it when releasing is on (DM_VK_MOD_RELEASE) and the lease is not pinned (a derived
// shader's own module, which nothing can make again); a module made again keeps its id unless what else decides its content (tag) changed; a recipe whose first
// making failed is never tried again, while a later failure of one made before (an out-of-memory) fails only that build
#ifndef VKA_MOD_LEASE_H
#define VKA_MOD_LEASE_H
#include <stdint.h>

enum { VKA_ML_UNKNOWN, VKA_ML_OK, VKA_ML_FAILED };
typedef struct { uint64_t h, id; uint32_t refs, tag; uint8_t state, pinned; } vka_mod_lease;

// A hold of l's module: 1 = *h is made and now held; 0 = none is made, the caller makes one and gives it to vka_ml_put; -1 = its first making failed (none is made again)
static inline int vka_ml_get(vka_mod_lease *l, uint64_t *h) {
    if (l->h) { l->refs++; *h = l->h; return 1; }
    return l->state == VKA_ML_FAILED ? -1 : 0;
}
// After vka_ml_get gave 0: made (0 = the making failed) with tag. Returns the module now held (0 = none). *drop: a module the caller destroys, made while another thread
// put one in (that one is held instead). *next_id: the owner's id counter
static inline uint64_t vka_ml_put(vka_mod_lease *l, uint64_t made, uint32_t tag, uint64_t *next_id, uint64_t *drop) {
    *drop = 0;
    if (l->h) { l->refs++; *drop = made; return l->h; }
    if (!made) { if (l->state == VKA_ML_UNKNOWN) l->state = VKA_ML_FAILED; return 0; }
    if (!l->id || l->tag != tag) l->id = ++*next_id;
    l->h = made; l->tag = tag; l->state = VKA_ML_OK; l->refs++;
    return made;
}
// A hold given back. Returns the module the caller destroys (0 = it stays: still held, releasing off, or pinned)
static inline uint64_t vka_ml_drop(vka_mod_lease *l, int release) {
    if (l->refs) l->refs--;
    if (l->refs || !release || l->pinned || !l->h) return 0;
    uint64_t h = l->h; l->h = 0; return h;
}
// A module that cannot be made again (a derived shader's own): kept for the process
static inline void vka_ml_pin(vka_mod_lease *l, uint64_t h, uint64_t *next_id) {
    l->h = h; l->id = ++*next_id; l->tag = 0; l->state = VKA_ML_OK; l->pinned = 1;
}
#endif

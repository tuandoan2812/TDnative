// CPU-side NVN texture registry. The includer supplies treg_ent and holds the registry lock.
#ifndef VKA_TREG_H
#define VKA_TREG_H
#include <stdlib.h>
#include <stdint.h>
#include "../nvn/nvn_dpool.h"

enum { TREG_PAGE = 256, TREG_GPU = 1 << 20, TREG_PAGES = NVN_NDPOOL * TREG_GPU / TREG_PAGE };
static treg_ent *g_tpage[TREG_PAGES];
static unsigned g_torigin[TREG_PAGES];   // insertion order: stable capture ordinals without scanning holes
static int g_ntreg;
static const treg_ent *treg_lookup(int id) {
    static const treg_ent empty;
    unsigned p = (unsigned)id / TREG_PAGE;
    return p < TREG_PAGES && g_tpage[p] ? &g_tpage[p][(unsigned)id % TREG_PAGE] : &empty;
}
static int treg_id(int i) { return (int)g_torigin[i / TREG_PAGE] + i % TREG_PAGE; }
static treg_ent *treg_at(int i) { return &g_tpage[g_torigin[i / TREG_PAGE] / TREG_PAGE][i % TREG_PAGE]; }
static treg_ent *treg_add(int id) {
    unsigned p = (unsigned)id / TREG_PAGE;
    if (id <= 0 || p >= TREG_PAGES) return NULL;
    if (!g_tpage[p]) {
        g_tpage[p] = calloc(TREG_PAGE, sizeof(treg_ent));
        if (!g_tpage[p]) return NULL;
        g_torigin[g_ntreg / TREG_PAGE] = p * TREG_PAGE;
        g_ntreg += TREG_PAGE;
    }
    return &g_tpage[p][(unsigned)id % TREG_PAGE];
}

// Each GPU registration belongs to one bucket of serials. Links live in the
// existing sparse pages and are updated under the same lock as the serial.
// Zero is never registered. IDs outside the GPU table are capture-only here.
enum { TREG_BUCKETS = 16384 };
static int g_thead[TREG_BUCKETS];
static unsigned treg_bucket(uint64_t serial) { return serial % TREG_BUCKETS; }
static treg_ent *treg_link(int id) { return &g_tpage[id / TREG_PAGE][id % TREG_PAGE]; }
static void treg_relink(int id, treg_ent *entry, uint64_t serial) {
    uint64_t old = entry->t.serial;
    if (id >= TREG_GPU || old == serial) return;
    if (old) {
        if (entry->prev) treg_link(entry->prev)->next = entry->next;
        else g_thead[treg_bucket(old)] = entry->next;
        if (entry->next) treg_link(entry->next)->prev = entry->prev;
    }
    entry->prev = entry->next = 0;
    if (serial) {
        int *head = &g_thead[treg_bucket(serial)];
        entry->next = *head;
        if (*head) treg_link(*head)->prev = id;
        *head = id;
    }
}
static int treg_match(uint64_t serial, int after) {
    int id = after ? treg_link(after)->next : g_thead[treg_bucket(serial)];
    while (id && treg_link(id)->t.serial != serial) id = treg_link(id)->next;
    return id;
}
#endif

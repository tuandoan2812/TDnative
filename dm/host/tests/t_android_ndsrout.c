// Which store a replaced NDSR upscaler's SGSR 1 / FSR 1 pass uses for its output image (dm/gfx/vk_android/vka_ndsr_out.h; vka_draw.c nf_out_kind): B10G11R11 as before, an
// R8G8B8A8_UNORM output only with the profile's ndsr_rgba8, the generated vka_ndsr_rgba8_spv.h built in and a device that stores to it; every other case leaves the pass to the
// caller's stretch blit or the network, exactly as without the key (a clean checkout has no vka_ndsr_rgba8_spv.h)
#include <stdio.h>
#include "../../gfx/vk_android/vka_ndsr_out.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

int main(void) {
    int why;
    // B10G11R11 outputs: always the existing store, whatever the key, the header or the RGBA8 storage
    for (int key = 0; key < 2; key++) for (int hdr = 0; hdr < 2; hdr++) for (int st = 0; st < 2; st++) {
        why = -1; int k = ndsr_out_kind(1, 0, key, hdr, st, &why);
        CHECK(k == NDSR_OUT_B10G11R11 && why == NDSR_OUT_WHY_NONE, "B10G11R11 key %d header %d storage %d: %d why %d", key, hdr, st, k, why);
    }
    // an R8G8B8A8_UNORM output, key off: none, with or without the header (the stretch's blit, as before the key existed), no reason (nothing to say)
    for (int hdr = 0; hdr < 2; hdr++) for (int st = 0; st < 2; st++) {
        why = -1; int k = ndsr_out_kind(0, 1, 0, hdr, st, &why);
        CHECK(k == NDSR_OUT_NONE && why == NDSR_OUT_WHY_NONE, "RGBA8 key off header %d storage %d: %d why %d", hdr, st, k, why);
    }
    // key on, no generated header (the PR's own state): none, and the reason is the missing header whatever the device says
    for (int st = 0; st < 2; st++) {
        why = -1; int k = ndsr_out_kind(0, 1, 1, 0, st, &why);
        CHECK(k == NDSR_OUT_NONE && why == NDSR_OUT_WHY_NO_HEADER, "RGBA8 key on, no header, storage %d: %d why %d", st, k, why);
    }
    // key on, header built in: the RGBA8 store where the device stores to the format, else none with its reason
    why = -1; CHECK(ndsr_out_kind(0, 1, 1, 1, 1, &why) == NDSR_OUT_RGBA8 && why == NDSR_OUT_WHY_NONE, "RGBA8 key on, header, storage: why %d", why);
    why = -1; CHECK(ndsr_out_kind(0, 1, 1, 1, 0, &why) == NDSR_OUT_NONE && why == NDSR_OUT_WHY_NO_STORAGE, "RGBA8 key on, header, no storage: why %d", why);
    // another format (neither): none, with or without the key
    for (int key = 0; key < 2; key++) for (int hdr = 0; hdr < 2; hdr++) {
        why = -1; int k = ndsr_out_kind(0, 0, key, hdr, 1, &why);
        CHECK(k == NDSR_OUT_NONE && why == NDSR_OUT_WHY_NONE, "other format key %d header %d: %d why %d", key, hdr, k, why);
    }
    // a caller may pass no reason
    CHECK(ndsr_out_kind(0, 1, 1, 1, 1, 0) == NDSR_OUT_RGBA8, "no why pointer");
    CHECK(ndsr_out_kind(0, 1, 1, 0, 1, 0) == NDSR_OUT_NONE, "no why pointer, no header");
    if (fails) { printf("%d failed\n", fails); return 1; }
    printf("t_android_ndsrout: ok\n");
    return 0;
}

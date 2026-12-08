// Which store a replaced NDSR upscaler's SGSR 1 / FSR 1 pass uses for its output image (vka_draw.c ndsr_fsr / ndsr_sgsr, DM_VK_NDSR): the B10G11R11 stores of
// vka_ndsr_fsr.h and vka_ndsr_sgsr.h, or with the profile's ndsr_rgba8 the R8G8B8A8_UNORM store (-DNDSR_RGBA8 of fsr/ndsr_out.h), whose SPIR-V is in vka_ndsr_rgba8_spv.h:
// a header made by fsr/ndsr_rgba8_spv.py, not kept in the tree, included where it exists (__has_include). Without it the profile's key has no effect and an RGBA8
// output keeps the stretch's blit, as without the key. Pure decision, no Vulkan (dm/host/tests/t_android_ndsrout.c)
#pragma once

enum { NDSR_OUT_NONE, NDSR_OUT_B10G11R11, NDSR_OUT_RGBA8 };                       // the store: none (the caller does not replace the pass), floats / packed words, RGBA8
enum { NDSR_OUT_WHY_NONE, NDSR_OUT_WHY_NO_HEADER, NDSR_OUT_WHY_NO_STORAGE };        // why an RGBA8 output with the key on is not stored: no vka_ndsr_rgba8_spv.h, no storage use
// b10: the output texture's format is B10G11R11; rgba8: it is R8G8B8A8_UNORM; key: the profile's ndsr_rgba8; header: vka_ndsr_rgba8_spv.h was included; storage: the device stores
// to R8G8B8A8_UNORM (read only when the other three allow it). *why (optional) says why an RGBA8 output with the key on got NDSR_OUT_NONE
static inline int ndsr_out_kind(int b10, int rgba8, int key, int header, int storage, int *why) {
    int w = NDSR_OUT_WHY_NONE, k = NDSR_OUT_NONE;
    if (b10) k = NDSR_OUT_B10G11R11;
    else if (rgba8 && key) { if (!header) w = NDSR_OUT_WHY_NO_HEADER; else if (!storage) w = NDSR_OUT_WHY_NO_STORAGE; else k = NDSR_OUT_RGBA8; }
    if (why) *why = w;
    return k;
}

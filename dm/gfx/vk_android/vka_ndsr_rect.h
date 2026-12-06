// The rectangle a replaced NDSR upscaler writes (vka_draw.c, DM_VK_NDSR): the whole output image, or with the profile's ndsr_dst_crop the size of the game's window
// crop (nvnWindowSetCrop) from the image's origin. A game whose upscaler writes only the top-left part of a larger image and presents that part (Xenoblade Chronicles 3 -
// Nintendo Switch 2 Edition: 1536x864 to 3072x1728 of a 3840x2160 window image in console mode, 1280x720 to 1920x1080 in handheld mode) otherwise gets the picture
// stretched over the whole image and shown zoomed from the top-left corner. The crop is taken only when it has the input's shape (to a pixel either way) and starts at
// the origin; it is clamped to the image. Pure arithmetic, no Vulkan (dm/host/tests/t_android_ndsrrect.c)
#pragma once
#include <stdint.h>

enum { NDSR_RECT_IMAGE, NDSR_RECT_CROP, NDSR_RECT_NO_CROP, NDSR_RECT_ORIGIN, NDSR_RECT_SHAPE };   // what the rectangle is and why
static inline const char *ndsr_rect_why(int k) {
    return k == NDSR_RECT_CROP ? "the window crop" : k == NDSR_RECT_NO_CROP ? "the whole image (no window crop)" : k == NDSR_RECT_ORIGIN ? "the whole image (the crop is not at 0,0)"
         : k == NDSR_RECT_SHAPE ? "the whole image (the crop's shape is not the input's)" : "the whole image";
}
// img: the output image's size; in: the input's; crop x, y, w, h: the window crop (w or h 0: none); on: the profile's key. *rw x *rh: the rectangle from 0,0
static inline int ndsr_dst_rect(uint32_t img_w, uint32_t img_h, uint32_t in_w, uint32_t in_h, int on, int cx, int cy, int cw, int ch, uint32_t *rw, uint32_t *rh) {
    *rw = img_w; *rh = img_h;
    if (!on) return NDSR_RECT_IMAGE;
    if (cw <= 0 || ch <= 0 || !in_w || !in_h) return NDSR_RECT_NO_CROP;
    if (cx || cy) return NDSR_RECT_ORIGIN;
    uint32_t w = (uint32_t)cw < img_w ? (uint32_t)cw : img_w, h = (uint32_t)ch < img_h ? (uint32_t)ch : img_h;
    if (w == img_w && h == img_h) return NDSR_RECT_IMAGE;
    // the same shape as the input: an input made from the crop by a ceil per side (in = crop x r + e, 0 <= e < 1) gives |w x in_h - h x in_w| < max(w, h) at any ratio
    // (the old bound, max(in_w, in_h), refused a x3 input such as 854x480 for a 2560x1440 crop); two or more output pixels off stays another shape
    int64_t d = (int64_t)w * in_h - (int64_t)h * in_w; if (d < 0) d = -d;
    if (d >= (int64_t)(w > h ? w : h)) return NDSR_RECT_SHAPE;
    *rw = w; *rh = h;
    return NDSR_RECT_CROP;
}
